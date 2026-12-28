// Auto HDR turned on and off while a game runs: a window (X11) with a swapchain that is created again whenever
// vkQueuePresentKHR returns VK_SUBOPTIMAL_KHR or VK_ERROR_OUT_OF_DATE_KHR, as games do. The config file is rewritten to
// add autohdr and to take it out again; vkPost asks for a new swapchain each time, which then is HDR or SDR again.
// Used by run-runtime-tests.sh with the fake HDR layer (hdr_test_layer.c) on an X server of depth 30.
//
// usage: vkpost-autohdr-switch-test <config file>     prints "recreated N" and exits 0 if the swapchain was created again
//                                                      after both changes
//        vkpost-autohdr-switch-test <config file> stress
//                                                      600 frames in which the window is resized (down to 1x1) and the
//                                                      config switches between Auto HDR, its formats, other effects and
//                                                      the before/after view: exits 0 if every call worked

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <X11/Xlib.h>
#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        VkResult r_ = (expr);                                                                                          \
        if (r_ < 0)                                                                                                    \
        {                                                                                                              \
            fprintf(stderr, "FAILED: %s returned %d\n", #expr, (int) r_);                                              \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

static VkDevice       device;
static VkSurfaceKHR   surface;
static VkSwapchainKHR swapchain;
static VkFormat       format;
static VkImage        images[8];
static uint32_t       imageCount;

static void createSwapchain(VkPhysicalDevice physicalDevice)
{
    VkSurfaceCapabilitiesKHR capabilities;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities));
    VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface                  = surface;
    info.minImageCount            = capabilities.minImageCount < 3 ? 3 : capabilities.minImageCount;
    info.imageFormat              = format;
    info.imageColorSpace          = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    info.imageExtent              = capabilities.currentExtent;
    info.imageArrayLayers         = 1;
    info.imageUsage               = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.preTransform             = capabilities.currentTransform;
    info.compositeAlpha           = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode              = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped                  = VK_TRUE;
    info.oldSwapchain             = swapchain;
    VkSwapchainKHR created;
    CHECK(vkCreateSwapchainKHR(device, &info, NULL, &created));
    if (swapchain)
        vkDestroySwapchainKHR(device, swapchain, NULL);
    swapchain  = created;
    imageCount = 8;
    CHECK(vkGetSwapchainImagesKHR(device, swapchain, &imageCount, images));
}

// every config of the stress run: screenshots at frames of several of the configs (with Auto HDR and without)
#define STRESS_COMMON "fpsLimit = 120\nscreenshotAtFrame = 236:240:300:310:400:410:500:510:590\nscreenshotOriginal = on"

