/* Creates and destroys a Vulkan instance, which is enough for the Vulkan loader to load implicit layers like vkPost
 * (vkPost reads its config then). Needs no window and no Vulkan headers, so it builds as 32-bit too:
 *   cc -o vulkan-instance-test tests/vulkan-instance-test.c -ldl
 *   ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info ./vulkan-instance-test
 * Used by packaging/test-packages.sh. */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

typedef struct
{
    int32_t     sType;
    const void* pNext;
    const char* pApplicationName;
    uint32_t    applicationVersion;
    const char* pEngineName;
    uint32_t    engineVersion;
    uint32_t    apiVersion;
} ApplicationInfo;

typedef struct
{
    int32_t                sType;
    const void*            pNext;
    uint32_t               flags;
    const ApplicationInfo* pApplicationInfo;
    uint32_t               enabledLayerCount;
    const char* const*     ppEnabledLayerNames;
    uint32_t               enabledExtensionCount;
    const char* const*     ppEnabledExtensionNames;
} InstanceCreateInfo;

typedef void (*Function)(void);
typedef Function (*GetInstanceProcAddr)(void* instance, const char* name);
typedef int32_t (*CreateInstance)(const InstanceCreateInfo* info, const void* allocator, void** instance);
typedef void (*DestroyInstance)(void* instance, const void* allocator);

int main(void)
{
    void* vulkan = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!vulkan)
    {
        fprintf(stderr, "can't load libvulkan.so.1: %s\n", dlerror());
        return 2;
    }
    GetInstanceProcAddr getProcAddr = (GetInstanceProcAddr) dlsym(vulkan, "vkGetInstanceProcAddr");
    CreateInstance      create      = (CreateInstance) getProcAddr(NULL, "vkCreateInstance");

    /* VK_STRUCTURE_TYPE_APPLICATION_INFO = 0, VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO = 1, Vulkan 1.1 */
    ApplicationInfo    app  = {0, NULL, "vulkan-instance-test", 1, NULL, 0, (1u << 22) | (1u << 12)};
    InstanceCreateInfo info = {1, NULL, 0, &app, 0, NULL, 0, NULL};
    void*              instance = NULL;

    int32_t result = create(&info, NULL, &instance);
    printf("vkCreateInstance: %d (%d-bit)\n", (int) result, (int) (sizeof(void*) * 8));
    if (result != 0)
    {
        return 1;
    }
    ((DestroyInstance) getProcAddr(instance, "vkDestroyInstance"))(instance, NULL);
    return 0;
}
