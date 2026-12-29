// Headless depth capture tests for vkPost (depthCapture): renders depth the ways games do, with several depth images of
// which one is the scene's, and leaves it in different layouts. Run under the Khronos validation layer by
// tests/run-stress-tests.sh, which fails on validation errors (a wrong layout vkPost assumed shows there), and checks
// a screenshot of the frame with an effect that shows the depth buffer: it must be the scene's depth (0.25).
//
// usage: vkpost-depth-test <variant> [frames] [config written at frame 10]
//   renderpass  render passes and framebuffers; the scene's depth image is created after a "UI" one of the same size
//               that is used less, and a smaller "shadow map" used more; all images are created before any memory is bound
//   readonly    like renderpass, the scene's depth is left in SHADER_READ_ONLY_OPTIMAL (read by a post effect)
//   dynamic     dynamic rendering (Vulkan 1.3), separate depth layouts, vkCmdPipelineBarrier2 and vkQueueSubmit2
//   stencil     like renderpass with a depth and stencil format
//   imageless   imageless framebuffers
//   secondary   the barrier that leaves it read-only is in a secondary command buffer
//   order       the command buffer that leaves it read-only is recorded before the one that renders it, submitted after
//   resize      the window and the depth images change size on frame 30 (vkPost reads the old one when it is destroyed)
//   memreq      the memory size comes from vkGetDeviceImageMemoryRequirements before the images are created
// The game clears the scene's depth to 1.0 after it drew the scene (3000 vertices) and draws a weapon (6 vertices); the
// effects must get the scene's (depthBeforeClear):
//   cleared-renderpass   with a render pass that clears
//   cleared-stencil      the same with a depth and stencil format
//   cleared-dynamic      with a barrier from UNDEFINED and dynamic rendering that clears
//   cleared-attachments  with vkCmdClearAttachments, in the middle of a dynamic rendering
//   cleared-image        with vkCmdClearDepthStencilImage
//   cleared-secondary    the draws are in secondary command buffers
//   cleared-two          the weapon is in a command buffer of its own
//   cleared-resize       like cleared-renderpass, the window and the depth images change size on frame 30
//   cleared-query        like cleared-attachments, in a query that can't be interrupted: the effects get the weapon's
//   cleared-corner       only a corner is cleared: that's the scene's depth still, nothing to copy
//   cleared-never        draws like that, but no second clear: nothing to copy
// With a third argument, the program writes it to VKPOST_CONFIG_FILE on frame 10 (depthCapture turned on while running).

