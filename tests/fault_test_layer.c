// A Vulkan layer that lets vkPost's own Vulkan calls go wrong, for testing that a game goes on when they do (and that a
// crash is noticed): it sits below vkPost, counts the calls that come from vkPost's library, not the game's, and
//
//   VKPOST_TEST_FAULT=error  returns VK_ERROR_OUT_OF_DEVICE_MEMORY (without calling the driver)
//   VKPOST_TEST_FAULT=crash  crashes, like a bug in a driver
//   VKPOST_TEST_FAULT=count  does nothing
//
// for call VKPOST_TEST_FAULT_AT (from 1) to VKPOST_TEST_FAULT_TO (the same if not set), counting every function of the list
// below or only VKPOST_TEST_FAULT_CALL=vkCreateImage. (The game's own calls that go through vkPost's hooks can't be told
// apart: the tests turn the depth hooks off, and vkGetSwapchainImagesKHR only counts when it is named.) With
// VKPOST_TEST_FAULT_WHEN=<file> only the calls from when that file exists count. It prints the number of calls at the end.
// Only for the tests: enable with VK_INSTANCE_LAYERS.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define EXPORT __attribute__((visibility("default")))

static PFN_vkGetInstanceProcAddr nextGetInstanceProcAddr;
static PFN_vkGetDeviceProcAddr   nextGetDeviceProcAddr;
static VkInstance                layerInstance;
static unsigned long             calls;

static unsigned long number(const char* name, unsigned long otherwise)
{
    const char* value = getenv(name);
    return value ? strtoul(value, NULL, 10) : otherwise;
}

__attribute__((noinline)) static int useUpStack(int n)
{
    volatile char some[2000];
    some[n % 2000] = (char) n;
    return n < 0 ? 0 : useUpStack(n + 1) + some[(n + 1) % 2000];
}

// whether this call (from the code at caller) goes wrong
static int fault(const char* name, void* caller)
{
    Dl_info     info;
    const char* only = getenv("VKPOST_TEST_FAULT_CALL");
    if ((only && strcmp(only, name)) || !dladdr(caller, &info) || !info.dli_fname || !strstr(info.dli_fname, "libvkpost.so"))
        return 0;
    const char* when = getenv("VKPOST_TEST_FAULT_WHEN");
    if (when && access(when, F_OK))
        return 0;
    const unsigned long call = __atomic_add_fetch(&calls, 1, __ATOMIC_RELAXED);
    const unsigned long from = number("VKPOST_TEST_FAULT_AT", 0);
    const char*         kind = getenv("VKPOST_TEST_FAULT");
    if (!kind || !from || call < from || call > number("VKPOST_TEST_FAULT_TO", from))
        return 0;
    if (!strcmp(kind, "crash"))
    {
        fprintf(stderr, "fault layer: crashing in call %lu, %s\n", call, name);
        if (getenv("VKPOST_TEST_ABORT"))
            abort();
        if (getenv("VKPOST_TEST_STACK"))
            useUpStack(1);
        int* volatile nowhere = (int*) (uintptr_t) strtoul("8", NULL, 10);
        *nowhere              = 1;
    }
    if (strcmp(kind, "error"))
        return 0;
    if (call == from)
        fprintf(stderr, "fault layer: call %lu fails, %s\n", call, name);
    return 1;
}

__attribute__((destructor)) static void report(void)
{
    if (calls)
        fprintf(stderr, "fault layer: %lu calls of vkPost\n", calls);
}

