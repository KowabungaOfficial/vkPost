#include "vulkan_include.hpp"

#include <mutex>
#include <map>
#include <vector>
#include <unordered_map>
#include <iostream>
#include <string>
#include <memory>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <stdexcept>

#include "util.hpp"
#include "keyboard_input.hpp"
#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

#include "logical_device.hpp"
#include "logical_swapchain.hpp"

#include "image_view.hpp"
#include "sampler.hpp"
#include "framebuffer.hpp"
#include "descriptor_set.hpp"
#include "shader.hpp"
#include "graphics_pipeline.hpp"
#include "command_buffer.hpp"
#include "buffer.hpp"
#include "config.hpp"
#include "fake_swapchain.hpp"
#include "renderpass.hpp"
#include "format.hpp"
#include "logger.hpp"

#include "effect.hpp"
#include "effect_fxaa.hpp"
#include "effect_cas.hpp"
#include "effect_dls.hpp"
#include "effect_smaa.hpp"
#include "effect_deband.hpp"
#include "effect_lut.hpp"
#include "effect_color.hpp"
#include "effect_reshade.hpp"
#include "effect_transfer.hpp"

#define VKPOST_NAME "VK_LAYER_VKPOST_post_processing"

#if defined(__GNUC__) && __GNUC__ >= 4
#define VK_POST_EXPORT __attribute__((visibility("default")))
#else
#error "Unsupported platform!"
#endif

namespace vkPost
{
    std::shared_ptr<Config> pConfig = nullptr;

    // depth capture hooks vkCreateImage & co, that can only be decided when the function pointers are handed out
    bool depthCaptureEnabled = false;

    Logger Logger::s_instance;

    // layer book-keeping information, to store dispatch tables by key
    std::unordered_map<void*, InstanceDispatch>                           instanceDispatchMap;
    std::unordered_map<void*, VkInstance>                                 instanceMap;
    std::unordered_map<void*, uint32_t>                                   instanceVersionMap;
    std::unordered_map<void*, std::shared_ptr<LogicalDevice>>             deviceMap;
    std::unordered_map<VkSwapchainKHR, std::shared_ptr<LogicalSwapchain>> swapchainMap;
    std::unordered_map<VkSurfaceKHR, wl_display*>                        waylandSurfaces; // for Wayland key input

    std::mutex globalLock;

    VkExtent2D currentSwapchainExtent = {0, 0};
#ifdef _GCC_
    using scoped_lock __attribute__((unused)) = std::lock_guard<std::mutex>;
#else
    using scoped_lock = std::lock_guard<std::mutex>;
#endif

    // State for runtime control: effect toggle, reload key and reloading when the config file changes
    struct RuntimeControl
    {
        bool          initialized    = false;
        bool          effectsEnabled = true;
        bool          autoReload     = true;
        KeyboardState keyboard;
        KeyBinding    toggleKey;
        KeyBinding    reloadKey;
        bool          toggleHeld        = false;
        bool          reloadHeld        = false;
        uint64_t      lastConfigCheckNs = 0;

        void applyConfig(Config* config)
        {
            toggleKey  = parseKeyBinding(config->getOption<std::string>("toggleKey", "Home"));
            reloadKey  = parseKeyBinding(config->getOption<std::string>("reloadKey", ""));
            autoReload = config->getOption<bool>("reloadOnConfigChange", true);
        }
    };
    RuntimeControl control;

    void initConfig()
    {
        static std::once_flag configOnce;
        std::call_once(configOnce, []() {
            pConfig             = std::make_shared<Config>();
            depthCaptureEnabled = pConfig->getOption<bool>("depthCapture", false);
        });
    }

    uint64_t nowNs()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    template<typename DispatchableType>
    void* GetKey(DispatchableType inst)
    {
        return *(void**) inst;
    }

    LogicalDevice* findDevice(void* key)
    {
        auto it = deviceMap.find(key);
        return it == deviceMap.end() ? nullptr : it->second.get();
    }

    LogicalSwapchain* findSwapchain(VkSwapchainKHR swapchain)
    {
        auto it = swapchainMap.find(swapchain);
        return it == swapchainMap.end() ? nullptr : it->second.get();
    }

    std::string toLower(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
        return text;
    }

    std::vector<std::string> getConfiguredEffects()
    {
        std::vector<std::string> effectStrings = pConfig->getOption<std::vector<std::string>>("effects", {"cas"});
        if (effectStrings.size() == 1 && (toLower(effectStrings[0]) == "none" || toLower(effectStrings[0]) == "off"))
        {
            effectStrings.clear();
        }
        return effectStrings;
    }

    std::shared_ptr<Effect> createEffect(const std::string&   effectName,
                                         LogicalSwapchain*    pLogicalSwapchain,
                                         std::vector<VkImage> inputImages,
                                         std::vector<VkImage> outputImages)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        VkFormat       unormFormat    = convertToUNORM(pLogicalSwapchain->format);
        VkFormat       srgbFormat     = convertToSRGB(pLogicalSwapchain->format);
        VkExtent2D     extent         = pLogicalSwapchain->imageExtent;
        Config*        config         = pConfig.get();

