// An SDL game that draws with Vulkan, for supersampling next to vkPost's OpenGL library: it says how large its window is, and
// its swapchain has to be (tests/run-gl-supersampling-tests.sh). --fullscreen, --swapchain: makes a swapchain and shows a
// frame, which is when vkPost knows what the game draws with

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) \
    do \
    { \
        const VkResult r = call; \
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) \
        { \
            printf("%s: %d\n", #call, r); \
            exit(1); \
        } \
    } while (0)

int main(int argc, char** argv)
{
    int fullscreen = 0, swapchains = 0;
    for (int i = 1; i < argc; i++)
    {
        fullscreen |= !strcmp(argv[i], "--fullscreen");
        swapchains |= !strcmp(argv[i], "--swapchain");
    }
    if (SDL_Init(SDL_INIT_VIDEO))
        return 1;
    SDL_DisplayMode mode;
    SDL_GetDesktopDisplayMode(0, &mode);
    printf("driver: %s\ndesktop: %dx%d\n", SDL_GetCurrentVideoDriver(), mode.w, mode.h);
    SDL_Window* window = SDL_CreateWindow("vulkan window test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, fullscreen ? mode.w : 800, fullscreen ? mode.h : 600,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    unsigned    count = 16;
    const char* extensions[16];
    if (!window || !SDL_Vulkan_GetInstanceExtensions(window, &count, extensions))
        return 1;
    VkInstanceCreateInfo info    = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.enabledExtensionCount   = count;
    info.ppEnabledExtensionNames = extensions;
    VkInstance   instance;
    VkSurfaceKHR surface;
    CHECK(vkCreateInstance(&info, NULL, &instance));
    if (!SDL_Vulkan_CreateSurface(window, instance, &surface))
        return 1;
    for (int i = 0; i < 25; i++)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
        }
        SDL_Delay(20);
    }
    count = 1;
    VkPhysicalDevice physical;
    vkEnumeratePhysicalDevices(instance, &count, &physical);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
    int width, height;
    SDL_GetWindowSize(window, &width, &height);
    printf("window: %dx%d\nswapchain: %ux%u\n", width, height, caps.currentExtent.width, caps.currentExtent.height);
    if (swapchains)
    {
        const float             priority    = 1.0f;
        VkDeviceQueueCreateInfo queueInfo   = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueCount                = 1;
        queueInfo.pQueuePriorities          = &priority;
        const char*        deviceExtensions = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo deviceInfo       = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount     = 1;
        deviceInfo.pQueueCreateInfos        = &queueInfo;
        deviceInfo.enabledExtensionCount    = 1;
        deviceInfo.ppEnabledExtensionNames  = &deviceExtensions;
        VkDevice device;
        CHECK(vkCreateDevice(physical, &deviceInfo, NULL, &device));
        VkBool32 supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(physical, 0, surface, &supported);
        count = 1;
        VkSurfaceFormatKHR format;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, &format);
        VkSwapchainCreateInfoKHR swapchainInfo = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        swapchainInfo.surface                  = surface;
        swapchainInfo.minImageCount            = caps.minImageCount;
        swapchainInfo.imageFormat              = format.format;
        swapchainInfo.imageColorSpace          = format.colorSpace;
        swapchainInfo.imageExtent              = caps.currentExtent;
        swapchainInfo.imageArrayLayers         = 1;
        swapchainInfo.imageUsage               = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        swapchainInfo.preTransform             = caps.currentTransform;
        swapchainInfo.compositeAlpha           = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        swapchainInfo.presentMode              = VK_PRESENT_MODE_FIFO_KHR;
        VkSwapchainKHR swapchain;
        CHECK(vkCreateSwapchainKHR(device, &swapchainInfo, NULL, &swapchain));
        vkDestroySwapchainKHR(device, swapchain, NULL);
        vkDestroyDevice(device, NULL);
    }
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