// name, the parameters, the arguments, what the function would have made (set to 0)
#define FUNCTIONS(X) \
    X(AllocateMemory, (VkDevice d, const VkMemoryAllocateInfo* i, const VkAllocationCallbacks* a, VkDeviceMemory* o), (d, i, a, o), *o = 0) \
    X(BindImageMemory, (VkDevice d, VkImage i, VkDeviceMemory m, VkDeviceSize o), (d, i, m, o), ) \
    X(BindBufferMemory, (VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize o), (d, b, m, o), ) \
    X(MapMemory, (VkDevice d, VkDeviceMemory m, VkDeviceSize f, VkDeviceSize s, VkMemoryMapFlags l, void** o), (d, m, f, s, l, o), *o = NULL) \
    X(CreateImage, (VkDevice d, const VkImageCreateInfo* i, const VkAllocationCallbacks* a, VkImage* o), (d, i, a, o), *o = 0) \
    X(CreateImageView, (VkDevice d, const VkImageViewCreateInfo* i, const VkAllocationCallbacks* a, VkImageView* o), (d, i, a, o), *o = 0) \
    X(CreateBuffer, (VkDevice d, const VkBufferCreateInfo* i, const VkAllocationCallbacks* a, VkBuffer* o), (d, i, a, o), *o = 0) \
    X(CreateSampler, (VkDevice d, const VkSamplerCreateInfo* i, const VkAllocationCallbacks* a, VkSampler* o), (d, i, a, o), *o = 0) \
    X(CreateShaderModule, (VkDevice d, const VkShaderModuleCreateInfo* i, const VkAllocationCallbacks* a, VkShaderModule* o), (d, i, a, o), *o = 0) \
    X(CreateRenderPass, (VkDevice d, const VkRenderPassCreateInfo* i, const VkAllocationCallbacks* a, VkRenderPass* o), (d, i, a, o), *o = 0) \
    X(CreateFramebuffer, (VkDevice d, const VkFramebufferCreateInfo* i, const VkAllocationCallbacks* a, VkFramebuffer* o), (d, i, a, o), *o = 0) \
    X(CreateDescriptorSetLayout, (VkDevice d, const VkDescriptorSetLayoutCreateInfo* i, const VkAllocationCallbacks* a, VkDescriptorSetLayout* o), (d, i, a, o), *o = 0) \
    X(CreateDescriptorPool, (VkDevice d, const VkDescriptorPoolCreateInfo* i, const VkAllocationCallbacks* a, VkDescriptorPool* o), (d, i, a, o), *o = 0) \
    X(AllocateDescriptorSets, (VkDevice d, const VkDescriptorSetAllocateInfo* i, VkDescriptorSet* o), (d, i, o), memset(o, 0, i->descriptorSetCount * sizeof(*o))) \
    X(CreatePipelineLayout, (VkDevice d, const VkPipelineLayoutCreateInfo* i, const VkAllocationCallbacks* a, VkPipelineLayout* o), (d, i, a, o), *o = 0) \
    X(CreateGraphicsPipelines, (VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo* i, const VkAllocationCallbacks* a, VkPipeline* o), (d, c, n, i, a, o), memset(o, 0, n * sizeof(*o))) \
    X(CreateComputePipelines, (VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo* i, const VkAllocationCallbacks* a, VkPipeline* o), (d, c, n, i, a, o), memset(o, 0, n * sizeof(*o))) \
    X(CreatePipelineCache, (VkDevice d, const VkPipelineCacheCreateInfo* i, const VkAllocationCallbacks* a, VkPipelineCache* o), (d, i, a, o), *o = 0) \
    X(CreateQueryPool, (VkDevice d, const VkQueryPoolCreateInfo* i, const VkAllocationCallbacks* a, VkQueryPool* o), (d, i, a, o), *o = 0) \
    X(CreateCommandPool, (VkDevice d, const VkCommandPoolCreateInfo* i, const VkAllocationCallbacks* a, VkCommandPool* o), (d, i, a, o), *o = 0) \
    X(AllocateCommandBuffers, (VkDevice d, const VkCommandBufferAllocateInfo* i, VkCommandBuffer* o), (d, i, o), memset(o, 0, i->commandBufferCount * sizeof(*o))) \
    X(BeginCommandBuffer, (VkCommandBuffer c, const VkCommandBufferBeginInfo* i), (c, i), ) \
    X(EndCommandBuffer, (VkCommandBuffer c), (c), ) \
    X(CreateSemaphore, (VkDevice d, const VkSemaphoreCreateInfo* i, const VkAllocationCallbacks* a, VkSemaphore* o), (d, i, a, o), *o = 0) \
    X(CreateFence, (VkDevice d, const VkFenceCreateInfo* i, const VkAllocationCallbacks* a, VkFence* o), (d, i, a, o), *o = 0)

#define DEFINE(name, parameters, arguments, nothing) \
    static PFN_vk##name next##name; \
    static VkResult VKAPI_CALL fault##name parameters \
    { \
        if (fault("vk" #name, __builtin_return_address(0))) \
        { \
            nothing; \
            return VK_ERROR_OUT_OF_DEVICE_MEMORY; \
        } \
        return next##name arguments; \
    }
FUNCTIONS(DEFINE)

static VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance)
{
    VkLayerInstanceCreateInfo* chain = (VkLayerInstanceCreateInfo*) info->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerInstanceCreateInfo*) chain->pNext;
    if (!chain)
        return VK_ERROR_INITIALIZATION_FAILED;
    nextGetInstanceProcAddr     = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo         = chain->u.pLayerInfo->pNext;
    PFN_vkCreateInstance next   = (PFN_vkCreateInstance) nextGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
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
    // a driver that doesn't take the device with an extension vkPost adds
    const char* refused = getenv("VKPOST_TEST_REFUSE_EXTENSION");
    for (uint32_t i = 0; refused && i < info->enabledExtensionCount; i++)
        if (!strcmp(info->ppEnabledExtensionNames[i], refused))
            return VK_ERROR_EXTENSION_NOT_PRESENT;
    return ((PFN_vkCreateDevice) gipa(layerInstance, "vkCreateDevice"))(physicalDevice, info, allocator, device);
}