        // built-in effects are matched case-insensitively, everything else is a ReShade shader set in the config
        const std::string name = toLower(effectName);
        if (name == "fxaa")
            return std::make_shared<FxaaEffect>(pLogicalDevice, srgbFormat, extent, inputImages, outputImages, config);
        if (name == "cas")
            return std::make_shared<CasEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "deband")
            return std::make_shared<DebandEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "smaa")
            return std::make_shared<SmaaEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "lut")
            return std::make_shared<LutEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "dls")
            return std::make_shared<DlsEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "color")
            return std::make_shared<ColorEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);

        return std::make_shared<ReshadeEffect>(pLogicalDevice,
                                               pLogicalSwapchain->format,
                                               extent,
                                               inputImages,
                                               outputImages,
                                               config,
                                               effectName,
                                               pLogicalSwapchain->swapchainCreateInfo.imageColorSpace);
    }

    void getCurrentDepth(LogicalDevice* pLogicalDevice, VkImage& depthImage, VkImageView& depthImageView, VkFormat& depthFormat)
    {
        bool hasDepth  = pLogicalDevice->depthImageViews.size() > 0;
        depthImageView = hasDepth ? pLogicalDevice->depthImageViews[0] : VK_NULL_HANDLE;
        depthImage     = hasDepth ? pLogicalDevice->depthImages[0] : VK_NULL_HANDLE;
        depthFormat    = hasDepth ? pLogicalDevice->depthFormats[0] : VK_FORMAT_UNDEFINED;
    }

    // (Re)records the command buffers that apply the effect chain. The caller must make sure that none of them is in use.
    void recordEffectCommandBuffers(LogicalSwapchain* pLogicalSwapchain)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;

        if (pLogicalSwapchain->commandBuffersEffect.size())
        {
            pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device,
                                                   pLogicalDevice->commandPool,
                                                   pLogicalSwapchain->commandBuffersEffect.size(),
                                                   pLogicalSwapchain->commandBuffersEffect.data());
            pLogicalSwapchain->commandBuffersEffect.clear();
        }
        pLogicalSwapchain->commandBuffersEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);

        VkImage     depthImage;
        VkImageView depthImageView;
        VkFormat    depthFormat;
        getCurrentDepth(pLogicalDevice, depthImage, depthImageView, depthFormat);

        writeCommandBuffers(
            pLogicalDevice, pLogicalSwapchain->effects, depthImage, depthImageView, depthFormat, pLogicalSwapchain->commandBuffersEffect);
        Logger::debug("wrote effect command buffers");
    }

    // Creates the effects listed in the config, the images between them and the command buffers that apply them.
    // An effect that fails to load (missing shader, bad LUT, ...) is replaced by a copy so that the game keeps running.
    void buildEffectChain(LogicalSwapchain* pLogicalSwapchain)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        const uint32_t imageCount     = pLogicalSwapchain->imageCount;

        std::vector<std::string> effectStrings = getConfiguredEffects();
        const size_t             effectCount   = effectStrings.size();

        // images between effects; without mutable format support the last effect can't write the swapchain image directly
        // and renders into one more set of images that is then copied
        size_t intermediateSets = 0;
        if (effectCount > 0)
        {
            intermediateSets = effectCount - 1 + (pLogicalSwapchain->mutableFormat ? 0 : 1);
        }
        pLogicalSwapchain->intermediateImages = createFakeSwapchainImages(pLogicalDevice,
                                                                          pLogicalSwapchain->swapchainCreateInfo,
                                                                          imageCount * intermediateSets,
                                                                          pLogicalSwapchain->intermediateImageMemory);

        auto imageSet = [&](size_t set) {
            return std::vector<VkImage>(pLogicalSwapchain->intermediateImages.begin() + imageCount * set,
                                        pLogicalSwapchain->intermediateImages.begin() + imageCount * (set + 1));
        };

        for (size_t i = 0; i < effectCount; i++)
        {
            Logger::debug("current effectString " + effectStrings[i]);
            std::vector<VkImage> inputImages = i == 0 ? pLogicalSwapchain->fakeImages : imageSet(i - 1);
            std::vector<VkImage> outputImages;
            if (i == effectCount - 1 && pLogicalSwapchain->mutableFormat)
            {
                outputImages = pLogicalSwapchain->images;
            }
            else
            {
                outputImages = imageSet(i);
            }

            std::shared_ptr<Effect> effect;
            try
            {
                effect = createEffect(effectStrings[i], pLogicalSwapchain, inputImages, outputImages);
                Logger::debug("created effect " + effectStrings[i]);
            }
            catch (const std::exception& e)
            {
                Logger::err("effect \"" + effectStrings[i] + "\" could not be loaded and is skipped: " + e.what());
                effect = std::make_shared<TransferEffect>(
                    pLogicalDevice, pLogicalSwapchain->format, pLogicalSwapchain->imageExtent, inputImages, outputImages, pConfig.get());
            }
            pLogicalSwapchain->effects.push_back(effect);
            pLogicalSwapchain->effectNames.push_back(effectStrings[i]);
        }

        if (effectCount == 0 || !pLogicalSwapchain->mutableFormat)
        {
            std::vector<VkImage> lastImages = effectCount == 0 ? pLogicalSwapchain->fakeImages : imageSet(intermediateSets - 1);
            pLogicalSwapchain->effects.push_back(std::make_shared<TransferEffect>(pLogicalDevice,
                                                                                  pLogicalSwapchain->format,
                                                                                  pLogicalSwapchain->imageExtent,
                                                                                  lastImages,
                                                                                  pLogicalSwapchain->images,
                                                                                  pConfig.get()));
        }

        Logger::debug("effect string count: " + std::to_string(effectCount));
        Logger::debug("effect count: " + std::to_string(pLogicalSwapchain->effects.size()));

        recordEffectCommandBuffers(pLogicalSwapchain);
    }

    // Re-reads the config and rebuilds the effects of every swapchain.
    // Called from vkQueuePresentKHR, presentQueue is the queue the application presents on and is safe to use here.
    void reloadConfig(LogicalDevice* pPresentDevice, VkQueue presentQueue)
    {
        auto start = std::chrono::steady_clock::now();

        pConfig->reload();
        control.applyConfig(pConfig.get());

        for (auto& it : swapchainMap)
        {
            LogicalSwapchain* pLogicalSwapchain = it.second.get();
            LogicalDevice*    pLogicalDevice    = pLogicalSwapchain->pLogicalDevice;
            if (pLogicalSwapchain->fakeImages.empty())
            {
                // the effects of this swapchain are created when the application gets its images
                continue;
            }

            // uploads (SMAA textures, LUTs, ReShade textures) must not race with the application's own submissions
            auto queueFamily            = pLogicalDevice->queueFamilies.find(presentQueue);
            pLogicalDevice->uploadQueue = (pLogicalDevice == pPresentDevice && queueFamily != pLogicalDevice->queueFamilies.end()
                                           && queueFamily->second == pLogicalDevice->queueFamilyIndex)
                                              ? presentQueue
                                              : pLogicalDevice->queue;

            pLogicalSwapchain->waitForSubmissions();
            pLogicalSwapchain->destroyEffectChain();
            buildEffectChain(pLogicalSwapchain);

            pLogicalDevice->uploadQueue = pLogicalDevice->queue;
        }

        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Logger::info("config reloaded in " + std::to_string(ms) + " ms");
    }

    VkResult VKAPI_CALL vkPost_CreateInstance(const VkInstanceCreateInfo*  pCreateInfo,
                                              const VkAllocationCallbacks* pAllocator,
                                              VkInstance*                  pInstance)
    {
        VkLayerInstanceCreateInfo* layerCreateInfo = (VkLayerInstanceCreateInfo*) pCreateInfo->pNext;

        // step through the chain of pNext until we get to the link info
        while (layerCreateInfo
               && (layerCreateInfo->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO || layerCreateInfo->function != VK_LAYER_LINK_INFO))
        {
            layerCreateInfo = (VkLayerInstanceCreateInfo*) layerCreateInfo->pNext;
        }

        Logger::trace("vkCreateInstance");

        if (layerCreateInfo == nullptr)
        {
            // No loader instance create info
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        PFN_vkGetInstanceProcAddr gpa = layerCreateInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
        // move chain on for next layer
        layerCreateInfo->u.pLayerInfo = layerCreateInfo->u.pLayerInfo->pNext;

        PFN_vkCreateInstance createFunc = (PFN_vkCreateInstance) gpa(VK_NULL_HANDLE, "vkCreateInstance");

        VkInstanceCreateInfo modifiedCreateInfo = *pCreateInfo;
        VkApplicationInfo    appInfo;
        if (modifiedCreateInfo.pApplicationInfo)
        {
            appInfo = *(modifiedCreateInfo.pApplicationInfo);
            if (appInfo.apiVersion < VK_API_VERSION_1_1)
            {
                appInfo.apiVersion = VK_API_VERSION_1_1;
            }
        }
        else
        {
            appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            appInfo.pNext              = nullptr;
            appInfo.pApplicationName   = nullptr;
            appInfo.applicationVersion = 0;
            appInfo.pEngineName        = nullptr;
            appInfo.engineVersion      = 0;
            appInfo.apiVersion         = VK_API_VERSION_1_1;
        }

        modifiedCreateInfo.pApplicationInfo = &appInfo;
        VkResult ret                        = createFunc(&modifiedCreateInfo, pAllocator, pInstance);
        if (ret != VK_SUCCESS)
        {
            return ret;
        }

        // fetch our own dispatch table for the functions we need, into the next layer
        InstanceDispatch dispatchTable;
        fillDispatchTableInstance(*pInstance, gpa, &dispatchTable);

        // store the table by key
        {
            scoped_lock l(globalLock);
            instanceDispatchMap[GetKey(*pInstance)] = dispatchTable;
            instanceMap[GetKey(*pInstance)]         = *pInstance;
            instanceVersionMap[GetKey(*pInstance)]  = modifiedCreateInfo.pApplicationInfo->apiVersion;
        }

        return ret;
    }

    void VKAPI_CALL vkPost_DestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator)
    {
        if (!instance)
            return;

        scoped_lock l(globalLock);

        Logger::trace("vkDestroyInstance");

        InstanceDispatch dispatchTable = instanceDispatchMap[GetKey(instance)];

        dispatchTable.DestroyInstance(instance, pAllocator);

        instanceDispatchMap.erase(GetKey(instance));
        instanceMap.erase(GetKey(instance));
        instanceVersionMap.erase(GetKey(instance));
    }

    VkResult VKAPI_CALL vkPost_CreateDevice(VkPhysicalDevice             physicalDevice,
                                            const VkDeviceCreateInfo*    pCreateInfo,
                                            const VkAllocationCallbacks* pAllocator,
                                            VkDevice*                    pDevice)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkCreateDevice");
        VkLayerDeviceCreateInfo* layerCreateInfo = (VkLayerDeviceCreateInfo*) pCreateInfo->pNext;

        // step through the chain of pNext until we get to the link info
        while (layerCreateInfo
               && (layerCreateInfo->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO || layerCreateInfo->function != VK_LAYER_LINK_INFO))
        {
            layerCreateInfo = (VkLayerDeviceCreateInfo*) layerCreateInfo->pNext;
        }

        if (layerCreateInfo == nullptr)
        {
            // No loader instance create info
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        PFN_vkGetInstanceProcAddr gipa = layerCreateInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
        PFN_vkGetDeviceProcAddr   gdpa = layerCreateInfo->u.pLayerInfo->pfnNextGetDeviceProcAddr;
        // move chain on for next layer
        layerCreateInfo->u.pLayerInfo = layerCreateInfo->u.pLayerInfo->pNext;

        PFN_vkCreateDevice createFunc = (PFN_vkCreateDevice) gipa(VK_NULL_HANDLE, "vkCreateDevice");

        InstanceDispatch& vki = instanceDispatchMap[GetKey(physicalDevice)];

        // check and activate extentions
        uint32_t extensionCount = 0;

        vki.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> extensionProperties(extensionCount);
        vki.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, extensionProperties.data());

        bool supportsMutableFormat = false;
        for (VkExtensionProperties properties : extensionProperties)
        {
            if (properties.extensionName == std::string("VK_KHR_swapchain_mutable_format"))
            {
                Logger::debug("device supports VK_KHR_swapchain_mutable_format");
                supportsMutableFormat = true;
                break;
            }
        }
        // debug switch for drivers with broken mutable format swapchains, also used to test the copy path
        const char* disableMutable = std::getenv("VKPOST_DISABLE_MUTABLE_FORMAT");
        if (supportsMutableFormat && disableMutable && std::strcmp(disableMutable, "0") != 0)
        {
            Logger::info("VKPOST_DISABLE_MUTABLE_FORMAT is set, not using VK_KHR_swapchain_mutable_format");
            supportsMutableFormat = false;
        }

        VkPhysicalDeviceProperties deviceProps;
        vki.GetPhysicalDeviceProperties(physicalDevice, &deviceProps);

        VkDeviceCreateInfo       modifiedCreateInfo = *pCreateInfo;
        std::vector<const char*> enabledExtensionNames;
        if (modifiedCreateInfo.enabledExtensionCount)
        {
            enabledExtensionNames = std::vector<const char*>(modifiedCreateInfo.ppEnabledExtensionNames,
                                                             modifiedCreateInfo.ppEnabledExtensionNames + modifiedCreateInfo.enabledExtensionCount);
        }

        if (supportsMutableFormat)
        {
            Logger::debug("activating mutable_format");
            addUniqueCString(enabledExtensionNames, "VK_KHR_swapchain_mutable_format");
        }
        if (deviceProps.apiVersion < VK_API_VERSION_1_2 || instanceVersionMap[GetKey(physicalDevice)] < VK_API_VERSION_1_2)
        {
            addUniqueCString(enabledExtensionNames, "VK_KHR_image_format_list");
        }
        modifiedCreateInfo.ppEnabledExtensionNames = enabledExtensionNames.data();
        modifiedCreateInfo.enabledExtensionCount   = enabledExtensionNames.size();

        // Active needed Features
        VkPhysicalDeviceFeatures deviceFeatures = {};
        if (modifiedCreateInfo.pEnabledFeatures)
        {
            deviceFeatures = *(modifiedCreateInfo.pEnabledFeatures);
        }
        deviceFeatures.shaderImageGatherExtended = VK_TRUE;
        modifiedCreateInfo.pEnabledFeatures      = &deviceFeatures;

        VkResult ret = createFunc(physicalDevice, &modifiedCreateInfo, pAllocator, pDevice);

        if (ret != VK_SUCCESS)
            return ret;

        std::shared_ptr<LogicalDevice> pLogicalDevice(new LogicalDevice());
        pLogicalDevice->vki                   = vki;
        pLogicalDevice->device                = *pDevice;
        pLogicalDevice->physicalDevice        = physicalDevice;
        pLogicalDevice->instance              = instanceMap[GetKey(physicalDevice)];
        pLogicalDevice->queue                 = VK_NULL_HANDLE;
        pLogicalDevice->uploadQueue           = VK_NULL_HANDLE;
        pLogicalDevice->queueFamilyIndex      = 0;
        pLogicalDevice->commandPool           = VK_NULL_HANDLE;
        pLogicalDevice->supportsMutableFormat = supportsMutableFormat;

        fillDispatchTableDevice(*pDevice, gdpa, &pLogicalDevice->vkd);

        uint32_t count;

        pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &count, nullptr);

        std::vector<VkQueueFamilyProperties> queueProperties(count);

        pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &count, queueProperties.data());
        for (uint32_t i = 0; i < pCreateInfo->queueCreateInfoCount; i++)
        {
            auto& queueInfo = pCreateInfo->pQueueCreateInfos[i];
            if (queueInfo.flags != 0)
            {
                // e.g. protected queues, they can only be retrieved with vkGetDeviceQueue2 and are no use for us
                continue;
            }

            // remember every queue and its family, so that vkQueuePresentKHR knows whether it can use the present queue
            for (uint32_t j = 0; j < queueInfo.queueCount; j++)
            {
                VkQueue queue = VK_NULL_HANDLE;
                pLogicalDevice->vkd.GetDeviceQueue(pLogicalDevice->device, queueInfo.queueFamilyIndex, j, &queue);
                if (queue)
                {
                    initializeDispatchTable(queue, pLogicalDevice->device);
                    pLogicalDevice->queueFamilies[queue] = queueInfo.queueFamilyIndex;
                }
            }

            if (!pLogicalDevice->queue && (queueProperties[queueInfo.queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            {
                pLogicalDevice->vkd.GetDeviceQueue(pLogicalDevice->device, queueInfo.queueFamilyIndex, 0, &pLogicalDevice->queue);

                VkCommandPoolCreateInfo commandPoolCreateInfo;
                commandPoolCreateInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                commandPoolCreateInfo.pNext            = nullptr;
                commandPoolCreateInfo.flags            = 0;
                commandPoolCreateInfo.queueFamilyIndex = queueInfo.queueFamilyIndex;

                Logger::debug("Found graphics capable queue");
                VkResult result = pLogicalDevice->vkd.CreateCommandPool(
                    pLogicalDevice->device, &commandPoolCreateInfo, nullptr, &pLogicalDevice->commandPool);
                ASSERT_VULKAN(result);
                pLogicalDevice->queueFamilyIndex = queueInfo.queueFamilyIndex;
                pLogicalDevice->uploadQueue      = pLogicalDevice->queue;
            }
        }

        if (!pLogicalDevice->queue || !pLogicalDevice->commandPool)
            Logger::err("Did not find a graphics queue, vkPost is disabled for this device");

        deviceMap[GetKey(*pDevice)] = pLogicalDevice;

        return VK_SUCCESS;
    }

    void VKAPI_CALL vkPost_DestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator)
    {
        if (!device)
            return;

        scoped_lock l(globalLock);

        Logger::trace("vkDestroyDevice");

        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));
        if (!pLogicalDevice)
            return;

        // swapchains must be destroyed before the device, clean up in case the application didn't
        for (auto it = swapchainMap.begin(); it != swapchainMap.end();)
        {
            if (it->second->pLogicalDevice == pLogicalDevice)
            {
                Logger::warn("swapchain wasn't destroyed before its device");
                it->second->destroy();
                it = swapchainMap.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto imageView : pLogicalDevice->depthImageViews)
        {
            pLogicalDevice->vkd.DestroyImageView(device, imageView, nullptr);
        }

        if (pLogicalDevice->commandPool != VK_NULL_HANDLE)
        {
            Logger::debug("DestroyCommandPool");
            pLogicalDevice->vkd.DestroyCommandPool(device, pLogicalDevice->commandPool, nullptr);
        }

        pLogicalDevice->vkd.DestroyDevice(device, pAllocator);

        deviceMap.erase(GetKey(device));
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateSwapchainKHR(VkDevice                        device,
                                                             const VkSwapchainCreateInfoKHR* pCreateInfo,
                                                             const VkAllocationCallbacks*    pAllocator,
                                                             VkSwapchainKHR*                 pSwapchain)
    {
        scoped_lock l(globalLock);

        Logger::trace("vkCreateSwapchainKHR");

        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));

        if (!pLogicalDevice->queue || !pLogicalDevice->commandPool)
        {
            // no graphics queue, we can't do anything for this swapchain
            return pLogicalDevice->vkd.CreateSwapchainKHR(device, pCreateInfo, pAllocator, pSwapchain);
        }

        VkSwapchainCreateInfoKHR modifiedCreateInfo = *pCreateInfo;

        VkFormat format = modifiedCreateInfo.imageFormat;

        VkFormat srgbFormat  = isSRGB(format) ? format : convertToSRGB(format);
        VkFormat unormFormat = isSRGB(format) ? convertToUNORM(format) : format;
        Logger::debug(std::to_string(srgbFormat) + " " + std::to_string(unormFormat));

        VkFormat formats[] = {unormFormat, srgbFormat};

        // Only one VkImageFormatListCreateInfo may be in the chain. If the application already brings one we can only use
        // the mutable format path if it already contains the formats we need.
        const VkImageFormatListCreateInfo* appFormatList = nullptr;
        for (auto pNext = (const VkBaseInStructure*) pCreateInfo->pNext; pNext; pNext = pNext->pNext)
        {
            if (pNext->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)
            {
                appFormatList = (const VkImageFormatListCreateInfo*) pNext;
            }
        }

        bool useMutableFormat = pLogicalDevice->supportsMutableFormat;
        if (useMutableFormat && appFormatList)
        {
            auto contains = [&](VkFormat f) {
                return std::find(appFormatList->pViewFormats, appFormatList->pViewFormats + appFormatList->viewFormatCount, f)
                       != appFormatList->pViewFormats + appFormatList->viewFormatCount;
            };
            useMutableFormat = contains(unormFormat) && contains(srgbFormat);
            Logger::debug(useMutableFormat ? "application format list contains the needed formats"
                                           : "application format list misses formats, not using mutable format");
        }

        VkImageFormatListCreateInfoKHR imageFormatListCreateInfo;
        if (useMutableFormat)
        {
            // we want to use the swapchain images as output of the graphics pipeline
            modifiedCreateInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            if (srgbFormat != unormFormat)
            {
                modifiedCreateInfo.flags |= VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
            }

            if (!appFormatList)
            {
                imageFormatListCreateInfo.sType           = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO_KHR;
                imageFormatListCreateInfo.pNext           = modifiedCreateInfo.pNext;
                imageFormatListCreateInfo.viewFormatCount = (srgbFormat == unormFormat) ? 1 : 2;
                imageFormatListCreateInfo.pViewFormats    = formats;

                modifiedCreateInfo.pNext = &imageFormatListCreateInfo;
            }
        }

        modifiedCreateInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        Logger::debug("format " + std::to_string(modifiedCreateInfo.imageFormat));

        VkResult result = pLogicalDevice->vkd.CreateSwapchainKHR(device, &modifiedCreateInfo, pAllocator, pSwapchain);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        std::shared_ptr<LogicalSwapchain> pLogicalSwapchain(new LogicalSwapchain());
        pLogicalSwapchain->pLogicalDevice      = pLogicalDevice;
        pLogicalSwapchain->swapchainCreateInfo = *pCreateInfo;
        // the application's pNext chain and queue family array don't outlive this call
        pLogicalSwapchain->swapchainCreateInfo.pNext = nullptr;
        if (pCreateInfo->imageSharingMode == VK_SHARING_MODE_CONCURRENT && pCreateInfo->pQueueFamilyIndices)
        {
            pLogicalSwapchain->queueFamilyIndices = std::vector<uint32_t>(
                pCreateInfo->pQueueFamilyIndices, pCreateInfo->pQueueFamilyIndices + pCreateInfo->queueFamilyIndexCount);
        }
        pLogicalSwapchain->swapchainCreateInfo.pQueueFamilyIndices =
            pLogicalSwapchain->queueFamilyIndices.empty() ? nullptr : pLogicalSwapchain->queueFamilyIndices.data();
        pLogicalSwapchain->swapchainCreateInfo.queueFamilyIndexCount = pLogicalSwapchain->queueFamilyIndices.size();
        pLogicalSwapchain->imageExtent                               = modifiedCreateInfo.imageExtent;
        pLogicalSwapchain->format                                    = modifiedCreateInfo.imageFormat;
        pLogicalSwapchain->mutableFormat                             = useMutableFormat;
        pLogicalSwapchain->imageCount                                = 0;

        swapchainMap[*pSwapchain] = pLogicalSwapchain;

        currentSwapchainExtent = pCreateInfo->imageExtent;

        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_GetSwapchainImagesKHR(VkDevice       device,
                                                                VkSwapchainKHR swapchain,
                                                                uint32_t*      pCount,
                                                                VkImage*       pSwapchainImages)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkGetSwapchainImagesKHR " + std::to_string(*pCount));

        LogicalDevice*    pLogicalDevice    = findDevice(GetKey(device));
        LogicalSwapchain* pLogicalSwapchain = findSwapchain(swapchain);

        if (pSwapchainImages == nullptr || !pLogicalSwapchain)
        {
            return pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, pCount, pSwapchainImages);
        }

        // If the images got already requested once, return them again instead of creating new images
        if (pLogicalSwapchain->fakeImages.size())
        {
            *pCount = std::min<uint32_t>(*pCount, pLogicalSwapchain->imageCount);
            std::memcpy(pSwapchainImages, pLogicalSwapchain->fakeImages.data(), sizeof(VkImage) * (*pCount));
            return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
        }

        pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &pLogicalSwapchain->imageCount, nullptr);
        pLogicalSwapchain->images.resize(pLogicalSwapchain->imageCount);
        pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &pLogicalSwapchain->imageCount, pLogicalSwapchain->images.data());

        // the images the application renders into
        pLogicalSwapchain->fakeImages = createFakeSwapchainImages(
            pLogicalDevice, pLogicalSwapchain->swapchainCreateInfo, pLogicalSwapchain->imageCount, pLogicalSwapchain->fakeImageMemory);
        Logger::debug("created fake swapchain images");

        pLogicalSwapchain->semaphores     = createSemaphores(pLogicalDevice, pLogicalSwapchain->imageCount);
        pLogicalSwapchain->fences         = createFences(pLogicalDevice, pLogicalSwapchain->imageCount, false);
        pLogicalSwapchain->fenceSubmitted = std::vector<bool>(pLogicalSwapchain->imageCount, false);
        Logger::debug("created semaphores and fences");

        buildEffectChain(pLogicalSwapchain);

        // used while effects are toggled off
        pLogicalSwapchain->defaultTransfer        = std::make_shared<TransferEffect>(pLogicalDevice,
                                                                              pLogicalSwapchain->format,
                                                                              pLogicalSwapchain->imageExtent,
                                                                              pLogicalSwapchain->fakeImages,
                                                                              pLogicalSwapchain->images,
                                                                              pConfig.get());
        pLogicalSwapchain->commandBuffersNoEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);

        writeCommandBuffers(pLogicalDevice,
                            {pLogicalSwapchain->defaultTransfer},
                            VK_NULL_HANDLE,
                            VK_NULL_HANDLE,
                            VK_FORMAT_UNDEFINED,
                            pLogicalSwapchain->commandBuffersNoEffect);

        Logger::trace("vkGetSwapchainImagesKHR done");

        *pCount = std::min<uint32_t>(*pCount, pLogicalSwapchain->imageCount);
        std::memcpy(pSwapchainImages, pLogicalSwapchain->fakeImages.data(), sizeof(VkImage) * (*pCount));
        return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
    }

    // Toggle key, reload key and reload on config change. Runs at the start of every present.
    void handleRuntimeControl(LogicalDevice* pLogicalDevice, VkQueue queue)
    {
        if (!control.initialized)
        {
            control.initialized    = true;
            control.effectsEnabled = pConfig->getOption<bool>("enableOnLaunch", true);
            control.applyConfig(pConfig.get());
            control.lastConfigCheckNs = nowNs();
        }

        control.keyboard.update();

        bool toggleDown = control.keyboard.isPressed(control.toggleKey);
        if (toggleDown && !control.toggleHeld)
        {
            control.effectsEnabled = !control.effectsEnabled;
            Logger::info(control.effectsEnabled ? "effects enabled" : "effects disabled");
        }
        control.toggleHeld = toggleDown;

        bool reloadDown = control.keyboard.isPressed(control.reloadKey);
        bool reload     = reloadDown && !control.reloadHeld;
        control.reloadHeld = reloadDown;

        if (!reload && control.autoReload)
        {
            uint64_t now = nowNs();
            // checking the file costs a stat() call, twice a second is plenty
            if (now - control.lastConfigCheckNs > 500000000)
            {
                control.lastConfigCheckNs = now;
                if (pConfig->fileChanged())
                {
                    Logger::info("config file changed");
                    reload = true;
                }
            }
        }

        if (reload)
        {
            reloadConfig(pLogicalDevice, queue);
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
    {
        std::unique_lock<std::mutex> lock(globalLock);

        LogicalDevice* pLogicalDevice = findDevice(GetKey(queue));

        // the swapchains of this present that we manage
        std::vector<LogicalSwapchain*> logicalSwapchains;
        std::vector<uint32_t>          imageIndices;
        for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++)
        {
            LogicalSwapchain* pLogicalSwapchain = findSwapchain(pPresentInfo->pSwapchains[i]);
            if (pLogicalSwapchain && pLogicalSwapchain->imageCount > 0)
            {
                logicalSwapchains.push_back(pLogicalSwapchain);
                imageIndices.push_back(pPresentInfo->pImageIndices[i]);
            }
        }

        if (logicalSwapchains.empty())
        {
            lock.unlock();
            return pLogicalDevice->vkd.QueuePresentKHR(queue, pPresentInfo);
        }

        handleRuntimeControl(pLogicalDevice, queue);

        // Submit on the queue the application presents on whenever our command buffers are allowed to run there.
        // The application synchronizes access to that queue for this call, a different queue could be in use by another thread.
        VkQueue submitQueue = pLogicalDevice->queue;
        auto    queueFamily = pLogicalDevice->queueFamilies.find(queue);
        if (queueFamily != pLogicalDevice->queueFamilies.end() && queueFamily->second == pLogicalDevice->queueFamilyIndex)
        {
            submitQueue = queue;
        }

        std::vector<VkCommandBuffer> commandBuffers;
        std::vector<VkSemaphore>     presentSemaphores;
        std::vector<VkFence>         fences;
        for (size_t i = 0; i < logicalSwapchains.size(); i++)
        {
            LogicalSwapchain* pLogicalSwapchain = logicalSwapchains[i];
            uint32_t          index             = imageIndices[i];

            for (auto& effect : pLogicalSwapchain->effects)
            {
                effect->updateEffect();
            }

            // usually already signaled: the presentation engine released the image, so our last submission for it is done
            if (pLogicalSwapchain->fenceSubmitted[index])
            {
                VkResult result =
                    pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &pLogicalSwapchain->fences[index], VK_TRUE, UINT64_MAX);
                ASSERT_VULKAN(result);
            }
            pLogicalDevice->vkd.ResetFences(pLogicalDevice->device, 1, &pLogicalSwapchain->fences[index]);
            pLogicalSwapchain->fenceSubmitted[index] = true;

            commandBuffers.push_back(control.effectsEnabled ? pLogicalSwapchain->commandBuffersEffect[index]
                                                            : pLogicalSwapchain->commandBuffersNoEffect[index]);
            presentSemaphores.push_back(pLogicalSwapchain->semaphores[index]);
            fences.push_back(pLogicalSwapchain->fences[index]);
        }

        // One batch for all swapchains: all of them have to wait for the application's semaphores
        std::vector<VkPipelineStageFlags> waitStages(pPresentInfo->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);

        VkSubmitInfo submitInfo;
        submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.pNext                = nullptr;
        submitInfo.waitSemaphoreCount   = pPresentInfo->waitSemaphoreCount;
        submitInfo.pWaitSemaphores      = pPresentInfo->pWaitSemaphores;
        submitInfo.pWaitDstStageMask    = waitStages.data();
        submitInfo.commandBufferCount   = commandBuffers.size();
        submitInfo.pCommandBuffers      = commandBuffers.data();
        submitInfo.signalSemaphoreCount = presentSemaphores.size();
        submitInfo.pSignalSemaphores    = presentSemaphores.data();

        VkResult vr = pLogicalDevice->vkd.QueueSubmit(submitQueue, 1, &submitInfo, fences[0]);
        // a submission without batches signals its fence once all previous work on the queue is done
        for (size_t i = 1; i < fences.size() && vr == VK_SUCCESS; i++)
        {
            vr = pLogicalDevice->vkd.QueueSubmit(submitQueue, 0, nullptr, fences[i]);
        }

        if (vr != VK_SUCCESS)
        {
            for (size_t i = 0; i < logicalSwapchains.size(); i++)
            {
                logicalSwapchains[i]->fenceSubmitted[imageIndices[i]] = false;
            }
            return vr;
        }

        VkPresentInfoKHR presentInfo   = *pPresentInfo;
        presentInfo.waitSemaphoreCount = presentSemaphores.size();
        presentInfo.pWaitSemaphores    = presentSemaphores.data();

        // vkQueuePresentKHR can block for a long time with vsync, don't keep other threads waiting meanwhile
        lock.unlock();

        return pLogicalDevice->vkd.QueuePresentKHR(queue, &presentInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* pAllocator)
    {
        if (!swapchain)
            return;

        scoped_lock l(globalLock);
        // we need to delete the infos of the oldswapchain

        Logger::trace("vkDestroySwapchainKHR " + convertToString(swapchain));
        LogicalSwapchain* pLogicalSwapchain = findSwapchain(swapchain);
        if (pLogicalSwapchain)
        {
            pLogicalSwapchain->destroy();
            swapchainMap.erase(swapchain);
        }
        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));

        pLogicalDevice->vkd.DestroySwapchainKHR(device, swapchain, pAllocator);
    }

    // Re-records the effect command buffers of every swapchain of the device after the depth image changed
    void updateDepthForSwapchains(LogicalDevice* pLogicalDevice)
    {
        for (auto& it : swapchainMap)
        {
            LogicalSwapchain* pLogicalSwapchain = it.second.get();
            if (pLogicalSwapchain->pLogicalDevice == pLogicalDevice && pLogicalSwapchain->commandBuffersEffect.size())
            {
                // the command buffers could still be executing, they must not be freed before they are done
                pLogicalSwapchain->waitForSubmissions();
                recordEffectCommandBuffers(pLogicalSwapchain);
                Logger::debug("updated depth for swapchain " + convertToString(it.first));
            }
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateImage(VkDevice                     device,
                                                      const VkImageCreateInfo*     pCreateInfo,
                                                      const VkAllocationCallbacks* pAllocator,
                                                      VkImage*                     pImage)
    {
        scoped_lock l(globalLock);

        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));
        if (isDepthFormat(pCreateInfo->format) && pCreateInfo->samples == VK_SAMPLE_COUNT_1_BIT
            && ((pCreateInfo->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
        {
            Logger::debug("detected depth image with format: " + convertToString(pCreateInfo->format));
            Logger::debug(std::to_string(pCreateInfo->extent.width) + "x" + std::to_string(pCreateInfo->extent.height));

            VkImageCreateInfo modifiedCreateInfo = *pCreateInfo;
            modifiedCreateInfo.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
            VkResult result = pLogicalDevice->vkd.CreateImage(device, &modifiedCreateInfo, pAllocator, pImage);
            if (result == VK_SUCCESS && pCreateInfo->extent.width == currentSwapchainExtent.width
                && pCreateInfo->extent.height == currentSwapchainExtent.height)
            {
                Logger::debug("depth image matches the swapchain size, adding to depth image list");
                pLogicalDevice->depthImages.push_back(*pImage);
                pLogicalDevice->depthFormats.push_back(pCreateInfo->format);
            }

            return result;
        }
        else
        {
            return pLogicalDevice->vkd.CreateImage(device, pCreateInfo, pAllocator, pImage);
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_BindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset)
    {
        scoped_lock l(globalLock);

        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));

        VkResult result = pLogicalDevice->vkd.BindImageMemory(device, image, memory, memoryOffset);
        // TODO what if the application creates more than one image before binding memory?
        if (result == VK_SUCCESS && pLogicalDevice->depthImages.size() && image == pLogicalDevice->depthImages.back()
            && pLogicalDevice->depthImageViews.size() < pLogicalDevice->depthImages.size())
        {
            Logger::debug("before creating depth image view");
            VkFormat    depthFormat    = pLogicalDevice->depthFormats[pLogicalDevice->depthImages.size() - 1];
            VkImageView depthImageView = createImageViews(pLogicalDevice, depthFormat, {image}, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT)[0];

            Logger::debug("created depth image view");
            pLogicalDevice->depthImageViews.push_back(depthImageView);
            if (pLogicalDevice->depthImageViews.size() > 1)
            {
                return result;
            }

            updateDepthForSwapchains(pLogicalDevice);
        }
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* pAllocator)
    {
        if (!image)
            return;

        scoped_lock l(globalLock);

        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));

        for (uint32_t i = 0; i < pLogicalDevice->depthImages.size(); i++)
        {
            if (pLogicalDevice->depthImages[i] == image)
            {
                // the effect command buffers may reference the image, wait for them and stop using it first
                if (i < pLogicalDevice->depthImageViews.size())
                {
                    for (auto& it : swapchainMap)
                    {
                        if (it.second->pLogicalDevice == pLogicalDevice)
                        {
                            it.second->waitForSubmissions();
                        }
                    }
                }

                pLogicalDevice->depthImages.erase(pLogicalDevice->depthImages.begin() + i);
                // TODO what if a image gets destroyed before binding memory?
                if (i < pLogicalDevice->depthImageViews.size())
                {
                    pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, pLogicalDevice->depthImageViews[i], nullptr);
                    pLogicalDevice->depthImageViews.erase(pLogicalDevice->depthImageViews.begin() + i);
                }
                pLogicalDevice->depthFormats.erase(pLogicalDevice->depthFormats.begin() + i);

                updateDepthForSwapchains(pLogicalDevice);
                break;
            }
        }

        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, pAllocator);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateWaylandSurfaceKHR(VkInstance                           instance,
                                                                  const VkWaylandSurfaceCreateInfoKHR* pCreateInfo,
                                                                  const VkAllocationCallbacks*         pAllocator,
                                                                  VkSurfaceKHR*                        pSurface)
    {
        InstanceDispatch dispatch;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(instance)];
        }
        if (!dispatch.CreateWaylandSurfaceKHR)
        {
            return VK_ERROR_EXTENSION_NOT_PRESENT;
        }

        VkResult result = dispatch.CreateWaylandSurfaceKHR(instance, pCreateInfo, pAllocator, pSurface);