#include <vulkan/vulkan.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace
{
#define CHECK(expr) \
    do \
    { \
        VkResult r_ = (expr); \
        if (r_ < 0) \
        { \
            std::fprintf(stderr, "FAILED: %s returned %d (%s:%d)\n", #expr, (int) r_, __FILE__, __LINE__); \
            std::exit(1); \
        } \
    } while (false)

    std::string variant;

    VkInstance           instance;
    VkPhysicalDevice     physical;
    VkDevice             device;
    VkQueue              queue;
    uint32_t             family = 0;
    VkCommandPool        pool;
    VkSurfaceKHR         surface;
    VkSwapchainKHR       swapchain = VK_NULL_HANDLE;
    VkExtent2D           extent    = {320, 240};
    VkFormat             depthFormat;
    std::vector<VkImage> swapchainImages;

    PFN_vkCmdBeginRendering                pCmdBeginRendering                = nullptr;
    PFN_vkCmdEndRendering                  pCmdEndRendering                  = nullptr;
    PFN_vkCmdPipelineBarrier2              pCmdPipelineBarrier2              = nullptr;
    PFN_vkQueueSubmit2                     pQueueSubmit2                     = nullptr;
    PFN_vkGetDeviceImageMemoryRequirements pGetDeviceImageMemoryRequirements = nullptr;

    bool cleared()
    {
        return variant.rfind("cleared-", 0) == 0;
    }
    bool dynamic()
    {
        return variant == "dynamic" || variant == "cleared-dynamic" || variant == "cleared-attachments" || variant == "cleared-query"
               || variant == "cleared-corner";
    }
    bool readOnly()
    {
        return variant == "readonly" || variant == "secondary" || variant == "order";
    }

    struct DepthImage
    {
        VkImage        image       = VK_NULL_HANDLE;
        VkDeviceMemory memory      = VK_NULL_HANDLE;
        VkImageView    view        = VK_NULL_HANDLE;
        VkFramebuffer  framebuffer = VK_NULL_HANDLE;
        VkExtent2D     size;
        float          clear;
        int            passes;                             // render passes per frame
        VkImageLayout  layout = VK_IMAGE_LAYOUT_UNDEFINED; // where the last frame left it
    };
    // created in this order: the UI's (window size, 1 pass), the scene's (window size, 2 passes), a shadow map (3 passes)
    std::vector<DepthImage> depthImages;
    VkRenderPass            clearPass = VK_NULL_HANDLE; // clears, stores
    VkRenderPass            loadPass  = VK_NULL_HANDLE; // loads, stores

    VkImageAspectFlags depthAspects()
    {
        return depthFormat == VK_FORMAT_D32_SFLOAT || depthFormat == VK_FORMAT_D16_UNORM ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                                         : VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }

    // the layout of the scene's depth while it is rendered and after
    VkImageLayout attachmentLayout()
    {
        return dynamic() ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    VkImageLayout readLayout()
    {
        return dynamic() ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags)
    {
        VkPhysicalDeviceMemoryProperties properties;
        vkGetPhysicalDeviceMemoryProperties(physical, &properties);
        for (uint32_t i = 0; i < properties.memoryTypeCount; i++)
        {
            if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags)
                return i;
        }
        std::fprintf(stderr, "FAILED: no memory type\n");
        std::exit(1);
    }

    void createDevice()
    {
        const char*       extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
        VkApplicationInfo app          = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName           = "vkpost-depth-test";
        app.apiVersion                 = VK_API_VERSION_1_3;
        VkInstanceCreateInfo info      = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo          = &app;
        info.enabledExtensionCount     = 2;
        info.ppEnabledExtensionNames   = extensions;
        CHECK(vkCreateInstance(&info, nullptr, &instance));

        uint32_t count = 1;
        vkEnumeratePhysicalDevices(instance, &count, &physical);
        if (count == 0)
        {
            std::fprintf(stderr, "no Vulkan device\n");
            std::exit(2);
        }
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(physical, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_3)
        {
            std::fprintf(stderr, "the device has no Vulkan 1.3, skipped\n");
            std::exit(77);
        }

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
        for (uint32_t i = 0; i < familyCount; i++)
        {
            if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
            {
                family = i;
                break;
            }
        }

        float                   priority  = 1.0f;
        VkDeviceQueueCreateInfo queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex        = family;
        queueInfo.queueCount              = 1;
        queueInfo.pQueuePriorities        = &priority;

        VkPhysicalDeviceVulkan13Features features13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        features13.dynamicRendering                 = VK_TRUE;
        features13.synchronization2                 = VK_TRUE;
        features13.maintenance4                     = VK_TRUE;
        VkPhysicalDeviceVulkan12Features features12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        features12.pNext                            = &features13;
        features12.separateDepthStencilLayouts      = VK_TRUE;
        features12.imagelessFramebuffer             = VK_TRUE;

        const char*        deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo deviceInfo         = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.pNext                      = &features12;
        deviceInfo.queueCreateInfoCount       = 1;
        deviceInfo.pQueueCreateInfos          = &queueInfo;
        deviceInfo.enabledExtensionCount      = 1;
        deviceInfo.ppEnabledExtensionNames    = deviceExtensions;
        CHECK(vkCreateDevice(physical, &deviceInfo, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);

        pCmdBeginRendering   = (PFN_vkCmdBeginRendering) vkGetDeviceProcAddr(device, "vkCmdBeginRendering");
        pCmdEndRendering     = (PFN_vkCmdEndRendering) vkGetDeviceProcAddr(device, "vkCmdEndRendering");
        pCmdPipelineBarrier2 = (PFN_vkCmdPipelineBarrier2) vkGetDeviceProcAddr(device, "vkCmdPipelineBarrier2");
        pQueueSubmit2        = (PFN_vkQueueSubmit2) vkGetDeviceProcAddr(device, "vkQueueSubmit2");
        pGetDeviceImageMemoryRequirements =
            (PFN_vkGetDeviceImageMemoryRequirements) vkGetDeviceProcAddr(device, "vkGetDeviceImageMemoryRequirements");
        if (!pCmdBeginRendering || !pCmdEndRendering || !pCmdPipelineBarrier2 || !pQueueSubmit2 || !pGetDeviceImageMemoryRequirements)
        {
            std::fprintf(stderr, "FAILED: Vulkan 1.3 functions missing\n");
            std::exit(1);
        }

        VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags                   = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex        = family;
        CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));

        depthFormat = VK_FORMAT_D32_SFLOAT;
        if (variant == "stencil" || variant == "cleared-stencil")
        {
            for (VkFormat format : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT})
            {
                VkFormatProperties formatProperties;
                vkGetPhysicalDeviceFormatProperties(physical, format, &formatProperties);
                if (formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
                {
                    depthFormat = format;
                    break;
                }
            }
        }

        VkHeadlessSurfaceCreateInfoEXT surfaceInfo = {VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
        CHECK(vkCreateHeadlessSurfaceEXT(instance, &surfaceInfo, nullptr, &surface));
    }

    void createSwapchain()
    {
        VkSurfaceCapabilitiesKHR caps;
        CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
        uint32_t formatCount = 0;
        CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, nullptr));
        std::vector<VkSurfaceFormatKHR> formats(formatCount);
        CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, formats.data()));
        VkBool32 supported = VK_FALSE;
        CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface, &supported));
        // a UNORM format: the screenshot then has the depth values themselves
        VkSurfaceFormatKHR format = formats[0];
        for (const auto& f : formats)
        {
            if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM)
            {
                format = f;
                break;
            }
        }

        VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface                  = surface;
        info.minImageCount            = std::max(caps.minImageCount, 3u);
        if (caps.maxImageCount)
            info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
        info.imageFormat      = format.format;
        info.imageColorSpace  = format.colorSpace;
        info.imageExtent      = extent;
        info.imageArrayLayers = 1;
        info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.preTransform     = caps.currentTransform;
        info.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        info.presentMode      = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped          = VK_TRUE;
        VkSwapchainKHR old    = swapchain;
        info.oldSwapchain     = old;
        CHECK(vkCreateSwapchainKHR(device, &info, nullptr, &swapchain));
        if (old)
            vkDestroySwapchainKHR(device, old, nullptr);

        uint32_t count = 0;
        CHECK(vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr));
        swapchainImages.resize(count);
        CHECK(vkGetSwapchainImagesKHR(device, swapchain, &count, swapchainImages.data()));
    }

    void createRenderPasses()
    {
        if (dynamic())
            return;
        for (int load = 0; load < 2; load++)
        {
            VkAttachmentDescription attachment = {};
            attachment.format                  = depthFormat;
            attachment.samples                 = VK_SAMPLE_COUNT_1_BIT;
            attachment.loadOp                  = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachment.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp           = attachment.loadOp;
            attachment.stencilStoreOp          = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.initialLayout           = load ? attachmentLayout() : VK_IMAGE_LAYOUT_UNDEFINED;
            attachment.finalLayout             = attachmentLayout();

            VkAttachmentReference reference = {0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
            VkSubpassDescription  subpass   = {};
            subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.pDepthStencilAttachment = &reference;

            // the depth of the previous render pass (and frame) before this one's tests
            VkSubpassDependency dependency = {};
            dependency.srcSubpass          = VK_SUBPASS_EXTERNAL;
            dependency.dstSubpass          = 0;
            dependency.srcStageMask =
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            dependency.dstStageMask  = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            dependency.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            dependency.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

            VkRenderPassCreateInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            info.attachmentCount        = 1;
            info.pAttachments           = &attachment;
            info.subpassCount           = 1;
            info.pSubpasses             = &subpass;
            info.dependencyCount        = 1;
            info.pDependencies          = &dependency;
            CHECK(vkCreateRenderPass(device, &info, nullptr, load ? &loadPass : &clearPass));
        }
    }

    VkImageCreateInfo depthImageInfo(VkExtent2D size)
    {
        VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType         = VK_IMAGE_TYPE_2D;
        info.format            = depthFormat;
        info.extent            = {size.width, size.height, 1};
        info.mipLevels         = 1;
        info.arrayLayers       = 1;
        info.samples           = VK_SAMPLE_COUNT_1_BIT;
        info.tiling            = VK_IMAGE_TILING_OPTIMAL;
        // read by the game itself too in the variants that leave it read-only
        info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | (readOnly() ? VK_IMAGE_USAGE_SAMPLED_BIT : 0)
                     | (variant == "cleared-image" ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0);
        return info;
    }

    void createDepthImages()
    {
        const VkExtent2D shadow = {256, 256};
        depthImages             = {{}, {}, {}};
        depthImages[0].size     = extent;
        depthImages[0].clear    = 0.75f;
        depthImages[0].passes   = 1;
        depthImages[1].size     = extent;
        depthImages[1].clear    = 0.25f;
        depthImages[1].passes   = 2;
        depthImages[2].size     = shadow;
        depthImages[2].clear    = 0.5f;
        depthImages[2].passes   = 3;

        // memreq: the size is known before the images exist, like VKD3D-Proton's placed resources
        std::vector<VkDeviceSize> sizes;
        if (variant == "memreq")
        {
            for (auto& depth : depthImages)
            {
                VkImageCreateInfo               info    = depthImageInfo(depth.size);
                VkDeviceImageMemoryRequirements request = {VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS};
                request.pCreateInfo                     = &info;
                VkMemoryRequirements2 requirements      = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
                pGetDeviceImageMemoryRequirements(device, &request, &requirements);
                sizes.push_back(requirements.memoryRequirements.size);
            }
        }

        // all of them before memory is bound to any
        for (auto& depth : depthImages)
        {
            VkImageCreateInfo info = depthImageInfo(depth.size);
            CHECK(vkCreateImage(device, &info, nullptr, &depth.image));
        }
        for (size_t i = 0; i < depthImages.size(); i++)
        {
            auto&                depth = depthImages[i];
            VkMemoryRequirements requirements;
            vkGetImageMemoryRequirements(device, depth.image, &requirements);
            if (variant == "memreq" && requirements.size != sizes[i])
            {
                std::fprintf(stderr,
                             "FAILED: vkGetDeviceImageMemoryRequirements said %llu bytes, the image needs %llu\n",
                             (unsigned long long) sizes[i],
                             (unsigned long long) requirements.size);
            }
            VkMemoryAllocateInfo allocate = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize       = variant == "memreq" ? sizes[i] : requirements.size;
            allocate.memoryTypeIndex      = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            CHECK(vkAllocateMemory(device, &allocate, nullptr, &depth.memory));
            CHECK(vkBindImageMemory(device, depth.image, depth.memory, 0));

            VkImageViewCreateInfo view       = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image                       = depth.image;
            view.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
            view.format                      = depthFormat;
            view.subresourceRange.aspectMask = dynamic() ? VK_IMAGE_ASPECT_DEPTH_BIT : depthAspects();
            view.subresourceRange.levelCount = 1;
            view.subresourceRange.layerCount = 1;
            CHECK(vkCreateImageView(device, &view, nullptr, &depth.view));

            if (dynamic())
                continue;
            VkFramebufferCreateInfo framebuffer = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebuffer.renderPass              = clearPass;
            framebuffer.attachmentCount         = 1;
            framebuffer.pAttachments            = &depth.view;
            framebuffer.width                   = depth.size.width;
            framebuffer.height                  = depth.size.height;
            framebuffer.layers                  = 1;

            // imageless: the framebuffer states the images' usage, as the game created them
            VkImageCreateInfo                imageInfo     = depthImageInfo(depth.size);
            VkFramebufferAttachmentImageInfo attachment    = {VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO};
            attachment.usage                               = imageInfo.usage;
            attachment.width                               = depth.size.width;
            attachment.height                              = depth.size.height;
            attachment.layerCount                          = 1;
            attachment.viewFormatCount                     = 1;
            attachment.pViewFormats                        = &depthFormat;
            VkFramebufferAttachmentsCreateInfo attachments = {VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO};
            attachments.attachmentImageInfoCount           = 1;
            attachments.pAttachmentImageInfos              = &attachment;
            if (variant == "imageless")
            {
                framebuffer.flags        = VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT;
                framebuffer.pNext        = &attachments;
                framebuffer.pAttachments = nullptr;
            }
            CHECK(vkCreateFramebuffer(device, &framebuffer, nullptr, &depth.framebuffer));
        }
    }

    void destroyDepthImages()
    {
        for (auto& depth : depthImages)
        {
            vkDestroyFramebuffer(device, depth.framebuffer, nullptr);
            vkDestroyImageView(device, depth.view, nullptr);
            vkDestroyImage(device, depth.image, nullptr);
            vkFreeMemory(device, depth.memory, nullptr);
        }
        depthImages.clear();
    }

    void barrier(VkCommandBuffer cb, DepthImage& depth, VkImageLayout from, VkImageLayout to)
    {
        if (dynamic())
        {
            VkImageMemoryBarrier2 barrier      = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask               = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.srcAccessMask              = VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.dstStageMask               = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.dstAccessMask              = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.oldLayout                  = from;
            barrier.newLayout                  = to;
            barrier.srcQueueFamilyIndex        = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex        = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                      = depth.image;
            barrier.subresourceRange           = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            VkDependencyInfo dependency        = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers    = &barrier;
            pCmdPipelineBarrier2(cb, &dependency);
        }
        else
        {
            VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask        = VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask        = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.oldLayout            = from;
            barrier.newLayout            = to;
            barrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                = depth.image;
            barrier.subresourceRange     = {depthAspects(), 0, 1, 0, 1};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
        depth.layout = to;
    }

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline       pipeline       = VK_NULL_HANDLE; // draws nothing, for the draws that count
    VkQueryPool      queryPool      = VK_NULL_HANDLE;
    VkCommandBuffer  drawBuffers[2] = {};             // secondary ones, of the scene and the weapon

    void createPipeline()
    {
        // gl_Position = vec4(0.0, 0.0, -1.0, 1.0)
        static const uint32_t code[] = {
        0x07230203, 0x00010000, 0x0008000b, 0x00000016, 0x00000000, 0x00020011, 0x00000001, 0x0006000b, 0x00000001, 0x4c534c47,
        0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001, 0x0006000f, 0x00000000, 0x00000004, 0x6e69616d,
        0x00000000, 0x0000000d, 0x00030047, 0x0000000b, 0x00000002, 0x00050048, 0x0000000b, 0x00000000, 0x0000000b, 0x00000000,
        0x00050048, 0x0000000b, 0x00000001, 0x0000000b, 0x00000001, 0x00050048, 0x0000000b, 0x00000002, 0x0000000b, 0x00000003,
        0x00050048, 0x0000000b, 0x00000003, 0x0000000b, 0x00000004, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002,
        0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008, 0x00000020,
        0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000001, 0x0004001c, 0x0000000a, 0x00000006, 0x00000009, 0x0006001e,
        0x0000000b, 0x00000007, 0x00000006, 0x0000000a, 0x0000000a, 0x00040020, 0x0000000c, 0x00000003, 0x0000000b, 0x0004003b,
        0x0000000c, 0x0000000d, 0x00000003, 0x00040015, 0x0000000e, 0x00000020, 0x00000001, 0x0004002b, 0x0000000e, 0x0000000f,
        0x00000000, 0x0004002b, 0x00000006, 0x00000010, 0x00000000, 0x0004002b, 0x00000006, 0x00000011, 0xbf800000, 0x0004002b,
        0x00000006, 0x00000012, 0x3f800000, 0x0007002c, 0x00000007, 0x00000013, 0x00000010, 0x00000010, 0x00000011, 0x00000012,
        0x00040020, 0x00000014, 0x00000003, 0x00000007, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8,
        0x00000005, 0x00050041, 0x00000014, 0x00000015, 0x0000000d, 0x0000000f, 0x0003003e, 0x00000015, 0x00000013, 0x000100fd,
        0x00010038,
        };
        VkShaderModuleCreateInfo moduleInfo = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize                 = sizeof(code);
        moduleInfo.pCode                    = code;
        VkShaderModule module;
        CHECK(vkCreateShaderModule(device, &moduleInfo, nullptr, &module));
        VkPipelineLayoutCreateInfo layoutInfo = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout));

        VkPipelineShaderStageCreateInfo stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stage.stage                           = VK_SHADER_STAGE_VERTEX_BIT;
        stage.module                          = module;
        stage.pName                           = "main";
        VkPipelineVertexInputStateCreateInfo   vertexInput = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly    = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology                                  = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkViewport                        view     = {0, 0, 16, 16, 0, 1};
        VkRect2D                          scissor  = {{0, 0}, {16, 16}};
        VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount                     = 1;
        viewport.pViewports                        = &view;
        viewport.scissorCount                      = 1;
        viewport.pScissors                         = &scissor;
        VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.lineWidth                              = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples                 = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth      = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineRenderingCreateInfo         rendering  = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.depthAttachmentFormat                  = depthFormat;
        VkGraphicsPipelineCreateInfo info                = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.pNext                                       = dynamic() ? &rendering : nullptr;
        info.stageCount                                  = 1;
        info.pStages                                     = &stage;
        info.pVertexInputState                           = &vertexInput;
        info.pInputAssemblyState                         = &assembly;
        info.pViewportState                              = &viewport;
        info.pRasterizationState                         = &raster;
        info.pMultisampleState                           = &multisample;
        info.pDepthStencilState                          = &depth;
        info.layout                                      = pipelineLayout;
        info.renderPass                                  = clearPass;
        CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
        vkDestroyShaderModule(device, module, nullptr);

        VkQueryPoolCreateInfo queries = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queries.queryType             = VK_QUERY_TYPE_OCCLUSION;
        queries.queryCount            = 1;
        CHECK(vkCreateQueryPool(device, &queries, nullptr, &queryPool));
        VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool                 = pool;
        allocate.level                       = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        allocate.commandBufferCount          = 2;
        CHECK(vkAllocateCommandBuffers(device, &allocate, drawBuffers));
    }

    // vertices in triangles, some of them as instances and with vkCmdDraw's sibling, in pieces like a game's
    void draw(VkCommandBuffer cb, uint32_t vertices)
    {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        for (uint32_t i = 0; i < vertices / 6; i++)
            vkCmdDraw(cb, 3, 2, 0, 0);
    }

    void beginDepthPass(VkCommandBuffer cb, DepthImage& depth, bool clears, float value, bool secondary = false)
    {
        VkClearValue clear       = {};
        clear.depthStencil.depth = value;
        if (dynamic())
        {
            VkRenderingAttachmentInfo attachment = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            attachment.imageView                 = depth.view;
            attachment.imageLayout               = attachmentLayout();
            attachment.loadOp                    = clears ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.clearValue                = clear;
            VkRenderingInfo rendering            = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            rendering.renderArea.extent          = depth.size;
            rendering.layerCount                 = 1;
            rendering.pDepthAttachment           = &attachment;
            pCmdBeginRendering(cb, &rendering);
            return;
        }
        VkRenderPassBeginInfo begin = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass            = clears ? clearPass : loadPass;
        begin.framebuffer           = depth.framebuffer;
        begin.renderArea.extent     = depth.size;
        begin.clearValueCount       = 1;
        begin.pClearValues          = &clear;
        vkCmdBeginRenderPass(cb, &begin, secondary ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
    }
    void endDepthPass(VkCommandBuffer cb)
    {
        if (dynamic())
            pCmdEndRendering(cb);
        else
            vkCmdEndRenderPass(cb);
    }

    // the variants that clear the scene's depth: a shadow map, the scene, and the weapon with cleared depth, which can go
    // into a command buffer of its own
    void recordCleared(VkCommandBuffer cb, VkCommandBuffer weapon)
    {
        DepthImage& shadow = depthImages[2];
        DepthImage& scene  = depthImages[1];
        const bool  secondaries = variant == "cleared-secondary";
        if (variant == "cleared-query")
            vkCmdResetQueryPool(cb, queryPool, 0, 1);
        if (secondaries)
        {
            for (int i = 0; i < 2; i++)
            {
                VkCommandBufferInheritanceInfo inheritance = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
                inheritance.renderPass                     = clearPass;
                VkCommandBufferBeginInfo begin             = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                begin.flags            = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
                begin.pInheritanceInfo = &inheritance;
                CHECK(vkBeginCommandBuffer(drawBuffers[i], &begin));
                draw(drawBuffers[i], i == 0 ? 3000 : 6);
                CHECK(vkEndCommandBuffer(drawBuffers[i]));
            }
        }
        // more vertices than the scene, in an image that isn't the window's
        if (dynamic())
            barrier(cb, shadow, VK_IMAGE_LAYOUT_UNDEFINED, attachmentLayout());
        beginDepthPass(cb, shadow, true, 0.5f);
        draw(cb, 6000);
        endDepthPass(cb);

        if (dynamic())
            barrier(cb, scene, VK_IMAGE_LAYOUT_UNDEFINED, attachmentLayout());
        const bool query = variant == "cleared-query";
        beginDepthPass(cb, scene, true, scene.clear, secondaries);
        if (query)
            vkCmdBeginQuery(cb, queryPool, 0, 0);
        if (secondaries)
            vkCmdExecuteCommands(cb, 1, &drawBuffers[0]);
        else
            draw(cb, 3000);

        if (variant == "cleared-attachments" || query || variant == "cleared-corner")
        {
            VkClearAttachment clear             = {};
            clear.aspectMask                    = VK_IMAGE_ASPECT_DEPTH_BIT;
            clear.clearValue.depthStencil.depth = 1.0f;
            VkClearRect rect                    = {};
            rect.rect.extent                    = variant == "cleared-corner" ? VkExtent2D{32, 32} : scene.size;
            rect.layerCount                     = 1;
            vkCmdClearAttachments(cb, 1, &clear, 1, &rect);
            draw(cb, 6);
            if (query)
                vkCmdEndQuery(cb, queryPool, 0);
            endDepthPass(cb);
        }
        else
        {
            endDepthPass(cb);
            scene.layout = attachmentLayout();
            if (variant == "cleared-image")
            {
                barrier(weapon, scene, attachmentLayout(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkClearDepthStencilValue value = {1.0f, 0};
                VkImageSubresourceRange  range = {depthAspects(), 0, 1, 0, 1};
                vkCmdClearDepthStencilImage(weapon, scene.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
                barrier(weapon, scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, attachmentLayout());
                beginDepthPass(weapon, scene, false, 0.0f);
            }
            else
            {
                if (dynamic())
                    barrier(weapon, scene, VK_IMAGE_LAYOUT_UNDEFINED, attachmentLayout());
                beginDepthPass(weapon, scene, variant != "cleared-never", 1.0f, secondaries);
            }
            if (secondaries)
                vkCmdExecuteCommands(weapon, 1, &drawBuffers[1]);
            else
                draw(weapon, 6);
            endDepthPass(weapon);
        }
        scene.layout  = attachmentLayout();
        shadow.layout = attachmentLayout();
    }

    // the render passes of a frame: each clears its depth image in the first one and loads it in the others
    void recordPasses(VkCommandBuffer cb)
    {
        for (auto& depth : depthImages)
        {
            for (int pass = 0; pass < depth.passes; pass++)
            {
                // a render pass that clears starts from UNDEFINED, dynamic rendering needs the barrier for that
                if (dynamic() && pass == 0)
                    barrier(cb, depth, VK_IMAGE_LAYOUT_UNDEFINED, attachmentLayout());
                else if (depth.layout != VK_IMAGE_LAYOUT_UNDEFINED && depth.layout != attachmentLayout())
                    barrier(cb, depth, depth.layout, attachmentLayout());
                VkClearValue clear       = {};
                clear.depthStencil.depth = depth.clear;
                if (dynamic())
                {
                    VkRenderingAttachmentInfo attachment = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                    attachment.imageView                 = depth.view;
                    attachment.imageLayout               = attachmentLayout();
                    attachment.loadOp                    = pass == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                    attachment.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
                    attachment.clearValue                = clear;
                    VkRenderingInfo rendering            = {VK_STRUCTURE_TYPE_RENDERING_INFO};
                    rendering.renderArea.extent          = depth.size;
                    rendering.layerCount                 = 1;
                    rendering.pDepthAttachment           = &attachment;
                    pCmdBeginRendering(cb, &rendering);
                    pCmdEndRendering(cb);
                }
                else
                {
                    VkRenderPassAttachmentBeginInfo attachments = {VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO};
                    attachments.attachmentCount                 = 1;
                    attachments.pAttachments                    = &depth.view;
                    VkRenderPassBeginInfo begin                 = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                    begin.pNext                                 = variant == "imageless" ? &attachments : nullptr;
                    begin.renderPass                            = pass == 0 ? clearPass : loadPass;
                    begin.framebuffer                           = depth.framebuffer;
                    begin.renderArea.extent                     = depth.size;
                    begin.clearValueCount                       = 1;
                    begin.pClearValues                          = &clear;
                    vkCmdBeginRenderPass(cb, &begin, VK_SUBPASS_CONTENTS_INLINE);
                    vkCmdEndRenderPass(cb);
                }
                depth.layout = attachmentLayout();
            }
        }
    }

    // the swapchain image gets a color (the effects replace it with the depth)
    void recordColor(VkCommandBuffer cb, VkImage image)
    {
        VkImageSubresourceRange range   = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier    barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask           = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout               = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout               = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex     = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex     = VK_QUEUE_FAMILY_IGNORED;
        barrier.image                   = image;
        barrier.subresourceRange        = range;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkClearColorValue color = {{0.0f, 1.0f, 0.0f, 1.0f}};
        vkCmdClearColorImage(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    int run(int frames, const std::string& laterConfig)
    {
        createDevice();
        createSwapchain();
        createRenderPasses();
        createDepthImages();
        if (cleared())
            createPipeline();

        VkCommandBuffer             cbs[3];
        VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool                 = pool;
        allocate.level                       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount          = 2;
        CHECK(vkAllocateCommandBuffers(device, &allocate, cbs));
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        allocate.commandBufferCount = 1;
        CHECK(vkAllocateCommandBuffers(device, &allocate, &cbs[2]));

        VkFence               fence;
        VkFenceCreateInfo     fenceInfo = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkSemaphoreCreateInfo semInfo   = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore           acquired, rendered;
        CHECK(vkCreateFence(device, &fenceInfo, nullptr, &fence));
        CHECK(vkCreateSemaphore(device, &semInfo, nullptr, &acquired));
        CHECK(vkCreateSemaphore(device, &semInfo, nullptr, &rendered));

        for (int frame = 0; frame < frames; frame++)
        {
            if (frame == 10 && !laterConfig.empty())
            {
                const char* path = std::getenv("VKPOST_CONFIG_FILE");
                if (!path)
                {
                    std::fprintf(stderr, "FAILED: no VKPOST_CONFIG_FILE\n");
                    return 1;
                }
                std::ofstream(path) << laterConfig << "\n";
            }
            if (frame == 30 && (variant == "resize" || variant == "cleared-resize"))
            {
                // a new window size: new depth images, the old ones (one is read by vkPost) are destroyed
                CHECK(vkQueueWaitIdle(queue));
                destroyDepthImages();
                extent = {400, 300};
                createSwapchain();
                createDepthImages();
            }

            uint32_t index;
            CHECK(vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index));

            VkCommandBufferBeginInfo begin     = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags                        = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            DepthImage&                  scene = depthImages[1];
            std::vector<VkCommandBuffer> submit;
            if (variant == "order")
            {
                // the command buffer that leaves it read-only is recorded first, submitted last
                const VkImageLayout lastFrame = scene.layout;
                CHECK(vkBeginCommandBuffer(cbs[1], &begin));
                barrier(cbs[1], scene, attachmentLayout(), readLayout());
                CHECK(vkEndCommandBuffer(cbs[1]));
                scene.layout = lastFrame; // what the other one starts from
                CHECK(vkBeginCommandBuffer(cbs[0], &begin));
                recordPasses(cbs[0]);
                recordColor(cbs[0], swapchainImages[index]);
                CHECK(vkEndCommandBuffer(cbs[0]));
                scene.layout = readLayout();
                submit       = {cbs[0], cbs[1]};
            }
            else if (cleared())
            {
                const bool two = variant == "cleared-two";
                CHECK(vkBeginCommandBuffer(cbs[0], &begin));
                if (two)
                    CHECK(vkBeginCommandBuffer(cbs[1], &begin));
                recordCleared(cbs[0], two ? cbs[1] : cbs[0]);
                recordColor(cbs[0], swapchainImages[index]);
                CHECK(vkEndCommandBuffer(cbs[0]));
                submit = {cbs[0]};
                if (two)
                {
                    CHECK(vkEndCommandBuffer(cbs[1]));
                    submit.push_back(cbs[1]);
                }
            }
            else
            {
                CHECK(vkBeginCommandBuffer(cbs[0], &begin));
                recordPasses(cbs[0]);
                if (variant == "secondary")
                {
                    VkCommandBufferInheritanceInfo inheritance = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
                    VkCommandBufferBeginInfo       secondary   = begin;
                    secondary.pInheritanceInfo                 = &inheritance;
                    CHECK(vkBeginCommandBuffer(cbs[2], &secondary));
                    barrier(cbs[2], scene, attachmentLayout(), readLayout());
                    CHECK(vkEndCommandBuffer(cbs[2]));
                    vkCmdExecuteCommands(cbs[0], 1, &cbs[2]);
                }
                else if (readOnly() || dynamic())
                {
                    barrier(cbs[0], scene, attachmentLayout(), readLayout());
                }
                recordColor(cbs[0], swapchainImages[index]);
                CHECK(vkEndCommandBuffer(cbs[0]));
                submit = {cbs[0]};
            }

            VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            if (dynamic())
            {
                VkSemaphoreSubmitInfo wait    = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
                wait.semaphore                = acquired;
                wait.stageMask                = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                VkSemaphoreSubmitInfo signal  = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
                signal.semaphore              = rendered;
                signal.stageMask              = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                VkCommandBufferSubmitInfo cb  = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
                cb.commandBuffer              = submit[0];
                VkSubmitInfo2 info            = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
                info.waitSemaphoreInfoCount   = 1;
                info.pWaitSemaphoreInfos      = &wait;
                info.commandBufferInfoCount   = 1;
                info.pCommandBufferInfos      = &cb;
                info.signalSemaphoreInfoCount = 1;
                info.pSignalSemaphoreInfos    = &signal;
                CHECK(pQueueSubmit2(queue, 1, &info, fence));
            }
            else
            {
                VkSubmitInfo info         = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                info.waitSemaphoreCount   = 1;
                info.pWaitSemaphores      = &acquired;
                info.pWaitDstStageMask    = &waitStage;
                info.commandBufferCount   = static_cast<uint32_t>(submit.size());
                info.pCommandBuffers      = submit.data();
                info.signalSemaphoreCount = 1;
                info.pSignalSemaphores    = &rendered;
                CHECK(vkQueueSubmit(queue, 1, &info, fence));
            }

            VkPresentInfoKHR present   = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            present.waitSemaphoreCount = 1;
            present.pWaitSemaphores    = &rendered;
            present.swapchainCount     = 1;
            present.pSwapchains        = &swapchain;
            present.pImageIndices      = &index;
            CHECK(vkQueuePresentKHR(queue, &present));
            // one frame at a time: the command buffers and semaphores are used again
            CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
            CHECK(vkResetFences(device, 1, &fence));
            CHECK(vkQueueWaitIdle(queue));
            // vkPost looks for config changes twice a second
            if (!laterConfig.empty())
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        CHECK(vkDeviceWaitIdle(device));
        destroyDepthImages();
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        vkDestroyQueryPool(device, queryPool, nullptr);
        vkDestroyRenderPass(device, clearPass, nullptr);
        vkDestroyRenderPass(device, loadPass, nullptr);
        vkDestroyFence(device, fence, nullptr);
        vkDestroySemaphore(device, acquired, nullptr);
        vkDestroySemaphore(device, rendered, nullptr);
        vkDestroySwapchainKHR(device, swapchain, nullptr);
        vkDestroyCommandPool(device, pool, nullptr);
        vkDestroyDevice(device, nullptr);
        vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        return 0;
    }
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: vkpost-depth-test <variant> [frames] [config written at frame 10]\n");
        return 2;
    }
    variant                = argv[1];
    const char* variants[] = {"renderpass", "readonly", "dynamic", "stencil", "imageless", "secondary", "order", "resize", "memreq",
                              "cleared-renderpass", "cleared-stencil", "cleared-dynamic", "cleared-attachments", "cleared-image", "cleared-secondary",
                              "cleared-two", "cleared-resize", "cleared-query", "cleared-corner", "cleared-never"};
    if (std::none_of(std::begin(variants), std::end(variants), [](const char* v) { return variant == v; }))
    {
        std::fprintf(stderr, "unknown variant %s\n", argv[1]);
        return 2;
    }
    return run(argc > 2 ? std::atoi(argv[2]) : 60, argc > 3 ? argv[3] : "");
}
