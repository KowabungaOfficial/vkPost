// A Vulkan layer for the tests that is between the game and vkPost, like the ones that show something in games or record them:
// it asks for more with every swapchain, to draw into its pictures (MangoHud) and to copy from them (OBS). It doesn't do
// either. Enable it with VKPOST_TEST_OVERLAY=1, in a directory of VK_IMPLICIT_LAYER_PATH before vkPost's.

#include <string.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define EXPORT __attribute__((visibility("default")))

// (the tests' programs have one instance and one device that draws at a time)
static PFN_vkGetInstanceProcAddr nextGetInstanceProcAddr;
static PFN_vkGetDeviceProcAddr   nextGetDeviceProcAddr;
static VkInstance                layerInstance;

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

static VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain)
{
    VkSwapchainCreateInfoKHR more = *info;
    more.imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return ((PFN_vkCreateSwapchainKHR) nextGetDeviceProcAddr(device, "vkCreateSwapchainKHR"))(device, &more, allocator, swapchain);
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestOverlay_GetDeviceProcAddr(VkDevice device, const char* name);

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestOverlay_GetInstanceProcAddr(VkInstance instance, const char* name)
{
    if (!strcmp(name, "vkGetInstanceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestOverlay_GetInstanceProcAddr;
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestOverlay_GetDeviceProcAddr;
    if (!strcmp(name, "vkCreateInstance"))
        return (PFN_vkVoidFunction) CreateInstance;
    if (!strcmp(name, "vkCreateDevice"))
        return (PFN_vkVoidFunction) CreateDevice;
    if (!strcmp(name, "vkCreateSwapchainKHR"))
        return (PFN_vkVoidFunction) CreateSwapchainKHR;
    return nextGetInstanceProcAddr ? nextGetInstanceProcAddr(instance, name) : NULL;
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestOverlay_GetDeviceProcAddr(VkDevice device, const char* name)
{
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestOverlay_GetDeviceProcAddr;
    if (!strcmp(name, "vkCreateSwapchainKHR"))
        return nextGetDeviceProcAddr(device, name) ? (PFN_vkVoidFunction) CreateSwapchainKHR : NULL;
    return nextGetDeviceProcAddr(device, name);
}