#if VKPOST_WAYLAND
        if (result == VK_SUCCESS)
        {
            {
                scoped_lock l(globalLock);
                waylandSurfaces[*pSurface] = pCreateInfo->display;
            }
            // outside of the global lock, this does two round trips to the compositor
            setWaylandDisplay(pCreateInfo->display);
        }
#endif
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* pAllocator)
    {
        InstanceDispatch dispatch;
        wl_display*      releaseDisplay = nullptr;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(instance)];
            auto it  = waylandSurfaces.find(surface);
            if (it != waylandSurfaces.end())
            {
                wl_display* display = it->second;
                waylandSurfaces.erase(it);
                releaseDisplay = display;
                for (auto& other : waylandSurfaces)
                {
                    if (other.second == display)
                    {
                        releaseDisplay = nullptr; // still in use by another surface
                    }
                }
            }
        }
#if VKPOST_WAYLAND
        // the game disconnects the display after destroying its surfaces, stop using it before that
        if (releaseDisplay)
        {
            releaseWaylandDisplay(releaseDisplay);
        }
#else
        (void) releaseDisplay;
#endif
        if (dispatch.DestroySurfaceKHR)
        {
            dispatch.DestroySurfaceKHR(instance, surface, pAllocator);
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Enumeration function

    VkResult VKAPI_CALL vkPost_EnumerateInstanceLayerProperties(uint32_t* pPropertyCount, VkLayerProperties* pProperties)
    {
        if (pProperties == nullptr)
        {
            if (pPropertyCount)
                *pPropertyCount = 1;
            return VK_SUCCESS;
        }

        if (!pPropertyCount || *pPropertyCount < 1)
        {
            if (pPropertyCount)
                *pPropertyCount = 0;
            return VK_INCOMPLETE;
        }

        *pPropertyCount = 1;
        std::strcpy(pProperties->layerName, VKPOST_NAME);
        std::strcpy(pProperties->description, "A Post Processing Layer");
        pProperties->implementationVersion = 1;
        pProperties->specVersion           = VK_MAKE_VERSION(1, 2, 0);

        return VK_SUCCESS;
    }

    VkResult VKAPI_CALL vkPost_EnumerateDeviceLayerProperties(VkPhysicalDevice   physicalDevice,
                                                              uint32_t*          pPropertyCount,
                                                              VkLayerProperties* pProperties)
    {
        return vkPost_EnumerateInstanceLayerProperties(pPropertyCount, pProperties);
    }

    VkResult VKAPI_CALL vkPost_EnumerateInstanceExtensionProperties(const char*            pLayerName,
                                                                    uint32_t*              pPropertyCount,
                                                                    VkExtensionProperties* pProperties)
    {
        if (pLayerName == NULL || std::strcmp(pLayerName, VKPOST_NAME))
        {
            return VK_ERROR_LAYER_NOT_PRESENT;
        }

        // don't expose any extensions
        if (pPropertyCount)
        {
            *pPropertyCount = 0;
        }
        return VK_SUCCESS;
    }

    VkResult VKAPI_CALL vkPost_EnumerateDeviceExtensionProperties(VkPhysicalDevice       physicalDevice,
                                                                  const char*            pLayerName,
                                                                  uint32_t*              pPropertyCount,
                                                                  VkExtensionProperties* pProperties)
    {
        // pass through any queries that aren't to us
        if (pLayerName == NULL || std::strcmp(pLayerName, VKPOST_NAME))
        {
            if (physicalDevice == VK_NULL_HANDLE)
            {
                if (pPropertyCount)
                    *pPropertyCount = 0;
                return VK_SUCCESS;
            }

            scoped_lock l(globalLock);
            return instanceDispatchMap[GetKey(physicalDevice)].EnumerateDeviceExtensionProperties(
                physicalDevice, pLayerName, pPropertyCount, pProperties);
        }

        // don't expose any extensions
        if (pPropertyCount)
        {
            *pPropertyCount = 0;
        }
        return VK_SUCCESS;
    }
} // namespace vkPost