static PFN_vkGetSwapchainImagesKHR nextGetSwapchainImagesKHR;
static VkResult VKAPI_CALL faultGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count, VkImage* images)
{
    // only when asked for by name: vkPost also passes the game's own call on
    if (images && getenv("VKPOST_TEST_FAULT_CALL") && fault("vkGetSwapchainImagesKHR", __builtin_return_address(0)))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    return nextGetSwapchainImagesKHR(device, swapchain, count, images);
}

static VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain)
{
    // a driver that doesn't take the swapchain with what vkPost changes (more uses of its images)
    if (getenv("VKPOST_TEST_REFUSE_SWAPCHAIN") && (info->imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return VK_ERROR_INITIALIZATION_FAILED;
    return ((PFN_vkCreateSwapchainKHR) nextGetDeviceProcAddr(device, "vkCreateSwapchainKHR"))(device, info, allocator, swapchain);
}

// VKPOST_TEST_DESCRIPTOR_HEAP=1: a driver with VK_EXT_descriptor_heap's function that writes samplers into memory. Here the
// anisotropy (0 without) and the bias are what it writes
struct Range
{
    void*  address;
    size_t size;
};
static VkResult VKAPI_CALL writeSamplerDescriptors(VkDevice device, uint32_t count, const VkSamplerCreateInfo* samplers, const struct Range* ranges)
{
    (void) device;
    for (uint32_t i = 0; i < count; i++)
    {
        const float written[2] = {samplers[i].anisotropyEnable ? samplers[i].maxAnisotropy : 0.0f, samplers[i].mipLodBias};
        if (ranges[i].size >= sizeof(written))
            memcpy(ranges[i].address, written, sizeof(written));
    }
    return VK_SUCCESS;
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestFault_GetDeviceProcAddr(VkDevice device, const char* name);

static PFN_vkVoidFunction own(const char* name)
{
    if (!strcmp(name, "vkCreateInstance"))
        return (PFN_vkVoidFunction) CreateInstance;
    if (!strcmp(name, "vkCreateDevice"))
        return (PFN_vkVoidFunction) CreateDevice;
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestFault_GetDeviceProcAddr;
    if (!strcmp(name, "vkCreateSwapchainKHR"))
        return (PFN_vkVoidFunction) CreateSwapchainKHR;
    return NULL;
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestFault_GetDeviceProcAddr(VkDevice device, const char* name)
{
    if (getenv("VKPOST_TEST_DESCRIPTOR_HEAP") && !strcmp(name, "vkWriteSamplerDescriptorsEXT"))
        return (PFN_vkVoidFunction) writeSamplerDescriptors;
    PFN_vkVoidFunction function = own(name);
    if (function)
        return function;
    function = nextGetDeviceProcAddr(device, name);
#define LOOKUP(func, parameters, arguments, nothing) \
    if (function && !strcmp(name, "vk" #func)) \
    { \
        next##func = (PFN_vk##func) function; \
        return (PFN_vkVoidFunction) fault##func; \
    }
    FUNCTIONS(LOOKUP)
    if (function && !strcmp(name, "vkGetSwapchainImagesKHR"))
    {
        nextGetSwapchainImagesKHR = (PFN_vkGetSwapchainImagesKHR) function;
        return (PFN_vkVoidFunction) faultGetSwapchainImagesKHR;
    }
    return function;
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkPostTestFault_GetInstanceProcAddr(VkInstance instance, const char* name)
{
    if (!strcmp(name, "vkGetInstanceProcAddr"))
        return (PFN_vkVoidFunction) vkPostTestFault_GetInstanceProcAddr;
    PFN_vkVoidFunction function = own(name);
    if (function)
        return function;
    return nextGetInstanceProcAddr ? nextGetInstanceProcAddr(instance ? instance : layerInstance, name) : NULL;
}