static void writeConfig(const char* path, const char* effects, const char* more)
{
    // written next to it and renamed, so vkPost never reads a half written file
    char temporary[4096];
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    FILE* file = fopen(temporary, "w");
    fprintf(file, "effects = %s\n%s\n", effects, more);
    // screenshots go there (the stress run takes some)
    if (getenv("VKPOST_TEST_SCREENSHOT_DIR"))
        fprintf(file, "screenshotDir = %s\n", getenv("VKPOST_TEST_SCREENSHOT_DIR"));
    fclose(file);
    rename(temporary, path);
}

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;
    const char* configPath = argv[1];
    const int   stress     = argc > 2 && strcmp(argv[2], "stress") == 0;
    writeConfig(configPath, "cas", stress ? STRESS_COMMON : "fpsLimit = 60");

    Display* display = XOpenDisplay(NULL);
    if (!display)
        return 2;
    Window window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 320, 240, 0, 0, 0);
    XMapWindow(display, window);
    XFlush(display);

    const char*          instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
    VkApplicationInfo    app                  = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName                      = "autohdr-switch-test";
    app.apiVersion                            = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo         = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo             = &app;
    instanceInfo.enabledExtensionCount        = 2;
    instanceInfo.ppEnabledExtensionNames      = instanceExtensions;
    VkInstance instance;
    CHECK(vkCreateInstance(&instanceInfo, NULL, &instance));

    VkXlibSurfaceCreateInfoKHR surfaceInfo = {VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
    surfaceInfo.dpy                        = display;
    surfaceInfo.window                     = window;
    CHECK(vkCreateXlibSurfaceKHR(instance, &surfaceInfo, NULL, &surface));

    uint32_t         count = 1;
    VkPhysicalDevice physicalDevice;
    vkEnumeratePhysicalDevices(instance, &count, &physicalDevice);

    // a 10-bit SDR format if there is one (the fake layer offers HDR10 for those), else the first
    VkSurfaceFormatKHR formats[32];
    uint32_t           formatCount = 32;
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, formats));
    format = formats[0].format;
    for (uint32_t i = 0; i < formatCount; i++)
        if (formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
            && (formats[i].format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 || formats[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32))
            format = formats[i].format;

    const float             priority      = 1.0f;
    VkDeviceQueueCreateInfo queueInfo     = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount                  = 1;
    queueInfo.pQueuePriorities            = &priority;
    const char*        deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo deviceInfo         = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount       = 1;
    deviceInfo.pQueueCreateInfos          = &queueInfo;
    deviceInfo.enabledExtensionCount      = 1;
    deviceInfo.ppEnabledExtensionNames    = deviceExtensions;
    CHECK(vkCreateDevice(physicalDevice, &deviceInfo, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, 0, 0, &queue);

    VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags                   = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &poolInfo, NULL, &pool));
    VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool                 = pool;
    allocate.commandBufferCount          = 1;
    VkCommandBuffer commandBuffer;
    CHECK(vkAllocateCommandBuffers(device, &allocate, &commandBuffer));
    VkSemaphoreCreateInfo semaphoreInfo = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore           acquired, rendered;
    CHECK(vkCreateSemaphore(device, &semaphoreInfo, NULL, &acquired));
    CHECK(vkCreateSemaphore(device, &semaphoreInfo, NULL, &rendered));
    VkFenceCreateInfo fenceInfo = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence           fence;
    CHECK(vkCreateFence(device, &fenceInfo, NULL, &fence));

    createSwapchain(physicalDevice);

    int recreated = 0, changes = 0, sinceChange = 0;
    for (int frame = 0; frame < (stress ? 600 : 900) && (stress || recreated < 2); frame++)
    {
        if (stress)
        {
            // configs that turn Auto HDR on and off, change its format and run effects with textures of their own
            static const char* const configs[][2] = {
                {"taa:autohdr", "splitViewOnLaunch = on\n" STRESS_COMMON},
                {"cas", "fpsLimitMethod = early\n" STRESS_COMMON},
                {"cmaa2:autohdr", "autoHdrFormat = scrgb\nosdOnLaunch = on\n" STRESS_COMMON},
                {"autohdr", "autoHdrPeakBrightness = 4000\nautoHdrPaperWhite = 80\n" STRESS_COMMON},
                {"autohdr:taa:nis", STRESS_COMMON},
                {"none", STRESS_COMMON},
            };
            if (frame % 45 == 20)
            {
                const int which = (frame / 45) % 6;
                writeConfig(configPath, configs[which][0], configs[which][1]);
            }
            // resized now and then, also to 1x1 and to odd sizes
            if (frame % 37 == 30)
            {
                static const unsigned sizes[][2] = {{1, 1}, {333, 17}, {64, 480}, {320, 240}, {2, 3}, {101, 99}};
                const int             which      = (frame / 37) % 6;
                XResizeWindow(display, window, sizes[which][0], sizes[which][1]);
                XSync(display, False);
            }
        }
        // autohdr on after a second, off again once the swapchain was made again for it
        else if (sinceChange++ == 60 && changes == recreated)
        {
            writeConfig(configPath, changes == 0 ? "cas:autohdr" : "cas", "fpsLimit = 60");
            changes++;
            sinceChange = 0;
        }

        uint32_t index;
        VkResult result = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
        if (result == VK_ERROR_OUT_OF_DATE_KHR)
        {
            CHECK(vkDeviceWaitIdle(device));
            createSwapchain(physicalDevice);
            continue;
        }
        CHECK(result);

        CHECK(vkResetCommandBuffer(commandBuffer, 0));
        VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(commandBuffer, &begin));
        VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask        = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout            = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout            = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
        barrier.image                = images[index];
        barrier.subresourceRange     = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
        const VkClearColorValue gray = {{0.8f, 0.8f, 0.8f, 1.0f}};
        vkCmdClearColorImage(commandBuffer, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &gray, 1, &barrier.subresourceRange);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
        CHECK(vkEndCommandBuffer(commandBuffer));

        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo         submit    = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount      = 1;
        submit.pWaitSemaphores         = &acquired;
        submit.pWaitDstStageMask       = &waitStage;
        submit.commandBufferCount      = 1;
        submit.pCommandBuffers         = &commandBuffer;
        submit.signalSemaphoreCount    = 1;
        submit.pSignalSemaphores       = &rendered;
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));

        VkPresentInfoKHR present   = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores    = &rendered;
        present.swapchainCount     = 1;
        present.pSwapchains        = &swapchain;
        present.pImageIndices      = &index;
        result                     = vkQueuePresentKHR(queue, &present);
        CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
        CHECK(vkResetFences(device, 1, &fence));
        if (result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
        {
            CHECK(vkDeviceWaitIdle(device));
            createSwapchain(physicalDevice);
            recreated++;
            sinceChange = 0;
            continue;
        }
        CHECK(result);
    }

    vkDeviceWaitIdle(device);
    vkDestroySwapchainKHR(device, swapchain, NULL);
    vkDestroyFence(device, fence, NULL);
    vkDestroySemaphore(device, acquired, NULL);
    vkDestroySemaphore(device, rendered, NULL);
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    printf("recreated %d\n", recreated);
    return stress || recreated >= 2 ? 0 : 1;
}