extern "C"
{ // these are the entry points for the layer, so they need to be c-linkeable

    VK_POST_EXPORT PFN_vkVoidFunction VKAPI_CALL vkPost_GetDeviceProcAddr(VkDevice device, const char* pName);
    VK_POST_EXPORT PFN_vkVoidFunction VKAPI_CALL vkPost_GetInstanceProcAddr(VkInstance instance, const char* pName);

#define GETPROCADDR(func) \
    if (!std::strcmp(pName, "vk" #func)) \
        return (PFN_vkVoidFunction) &vkPost::vkPost_##func;
    /*
    Return our funktions for the funktions we want to intercept
    the macro takes the name and returns our vkPost_##func, if the name is equal
    */

    // vkGetDeviceProcAddr needs to behave like vkGetInstanceProcAddr thanks to some games
#define INTERCEPT_CALLS \
    /* instance chain functions we intercept */ \
    if (!std::strcmp(pName, "vkGetInstanceProcAddr")) \
        return (PFN_vkVoidFunction) &vkPost_GetInstanceProcAddr; \
    GETPROCADDR(EnumerateInstanceLayerProperties); \
    GETPROCADDR(EnumerateInstanceExtensionProperties); \
    GETPROCADDR(CreateInstance); \
    GETPROCADDR(DestroyInstance); \
    GETPROCADDR(CreateWaylandSurfaceKHR); \
    GETPROCADDR(DestroySurfaceKHR); \
\
    /* device chain functions we intercept*/ \
    if (!std::strcmp(pName, "vkGetDeviceProcAddr")) \
        return (PFN_vkVoidFunction) &vkPost_GetDeviceProcAddr; \
    GETPROCADDR(EnumerateDeviceLayerProperties); \
    GETPROCADDR(EnumerateDeviceExtensionProperties); \
    GETPROCADDR(CreateDevice); \
    GETPROCADDR(DestroyDevice); \
    GETPROCADDR(CreateSwapchainKHR); \
    GETPROCADDR(GetSwapchainImagesKHR); \
    GETPROCADDR(QueuePresentKHR); \
    GETPROCADDR(DestroySwapchainKHR); \
\
    if (vkPost::depthCaptureEnabled) \
    { \
        GETPROCADDR(CreateImage); \
        GETPROCADDR(DestroyImage); \
        GETPROCADDR(BindImageMemory); \
    }

    VK_POST_EXPORT PFN_vkVoidFunction VKAPI_CALL vkPost_GetDeviceProcAddr(VkDevice device, const char* pName)
    {
        vkPost::initConfig();

        INTERCEPT_CALLS

        if (device == VK_NULL_HANDLE)
        {
            return nullptr;
        }

        {
            vkPost::scoped_lock    l(vkPost::globalLock);
            vkPost::LogicalDevice* pLogicalDevice = vkPost::findDevice(vkPost::GetKey(device));
            return pLogicalDevice ? pLogicalDevice->vkd.GetDeviceProcAddr(device, pName) : nullptr;
        }
    }

    VK_POST_EXPORT PFN_vkVoidFunction VKAPI_CALL vkPost_GetInstanceProcAddr(VkInstance instance, const char* pName)
    {
        vkPost::initConfig();

        INTERCEPT_CALLS

        if (instance == VK_NULL_HANDLE)
        {
            return nullptr;
        }

        {
            vkPost::scoped_lock l(vkPost::globalLock);
            auto                it = vkPost::instanceDispatchMap.find(vkPost::GetKey(instance));
            return it != vkPost::instanceDispatchMap.end() ? it->second.GetInstanceProcAddr(instance, pName) : nullptr;
        }
    }

} // extern "C"
