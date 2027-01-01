// Headless stress tests for vkPost: drives the layer through the paths games hit, without a window
// (VK_EXT_headless_surface, e.g. lavapipe). Run under the Khronos validation layer by tests/run-stress-tests.sh,
// which fails on validation errors, sanitizer reports and crashes.
//
// usage: vkpost-stress-test <scenario> [frames]
//   frames      present frames on one swapchain: frames [count] [WIDTHxHEIGHT]
//   features2   device created with VkPhysicalDeviceFeatures2 in pNext (DXVK, VKD3D-Proton, most engines)
//   resize      recreate the swapchain many times with odd sizes, from 1x1 up, with and without oldSwapchain
//   multi       two swapchains presented with one vkQueuePresentKHR call, and one at a time
//   threads     two devices presenting from two threads at the same time
//   reload      rewrite VKPOST_CONFIG_FILE while presenting, so the effect chain is rebuilt again and again
//   acquire     the config changes once so that a new swapchain is needed, and the program doesn't look at what
//               vkQueuePresentKHR says: acquire 1 with vkAcquireNextImageKHR, 2 with vkAcquireNextImage2KHR
//   leak        destroy the device without destroying its swapchain first (seen in the wild)
//   images      vkGetSwapchainImagesKHR with too small arrays (VK_INCOMPLETE) and repeated calls
//   devices     create and destroy devices and swapchains in a loop
//   formats     a swapchain in every format the surface supports, 4 frames each
//   image       present a picture: image FILE.ppm [frames], the binary PPM (P6) scaled to the swapchain's size (point
//               sampled, like a game that renders at that size), for screenshots of the effects (the demo pictures)

