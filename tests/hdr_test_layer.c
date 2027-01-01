// A Vulkan layer for testing Auto HDR without an HDR display: below vkPost, it says that the surface has HDR10 for every
// 10-bit format it has (an X server of depth 30 has A2R10G10B10), and creates such swapchains in the SDR color space of
// the same format. The images are the same, so what vkPost writes into the "HDR10" swapchain is on the screen as it is
// and can be read back (xwd) and decoded as PQ. Only for the tests: enable with VK_INSTANCE_LAYERS after vkPost.
// With VKPOST_TEST_WINDOW_SIZE=WIDTHxHEIGHT the surface has that fixed size, like an X11 window (a headless surface
// has none), for the upscaling tests.
// With VKPOST_TEST_HDR_FORMATS=1 the surface also has the formats of HDR games, whatever it has itself: HDR10 with 10 bits
// and scRGB with 16-bit floats (a headless surface takes any format), for games that are HDR themselves.

#include <stdlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define EXPORT __attribute__((visibility("default")))

static PFN_vkGetInstanceProcAddr nextGetInstanceProcAddr;
static PFN_vkGetDeviceProcAddr   nextGetDeviceProcAddr;
static VkInstance                layerInstance;

static VkBool32 isTenBit(VkFormat format)
{
    return format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 || format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
}

static VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance)
{
    VkLayerInstanceCreateInfo* chain = (VkLayerInstanceCreateInfo*) info->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerInstanceCreateInfo*) chain->pNext;
    if (!chain)
        return VK_ERROR_INITIALIZATION_FAILED;
    nextGetInstanceProcAddr  = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo      = chain->u.pLayerInfo->pNext;
    PFN_vkCreateInstance next = (PFN_vkCreateInstance) nextGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
    VkResult             result = next(info, allocator, instance);
    if (result == VK_SUCCESS)
        layerInstance = *instance;
    return result;
}

static VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device)
{
    VkLayerDeviceCreateInfo* chain = (VkLayerDeviceCreateInfo*) info->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerDeviceCreateInfo*) chain->pNext;
    if (!chain)
        return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    nextGetDeviceProcAddr          = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain->u.pLayerInfo            = chain->u.pLayerInfo->pNext;
    PFN_vkCreateDevice next        = (PFN_vkCreateDevice) gipa(layerInstance, "vkCreateDevice");
    return next(physicalDevice, info, allocator, device);
}

static VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, uint32_t* count, VkSurfaceFormatKHR* formats)
{
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR next =
        (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR) nextGetInstanceProcAddr(layerInstance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    uint32_t realCount = 0;
    VkResult result    = next(physicalDevice, surface, &realCount, NULL);
    if (result != VK_SUCCESS)
        return result;
    VkSurfaceFormatKHR* all = calloc(2 * realCount + 4, sizeof(VkSurfaceFormatKHR));
    next(physicalDevice, surface, &realCount, all);
    // the real ones first (applications pick the first that fits), then HDR10 for the 10-bit ones
    uint32_t total = realCount;
    for (uint32_t i = 0; i < realCount; i++)
    {
        if (isTenBit(all[i].format) && all[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            all[total].format     = all[i].format;
            all[total].colorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT;
            total++;
        }
    }
    if (getenv("VKPOST_TEST_HDR_FORMATS"))
    {
        const VkSurfaceFormatKHR hdr[] = {{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                                          {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT},
                                          {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT}};
        for (uint32_t i = 0; i < 3; i++)
            all[total++] = hdr[i];
    }
    if (!formats)
    {
        *count = total;
        free(all);
        return VK_SUCCESS;
    }
    const uint32_t copied = *count < total ? *count : total;
    memcpy(formats, all, copied * sizeof(VkSurfaceFormatKHR));
    *count = copied;
    free(all);
    return copied < total ? VK_INCOMPLETE : VK_SUCCESS;
}

static VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormats2KHR(VkPhysicalDevice                       physicalDevice,
                                                               const VkPhysicalDeviceSurfaceInfo2KHR* surfaceInfo,
                                                               uint32_t*                              count,
                                                               VkSurfaceFormat2KHR*                   formats)
{
    uint32_t total  = 0;
    VkResult result = GetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surfaceInfo->surface, &total, NULL);
    if (result != VK_SUCCESS)
        return result;
    if (!formats)
    {
        *count = total;
        return VK_SUCCESS;
    }
    VkSurfaceFormatKHR* plain = calloc(total + 1, sizeof(VkSurfaceFormatKHR));
    GetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surfaceInfo->surface, &total, plain);
    const uint32_t copied = *count < total ? *count : total;
    for (uint32_t i = 0; i < copied; i++)
        formats[i].surfaceFormat = plain[i];
    *count = copied;
    free(plain);
    return copied < total ? VK_INCOMPLETE : VK_SUCCESS;
}

// VKPOST_TEST_WINDOW_SIZE: the window's fixed size
static int fixedWindowSize(VkExtent2D* size)
{
    const char* value = getenv("VKPOST_TEST_WINDOW_SIZE");
    unsigned    width = 0, height = 0;
    if (!value || sscanf(value, "%ux%u", &width, &height) != 2 || !width || !height)
        return 0;
    size->width  = width;
    size->height = height;
    return 1;
}

static void fixSize(VkSurfaceCapabilitiesKHR* capabilities)
{
    VkExtent2D size;
    if (!fixedWindowSize(&size))
        return;
    capabilities->currentExtent  = size;
    capabilities->minImageExtent = size;
    capabilities->maxImageExtent = size;
}

static VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* capabilities)
{
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR next =
        (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR) nextGetInstanceProcAddr(layerInstance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    VkResult result = next(physicalDevice, surface, capabilities);
    if (result == VK_SUCCESS)
        fixSize(capabilities);
    return result;
}

static VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice                       physicalDevice,
                                                                    const VkPhysicalDeviceSurfaceInfo2KHR* surfaceInfo,
                                                                    VkSurfaceCapabilities2KHR*             capabilities)
{
    PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR next =
        (PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR) nextGetInstanceProcAddr(layerInstance, "vkGetPhysicalDeviceSurfaceCapabilities2KHR");
    VkResult result = next ? next(physicalDevice, surfaceInfo, capabilities) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (result == VK_SUCCESS)
        fixSize(&capabilities->surfaceCapabilities);
    return result;
}

static VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain)
{
    VkSwapchainCreateInfoKHR real = *info;
    if ((real.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT && isTenBit(real.imageFormat))
        || real.imageColorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT)
        real.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    PFN_vkCreateSwapchainKHR next = (PFN_vkCreateSwapchainKHR) nextGetDeviceProcAddr(device, "vkCreateSwapchainKHR");
    return next(device, &real, allocator, swapchain);
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestHdr_GetDeviceProcAddr(VkDevice device, const char* name)
{
    if (!strcmp(name, "vkCreateSwapchainKHR"))
        return (PFN_vkVoidFunction) CreateSwapchainKHR;
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestHdr_GetDeviceProcAddr;
    return nextGetDeviceProcAddr(device, name);
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestHdr_GetInstanceProcAddr(VkInstance instance, const char* name)
{
    if (!strcmp(name, "vkCreateInstance"))
        return (PFN_vkVoidFunction) CreateInstance;
    if (!strcmp(name, "vkCreateDevice"))
        return (PFN_vkVoidFunction) CreateDevice;
    if (!strcmp(name, "vkGetPhysicalDeviceSurfaceFormatsKHR"))
        return (PFN_vkVoidFunction) GetPhysicalDeviceSurfaceFormatsKHR;
    if (!strcmp(name, "vkGetPhysicalDeviceSurfaceFormats2KHR"))
        return (PFN_vkVoidFunction) GetPhysicalDeviceSurfaceFormats2KHR;
    if (!strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"))
        return (PFN_vkVoidFunction) GetPhysicalDeviceSurfaceCapabilitiesKHR;
    if (!strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilities2KHR"))
        return (PFN_vkVoidFunction) GetPhysicalDeviceSurfaceCapabilities2KHR;
    if (!strcmp(name, "vkCreateSwapchainKHR"))
        return (PFN_vkVoidFunction) CreateSwapchainKHR;
    if (!strcmp(name, "vkGetInstanceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestHdr_GetInstanceProcAddr;
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestHdr_GetDeviceProcAddr;
    return nextGetInstanceProcAddr ? nextGetInstanceProcAddr(instance, name) : NULL;
}