#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace
{
    std::atomic<int> failures{0};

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

    void fail(const std::string& message)
    {
        std::fprintf(stderr, "FAILED: %s\n", message.c_str());
        failures++;
    }

    VkInstance createInstance()
    {
        const char*       extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
        VkApplicationInfo app          = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName           = "vkpost-stress-test";
        app.apiVersion                 = VK_API_VERSION_1_1;

        VkInstanceCreateInfo info    = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo        = &app;
        info.enabledExtensionCount   = 2;
        info.ppEnabledExtensionNames = extensions;

        VkInstance instance;
        CHECK(vkCreateInstance(&info, nullptr, &instance));
        return instance;
    }

    VkPhysicalDevice pickPhysicalDevice(VkInstance instance)
    {
        uint32_t count = 0;
        CHECK(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        if (count == 0)
        {
            std::fprintf(stderr, "no Vulkan device\n");
            std::exit(2);
        }
        std::vector<VkPhysicalDevice> devices(count);
        CHECK(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
        return devices[0];
    }

    struct Device
    {
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice         device         = VK_NULL_HANDLE;
        VkQueue          queue          = VK_NULL_HANDLE;
        uint32_t         queueFamily    = 0;
        VkCommandPool    pool           = VK_NULL_HANDLE;

        void create(VkPhysicalDevice physical, bool useFeatures2)
        {
            physicalDevice = physical;
            uint32_t count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
            for (uint32_t i = 0; i < count; i++)
            {
                if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
                {
                    queueFamily = i;
                    break;
                }
            }

            float                   priority  = 1.0f;
            VkDeviceQueueCreateInfo queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            queueInfo.queueFamilyIndex        = queueFamily;
            queueInfo.queueCount              = 1;
            queueInfo.pQueuePriorities        = &priority;

            const char*        extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
            VkDeviceCreateInfo info         = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
            info.queueCreateInfoCount       = 1;
            info.pQueueCreateInfos          = &queueInfo;
            info.enabledExtensionCount      = 1;
            info.ppEnabledExtensionNames    = extensions;

            // like DXVK: features in a VkPhysicalDeviceFeatures2 behind another structure, pEnabledFeatures NULL
            VkPhysicalDevice16BitStorageFeatures storage16 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
            VkPhysicalDeviceFeatures2            features2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            features2.features.samplerAnisotropy           = VK_FALSE;
            features2.features.shaderImageGatherExtended   = VK_FALSE;
            if (useFeatures2)
            {
                // not the first structure in the chain, to test the search
                storage16.pNext = &features2;
                info.pNext      = &storage16;
            }

            CHECK(vkCreateDevice(physical, &info, nullptr, &device));
            if (useFeatures2 && features2.features.shaderImageGatherExtended != VK_FALSE)
            {
                fail("the layer changed the application's VkPhysicalDeviceFeatures2 and didn't restore it");
            }
            vkGetDeviceQueue(device, queueFamily, 0, &queue);

            VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            poolInfo.flags                   = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            poolInfo.queueFamilyIndex        = queueFamily;
            CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));
        }

        void destroy()
        {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyDevice(device, nullptr);
            device = VK_NULL_HANDLE;
        }
    };

    VkSurfaceKHR createSurface(VkInstance instance)
    {
        VkHeadlessSurfaceCreateInfoEXT info = {VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
        VkSurfaceKHR                   surface;
        CHECK(vkCreateHeadlessSurfaceEXT(instance, &info, nullptr, &surface));
        return surface;
    }

    // a swapchain the test renders into by clearing its images with a different color every frame
    struct Swapchain
    {
        Device*                      pDevice   = nullptr;
        VkSurfaceKHR                 surface   = VK_NULL_HANDLE;
        VkSwapchainKHR               swapchain = VK_NULL_HANDLE;
        VkExtent2D                   extent    = {};
        std::vector<VkImage>         images;
        std::vector<VkCommandBuffer> commandBuffers;
        std::vector<VkFence>         fences; // per frame in flight
        std::vector<VkSemaphore>     acquired;
        std::vector<VkSemaphore>     rendered; // per swapchain image
        uint32_t                     frame      = 0;
        uint32_t                     lastImage  = 0;
        VkExtent2D                   requested  = {};
        int                          formatUsed = 0;
        int                          recreated  = 0; // after VK_SUBOPTIMAL_KHR
        // like programs that don't look at what vkQueuePresentKHR says, and make a new one when they can't get an image of
        // this one: 1 with vkAcquireNextImageKHR, 2 with vkAcquireNextImage2KHR
        int onAcquire = 0;
        // the image scenario: the picture (RGB) and the buffer of it in the swapchain's size and format
        const std::vector<uint8_t>* picture       = nullptr;
        uint32_t                    pictureWidth  = 0;
        uint32_t                    pictureHeight = 0;
        VkBuffer                    staging       = VK_NULL_HANDLE;
        VkDeviceMemory              stagingMemory = VK_NULL_HANDLE;
        VkExtent2D                  stagingExtent = {};
        VkFormat                    format        = VK_FORMAT_UNDEFINED;

        // the picture into the staging buffer, at the swapchain's size and in its format
        void fillStaging()
        {
            VkDevice device = pDevice->device;
            if (staging != VK_NULL_HANDLE && stagingExtent.width == extent.width && stagingExtent.height == extent.height)
                return;
            vkQueueWaitIdle(pDevice->queue);
            destroyStaging();
            const VkDeviceSize size = VkDeviceSize(extent.width) * extent.height * 4;
            VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size               = size;
            info.usage              = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            CHECK(vkCreateBuffer(device, &info, nullptr, &staging));
            VkMemoryRequirements needs;
            vkGetBufferMemoryRequirements(device, staging, &needs);
            VkPhysicalDeviceMemoryProperties properties;
            vkGetPhysicalDeviceMemoryProperties(pDevice->physicalDevice, &properties);
            uint32_t type = 0;
            for (; type < properties.memoryTypeCount; type++)
                if ((needs.memoryTypeBits & (1u << type))
                    && (properties.memoryTypes[type].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                           == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                    break;
            VkMemoryAllocateInfo allocate = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize       = needs.size;
            allocate.memoryTypeIndex      = type;
            CHECK(vkAllocateMemory(device, &allocate, nullptr, &stagingMemory));
            CHECK(vkBindBufferMemory(device, staging, stagingMemory, 0));
            uint8_t* out = nullptr;
            CHECK(vkMapMemory(device, stagingMemory, 0, size, 0, reinterpret_cast<void**>(&out)));
            const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
            for (uint32_t y = 0; y < extent.height; y++)
            {
                const uint32_t sy = std::min(pictureHeight - 1, uint32_t((y + 0.5) * pictureHeight / extent.height));
                for (uint32_t x = 0; x < extent.width; x++)
                {
                    const uint32_t sx = std::min(pictureWidth - 1, uint32_t((x + 0.5) * pictureWidth / extent.width));
                    const uint8_t* in = &(*picture)[(size_t(sy) * pictureWidth + sx) * 3];
                    uint8_t*       px = &out[(size_t(y) * extent.width + x) * 4];
                    px[0]             = bgra ? in[2] : in[0];
                    px[1]             = in[1];
                    px[2]             = bgra ? in[0] : in[2];
                    px[3]             = 255;
                }
            }
            vkUnmapMemory(device, stagingMemory);
            stagingExtent = extent;
        }

        void destroyStaging()
        {
            if (staging != VK_NULL_HANDLE)
                vkDestroyBuffer(pDevice->device, staging, nullptr);
            if (stagingMemory != VK_NULL_HANDLE)
                vkFreeMemory(pDevice->device, stagingMemory, nullptr);
            staging       = VK_NULL_HANDLE;
            stagingMemory = VK_NULL_HANDLE;
        }

        void create(Device* device, VkSurfaceKHR surf, VkExtent2D size, bool recreate, int formatIndex = 0)
        {
            pDevice    = device;
            surface    = surf;
            requested  = size;
            formatUsed = formatIndex;

            VkSurfaceCapabilitiesKHR caps;
            CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physicalDevice, surface, &caps));
            uint32_t formatCount = 0;
            CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(device->physicalDevice, surface, &formatCount, nullptr));
            std::vector<VkSurfaceFormatKHR> formats(formatCount);
            CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(device->physicalDevice, surface, &formatCount, formats.data()));
            VkBool32 supported = VK_FALSE;
            CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(device->physicalDevice, device->queueFamily, surface, &supported));
            if (!supported)
            {
                std::fprintf(stderr, "queue family can't present to the surface\n");
                std::exit(2);
            }

            extent        = size;
            extent.width  = std::max(caps.minImageExtent.width, std::min(caps.maxImageExtent.width, extent.width));
            extent.height = std::max(caps.minImageExtent.height, std::min(caps.maxImageExtent.height, extent.height));
            // a game that knows the size of its window itself and doesn't care for what Vulkan says (native Wayland)
            if (std::getenv("VKPOST_STRESS_OWN_SIZE"))
                extent = size;

            VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
            info.surface                  = surface;
            info.minImageCount            = std::max(caps.minImageCount, 3u);
            if (caps.maxImageCount)
                info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
            formatIndex          = std::min<int>(formatIndex, int(formatCount) - 1);
            info.imageFormat     = formats[formatIndex].format;
            format               = info.imageFormat;
            info.imageColorSpace = formats[formatIndex].colorSpace;
            std::fprintf(stderr,
                         "swapchain %ux%u format %d color space %d\n",
                         extent.width,
                         extent.height,
                         (int) info.imageFormat,
                         (int) info.imageColorSpace);
            info.imageExtent      = extent;
            info.imageArrayLayers = 1;
            info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
            info.preTransform     = caps.currentTransform;
            info.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            info.presentMode      = VK_PRESENT_MODE_FIFO_KHR;
            info.clipped          = VK_TRUE;
            VkSwapchainKHR old    = recreate ? swapchain : VK_NULL_HANDLE;
            info.oldSwapchain     = old;

            if (recreate)
            {
                vkQueueWaitIdle(device->queue);
                destroyFrameResources();
            }

            CHECK(vkCreateSwapchainKHR(device->device, &info, nullptr, &swapchain));
            if (old)
            {
                vkDestroySwapchainKHR(device->device, old, nullptr);
            }

            uint32_t count = 0;
            CHECK(vkGetSwapchainImagesKHR(device->device, swapchain, &count, nullptr));
            images.resize(count);
            CHECK(vkGetSwapchainImagesKHR(device->device, swapchain, &count, images.data()));

            commandBuffers.resize(2);
            VkCommandBufferAllocateInfo allocInfo = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocInfo.commandPool                 = device->pool;
            allocInfo.level                       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount          = 2;
            CHECK(vkAllocateCommandBuffers(device->device, &allocInfo, commandBuffers.data()));

            VkFenceCreateInfo     fenceInfo = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
            VkSemaphoreCreateInfo semInfo   = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            fences.resize(2);
            acquired.resize(2);
            for (int i = 0; i < 2; i++)
            {
                CHECK(vkCreateFence(device->device, &fenceInfo, nullptr, &fences[i]));
                CHECK(vkCreateSemaphore(device->device, &semInfo, nullptr, &acquired[i]));
            }
            rendered.resize(count);
            for (auto& s : rendered)
            {
                CHECK(vkCreateSemaphore(device->device, &semInfo, nullptr, &s));
            }
        }

        void destroyFrameResources()
        {
            VkDevice device = pDevice->device;
            for (auto f : fences)
                vkDestroyFence(device, f, nullptr);
            for (auto s : acquired)
                vkDestroySemaphore(device, s, nullptr);
            for (auto s : rendered)
                vkDestroySemaphore(device, s, nullptr);
            if (!commandBuffers.empty())
                vkFreeCommandBuffers(device, pDevice->pool, commandBuffers.size(), commandBuffers.data());
            fences.clear();
            acquired.clear();
            rendered.clear();
            commandBuffers.clear();
        }

        void destroy(bool destroySwapchain = true)
        {
            vkQueueWaitIdle(pDevice->queue);
            destroyFrameResources();
            destroyStaging();
            if (destroySwapchain)
            {
                vkDestroySwapchainKHR(pDevice->device, swapchain, nullptr);
            }
            swapchain = VK_NULL_HANDLE;
        }

        // acquires an image and records + submits its clear; returns the image index
        uint32_t render()
        {
            VkDevice device = pDevice->device;
            uint32_t slot   = frame % 2;
            CHECK(vkWaitForFences(device, 1, &fences[slot], VK_TRUE, UINT64_MAX));

            uint32_t index;
            const auto acquire = [&]() {
                VkAcquireNextImageInfoKHR info = {VK_STRUCTURE_TYPE_ACQUIRE_NEXT_IMAGE_INFO_KHR};
                info.swapchain                 = swapchain;
                info.timeout                   = UINT64_MAX;
                info.semaphore                 = acquired[slot];
                info.deviceMask                = 1;
                return onAcquire == 2 ? vkAcquireNextImage2KHR(device, &info, &index)
                                      : vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired[slot], VK_NULL_HANDLE, &index);
            };
            VkResult result = acquire();
            if (onAcquire && result == VK_ERROR_OUT_OF_DATE_KHR)
            {
                create(pDevice, surface, requested, true, formatUsed);
                recreated++;
                slot   = frame % 2;
                result = acquire();
            }
            CHECK(result);
            CHECK(vkResetFences(device, 1, &fences[slot]));

            VkCommandBuffer cb = commandBuffers[slot];
            CHECK(vkResetCommandBuffer(cb, 0));
            VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            CHECK(vkBeginCommandBuffer(cb, &begin));

            VkImageSubresourceRange range   = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageMemoryBarrier    barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask           = 0;
            barrier.dstAccessMask           = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.oldLayout               = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout               = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex     = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex     = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                   = images[index];
            barrier.subresourceRange        = range;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

            if (picture)
            {
                fillStaging();
                VkBufferImageCopy copy = {};
                copy.imageSubresource  = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageExtent       = {extent.width, extent.height, 1};
                vkCmdCopyBufferToImage(cb, staging, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            }
            else
            {
                float             t     = (frame % 60) / 60.0f;
                VkClearColorValue color = {{t, 0.5f, 1.0f - t, 1.0f}};
                vkCmdClearColorImage(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
            }

            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = 0;
            barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            CHECK(vkEndCommandBuffer(cb));

            VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkSubmitInfo         submit    = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.waitSemaphoreCount      = 1;
            submit.pWaitSemaphores         = &acquired[slot];
            submit.pWaitDstStageMask       = &waitStage;
            submit.commandBufferCount      = 1;
            submit.pCommandBuffers         = &cb;
            submit.signalSemaphoreCount    = 1;
            submit.pSignalSemaphores       = &rendered[index];
            CHECK(vkQueueSubmit(pDevice->queue, 1, &submit, fences[slot]));

            frame++;
            lastImage = index;
            return index;
        }

        void present()
        {
            render();
            VkPresentInfoKHR info   = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            info.waitSemaphoreCount = 1;
            info.pWaitSemaphores    = &rendered[lastImage];
            info.swapchainCount     = 1;
            info.pSwapchains        = &swapchain;
            info.pImageIndices      = &lastImage;
            VkResult result         = vkQueuePresentKHR(pDevice->queue, &info);
            if (onAcquire && result == VK_ERROR_OUT_OF_DATE_KHR)
                return;
            CHECK(result);
            if (onAcquire)
                return;
            // like a game: vkPost asks for a new swapchain (Auto HDR or upscaling turned on or off)
            if (result == VK_SUBOPTIMAL_KHR)
            {
                create(pDevice, surface, requested, true, formatUsed);
                recreated++;
            }
        }
    };

    struct Context
    {
        VkInstance       instance;
        VkPhysicalDevice physical;
    };

    Context init()
    {
        Context c;
        c.instance = createInstance();
        c.physical = pickPhysicalDevice(c.instance);
        return c;
    }

    int frames(int count, VkExtent2D size)
    {
        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        s.create(&d, surface, size, false);
        for (int i = 0; i < count; i++)
            s.present();
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    // a binary PPM (P6, 8 bits): its pixels as RGB, or nothing
    std::vector<uint8_t> readPpm(const char* path, uint32_t& width, uint32_t& height)
    {
        std::ifstream file(path, std::ios::binary);
        std::string   magic;
        int           w = 0, h = 0, most = 0;
        file >> magic >> w >> h >> most;
        file.get();
        if (!file || magic != "P6" || w <= 0 || h <= 0 || w > 16384 || h > 16384 || most != 255)
            return {};
        std::vector<uint8_t> pixels(size_t(w) * h * 3);
        file.read(reinterpret_cast<char*>(pixels.data()), std::streamsize(pixels.size()));
        if (!file)
            return {};
        width  = uint32_t(w);
        height = uint32_t(h);
        return pixels;
    }

    int image(const char* path, int count)
    {
        uint32_t                   width = 0, height = 0;
        const std::vector<uint8_t> pixels = readPpm(path, width, height);
        if (pixels.empty())
        {
            std::fprintf(stderr, "can't read %s (a binary PPM, P6 with 255 as the most)\n", path);
            return 2;
        }
        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        s.picture            = &pixels;
        s.pictureWidth       = width;
        s.pictureHeight      = height;
        s.create(&d, surface, {width, height}, false);
        // how many frames there were, for a test of the frame rate
        FILE* countFile = std::getenv("VKPOST_TEST_FRAME_COUNT") ? std::fopen(std::getenv("VKPOST_TEST_FRAME_COUNT"), "w") : nullptr;
        for (int i = 0; i < count; i++)
        {
            s.present();
            if (!countFile)
                continue;
            std::rewind(countFile);
            std::fprintf(countFile, "%d\n", i);
            std::fflush(countFile);
        }
        if (countFile)
            std::fclose(countFile);
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    int features2()
    {
        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, true);
        VkSurfaceKHR surface = createSurface(c.instance);
        s.create(&d, surface, {320, 240}, false);
        for (int i = 0; i < 10; i++)
            s.present();
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    int resize()
    {
        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, false);
        VkSurfaceKHR     surface = createSurface(c.instance);
        const VkExtent2D sizes[] = {{640, 480}, {1, 1}, {7, 3}, {1, 720}, {1920, 1}, {333, 777}, {1280, 720}, {3, 5}, {1023, 769}};
        s.create(&d, surface, sizes[0], false);
        for (int round = 0; round < 4; round++)
        {
            for (const auto& size : sizes)
            {
                s.create(&d, surface, size, true);
                s.present();
                s.present();
            }
        }
        // without oldSwapchain: destroy first, then create
        for (const auto& size : sizes)
        {
            s.destroy();
            s.create(&d, surface, size, false);
            s.present();
        }
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    int multi()
    {
        Context   c = init();
        Device    d;
        Swapchain a, b;
        d.create(c.physical, false);
        VkSurfaceKHR surfaceA = createSurface(c.instance);
        VkSurfaceKHR surfaceB = createSurface(c.instance);
        a.create(&d, surfaceA, {640, 360}, false);
        b.create(&d, surfaceB, {300, 200}, false);
        for (int i = 0; i < 40; i++)
        {
            if (i % 5 == 4)
            {
                a.present(); // one swapchain alone
                continue;
            }
            a.render();
            b.render();
            VkSwapchainKHR   swapchains[] = {a.swapchain, b.swapchain};
            uint32_t         indices[]    = {a.lastImage, b.lastImage};
            VkSemaphore      waits[]      = {a.rendered[a.lastImage], b.rendered[b.lastImage]};
            VkResult         results[2]   = {};
            VkPresentInfoKHR info         = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            info.waitSemaphoreCount       = 2;
            info.pWaitSemaphores          = waits;
            info.swapchainCount           = 2;
            info.pSwapchains              = swapchains;
            info.pImageIndices            = indices;
            info.pResults                 = results;
            CHECK(vkQueuePresentKHR(d.queue, &info));
            CHECK(results[0]);
            CHECK(results[1]);
        }
        a.destroy();
        b.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surfaceA, nullptr);
        vkDestroySurfaceKHR(c.instance, surfaceB, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    // three threads with a device and swapchain each, recreated every 25 frames at another size (smaller ones too)
    int threads(int frames)
    {
        Context c      = init();
        auto    worker = [&c](int frameCount) {
            Device    d;
            Swapchain s;
            d.create(c.physical, false);
            VkSurfaceKHR surface = createSurface(c.instance);
            s.create(&d, surface, {400, 300}, false);
            for (int i = 0; i < frameCount; i++)
            {
                s.present();
                if (i % 25 == 24)
                    s.create(&d, surface, {i % 50 == 49 ? 1u + i % 7 : 400u + i % 300, i % 50 == 49 ? 1u + i % 5 : 300u}, true);
            }
            s.destroy();
            d.destroy();
            vkDestroySurfaceKHR(c.instance, surface, nullptr);
        };
        std::thread t1(worker, frames), t2(worker, frames), t3(worker, frames * 3 / 5);
        t1.join();
        t2.join();
        t3.join();
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    int reload()
    {
        const char* path = std::getenv("VKPOST_CONFIG_FILE");
        if (!path)
        {
            std::fprintf(stderr, "reload needs VKPOST_CONFIG_FILE\n");
            return 2;
        }
        std::vector<std::string> chains = {"cas", "smaa:cas", "none", "fxaa:deband:color", "dls", "lut", "color:cas:smaa:fxaa"};
        // VKPOST_STRESS_CHAINS: other chains, separated by |; VKPOST_STRESS_OPTIONS: lines for every config written
        if (const char* list = std::getenv("VKPOST_STRESS_CHAINS"))
        {
            chains.clear();
            std::stringstream stream(list);
            for (std::string chain; std::getline(stream, chain, '|');)
                chains.push_back(chain);
        }
        const char* options = std::getenv("VKPOST_STRESS_OPTIONS");

        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        s.create(&d, surface, {320, 200}, false);
        auto start   = std::chrono::steady_clock::now();
        int  written = 0;
        while (std::chrono::steady_clock::now() - start < std::chrono::seconds(12))
        {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            if (elapsed / 700 >= written)
            {
                // like an editor: write a new file and rename it over the old one
                std::string tmp = std::string(path) + ".tmp";
                {
                    std::ofstream out(tmp);
                    out << "effects = " << chains[written % chains.size()] << "\ncasSharpness = 0." << written % 10 << "\n";
                    if (options)
                        out << options << "\n";
                }
                std::rename(tmp.c_str(), path);
                written++;
            }
            s.present();
            if (written % 4 == 3)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::printf("rewrote the config %d times, made the swapchain again %d times\n", written, s.recreated);
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    // the config changes once, and the program only finds out when it asks for an image
    int acquire(int function)
    {
        const char* path   = std::getenv("VKPOST_CONFIG_FILE");
        const char* config = std::getenv("VKPOST_STRESS_CHAINS");
        if (!path || !config)
        {
            std::fprintf(stderr, "acquire needs VKPOST_CONFIG_FILE and VKPOST_STRESS_CHAINS\n");
            return 2;
        }
        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        s.onAcquire          = function;
        s.create(&d, surface, {320, 200}, false);
        for (int i = 0; i < 20; i++)
            s.present();
        std::ofstream(path) << "effects = " << config << "\n";
        int after = 0;
        for (int i = 0; i < 5000 && after < 300; i++)
        {
            s.present();
            after += s.recreated > 0;
        }
        std::printf("made the swapchain again %d times\n", s.recreated);
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return s.recreated == 1 ? 0 : 3;
    }

    int leak()
    {
        Context   c = init();
        Device    d;
        Swapchain s;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        s.create(&d, surface, {320, 240}, false);
        for (int i = 0; i < 5; i++)
            s.present();
        s.destroy(false); // the swapchain stays, the layer must clean up its part when the device goes
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    int images()
    {
        Context c = init();
        Device  d;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        Swapchain    s;
        s.create(&d, surface, {320, 240}, false);
        uint32_t count = 0;
        CHECK(vkGetSwapchainImagesKHR(d.device, s.swapchain, &count, nullptr));
        if (count != s.images.size())
            fail("image count changed between calls");
        std::vector<VkImage> few(1);
        uint32_t             one    = 1;
        VkResult             result = vkGetSwapchainImagesKHR(d.device, s.swapchain, &one, few.data());
        if (count > 1 && result != VK_INCOMPLETE)
            fail("expected VK_INCOMPLETE for a too small array");
        if (few[0] != s.images[0])
            fail("vkGetSwapchainImagesKHR returned different images on the second call");
        for (int i = 0; i < 5; i++)
            s.present();
        s.destroy();
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }

    int devices()
    {
        Context      c       = init();
        VkSurfaceKHR surface = createSurface(c.instance);
        for (int i = 0; i < 8; i++)
        {
            Device    d;
            Swapchain s;
            d.create(c.physical, i % 2 == 1);
            s.create(&d, surface, {200u + 10 * i, 100}, false);
            for (int f = 0; f < 3; f++)
                s.present();
            s.destroy();
            d.destroy();
        }
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }
    int formats()
    {
        Context c = init();
        Device  d;
        d.create(c.physical, false);
        VkSurfaceKHR surface = createSurface(c.instance);
        uint32_t     count   = 0;
        CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(c.physical, surface, &count, nullptr));
        for (uint32_t i = 0; i < count; i++)
        {
            Swapchain s;
            s.create(&d, surface, {256, 144}, false, int(i));
            for (int f = 0; f < 4; f++)
                s.present();
            s.destroy();
        }
        d.destroy();
        vkDestroySurfaceKHR(c.instance, surface, nullptr);
        vkDestroyInstance(c.instance, nullptr);
        return 0;
    }
} // namespace

int main(int argc, char** argv)
{
    std::string scenario = argc > 1 ? argv[1] : "frames";
    int         result   = 2;
    if (scenario == "frames")
    {
        VkExtent2D size = {640, 360};
        if (argc > 3)
            std::sscanf(argv[3], "%ux%u", &size.width, &size.height);
        result = frames(argc > 2 ? std::atoi(argv[2]) : 100, size);
    }
    else if (scenario == "features2")
        result = features2();
    else if (scenario == "resize")
        result = resize();
    else if (scenario == "multi")
        result = multi();
    else if (scenario == "threads")
        result = threads(argc > 2 ? std::atoi(argv[2]) : 100);
    else if (scenario == "reload")
        result = reload();
    else if (scenario == "acquire")
        result = acquire(argc > 2 ? std::atoi(argv[2]) : 1);
    else if (scenario == "image" && argc > 2)
        result = image(argv[2], argc > 3 ? std::atoi(argv[3]) : 10);
    else if (scenario == "leak")
        result = leak();
    else if (scenario == "images")
        result = images();
    else if (scenario == "devices")
        result = devices();
    else if (scenario == "formats")
        result = formats();
    else
        std::fprintf(stderr, "unknown scenario %s\n", scenario.c_str());

    if (result == 0 && failures > 0)
        result = 1;
    std::printf("%s: %s\n", scenario.c_str(), result == 0 ? "done" : "FAILED");
    return result;
}
