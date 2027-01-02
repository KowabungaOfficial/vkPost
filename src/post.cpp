#include "vulkan_include.hpp"

#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <map>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <iostream>
#include <string>
#include <memory>
#include <cstring>
#include <cmath>
#include <fstream>
#include <chrono>
#include <algorithm>
#include <stdexcept>
#include <optional>
#include <thread>

#include <dlfcn.h>

#include "util.hpp"
#include "app_info.hpp"
#include "keyboard_input.hpp"
#include "runtime_control.hpp"
#include "sampler_settings.hpp"
#include "screenshot.hpp"
#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

#include "image.hpp"
#include "logical_device.hpp"
#include "pipeline_cache.hpp"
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
#include "number_text.hpp"
#include "config_paths.hpp"

#include "effect.hpp"
#include "effect_retroarch.hpp"
#include "effect_fxaa.hpp"
#include "effect_cas.hpp"
#include "effect_dls.hpp"
#include "effect_smaa.hpp"
#include "effect_deband.hpp"
#include "effect_lut.hpp"
#include "effect_color.hpp"
#include "effect_grain.hpp"
#include "effect_rcas.hpp"
#include "effect_upscale.hpp"
#include "proton_scale.hpp"
#include "supersampling.hpp"
#include "wine_window.hpp"
#include "presentation.hpp"
#include "program_end.hpp"
#include "run_record.hpp"
#include "effect_vignette.hpp"
#include "effect_simple.hpp"
#include "effect_autohdr.hpp"
#include "effect_params.hpp"
#include "icc_profile.hpp"
#if VKPOST_XCB
#include "x11_client.hpp"
#endif
#include "shader_sources.hpp"
#include "effect_reshade.hpp"
#include "effect_transfer.hpp"
#include "crash_guard.hpp"
#include "guarded.hpp"

#define VKPOST_NAME "VK_LAYER_VKPOST_post_processing"

#if defined(__GNUC__) && __GNUC__ >= 4
#define VK_POST_EXPORT __attribute__((visibility("default")))
#else
#error "Unsupported platform!"
#endif

namespace vkPost
{
    std::shared_ptr<Config> pConfig = nullptr;

    // depthCapture hooks vkCreateImage & co (depth_tracker.hpp), which can only be decided when the function pointers are
    // handed out: with depthCapture = on at the start, or depthCaptureLive = on (the default) so that it can be turned on
    // later
    bool depthHooksEnabled = false;
    bool protonFilterWanted = false; // a Windows game with supersampling, see proton_scale.hpp
    bool textureHooksEnabled = false; // the game's samplers are changed, see texture_settings.hpp
    // depthCapture is on now (the config can change it while the game runs)
    bool depthCaptureOn = false;
    // whether draws are counted, to copy depth before the game clears it (depthBeforeClear): with depthCapture on when the
    // game starts, since the hooks of draws cost a little time for every one of them
    bool drawHooksEnabled = false;

    Logger Logger::s_instance;

    // layer book-keeping information, to store dispatch tables by key
    std::unordered_map<void*, InstanceDispatch>                           instanceDispatchMap;
    std::unordered_map<void*, VkInstance>                                 instanceMap;
    std::unordered_map<void*, uint32_t>                                   instanceVersionMap;
    std::unordered_map<void*, std::shared_ptr<LogicalDevice>>             deviceMap;
    std::unordered_map<VkSwapchainKHR, std::shared_ptr<LogicalSwapchain>> swapchainMap;
    VkSwapchainKHR                                                        newestSwapchain = VK_NULL_HANDLE;
    std::unordered_map<VkSurfaceKHR, wl_display*>                        waylandSurfaces; // for Wayland key input
    // Upscaling in a native Wayland window, whose size the game chooses: the size of the game's first swapchain is the
    // window's. It is asked to make a new one, and told a smaller size for that one, once: a size that stays would keep the
    // window from being resized. When the game makes a swapchain of another size later, that is the window's new one.
    struct WaylandUpscale
    {
        VkExtent2D window   = {0, 0};
        VkExtent2D render   = {0, 0}; // the size the game got for it, {0, 0}: none
        VkExtent2D told     = {0, 0}; // what it is told next time it asks, {0, 0}: nothing
        int        refusals = 0;      // swapchains in a row of the window's size although it was told the smaller one
    };
    std::unordered_map<VkSurfaceKHR, WaylandUpscale> waylandUpscales;

    // Whether this is a Windows program in Wine's Wayland driver. It scales the picture of a game in fullscreen at a lower
    // resolution to the screen itself, whatever size the swapchain has, and tells games its own size of the window.
    bool inWineWayland()
    {
        static const bool found = []() {
            std::ifstream maps("/proc/self/maps");
            for (std::string line; std::getline(maps, line);)
                if (line.find("winewayland") != std::string::npos)
                    return true;
            return false;
        }();
        return found;
    }

    // Proton has made its shader that scales the game's picture to its size on the screen, in Wine's Wayland driver
    bool protonScalesOnWayland = false;

    // Whether Proton scales the game's picture to its size on the screen itself ("fullscreen hack"), into this swapchain: in
    // Wine's Wayland driver, where new versions of GE-Proton do it. (On X11 every Proton does.)
    bool scaledByProton(const VkSwapchainCreateInfoKHR& createInfo)
    {
        if (protonScalesOnWayland && (createInfo.imageUsage & VK_IMAGE_USAGE_STORAGE_BIT))
            return true;
        const char* disabled = std::getenv("WINE_DISABLE_VULKAN_FULLSCREEN_HACK");
        if (!disabled)
            disabled = std::getenv("WINE_DISABLE_FULLSCREEN_HACK");
        // (the vkpost command's library says it to Wine, not to this one)
        static const auto turnedOffHere = reinterpret_cast<int (*)()>(dlsym(RTLD_DEFAULT, "vkPostProtonScalingOff"));
        if (turnedOffHere && turnedOffHere())
            disabled = "1";
        VkExtent2D screen = {0, 0};
#if VKPOST_WAYLAND
        if (!disabled)
            waylandScreenSize(screen.width, screen.height);
#endif
        return inWine() && scaledByProton(createInfo, disabled, screen);
    }

    // Wine's Wayland driver: the size of the picture on the screen for a game that renders at renderResolution, {0, 0} if
    // it isn't that or there's nothing to upscale. outputResolution where the screen can't be found out.
    VkExtent2D wineWaylandOutput(VkExtent2D asked)
    {
        auto resolution = [](const char* option, VkExtent2D& size) {
            char rest = 0;
            return std::sscanf(lowerCase(pConfig->getOption<std::string>(option, "")).c_str(), "%ux%u%c", &size.width, &size.height, &rest) == 2 && size.width
                   && size.height;
        };
        VkExtent2D render = {0, 0}, screen = {0, 0};
        if (!resolution("renderResolution", render) || render.width != asked.width || render.height != asked.height)
            return {0, 0};
#if VKPOST_WAYLAND
        if (!resolution("outputResolution", screen) && !waylandScreenSize(screen.width, screen.height))
            return {0, 0};
#endif
        // as large as it gets on the screen, with the game's aspect ratio
        const double     scale = std::min(double(screen.width) / asked.width, double(screen.height) / asked.height);
        const VkExtent2D size  = {uint32_t(std::lround(asked.width * scale)), uint32_t(std::lround(asked.height * scale))};
        return scale > 1.01 ? size : VkExtent2D{0, 0};
    }
    std::unordered_map<VkSurfaceKHR, uint32_t>                           x11Windows;      // the mouse in the menu, the monitor
    std::unordered_set<void*>                                             zinkInstances;   // OpenGL on Vulkan (Mesa's Zink)
    std::unordered_set<void*>                                             d3dInstances;    // DXVK and VKD3D-Proton

    OwnedMutex globalLock;

    using scoped_lock = std::lock_guard<OwnedMutex>;

    // depth capture is off and nothing is intercepted but what a layer needs, when the app is excluded in the config
    bool bypassEnabled = false;

    RuntimeControl control;

    // vkPost failed in this run, or the program is about to end: new swapchains are the game's own, the ones it has get no effects
    std::atomic<bool> turnedOff{false};

    void finishAtEnd(std::chrono::milliseconds longest)
    {
        static std::atomic<bool> done{false};
        if (done.exchange(true))
            return;
        turnedOff          = true;
        const uint64_t end = nowNs() + uint64_t(longest.count()) * 1000000;
        // the frame another thread is at, or a swapchain whose effects are being made
        const bool locked = globalLock.lockAtEnd(longest);
        // and its frames that are still being drawn (a driver without a graphics card compiles their shaders only now)
        if (locked && longest.count() > 0 && !crashHappened())
            for (auto& it : swapchainMap)
                if (const uint64_t now = nowNs(); now < end)
                    contained([&]() { it.second->waitForSubmissions(end - now); }, [](const std::string&) {});
        ScreenshotWriter::finish();
        if (!locked)
            return;
        control.end();
        globalLock.unlock();
    }

    void turnOff(const char* where, const std::string& why)
    {
        // once in full, the rest is only what follows from it
        if (turnedOff.exchange(true))
        {
            Logger::debug(std::string(where) + ": " + why);
            return;
        }
        RuntimeControl::dropInput();
        DepthTracker::stopCopies();
        Logger::err(std::string("vkPost failed in ") + where + ": " + why);
        const std::string log = writeCrashLog(where, why);
        Logger::err("vkPost turned itself off, the game goes on without effects" + (log.empty() ? std::string() : ". The crash log is " + log));
    }

    // Shows a message on screen (if enabled) and logs it
    void notify(const std::string& text, bool error = false)
    {
        control.notify(text, error);
    }

    void readConfig()
    {
        pConfig = std::make_shared<Config>();
        setUpCrashGuard(pConfig.get());
        Logger::info("application: " + pConfig->getAppName());

        bypassEnabled = isBypassed(pConfig.get());
        if (bypassEnabled)
        {
            Logger::info("vkPost is bypassed for " + pConfig->getAppName() + " (bypass/bypassApps in the config)");
            runRecord().set("bypassed", "on");
        }
        runRecord().start(pConfig.get(), "vulkan");
        if (bypassEnabled)
            runRecord().write();

        std::string preset = pConfig->getOption<std::string>("preset", "");
        if (!preset.empty() && !pConfig->setActivePreset(preset))
        {
            Logger::warn("preset " + preset + " is not defined in the config");
        }

        depthCaptureOn    = !bypassEnabled && pConfig->getOption<bool>("depthCapture", false);
        // (turned on later it needs a new start of the game anyway)
        protonFilterWanted = !bypassEnabled && inWine() && parseSupersampling(pConfig->getOption<std::string>("supersampling", "off")).on();
        // (with upscaling it depends on the size, which is looked at for each device)
        textureHooksEnabled = !bypassEnabled
                              && textureSettings(pConfig.get(), upscaledTextureScale(pConfig.get(), parseUpscaleMode(pConfig->getOption<std::string>("upscale", "off")), 16384)).on();
        depthHooksEnabled  = !bypassEnabled && (depthCaptureOn || pConfig->getOption<bool>("depthCaptureLive", true));
        drawHooksEnabled  = depthCaptureOn && pConfig->getOption<bool>("depthBeforeClear", true);
    }

    void initConfig()
    {
        static std::once_flag configOnce;
        std::call_once(configOnce, []() {
            contained([]() { readConfig(); },
                      [](const std::string& what) {
                          turnOff("reading the config", what);
                          bypassEnabled = true;
                      });
        });
    }

    template<typename DispatchableType>
    void* GetKey(DispatchableType inst)
    {
        return *(void**) inst;
    }

    // The devices for the depth hooks (vkCreateImage, the render pass and barrier commands, vkQueueSubmit): the game calls
    // them often and from many threads, they don't take globalLock.
    std::shared_mutex                         hookDevicesLock;
    std::unordered_map<void*, LogicalDevice*> hookDevices;

    // the last device, which is the only one in most games: its commands (every draw) don't even take the shared lock
    std::atomic<void*>          hookDeviceKey{nullptr};
    std::atomic<LogicalDevice*> hookDevice{nullptr};

    void setHookDevice(void* key, LogicalDevice* pLogicalDevice)
    {
        std::unique_lock<std::shared_mutex> lock(hookDevicesLock);
        hookDeviceKey.store(nullptr);
        if (pLogicalDevice)
        {
            hookDevices[key] = pLogicalDevice;
            hookDevice.store(pLogicalDevice);
            hookDeviceKey.store(key, std::memory_order_release);
        }
        else
        {
            hookDevices.erase(key);
        }
    }

    LogicalDevice* findHookDevice(void* key)
    {
        if (key == hookDeviceKey.load(std::memory_order_acquire))
            return hookDevice.load(std::memory_order_relaxed);
        std::shared_lock<std::shared_mutex> lock(hookDevicesLock);
        auto                                it = hookDevices.find(key);
        return it == hookDevices.end() ? nullptr : it->second;
    }

    // The swapchain that vkQueuePresentKHR called out of date, to have the game make a new one. A graphics driver doesn't take
    // that back: it doesn't give an image of it either, and that's where many programs notice (all that use libplacebo, for
    // one). So vkPost doesn't, once. More often would stop a game that goes on with it.
    std::atomic<uint64_t> outOfDate{0};

    bool isOutOfDate(VkSwapchainKHR swapchain)
    {
        uint64_t number = (uint64_t) swapchain;
        return number && outOfDate.load(std::memory_order_relaxed) == number && outOfDate.compare_exchange_strong(number, 0);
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

    std::vector<std::string> getConfiguredEffects()
    {
        return vkPost::getConfiguredEffects(pConfig.get());
    }

    // autohdr is among the effects of the config (it is the last pass, wherever it is in the list)
    bool autoHdrConfigured()
    {
        for (const auto& name : getConfiguredEffects())
        {
            if (builtinEffectName(pConfig.get(), name) == "autohdr")
                return true;
        }
        return false;
    }

    // The HDR format and color space Auto HDR gives an SDR swapchain of the application, if the surface has one: HDR10
    // (10-bit PQ) or scRGB (16-bit float), the one autoHdrFormat asks for first. Returns 0 for none, 1 HDR10, 2 scRGB.
    // (whether autohdr is configured or not: the result says if it could be used for this swapchain)
    int chooseAutoHdr(LogicalDevice* pLogicalDevice, const VkSwapchainCreateInfoKHR* pCreateInfo, VkFormat& format, VkColorSpaceKHR& colorSpace)
    {
        if (pCreateInfo->imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || isFloatFormat(pCreateInfo->imageFormat))
            return 0; // the game's swapchain is HDR already
        if (!pLogicalDevice->vki.GetPhysicalDeviceSurfaceFormatsKHR)
            return 0;
        uint32_t count = 0;
        pLogicalDevice->vki.GetPhysicalDeviceSurfaceFormatsKHR(pLogicalDevice->physicalDevice, pCreateInfo->surface, &count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(count);
        if (count == 0
            || pLogicalDevice->vki.GetPhysicalDeviceSurfaceFormatsKHR(pLogicalDevice->physicalDevice, pCreateInfo->surface, &count, formats.data())
                   < VK_SUCCESS)
            return 0;
        auto find = [&](int kind) {
            for (const auto& f : formats)
            {
                const bool hdr10 = f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT
                                   && (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32);
                const bool scrgb = f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && f.format == VK_FORMAT_R16G16B16A16_SFLOAT;
                if ((kind == 1 && hdr10) || (kind == 2 && scrgb))
                {
                    format     = f.format;
                    colorSpace = f.colorSpace;
                    return true;
                }
            }
            return false;
        };
        const int preferred = toLowerCopy(pConfig->getOption<std::string>("autoHdrFormat", "hdr10")) == "scrgb" ? 2 : 1;
        if (find(preferred))
            return preferred;
        if (find(3 - preferred))
            return 3 - preferred;
        return 0;
    }

    // the display's brightness for the compositor's tone mapping, from the Auto HDR settings
    void setAutoHdrMetadata(LogicalDevice* pLogicalDevice, VkSwapchainKHR swapchain, int kind)
    {
        if (!pLogicalDevice->hdrMetadata || !pLogicalDevice->vkd.SetHdrMetadataEXT)
            return;
        const float paperWhite = autoHdrPaperWhite(pConfig.get());
        const float peak       = autoHdrPeak(pConfig.get());
        VkHdrMetadataEXT metadata = {};
        metadata.sType            = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
        if (kind == 1)
        {
            metadata.displayPrimaryRed   = {0.708f, 0.292f}; // BT.2020
            metadata.displayPrimaryGreen = {0.170f, 0.797f};
            metadata.displayPrimaryBlue  = {0.131f, 0.046f};
        }
        else
        {
            metadata.displayPrimaryRed   = {0.640f, 0.330f}; // BT.709
            metadata.displayPrimaryGreen = {0.300f, 0.600f};
            metadata.displayPrimaryBlue  = {0.150f, 0.060f};
        }
        metadata.whitePoint                = {0.3127f, 0.3290f};
        metadata.maxLuminance              = peak;
        metadata.minLuminance              = 0.0f;
        metadata.maxContentLightLevel      = peak;
        metadata.maxFrameAverageLightLevel = paperWhite;
        pLogicalDevice->vkd.SetHdrMetadataEXT(pLogicalDevice->device, 1, &swapchain, &metadata);
    }

    // how the effects' images hold color: 0 SDR (gamma encoded), 1 scRGB (float, linear), 2 HDR10 (PQ)
    int colorEncodingOf(const LogicalSwapchain* pLogicalSwapchain)
    {
        if (isFloatFormat(pLogicalSwapchain->format))
            return 1;
        return pLogicalSwapchain->swapchainCreateInfo.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? 2 : 0;
    }

    // nothing outside of vkPost sees the alpha of the picture
    bool opaqueWindow(const LogicalSwapchain* pLogicalSwapchain)
    {
        return pLogicalSwapchain->swapchainCreateInfo.compositeAlpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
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

        // built-in effects are matched case-insensitively, unless the name is set to a shader in the config; everything
        // else is a ReShade shader set in the config
        const std::string name = builtinEffectName(config, effectName);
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
        if (name == "screenprofile")
        {
            const std::string file = screenProfileFile(config, pLogicalSwapchain->monitor);
            if (file.empty())
                throw std::runtime_error("screenprofile needs screenProfile = /path/to/profile.icc (or a .cube) in the config");
            if (pLogicalSwapchain->autoHdr || colorEncodingOf(pLogicalSwapchain) != 0)
                throw std::runtime_error("the picture is HDR, a screen profile is for SDR");
            const LutData lut = loadScreenProfile(config, file);
            static std::string told;
            if (told != file + pLogicalSwapchain->monitor)
            {
                told = file + pLogicalSwapchain->monitor;
                Logger::info("screen profile " + file + (pLogicalSwapchain->monitor.empty() ? "" : " for " + pLogicalSwapchain->monitor));
            }
            return std::make_shared<LutEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config, &lut);
        }
        if (name == "dls")
            return std::make_shared<DlsEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "color")
            return std::make_shared<ColorEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "rcas")
            return std::make_shared<RcasEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "grain")
            return std::make_shared<GrainEffect>(pLogicalDevice, unormFormat, extent, inputImages, outputImages, config);
        if (name == "vignette")
            return std::make_shared<VignetteEffect>(pLogicalDevice,
                                                    unormFormat,
                                                    extent,
                                                    inputImages,
                                                    outputImages,
                                                    config,
                                                    pLogicalSwapchain->swapchainCreateInfo.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT);

        if (name == "nis")
            return std::make_shared<FragmentEffect>(pLogicalDevice,
                                                    unormFormat,
                                                    extent,
                                                    inputImages,
                                                    outputImages,
                                                    config,
                                                    nis_frag,
                                                    nisConstants(config, colorEncodingOf(pLogicalSwapchain)));
        if (name == "colorblind")
            return std::make_shared<FragmentEffect>(pLogicalDevice,
                                                    unormFormat,
                                                    extent,
                                                    inputImages,
                                                    outputImages,
                                                    config,
                                                    colorblind_frag,
                                                    colorblindConstants(config, colorEncodingOf(pLogicalSwapchain)));
        if (name == "hdrtonemap")
            return std::make_shared<FragmentEffect>(pLogicalDevice,
                                                    unormFormat,
                                                    extent,
                                                    inputImages,
                                                    outputImages,
                                                    config,
                                                    hdrtonemap_frag,
                                                    hdrToneMapConstants(config, colorEncodingOf(pLogicalSwapchain)));

        if (isRetroArchEffect(config, effectName))
            return std::make_shared<RetroArchEffect>(pLogicalDevice,
                                                     pLogicalSwapchain->format,
                                                     extent,
                                                     inputImages,
                                                     outputImages,
                                                     config,
                                                     effectName,
                                                     pLogicalSwapchain->swapchainCreateInfo.imageColorSpace,
                                                     pLogicalSwapchain->imageCount);

        return std::make_shared<ReshadeEffect>(pLogicalDevice,
                                               pLogicalSwapchain->format,
                                               extent,
                                               inputImages,
                                               outputImages,
                                               config,
                                               effectName,
                                               pLogicalSwapchain->swapchainCreateInfo.imageColorSpace,
                                               outputImages != pLogicalSwapchain->images || pLogicalSwapchain->canReadBack,
                                               pLogicalSwapchain->fakeImages,
                                               opaqueWindow(pLogicalSwapchain));
    }

    // the effects to record: a copy in place of the ones the performance mode leaves out now
    std::vector<std::shared_ptr<Effect>> recordedEffects(const LogicalSwapchain* pLogicalSwapchain)
    {
        std::vector<std::shared_ptr<Effect>> effects = pLogicalSwapchain->effects;
        for (size_t i = 0; i < effects.size() && i < pLogicalSwapchain->pausedCopies.size(); i++)
            if (pLogicalSwapchain->pausedCopies[i])
                effects[i] = pLogicalSwapchain->pausedCopies[i];
        return effects;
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
        const std::vector<std::shared_ptr<Effect>> effects = recordedEffects(pLogicalSwapchain);
        pLogicalSwapchain->usesDepth = std::any_of(effects.begin(), effects.end(), [](const auto& effect) { return effect->usesDepth(); });
        // the ones that are left out get the depth image too, it may be another one when they come back
        for (auto& effect : pLogicalSwapchain->effects)
            effect->useDepthImage(pLogicalDevice->depthImageView);

        // timestamps for the GPU time of each effect, if the queue family can write them
        if (pLogicalSwapchain->timestampPool != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.DestroyQueryPool(pLogicalDevice->device, pLogicalSwapchain->timestampPool, nullptr);
            pLogicalSwapchain->timestampPool = VK_NULL_HANDLE;
        }
        uint32_t familyCount = 0;
        pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &familyCount, families.data());
        const uint32_t validBits = pLogicalDevice->queueFamilyIndex < familyCount ? families[pLogicalDevice->queueFamilyIndex].timestampValidBits : 0;
        if (validBits > 0)
        {
            VkPhysicalDeviceProperties properties;
            pLogicalDevice->vki.GetPhysicalDeviceProperties(pLogicalDevice->physicalDevice, &properties);
            VkQueryPoolCreateInfo poolInfo = {};
            poolInfo.sType                 = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            poolInfo.queryType             = VK_QUERY_TYPE_TIMESTAMP;
            poolInfo.queryCount            = pLogicalSwapchain->imageCount * static_cast<uint32_t>(pLogicalSwapchain->effects.size() + 1);
            if (pLogicalDevice->vkd.CreateQueryPool(pLogicalDevice->device, &poolInfo, nullptr, &pLogicalSwapchain->timestampPool) != VK_SUCCESS)
            {
                pLogicalSwapchain->timestampPool = VK_NULL_HANDLE;
            }
            pLogicalSwapchain->timestampPeriodNs = properties.limits.timestampPeriod;
            pLogicalSwapchain->timestampMask     = validBits >= 64 ? ~0ull : (1ull << validBits) - 1;
        }
        pLogicalSwapchain->timestampsPending.assign(pLogicalSwapchain->imageCount, false);

        writeCommandBuffers(pLogicalDevice,
                            effects,
                            pLogicalDevice->depthImageView,
                            pLogicalSwapchain->commandBuffersEffect,
                            pLogicalSwapchain->timestampPool,
                            0,
                            false,
                            pLogicalSwapchain->downscale);
        Logger::debug("wrote effect command buffers");
    }

    // The effect command buffer of one image recorded again, for effects that record every frame (RetroArch shaders);
    // its last submission is done, the other images' may still run
    void rerecordEffectCommandBuffer(LogicalSwapchain* pLogicalSwapchain, uint32_t index)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &pLogicalSwapchain->commandBuffersEffect[index]);
        pLogicalSwapchain->commandBuffersEffect[index] = allocateCommandBuffer(pLogicalDevice, 1)[0];
        writeCommandBuffers(pLogicalDevice,
                            recordedEffects(pLogicalSwapchain),
                            pLogicalDevice->depthImageView,
                            {pLogicalSwapchain->commandBuffersEffect[index]},
                            pLogicalSwapchain->timestampPool,
                            index,
                            false,
                            pLogicalSwapchain->downscale);
    }

    // The GPU time of each effect from the last submission of image index (whose fence was waited for), for the on-screen
    // times
    void readEffectTimes(LogicalSwapchain* pLogicalSwapchain, uint32_t index, bool effectsActive)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        if (!effectsActive)
        {
            control.timingsText.clear();
            control.timingsUnavailable = "GPU time: the effects are off";
            return;
        }
        if (pLogicalSwapchain->timestampPool == VK_NULL_HANDLE)
        {
            control.timingsUnavailable = "GPU time: this GPU can't measure it";
            return;
        }
        control.timingsUnavailable.clear();
        if (index >= pLogicalSwapchain->timestampsPending.size() || !pLogicalSwapchain->timestampsPending[index])
        {
            return;
        }
        pLogicalSwapchain->timestampsPending[index] = false;
        const size_t          count = pLogicalSwapchain->effects.size() + 1;
        std::vector<uint64_t> stamps(count);
        if (pLogicalDevice->vkd.GetQueryPoolResults(pLogicalDevice->device,
                                                    pLogicalSwapchain->timestampPool,
                                                    index * static_cast<uint32_t>(count),
                                                    static_cast<uint32_t>(count),
                                                    stamps.size() * sizeof(uint64_t),
                                                    stamps.data(),
                                                    sizeof(uint64_t),
                                                    VK_QUERY_RESULT_64_BIT)
            != VK_SUCCESS)
        {
            return;
        }
        std::vector<std::string> names = pLogicalSwapchain->effectNames;
        names.resize(pLogicalSwapchain->effects.size(), "copy to the window"); // the copy after the effects, without mutable format
        std::vector<double> ms(names.size());
        for (size_t j = 0; j < ms.size(); j++)
        {
            const uint64_t ticks = (stamps[j + 1] - stamps[j]) & pLogicalSwapchain->timestampMask;
            ms[j]                = static_cast<double>(ticks) * pLogicalSwapchain->timestampPeriodNs / 1e6;
        }
        control.addTimings(names, ms, nowNs());
    }

    // Creates the effects listed in the config, the images between them and the command buffers that apply them.
    // An effect that fails to load (missing shader, bad LUT, ...) is replaced by a copy so that the game keeps running.
    // the images effect i of a chain of effectCount reads and writes: the game's image first, the swapchain's last (or a
    // set of images that is copied to it without mutable format support), intermediate images between them
    // the images the effects' result goes to: the swapchain's, or with the CRT beam simulator and frame generation the
    // picture their passes read
    const std::vector<VkImage>& chainTarget(LogicalSwapchain* pLogicalSwapchain)
    {
        return pLogicalSwapchain->presentSource.empty() ? pLogicalSwapchain->images : pLogicalSwapchain->presentSource;
    }

    // the last effect writes the swapchain image itself if it can (mutable format), unless Auto HDR's pass, the upscaling
    // or the presentation's passes come after it
    bool sameExtent(VkExtent2D a, VkExtent2D b)
    {
        return a.width == b.width && a.height == b.height;
    }

    bool lastWritesSwapchain(const LogicalSwapchain* pLogicalSwapchain)
    {
        return pLogicalSwapchain->mutableFormat && !pLogicalSwapchain->autoHdr && !pLogicalSwapchain->upscaled && pLogicalSwapchain->presentSource.empty();
    }

    void chainEffectImages(LogicalSwapchain* pLogicalSwapchain, size_t i, size_t effectCount, std::vector<VkImage>& inputImages, std::vector<VkImage>& outputImages)
    {
        const uint32_t imageCount = pLogicalSwapchain->imageCount;
        auto           imageSet   = [&](size_t set) {
            return std::vector<VkImage>(pLogicalSwapchain->intermediateImages.begin() + imageCount * set,
                                        pLogicalSwapchain->intermediateImages.begin() + imageCount * (set + 1));
        };
        inputImages = i == 0 ? pLogicalSwapchain->fakeImages : imageSet(i - 1);
        outputImages = i == effectCount - 1 && lastWritesSwapchain(pLogicalSwapchain) ? pLogicalSwapchain->images : imageSet(i);
    }

    // Auto HDR's last pass: the image after effectCount effects into the HDR swapchain image; expand false for the plain SDR
    // picture (effects off)
    // inputs: where to keep the SDR images the pass reads (screenshots of an Auto HDR swapchain are taken from them)
    // toSwapchain: into the swapchain images (the picture without effects), else where the chain ends
    std::shared_ptr<Effect>
    createAutoHdrPass(LogicalSwapchain* pLogicalSwapchain, size_t effectCount, bool expand, std::vector<VkImage>* inputs = nullptr, bool toSwapchain = false)
    {
        std::vector<VkImage> processed = pLogicalSwapchain->fakeImages;
        if (effectCount > 0)
        {
            std::vector<VkImage> unused;
            chainEffectImages(pLogicalSwapchain, effectCount - 1, effectCount, unused, processed);
        }
        if (inputs)
            *inputs = processed;
        auto pass = std::make_shared<AutoHdrEffect>(pLogicalSwapchain->pLogicalDevice,
                                                    convertToUNORM(pLogicalSwapchain->format),
                                                    pLogicalSwapchain->outputFormat,
                                                    pLogicalSwapchain->imageExtent,
                                                    processed,
                                                    pLogicalSwapchain->fakeImages,
                                                    pLogicalSwapchain->upscaled ? pLogicalSwapchain->upscaleInputs
                                                    : toSwapchain               ? pLogicalSwapchain->images
                                                                                : chainTarget(pLogicalSwapchain),
                                                    autoHdrConstants(pConfig.get(), pLogicalSwapchain->autoHdr == 2 ? 1 : 2, expand));
        if (expand)
            pLogicalSwapchain->autoHdrPass = pass.get();
        return pass;
    }

    // the settings that say at which size a game renders
    std::string scalingSettings()
    {
        std::string settings;
        for (const char* option : {"supersampling", "upscale", "renderScale", "renderResolution", "outputResolution"})
            settings += pConfig->getOption<std::string>(option, "") + ";";
        return settings;
    }
    // Couldn't be set up (not enough graphics memory for the larger pictures, for example): not tried again with these
    // settings, and why. The same for Auto HDR
    std::string failedScaling, failedScalingWhy;
    bool        autoHdrFailed = false;

    // upscale and supersampling from the config (Off if unknown, its error recorded): a game renders smaller or larger than its
    // window, supersampling goes first. windowsGame: it chooses the resolution it renders at itself, nothing to tell it here
    // for supersampling, see tellSupersampling
    UpscaleMode configuredUpscale(bool windowsGame, std::vector<std::string>* errors = nullptr)
    {
        std::string         upscaleError, supersamplingError;
        static bool         told          = false;
        UpscaleMode         mode          = parseUpscaleMode(pConfig->getOption<std::string>("upscale", "off"), &upscaleError);
        const Supersampling supersampling = parseSupersampling(pConfig->getOption<std::string>("supersampling", "off"), &supersamplingError);
        if (supersampling.on())
        {
            if (mode != UpscaleMode::Off && !told)
                Logger::info("supersampling is on, so upscale isn't used");
            told = mode != UpscaleMode::Off;
            mode = windowsGame ? UpscaleMode::Off : UpscaleMode::Supersample;
        }
        if (mode != UpscaleMode::Off && !failedScaling.empty() && failedScaling == scalingSettings())
        {
            (mode == UpscaleMode::Supersample ? supersamplingError : upscaleError) = failedScalingWhy;
            mode                                                                   = UpscaleMode::Off;
        }
        for (const std::string& error : {upscaleError, supersamplingError})
            if (!error.empty() && errors)
                errors->push_back(error);
        return mode;
    }

    // what the samplers of this device's game are changed to
    void setUpTextures(LogicalDevice* pLogicalDevice, const VkPhysicalDeviceLimits& limits, bool anisotropyEnabled)
    {
        const bool zink = pLogicalDevice->instance != VK_NULL_HANDLE && zinkInstances.count(GetKey(pLogicalDevice->instance));
        // (an OpenGL game's textures are the OpenGL library's, if it's there)
        if (zink && dlsym(RTLD_DEFAULT, "vkPostGlZinkUsesVulkanLayer"))
            return;
        UpscaleMode mode = zink ? UpscaleMode::Off : parseUpscaleMode(pConfig->getOption<std::string>("upscale", "off"));
        if (parseSupersampling(pConfig->getOption<std::string>("supersampling", "off")).on())
            mode = UpscaleMode::Off;
        uint32_t   screenWidth = 0, screenHeight = 0, renderWidth = 0, renderHeight = 0;
        const bool resolution  = configuredRenderResolution(pConfig.get(), renderWidth, renderHeight);
        // (a DirectX game renders at the resolution that the player sets in it, whatever renderScale is)
        if (!resolution && pLogicalDevice->instance != VK_NULL_HANDLE && d3dInstances.count(GetKey(pLogicalDevice->instance)))
            mode = UpscaleMode::Off;
#if VKPOST_XCB
        if (mode != UpscaleMode::Off && resolution)
            x11::monitorSize(screenWidth, screenHeight);
#endif
        pLogicalDevice->textures      = textureSettings(pConfig.get(), upscaledTextureScale(pConfig.get(), mode, screenWidth));
        pLogicalDevice->maxAnisotropy = anisotropyEnabled ? limits.maxSamplerAnisotropy : 0.0f;
        pLogicalDevice->maxLodBias    = limits.maxSamplerLodBias;
        if (pLogicalDevice->textures.anisotropy > 1.0f && !anisotropyEnabled)
            Logger::warn("anisotropicFiltering: the graphics card doesn't have it");
        static bool told = false;
        if (pLogicalDevice->textures.on() && !std::exchange(told, true))
            Logger::info("the game's textures: "
                         + (pLogicalDevice->textures.anisotropy > 1.0f && anisotropyEnabled ? std::to_string(int(pLogicalDevice->textures.anisotropy)) + "x anisotropic filtering, "
                                                                                            : std::string())
                         + "level of detail " + numberText(pLogicalDevice->textures.lodBias, 3));
    }

    bool isD3d(const LogicalDevice* pLogicalDevice)
    {
        return pLogicalDevice->instance != VK_NULL_HANDLE && d3dInstances.count(GetKey(pLogicalDevice->instance));
    }

    // a game in Wine or Proton (Wine tells it the size of its window itself), or one that draws with DXVK
    bool isWindowsGame(const LogicalDevice* pLogicalDevice)
    {
        return inWine() || isD3d(pLogicalDevice);
    }

    // Supersampling with Wine's Wayland driver: how large the picture of a game that renders at this size is on the screen, {0, 0}
    // if that isn't smaller. Wine would send the large picture to the compositor, which scales it down as it likes; this way
    // vkPost does it, with its own filter, and the effects run on the screen's pixels. In fullscreen, borderless and in windows:
    // everything is smaller by as much as the desktop is larger than the screen (gl/supersampled_modes.hpp).
    VkExtent2D wineWaylandSupersampled(VkExtent2D asked)
    {
        const Supersampling supersampling = parseSupersampling(pConfig->getOption<std::string>("supersampling", "off"));
        // (without the library of the vkpost command the desktop isn't larger)
        static const auto windowsMode = reinterpret_cast<void (*)(uint32_t*, uint32_t*)>(dlsym(RTLD_DEFAULT, "vkPostWindowsMode"));
        if (!supersampling.on() || !windowsMode || (!failedScaling.empty() && failedScaling == scalingSettings()))
            return {0, 0};
#if VKPOST_WAYLAND
        VkExtent2D mode = {0, 0}, window = {0, 0};
        windowsMode(&mode.width, &mode.height);
        bool same = true;
        for (const WaylandScreenSize& screen : waylandScreenSizes())
        {
            VkExtent2D larger = {screen.width, screen.height}, size = asked;
            supersampling.scale(larger.width, larger.height);
            larger.width += larger.width & 1;
            larger.height += larger.height & 1;
            const bool smaller = supersampledOnScreen(supersampling, screen.width, screen.height, mode.width, mode.height, size.width, size.height);
            // as large as the desktop: this is its screen
            if (smaller && sameExtent(asked, mode.width ? mode : larger))
                return size;
            // a window can be on any of them; with a screen that has a scale, the compositor shows it larger, and knows best
            if (!smaller || std::abs(screen.unit - 1.0) > 0.01 || (window.width && !sameExtent(window, size)))
                same = false;
            window = size;
        }
        if (same && window.width)
            return window;
#else
        (void) asked;
#endif
        return {0, 0};
    }

    // supersampling in a Windows game: how it's done there, said once, and on the screen when it was
    // turned on while the game runs
    void tellSupersampling(const LogicalSwapchain* pLogicalSwapchain)
    {
        static std::string  told  = "off"; // the setting it was said for
        static bool         first = true;
        const std::string   value         = pConfig->getOption<std::string>("supersampling", "off");
        const Supersampling supersampling = parseSupersampling(value);
        const bool          starting      = first;
        first                             = false;
        if (!isWindowsGame(pLogicalSwapchain->pLogicalDevice) || told == value)
            return;
        told = value;
        if (!supersampling.on())
            return;
        VkExtent2D size = pLogicalSwapchain->outputExtent;
        supersampling.scale(size.width, size.height);
        const std::string resolution = std::to_string(size.width) + "x" + std::to_string(size.height);
        // the library of the vkpost command puts the resolution into the game's list, and says so
        if (!dlsym(RTLD_DEFAULT, "vkPostAddsModes"))
            Logger::warn("supersampling: a Windows game renders at the resolution set in it. Start it with vkpost %command% (and Proton 10 or "
                         "later), then the game finds a screen of " + resolution);
        if (!starting)
            control.notify("supersampling: start the game again, if needed choose " + resolution + " in its settings");
    }

    // the first pass with supersampling, into the images of the window's size that the effects read
    std::shared_ptr<Effect> createDownscale(LogicalSwapchain* pLogicalSwapchain)
    {
        return std::make_shared<SupersampleEffect>(pLogicalSwapchain->pLogicalDevice,
                                                   convertToUNORM(pLogicalSwapchain->format),
                                                   pLogicalSwapchain->gameExtent,
                                                   pLogicalSwapchain->imageExtent,
                                                   pLogicalSwapchain->gameImages,
                                                   pLogicalSwapchain->fakeImages,
                                                   pLogicalSwapchain->swapchainCreateInfo,
                                                   pConfig.get(),
                                                   colorEncodingOf(pLogicalSwapchain));
    }

    // the last pass of an upscaled swapchain: source (the game's size, the window's format) into the swapchain images;
    // before: a pass that runs first (Auto HDR's)
    std::shared_ptr<Effect> createUpscale(LogicalSwapchain*       pLogicalSwapchain,
                                          UpscaleMode             mode,
                                          std::vector<VkImage>    source,
                                          std::shared_ptr<Effect> before      = nullptr,
                                          bool                    toSwapchain = false)
    {
        // turned off: bilinear until the game makes its swapchain again
        if (mode == UpscaleMode::Off || mode == UpscaleMode::Supersample)
            mode = UpscaleMode::Bilinear;
        return std::make_shared<UpscaleEffect>(pLogicalSwapchain->pLogicalDevice,
                                               mode,
                                               pLogicalSwapchain->outputFormat,
                                               pLogicalSwapchain->imageExtent,
                                               pLogicalSwapchain->outputExtent,
                                               source,
                                               toSwapchain ? pLogicalSwapchain->images : chainTarget(pLogicalSwapchain),
                                               pLogicalSwapchain->swapchainCreateInfo,
                                               pConfig.get(),
                                               isFloatFormat(pLogicalSwapchain->outputFormat)                               ? 1
                                               : pLogicalSwapchain->outputColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? 2
                                                                                                                       : 0,
                                               before,
                                               !toSwapchain && pLogicalSwapchain->hudMask);
    }

    // effect i of the chain; one that can't be created is a copy, and its error is recorded
    std::shared_ptr<Effect> createChainEffect(LogicalSwapchain* pLogicalSwapchain, const std::string& name, size_t i, size_t effectCount)
    {
        if (pLogicalSwapchain->autoHdr && builtinEffectName(pConfig.get(), name) == "autohdr")
            return createAutoHdrPass(pLogicalSwapchain, i, true); // the last one: i is the number of effects before it
        std::vector<VkImage> inputImages, outputImages;
        chainEffectImages(pLogicalSwapchain, i, effectCount, inputImages, outputImages);
        crashStep("setting up the effect " + name);
        auto copy = [&]() {
            return std::make_shared<TransferEffect>(pLogicalSwapchain->pLogicalDevice, pLogicalSwapchain->format, pLogicalSwapchain->imageExtent,
                                                    inputImages, outputImages, pConfig.get());
        };
        if (turnedOff) // the program ends: finishAtEnd() waits for this
            return copy();
        try
        {
            std::shared_ptr<Effect> effect = createEffect(name, pLogicalSwapchain, inputImages, outputImages);
            watchForEnd(true);
            Logger::debug("created effect " + name);
            return effect;
        }
        catch (const std::exception& e)
        {
            Logger::err("effect \"" + name + "\" could not be loaded and is skipped: " + e.what());
            pLogicalSwapchain->effectErrors.push_back(name + ": " + e.what());
            return copy();
        }
    }

    // the settings of the effects of a swapchain, for the settings menu and `vkpost settings`
    std::vector<Setting> collectSettings(LogicalSwapchain* pLogicalSwapchain)
    {
        std::vector<Setting>     result;
        std::vector<std::string> seen;
        for (size_t i = 0; i < pLogicalSwapchain->effectNames.size() && i < pLogicalSwapchain->effects.size(); i++)
        {
            const std::string& name = pLogicalSwapchain->effectNames[i];
            if (std::find(seen.begin(), seen.end(), name) != seen.end())
                continue;
            seen.push_back(name);
            const std::string builtin = builtinEffectName(pConfig.get(), name);
            if (!builtin.empty())
            {
                for (auto& setting : builtinSettings(pConfig.get(), name, builtin))
                    result.push_back(std::move(setting));
            }
            else if (const std::vector<Setting>* settings = pLogicalSwapchain->effects[i]->settings())
            {
                result.insert(result.end(), settings->begin(), settings->end());
            }
        }
        for (auto& setting : generalSettings(pConfig.get()))
            result.push_back(std::move(setting));
        return result;
    }

    void buildEffectChain(LogicalSwapchain* pLogicalSwapchain)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        pLogicalSwapchain->effectErrors.clear();
        const uint32_t imageCount     = pLogicalSwapchain->imageCount;

        std::vector<std::string> effectStrings = getConfiguredEffects();
        // the screen's calibration last, for a picture that stays SDR (not with Auto HDR or in an HDR game)
        const bool sdrOutput = !pLogicalSwapchain->autoHdr && pLogicalSwapchain->outputColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
                               && !isFloatFormat(pLogicalSwapchain->outputFormat);
#if VKPOST_XCB
        pLogicalSwapchain->monitor        = pLogicalSwapchain->x11Window ? x11::monitorOf(pLogicalSwapchain->x11Window) : "";
        pLogicalSwapchain->monitorCheckNs = 0;
#endif
        if (sdrOutput)
            effectStrings = withScreenProfile(pConfig.get(), effectStrings, pLogicalSwapchain->monitor);
        // autohdr is the last pass of an HDR swapchain of Auto HDR, and nothing for an SDR one
        bool autoHdrListed = false;
        effectStrings.erase(std::remove_if(effectStrings.begin(),
                                           effectStrings.end(),
                                           [&](const std::string& e) {
                                               const bool isAutoHdr = builtinEffectName(pConfig.get(), e) == "autohdr";
                                               autoHdrListed |= isAutoHdr;
                                               return isAutoHdr;
                                           }),
                            effectStrings.end());
        const size_t effectCount = effectStrings.size();
        pLogicalSwapchain->autoHdrPass = nullptr;
        pLogicalSwapchain->autoHdrInputs.clear();
        if (autoHdrListed && !pLogicalSwapchain->autoHdr && !pLogicalSwapchain->hdrAvailable)
        {
            const VkSwapchainCreateInfoKHR& created = pLogicalSwapchain->swapchainCreateInfo;
            if (created.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || isFloatFormat(created.imageFormat))
                pLogicalSwapchain->effectErrors.push_back("autohdr: the game is HDR already, autohdr isn't needed");
            else
                pLogicalSwapchain->effectErrors.push_back(
                    "autohdr: the window can't show HDR (no HDR10 or scRGB format: turn HDR on in the desktop's display settings, or use "
                    "gamescope with --hdr-enabled)");
        }
        // autohdr turned on (for a window that can show HDR) or off since the swapchain was made: the game is asked to make
        // it again (and asked again now and then, until it does)
        // the same for upscaling and supersampling: the game must take the new size of the window that vkPost tells it
        const UpscaleMode upscaleMode = configuredUpscale(isWindowsGame(pLogicalDevice), &pLogicalSwapchain->effectErrors);
        const bool        scaled      = pLogicalSwapchain->upscaled || pLogicalSwapchain->supersampled;
        bool              newUpscale  = false;
        tellSupersampling(pLogicalSwapchain);
        if (upscaleMode != UpscaleMode::Off && !scaled && !pLogicalSwapchain->upscaleError.empty())
        {
            pLogicalSwapchain->effectErrors.push_back(pLogicalSwapchain->upscaleError);
        }
        else if (pLogicalSwapchain->supersampled && isWindowsGame(pLogicalDevice))
        {
            // it chose the size it renders at itself, and is scaled down as long as it does
        }
        else if ((upscaleMode != UpscaleMode::Off || scaled) && !(upscaleMode == UpscaleMode::Supersample && pLogicalSwapchain->scaledBefore))
        {
            // (the size it has already: nothing to scale, nothing to ask for)
            const VkExtent2D size = upscaleMode == UpscaleMode::Off
                                        ? pLogicalSwapchain->outputExtent
                                        : upscaleRenderSize(pConfig.get(), upscaleMode, pLogicalSwapchain->outputExtent);
            newUpscale = !sameExtent(size, pLogicalSwapchain->gameExtent);
        }
        newUpscale |= pLogicalSwapchain->wrongSize;
        // and for the frames presented in between (the image count and present mode change)
        const PresentationMode configured      = configuredPresentation(pConfig.get(), &pLogicalSwapchain->effectErrors);
        const bool             newPresentation = configured != pLogicalSwapchain->presentation;
        if (!newPresentation)
            pLogicalSwapchain->presentation.crtGamma = configured.crtGamma; // (needs no new swapchain)
        const bool             newAutoHdr =
            (autoHdrListed && !pLogicalSwapchain->autoHdr && pLogicalSwapchain->hdrAvailable) || (!autoHdrListed && pLogicalSwapchain->autoHdr);
        // the filter in Proton has its sharpness from when the swapchain was made
        const bool newProtonFilter = pLogicalSwapchain->protonSharpness >= 0.0f
                                     && std::abs(pLogicalSwapchain->protonSharpness - pConfig->getOption<float>("supersamplingSharpness", 0.7f)) > 0.001f
                                     && parseSupersampling(pConfig->getOption<std::string>("supersampling", "off")).on();
        const bool newSwapchain    = newAutoHdr || newUpscale || newPresentation || newProtonFilter;
        if (newAutoHdr)
            pLogicalSwapchain->recreateMessage = pLogicalSwapchain->autoHdr ? "autohdr off: the window goes back to SDR" : "autohdr: the window switches to HDR";
        else if (newPresentation)
            pLogicalSwapchain->recreateMessage = configured.kind == PresentationMode::None
                                                     ? pLogicalSwapchain->presentation.name() + " off"
                                                     : configured.name() + " (" + configured.rate() + "): a new swapchain for it";
        else if (newUpscale)
            pLogicalSwapchain->recreateMessage = upscaleMode == UpscaleMode::Supersample ? "supersampling: a new swapchain for the new size"
                                                 : upscaleMode != UpscaleMode::Off       ? "upscale: a new swapchain for the new size"
                                                 : pLogicalSwapchain->supersampled       ? "supersampling off"
                                                                                         : "upscale off";
        else if (newProtonFilter)
            pLogicalSwapchain->recreateMessage = "supersampling: a new swapchain for the new sharpness";
        if (newSwapchain != pLogicalSwapchain->recreateRequested)
        {
            pLogicalSwapchain->recreateRequested = newSwapchain;
            pLogicalSwapchain->recreatePresents  = 0;
            pLogicalSwapchain->recreateAsked     = 0;
        }
        // a native Wayland game is told the size for that swapchain (the window's own to stop upscaling), only then
        auto waylandUpscale = waylandUpscales.find(pLogicalSwapchain->swapchainCreateInfo.surface);
        if (waylandUpscale != waylandUpscales.end())
        {
            WaylandUpscale& wayland = waylandUpscale->second;
            wayland.told            = !newUpscale                         ? VkExtent2D{0, 0}
                                      : upscaleMode == UpscaleMode::Off ? wayland.window
                                                                        : upscaleRenderSize(pConfig.get(), upscaleMode, wayland.window);
        }

        if (pLogicalSwapchain->supersampled)
            pLogicalSwapchain->downscale = createDownscale(pLogicalSwapchain);

        // images between effects; without mutable format support (or with Auto HDR's pass after them) the last effect can't
        // write the swapchain image directly and renders into one more set of images that is then copied (or converted)
        size_t intermediateSets = 0;
        if (effectCount > 0)
        {
            intermediateSets = effectCount - 1 + (lastWritesSwapchain(pLogicalSwapchain) ? 0 : 1);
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
            pLogicalSwapchain->effects.push_back(createChainEffect(pLogicalSwapchain, effectStrings[i], i, effectCount));
            pLogicalSwapchain->effectNames.push_back(effectStrings[i]);
        }

        // the hud effect worked and the built-in effects after it keep the alpha as it is (a shader may write anything there):
        // the upscaling and the frame generation see where the HUD is
        pLogicalSwapchain->hudMask = false;
        for (size_t i = 0; i < effectCount; i++)
        {
            const std::string builtin = builtinEffectName(pConfig.get(), effectStrings[i]);
            if (builtin == "hud")
                pLogicalSwapchain->hudMask = opaqueWindow(pLogicalSwapchain) && dynamic_cast<ReshadeEffect*>(pLogicalSwapchain->effects[i].get());
            else if (builtin.empty())
                pLogicalSwapchain->hudMask = false;
        }
        if (effectCount > 0 && builtinEffectName(pConfig.get(), effectStrings[0]) == "hud")
            Logger::warn("hud is the first effect: it keeps the ones before it off the HUD, so it goes after them");

        if (pLogicalSwapchain->autoHdr)
        {
            // the HDR swapchain: Auto HDR's pass, or the plain SDR picture once autohdr is off (until the game makes a new
            // swapchain)
            pLogicalSwapchain->effects.push_back(createAutoHdrPass(pLogicalSwapchain, effectCount, autoHdrListed, &pLogicalSwapchain->autoHdrInputs));
            if (autoHdrListed)
                pLogicalSwapchain->effectNames.push_back("autohdr");
        }

        if (pLogicalSwapchain->upscaled)
        {
            // from the game's size to the window's, after the effects (and Auto HDR's pass)
            std::vector<VkImage> source = pLogicalSwapchain->autoHdr ? pLogicalSwapchain->upscaleInputs
                                          : effectCount == 0         ? pLogicalSwapchain->fakeImages
                                                                     : imageSet(intermediateSets - 1);
            pLogicalSwapchain->effects.push_back(createUpscale(pLogicalSwapchain, upscaleMode, source));
        }
        else if (!pLogicalSwapchain->autoHdr && (effectCount == 0 || !lastWritesSwapchain(pLogicalSwapchain)))
        {
            std::vector<VkImage> lastImages = effectCount == 0 ? pLogicalSwapchain->fakeImages : imageSet(intermediateSets - 1);
            pLogicalSwapchain->effects.push_back(std::make_shared<TransferEffect>(pLogicalDevice,
                                                                                  pLogicalSwapchain->format,
                                                                                  pLogicalSwapchain->imageExtent,
                                                                                  lastImages,
                                                                                  chainTarget(pLogicalSwapchain),
                                                                                  pConfig.get()));
        }

        // the presentation's own passes after the effects
        const PresentationMode& presentation = pLogicalSwapchain->presentation;
        if (presentation.kind == PresentationMode::CrtBeam)
        {
            // a pass per subframe: the first one into the game's swapchain image, the others into the ones vkPost acquires
            const uint32_t subframes = presentation.extraFrames + 1;
            const bool     hdr10     = pLogicalSwapchain->outputColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
            for (uint32_t k = 0; k < subframes; k++)
            {
                SpecConstants constants;
                constants.addInt(int32_t(k));
                constants.addInt(int32_t(subframes));
                constants.addFloat(presentation.crtGamma);
                constants.addInt(isFloatFormat(pLogicalSwapchain->outputFormat) ? 1 : 0); // scRGB
                constants.addBool(hdr10);
                pLogicalSwapchain->subframePasses.push_back(std::make_shared<FragmentEffect>(pLogicalDevice,
                                                                                            pLogicalSwapchain->outputFormat,
                                                                                            pLogicalSwapchain->outputExtent,
                                                                                            pLogicalSwapchain->presentSource,
                                                                                            pLogicalSwapchain->images,
                                                                                            pConfig.get(),
                                                                                            crtbeam_frag,
                                                                                            constants));
            }
            pLogicalSwapchain->effects.push_back(pLogicalSwapchain->subframePasses[0]);
        }
        else if (presentation.kind == PresentationMode::FrameGeneration)
        {
            // the frames in between (shown first, at k / (generated + 1) of the way), each into its set of images, then the
            // frame itself into the swapchain image; adaptive: as many as it chose
            const uint32_t generated = presentation.adaptive ? std::min(pLogicalSwapchain->adaptiveFrames ? pLogicalSwapchain->adaptiveFrames - 1 : 1u,
                                                                        presentation.extraFrames)
                                                             : presentation.extraFrames;
            pLogicalSwapchain->generatedFrames = 0;
            try
            {
                for (uint32_t k = 0; k < generated; k++)
                {
                    const std::vector<VkImage> set(pLogicalSwapchain->generatedImages.begin() + size_t(k) * imageCount,
                                                   pLogicalSwapchain->generatedImages.begin() + size_t(k + 1) * imageCount);
                    pLogicalSwapchain->effects.push_back(std::make_shared<ReshadeEffect>(pLogicalDevice,
                                                                                         pLogicalSwapchain->outputFormat,
                                                                                         pLogicalSwapchain->outputExtent,
                                                                                         pLogicalSwapchain->presentSource,
                                                                                         set,
                                                                                         pConfig.get(),
                                                                                         frameGenerationEffectName(k + 1, generated + 1, pLogicalSwapchain->hudMask),
                                                                                         pLogicalSwapchain->outputColorSpace));
                }
                pLogicalSwapchain->generatedFrames = generated;
            }
            catch (const std::exception& e)
            {
                Logger::err(std::string("frame generation could not be set up: ") + e.what());
                pLogicalSwapchain->effectErrors.push_back(std::string("frameGeneration: ") + e.what());
            }
            pLogicalSwapchain->effects.push_back(std::make_shared<TransferEffect>(pLogicalDevice,
                                                                                  pLogicalSwapchain->outputFormat,
                                                                                  pLogicalSwapchain->outputExtent,
                                                                                  pLogicalSwapchain->presentSource,
                                                                                  pLogicalSwapchain->images,
                                                                                  pConfig.get()));
        }

        Logger::debug("effect string count: " + std::to_string(effectCount));
        Logger::debug("effect count: " + std::to_string(pLogicalSwapchain->effects.size()));
        // the effects' compiled shaders, for the next start
        savePipelineCache(pLogicalDevice);

        recordEffectCommandBuffers(pLogicalSwapchain);
        control.setSettings(collectSettings(pLogicalSwapchain));
        control.setPerformanceChain(pConfig.get(), pLogicalSwapchain->effectNames);
        crashStep("");
        runRecord().setChain(pConfig.get(), pLogicalSwapchain->effectNames, pLogicalSwapchain->effectErrors, control.configProblems(pConfig.get()));
    }

    // Leaves out the effects that the performance mode says (it follows the first window): if they are others than before,
    // the command buffers are recorded again with copies in place of those effects, which stay as they are
    void leaveOutEffects(LogicalSwapchain* pLogicalSwapchain)
    {
        const std::vector<bool>& paused = control.performance.paused();
        bool                     same   = true;
        for (size_t i = 0; i < pLogicalSwapchain->effectNames.size(); i++)
        {
            const bool now    = i < paused.size() && paused[i];
            const bool before = i < pLogicalSwapchain->pausedCopies.size() && pLogicalSwapchain->pausedCopies[i];
            same              = same && now == before;
        }
        if (same)
            return;
        const bool   autoHdrEnd  = pLogicalSwapchain->autoHdr && !pLogicalSwapchain->effectNames.empty()
                                && builtinEffectName(pConfig.get(), pLogicalSwapchain->effectNames.back()) == "autohdr";
        const size_t effectCount = pLogicalSwapchain->effectNames.size() - (autoHdrEnd ? 1 : 0);
        pLogicalSwapchain->waitForSubmissions();
        pLogicalSwapchain->pausedCopies.assign(effectCount, nullptr);
        for (size_t i = 0; i < effectCount && i < paused.size(); i++)
        {
            if (!paused[i])
                continue;
            std::vector<VkImage> inputImages, outputImages;
            chainEffectImages(pLogicalSwapchain, i, effectCount, inputImages, outputImages);
            pLogicalSwapchain->pausedCopies[i] = std::make_shared<TransferEffect>(
                pLogicalSwapchain->pLogicalDevice, pLogicalSwapchain->format, pLogicalSwapchain->imageExtent, inputImages, outputImages, pConfig.get());
        }
        recordEffectCommandBuffers(pLogicalSwapchain);
    }

    // Builds the effects of these names again (their settings changed), keeps the others
    void rebuildEffectsNamed(LogicalSwapchain* pLogicalSwapchain, VkQueue uploadQueue, const std::vector<std::string>& names)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        pLogicalDevice->uploadQueue   = uploadQueue;
        pLogicalSwapchain->waitForSubmissions();
        // the effects before Auto HDR's pass, which is the last name if there is one
        const size_t names_     = pLogicalSwapchain->effectNames.size();
        const bool   autoHdrEnd = pLogicalSwapchain->autoHdr && names_ > 0 && builtinEffectName(pConfig.get(), pLogicalSwapchain->effectNames.back()) == "autohdr";
        const size_t effectCount = autoHdrEnd ? names_ - 1 : names_;
        for (size_t i = 0; i < names_; i++)
        {
            const std::string& name = pLogicalSwapchain->effectNames[i];
            if (std::find(names.begin(), names.end(), name) == names.end())
                continue;
            // RetroArch parameters change without building the effect again
            if (pLogicalSwapchain->effects[i]->updateSettings(pConfig.get()))
                continue;
            auto& errors = pLogicalSwapchain->effectErrors;
            errors.erase(std::remove_if(errors.begin(), errors.end(), [&](const std::string& e) { return e.rfind(name + ": ", 0) == 0; }), errors.end());
            pLogicalSwapchain->effects[i].reset(); // its images and pipelines are gone before the new one makes its own
            pLogicalSwapchain->effects[i] = createChainEffect(pLogicalSwapchain, name, i, effectCount);
        }
        savePipelineCache(pLogicalDevice);
        recordEffectCommandBuffers(pLogicalSwapchain); // gives them the depth image too
        pLogicalDevice->uploadQueue = pLogicalDevice->queue;
        control.setSettings(collectSettings(pLogicalSwapchain));
        crashStep("");
        runRecord().setChain(pConfig.get(), pLogicalSwapchain->effectNames, pLogicalSwapchain->effectErrors, control.configProblems(pConfig.get()));
    }

    // Whether the effects of a swapchain of pLogicalDevice can be built while presentQueue is presented on: their uploads
    // (SMAA textures, LUTs, ReShade textures) go to that queue, which the application doesn't use in another thread during
    // its vkQueuePresentKHR. Any other queue (of another device, e.g. a game thread with a device of its own) may be in use.
    bool canUploadOn(LogicalDevice* pLogicalDevice, LogicalDevice* pPresentDevice, VkQueue presentQueue)
    {
        if (pLogicalDevice != pPresentDevice)
            return false;
        auto queueFamily = pLogicalDevice->queueFamilies.find(presentQueue);
        return queueFamily != pLogicalDevice->queueFamilies.end() && queueFamily->second == pLogicalDevice->queueFamilyIndex;
    }

    void rebuildEffectChain(LogicalSwapchain* pLogicalSwapchain, VkQueue uploadQueue)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        pLogicalDevice->uploadQueue   = uploadQueue;
        pLogicalSwapchain->waitForSubmissions();
        pLogicalSwapchain->destroyEffectChain();
        buildEffectChain(pLogicalSwapchain);
        pLogicalSwapchain->rebuildPending = false;
        pLogicalDevice->uploadQueue       = pLogicalDevice->queue;
    }

    // Rebuilds the effects of every swapchain, after the config was read again or another preset was chosen.
    // Called from vkQueuePresentKHR, presentQueue is the queue the application presents on and is safe to use here; the
    // swapchains that can't upload on it are built again in their own next present.
    // Returns the effects that failed to load.
    std::vector<std::string> rebuildEffectChains(LogicalDevice* pPresentDevice, VkQueue presentQueue, std::vector<std::string>& effectNames)
    {
        std::vector<std::string> errors;
        for (auto& it : swapchainMap)
        {
            LogicalSwapchain* pLogicalSwapchain = it.second.get();
            LogicalDevice*    pLogicalDevice    = pLogicalSwapchain->pLogicalDevice;
            if (pLogicalSwapchain->fakeImages.empty())
            {
                // the effects of this swapchain are created when the application gets its images
                continue;
            }
            if (!canUploadOn(pLogicalDevice, pPresentDevice, presentQueue))
            {
                pLogicalSwapchain->rebuildPending = true;
                continue;
            }

            rebuildEffectChain(pLogicalSwapchain, presentQueue);

            effectNames = pLogicalSwapchain->effectNames;
            for (const auto& error : pLogicalSwapchain->effectErrors)
            {
                if (std::find(errors.begin(), errors.end(), error) == errors.end())
                    errors.push_back(error);
            }
        }
        return errors;
    }

    // depthCapture from the config, which can turn it on and off while the game runs (it is read when the game presents)
    void applyDepthCapture()
    {
        const bool wanted = !bypassEnabled && pConfig->getOption<bool>("depthCapture", false);
        if (wanted && !depthHooksEnabled)
        {
            static bool warned = false;
            if (!warned)
                Logger::warn("depthCapture was turned on, with depthCaptureLive = off it needs a restart of the game");
            warned = true;
        }
        depthCaptureOn = wanted && depthHooksEnabled;
    }

    // Re-reads the config and rebuilds the effects of every swapchain.
    void reloadConfig(LogicalDevice* pPresentDevice, VkQueue presentQueue)
    {
        auto start = std::chrono::steady_clock::now();

        pConfig->reload();
        control.applyConfig(pConfig.get());
        applyDepthCapture();

        std::vector<std::string> names  = getConfiguredEffects();
        std::vector<std::string> errors = rebuildEffectChains(pPresentDevice, presentQueue, names);

        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Logger::info("config reloaded in " + std::to_string(ms) + " ms");
        std::string preset = pConfig->getActivePreset().empty() ? "" : " [" + pConfig->getActivePreset() + "]";
        const std::vector<std::string> problems = control.configProblems(pConfig.get());
        notify(chainSummary("config reloaded" + preset + ": ", names, errors, problems), !errors.empty() || !problems.empty());
    }

    // Switches to the next preset ([sections] of the config), after the last one back to the settings outside of them, or
    // to the one a command asked for
    void nextPreset(LogicalDevice* pPresentDevice, VkQueue presentQueue)
    {
        const PresetSwitch preset = switchPreset(pConfig.get(), control.takePresetRequest());
        if (!preset.switched)
        {
            notify(preset.error, !pConfig->getPresetNames().empty()); // an unknown name is an error, no presets isn't
            return;
        }
        const std::string next = preset.preset;
        control.applyConfig(pConfig.get());
        applyDepthCapture();

        auto                     start  = std::chrono::steady_clock::now();
        std::vector<std::string> names  = getConfiguredEffects();
        std::vector<std::string> errors = rebuildEffectChains(pPresentDevice, presentQueue, names);
        auto                     ms     = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Logger::info("preset switched in " + std::to_string(ms) + " ms");

        const std::vector<std::string> problems = control.configProblems(pConfig.get());
        notify(chainSummary("preset " + (next.empty() ? std::string("default") : next) + ": ", names, errors, problems), !errors.empty() || !problems.empty());
    }

    // what draws with this instance: DXVK, VKD3D-Proton or Mesa's Zink
    void lookAtEngine(VkInstance instance, const char* engine)
    {
        if (engine)
        {
            Logger::debug(std::string("vkCreateInstance: engine ") + engine);
        }
        if (engine && (std::strcmp(engine, "DXVK") == 0 || std::strncmp(engine, "vkd3d", 5) == 0))
        {
            scoped_lock l(globalLock);
            d3dInstances.insert(GetKey(instance));
        }
        if (engine && std::strcmp(engine, "mesa zink") == 0)
        {
            {
                scoped_lock l(globalLock);
                zinkInstances.insert(GetKey(instance));
            }
            // OpenGL on Vulkan with Mesa's Zink. When vkPost's OpenGL library is in the process too (the vkpost launcher
            // loads it and enables this layer for every game), the effects have to be applied only once: here, to
            // Zink's swapchains, and not in the OpenGL contexts. The library leaves contexts on Zink alone once told.
            using Notify = void (*)();
            if (auto notify = reinterpret_cast<Notify>(dlsym(RTLD_DEFAULT, "vkPostGlZinkUsesVulkanLayer")))
            {
                Logger::debug("vkPost's OpenGL library is loaded, the effects for Zink are applied by the Vulkan layer");
                notify();
            }
        }
    }

    // What the game can't go on without: once more if it fails, with vkPost turned off. false: it failed again
    template<typename F>
    bool tryTwice(const char* where, F&& f)
    {
        for (int i = 0; i < 2; i++)
        {
            const bool done = caught(
                [&]() {
                    f();
                    return true;
                },
                [&](const std::string& what) {
                    turnOff(where, what);
                    return false;
                });
            if (done)
                return true;
        }
        return false;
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
        // an error before there's an instance: as before the call, for a second try
        const OnException undo{[layerCreateInfo, link = layerCreateInfo->u.pLayerInfo]() { layerCreateInfo->u.pLayerInfo = link; }};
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

        // Auto HDR needs the HDR color spaces of swapchains (VK_EXT_swapchain_colorspace). If the driver doesn't have the
        // extension the instance is created as the application asked for it, and also if it's one without windows (programs
        // that look for the graphics cards): the extension needs VK_KHR_surface.
        std::vector<const char*> extensions(pCreateInfo->ppEnabledExtensionNames,
                                            pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount);
        const auto has = [&](const char* name) {
            return std::any_of(extensions.begin(), extensions.end(), [&](const char* e) { return std::strcmp(e, name) == 0; });
        };
        const bool addColorspace = has(VK_KHR_SURFACE_EXTENSION_NAME) && !has(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
        if (addColorspace)
        {
            extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
            modifiedCreateInfo.enabledExtensionCount   = static_cast<uint32_t>(extensions.size());
            modifiedCreateInfo.ppEnabledExtensionNames = extensions.data();
        }
        // the layers below advance the link info: it is set back for a second try
        VkLayerInstanceLink* nextLink = layerCreateInfo->u.pLayerInfo;
        VkResult             ret      = createFunc(&modifiedCreateInfo, pAllocator, pInstance);
        if (ret == VK_ERROR_EXTENSION_NOT_PRESENT && addColorspace)
        {
            Logger::debug("VK_EXT_swapchain_colorspace isn't there, the instance is created without it (no Auto HDR)");
            layerCreateInfo->u.pLayerInfo              = nextLink;
            modifiedCreateInfo.enabledExtensionCount   = pCreateInfo->enabledExtensionCount;
            modifiedCreateInfo.ppEnabledExtensionNames = pCreateInfo->ppEnabledExtensionNames;
            ret                                        = createFunc(&modifiedCreateInfo, pAllocator, pInstance);
        }
        if (ret != VK_SUCCESS)
        {
            return ret;
        }

        // fetch our own dispatch table for the functions we need, into the next layer
        InstanceDispatch dispatchTable;
        fillDispatchTableInstance(*pInstance, gpa, &dispatchTable);

        // store the table by key
        const bool stored = tryTwice("creating the instance", [&]() {
            scoped_lock l(globalLock);
            instanceDispatchMap[GetKey(*pInstance)] = dispatchTable;
            instanceMap[GetKey(*pInstance)]         = *pInstance;
            instanceVersionMap[GetKey(*pInstance)]  = modifiedCreateInfo.pApplicationInfo->apiVersion;
        });
        if (!stored)
            return VK_ERROR_OUT_OF_HOST_MEMORY;

        caught([&]() { lookAtEngine(*pInstance, pCreateInfo->pApplicationInfo ? pCreateInfo->pApplicationInfo->pEngineName : nullptr); },
               [](const std::string& what) { turnOff("creating the instance", what); });
        return ret;
    }

    void VKAPI_CALL vkPost_DestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator)
    {
        if (!instance)
            return;

        scoped_lock l(globalLock);

        Logger::trace("vkDestroyInstance");

        // the key lives inside the instance object, read it before the instance is freed
        zinkInstances.erase(GetKey(instance));
        d3dInstances.erase(GetKey(instance));
        void*            key           = GetKey(instance);
        InstanceDispatch dispatchTable = instanceDispatchMap[key];

        dispatchTable.DestroyInstance(instance, pAllocator);

        instanceDispatchMap.erase(key);
        instanceMap.erase(key);
        instanceVersionMap.erase(key);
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
        // an error before there's a device: as before the call, for a second try
        const OnException undo{[layerCreateInfo, link = layerCreateInfo->u.pLayerInfo]() { layerCreateInfo->u.pLayerInfo = link; }};
        // move chain on for next layer
        layerCreateInfo->u.pLayerInfo = layerCreateInfo->u.pLayerInfo->pNext;

        PFN_vkCreateDevice createFunc = (PFN_vkCreateDevice) gipa(VK_NULL_HANDLE, "vkCreateDevice");

        InstanceDispatch& vki = instanceDispatchMap[GetKey(physicalDevice)];

        // only what vkGetDeviceProcAddr and vkDestroyDevice need: without a queue vkPost does nothing on the device
        const auto plainDevice = [&]() {
            std::shared_ptr<LogicalDevice> pLogicalDevice(new LogicalDevice());
            pLogicalDevice->vki                   = vki;
            pLogicalDevice->device                = *pDevice;
            pLogicalDevice->physicalDevice        = physicalDevice;
            pLogicalDevice->instance              = instanceMap[GetKey(physicalDevice)];
            pLogicalDevice->queue                 = VK_NULL_HANDLE;
            pLogicalDevice->uploadQueue           = VK_NULL_HANDLE;
            pLogicalDevice->queueFamilyIndex      = 0;
            pLogicalDevice->commandPool           = VK_NULL_HANDLE;
            pLogicalDevice->supportsMutableFormat = false;
            fillDispatchTableDevice(*pDevice, gdpa, &pLogicalDevice->vkd);
            deviceMap[GetKey(*pDevice)] = pLogicalDevice;
            setHookDevice(GetKey(*pDevice), pLogicalDevice.get());
        };
        const auto keepPlainDevice = [&]() { return tryTwice("setting up the device", plainDevice) ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY; };
        if (bypassEnabled || turnedOff)
        {
            // don't change anything about the device
            VkResult ret = createFunc(physicalDevice, pCreateInfo, pAllocator, pDevice);
            return ret == VK_SUCCESS ? keepPlainDevice() : ret;
        }

        // check and activate extentions
        uint32_t extensionCount = 0;

        vki.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> extensionProperties(extensionCount);
        vki.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, extensionProperties.data());

        bool supportsMutableFormat = false;
        bool supportsHdrMetadata   = false;
        for (VkExtensionProperties properties : extensionProperties)
        {
            if (properties.extensionName == std::string("VK_KHR_swapchain_mutable_format"))
            {
                Logger::debug("device supports VK_KHR_swapchain_mutable_format");
                supportsMutableFormat = true;
            }
            if (properties.extensionName == std::string(VK_EXT_HDR_METADATA_EXTENSION_NAME))
                supportsHdrMetadata = true;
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
        // for the record of this run (`vkpost doctor`): the driver by its name, e.g. "radv Mesa 26.3.1"
        std::string driver = "driver " + std::to_string(VK_API_VERSION_MAJOR(deviceProps.driverVersion)) + "."
                             + std::to_string(VK_API_VERSION_MINOR(deviceProps.driverVersion)) + "." + std::to_string(VK_API_VERSION_PATCH(deviceProps.driverVersion));
        const auto properties2 =
            reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(gipa(instanceMap[GetKey(physicalDevice)], "vkGetPhysicalDeviceProperties2"));
        if (properties2 && deviceProps.apiVersion >= VK_API_VERSION_1_2)
        {
            VkPhysicalDeviceDriverProperties driverProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
            VkPhysicalDeviceProperties2      props2      = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driverProps};
            properties2(physicalDevice, &props2);
            if (driverProps.driverName[0])
                driver = std::string(driverProps.driverName) + (driverProps.driverInfo[0] ? std::string(" ") + driverProps.driverInfo : "");
        }

        VkDeviceCreateInfo       modifiedCreateInfo = *pCreateInfo;
        std::vector<const char*> enabledExtensionNames;
        if (modifiedCreateInfo.enabledExtensionCount)
        {
            enabledExtensionNames = std::vector<const char*>(modifiedCreateInfo.ppEnabledExtensionNames,
                                                             modifiedCreateInfo.ppEnabledExtensionNames + modifiedCreateInfo.enabledExtensionCount);
        }

        // (both are for swapchains: a program that only computes, or draws into files, has none)
        if (std::none_of(enabledExtensionNames.begin(), enabledExtensionNames.end(), [](const char* e) { return std::strcmp(e, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0; }))
            supportsMutableFormat = supportsHdrMetadata = false;
        if (supportsMutableFormat)
        {
            Logger::debug("activating mutable_format");
            addUniqueCString(enabledExtensionNames, "VK_KHR_swapchain_mutable_format");
        }
        if (deviceProps.apiVersion < VK_API_VERSION_1_2 || instanceVersionMap[GetKey(physicalDevice)] < VK_API_VERSION_1_2)
        {
            addUniqueCString(enabledExtensionNames, "VK_KHR_image_format_list");
        }
        if (supportsHdrMetadata)
        {
            // Auto HDR tells the display how bright its picture gets
            addUniqueCString(enabledExtensionNames, VK_EXT_HDR_METADATA_EXTENSION_NAME);
        }
        modifiedCreateInfo.ppEnabledExtensionNames = enabledExtensionNames.data();
        modifiedCreateInfo.enabledExtensionCount   = enabledExtensionNames.size();

        // ReShade shaders use shaderImageGatherExtended, and compute shaders shaderStorageImageExtendedFormats (storage
        // textures of formats like R8 or RG16F). Enable them if the device has them, either in pEnabledFeatures or, when the
        // application uses VkPhysicalDeviceFeatures2 (DXVK, VKD3D-Proton, most engines), in that structure: pEnabledFeatures
        // must stay NULL then.
        VkPhysicalDeviceFeatures supportedFeatures = {};
        vki.GetPhysicalDeviceFeatures(physicalDevice, &supportedFeatures);
        std::vector<VkBool32 VkPhysicalDeviceFeatures::*> wantedFeatures = {&VkPhysicalDeviceFeatures::shaderImageGatherExtended,
                                                                            &VkPhysicalDeviceFeatures::shaderStorageImageExtendedFormats};
        if (textureHooksEnabled)
            wantedFeatures.push_back(&VkPhysicalDeviceFeatures::samplerAnisotropy);

        VkPhysicalDeviceFeatures2* appFeatures2 = nullptr;
        for (auto pNext = (const VkBaseInStructure*) pCreateInfo->pNext; pNext; pNext = pNext->pNext)
        {
            if (pNext->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
            {
                appFeatures2 = (VkPhysicalDeviceFeatures2*) pNext;
            }
        }

        VkPhysicalDeviceFeatures deviceFeatures = {};
        if (!appFeatures2 && modifiedCreateInfo.pEnabledFeatures)
        {
            deviceFeatures = *(modifiedCreateInfo.pEnabledFeatures);
        }
        // the features the application didn't enable itself, restored in its VkPhysicalDeviceFeatures2 after the call: the
        // chain is the application's, it can't be copied without knowing every structure in it
        std::vector<VkBool32 VkPhysicalDeviceFeatures::*> addedToAppFeatures2;
        VkPhysicalDeviceFeatures                          enabledFeatures = appFeatures2 ? appFeatures2->features : deviceFeatures;
        for (auto feature : wantedFeatures)
        {
            if (!(supportedFeatures.*feature))
            {
                continue;
            }
            if (appFeatures2)
            {
                if (!(appFeatures2->features.*feature))
                {
                    appFeatures2->features.*feature = VK_TRUE;
                    addedToAppFeatures2.push_back(feature);
                }
            }
            else
            {
                deviceFeatures.*feature             = VK_TRUE;
                modifiedCreateInfo.pEnabledFeatures = &deviceFeatures;
            }
            enabledFeatures.*feature = VK_TRUE;
        }

        // (the driver has been loaded with the instance, and starts its compiler here)
        watchForEnd(true);
        VkLayerDeviceLink* nextLink = layerCreateInfo->u.pLayerInfo; // the layers below move it on
        VkResult           ret      = contained([&]() { return createFunc(physicalDevice, &modifiedCreateInfo, pAllocator, pDevice); },
                                 [](const std::string& what) {
                                     turnOff("creating the device", what);
                                     return VK_ERROR_INITIALIZATION_FAILED;
                                 });

        watchForEnd(true);

        for (auto feature : addedToAppFeatures2)
        {
            appFeatures2->features.*feature = VK_FALSE;
        }

        if (ret != VK_SUCCESS)
        {
            // maybe because of what vkPost added: exactly as the game asked for it
            layerCreateInfo->u.pLayerInfo = nextLink;
            const VkResult plain          = createFunc(physicalDevice, pCreateInfo, pAllocator, pDevice);
            if (plain != VK_SUCCESS)
                return plain;
            Logger::warn("the driver refused the device with vkPost's extensions and features (VkResult " + std::to_string(ret)
                         + "), the game gets it as it asked for it");
            supportsMutableFormat = false;
            supportsHdrMetadata   = false;
            enabledFeatures       = appFeatures2 ? appFeatures2->features : pCreateInfo->pEnabledFeatures ? *pCreateInfo->pEnabledFeatures : VkPhysicalDeviceFeatures{};
        }

        if (turnedOff)
            return keepPlainDevice();

        // the device is there: an error of vkPost from here on leaves it to the game
        return contained(
            [&]() -> VkResult {
                // one that shows something: the record of this run says that vkPost is in it, also when no window comes
                if (std::any_of(pCreateInfo->ppEnabledExtensionNames, pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount, [](const char* e) {
                        return std::strcmp(e, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
                    }))
                {
                    runRecord().set("gpu", deviceProps.deviceName);
                    runRecord().set("driver", driver);
                    runRecord().write();
                }

                std::shared_ptr<LogicalDevice> pLogicalDevice(new LogicalDevice());
                pLogicalDevice->vki                   = vki;
                pLogicalDevice->device                = *pDevice;
                pLogicalDevice->physicalDevice        = physicalDevice;
                pLogicalDevice->storageImageExtendedFormats = enabledFeatures.shaderStorageImageExtendedFormats;
                pLogicalDevice->instance              = instanceMap[GetKey(physicalDevice)];
                pLogicalDevice->queue                 = VK_NULL_HANDLE;
                pLogicalDevice->uploadQueue           = VK_NULL_HANDLE;
                pLogicalDevice->queueFamilyIndex      = 0;
                pLogicalDevice->commandPool           = VK_NULL_HANDLE;
                pLogicalDevice->supportsMutableFormat = supportsMutableFormat;
                pLogicalDevice->hdrMetadata           = supportsHdrMetadata;
                pLogicalDevice->gpuName               = deviceProps.deviceName;
                pLogicalDevice->driverName            = driver;
                if (textureHooksEnabled)
                    setUpTextures(pLogicalDevice.get(), deviceProps.limits, enabledFeatures.samplerAnisotropy);

                fillDispatchTableDevice(*pDevice, gdpa, &pLogicalDevice->vkd);
                initConfig();
                createPipelineCache(pLogicalDevice.get(), pConfig.get());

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

                pLogicalDevice->depthTracker.countDraws(drawHooksEnabled);
                deviceMap[GetKey(*pDevice)] = pLogicalDevice;
                setHookDevice(GetKey(*pDevice), pLogicalDevice.get());
                Logger::remember("GPU: " + std::string(deviceProps.deviceName) + ", driver version " + std::to_string(deviceProps.driverVersion) + " (vendor "
                                 + std::to_string(deviceProps.vendorID) + "), Vulkan " + std::to_string(VK_API_VERSION_MAJOR(deviceProps.apiVersion)) + "."
                                 + std::to_string(VK_API_VERSION_MINOR(deviceProps.apiVersion)));

                return VK_SUCCESS;
            },
            [&](const std::string& what) -> VkResult {
                turnOff("setting up the device", what);
                return keepPlainDevice();
            });
    }

    // Destroys what vkPost made for a swapchain. After a crash nobody knows what state it is in: it is left as it is, and
    // the memory is lost until the game ends.
    void discard(std::shared_ptr<LogicalSwapchain> pLogicalSwapchain)
    {
        static auto* left = new std::vector<std::shared_ptr<LogicalSwapchain>>; // never destroyed, nor what is in it
        if (!crashHappened())
            contained(
                [&]() {
                    pLogicalSwapchain->destroy();
                    pLogicalSwapchain.reset();
                },
                [](const std::string& what) { turnOff("closing a window", what); });
        else
            contained([&]() { pLogicalSwapchain->waitForSubmissions(); }, [](const std::string&) {});
        if (pLogicalSwapchain)
            left->push_back(std::move(pLogicalSwapchain));
    }

    void VKAPI_CALL vkPost_DestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator)
    {
        if (!device)
            return;

        scoped_lock l(globalLock);

        Logger::trace("vkDestroyDevice");

        // the key lives inside the device object, read it before the device is freed
        void*          deviceKey      = GetKey(device);
        LogicalDevice* pLogicalDevice = findDevice(deviceKey);
        if (!pLogicalDevice)
            return;

        // swapchains must be destroyed before the device, clean up in case the application didn't
        for (auto it = swapchainMap.begin(); it != swapchainMap.end();)
        {
            if (it->second->pLogicalDevice == pLogicalDevice)
            {
                Logger::warn("swapchain wasn't destroyed before its device");
                discard(it->second);
                it = swapchainMap.erase(it);
            }
            else
            {
                ++it;
            }
        }

        if (pLogicalDevice->depthImageView != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.DestroyImageView(device, pLogicalDevice->depthImageView, nullptr);
        }
        for (const auto& copy : pLogicalDevice->depthCopies)
        {
            pLogicalDevice->vkd.DestroyImage(device, copy.second.image, nullptr);
            pLogicalDevice->vkd.FreeMemory(device, copy.second.memory, nullptr);
        }
        setHookDevice(deviceKey, nullptr);

        if (pLogicalDevice->commandPool != VK_NULL_HANDLE)
        {
            Logger::debug("DestroyCommandPool");
            pLogicalDevice->vkd.DestroyCommandPool(device, pLogicalDevice->commandPool, nullptr);
        }
        if (!crashHappened())
            destroyPipelineCache(pLogicalDevice);

        pLogicalDevice->vkd.DestroyDevice(device, pAllocator);

        deviceMap.erase(deviceKey);
    }

    // vkCreateSwapchainKHR, with globalLock
    VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSwapchainKHR* pSwapchain)
    {
        Logger::debug("vkCreateSwapchainKHR: " + std::to_string(pCreateInfo->imageExtent.width) + "x" + std::to_string(pCreateInfo->imageExtent.height)
                      + ", format " + std::to_string(pCreateInfo->imageFormat) + ", usage " + std::to_string(pCreateInfo->imageUsage));

        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));

        if (!pLogicalDevice->queue || !pLogicalDevice->commandPool || turnedOff)
        {
            // no graphics queue (or vkPost failed), we can't do anything for this swapchain
            return pLogicalDevice->vkd.CreateSwapchainKHR(device, pCreateInfo, pAllocator, pSwapchain);
        }
        Logger::remember("swapchain: " + std::to_string(pCreateInfo->imageExtent.width) + "x" + std::to_string(pCreateInfo->imageExtent.height) + ", format "
                         + std::to_string(pCreateInfo->imageFormat) + ", color space " + std::to_string(pCreateInfo->imageColorSpace) + ", present mode "
                         + std::to_string(pCreateInfo->presentMode) + ", at least " + std::to_string(pCreateInfo->minImageCount) + " images");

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

        // screenshots copy from the swapchain images, if the surface allows it
        bool                     canReadBack      = false;
        bool                     haveCapabilities = false;
        VkSurfaceCapabilitiesKHR capabilities     = {};
        if (pLogicalDevice->vki.GetPhysicalDeviceSurfaceCapabilitiesKHR)
        {
            haveCapabilities = pLogicalDevice->vki.GetPhysicalDeviceSurfaceCapabilitiesKHR(pLogicalDevice->physicalDevice, pCreateInfo->surface, &capabilities)
                               == VK_SUCCESS;
            if (haveCapabilities && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
            {
                modifiedCreateInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                canReadBack = true;
            }
        }

        // Upscaling: the game took the smaller size that vkPost told it (vkPost_GetPhysicalDeviceSurfaceCapabilitiesKHR),
        // the swapchain gets the window's size and the last pass upscales into it
        bool              upscaled = false;
        bool              supersampled = false; // the same with a larger size, and the first pass scales it down
        bool              scaledBefore = false;
        std::string       upscaleError;
        VkExtent2D        window      = capabilities.currentExtent;
        const bool        zink        = pLogicalDevice->instance != VK_NULL_HANDLE && zinkInstances.count(GetKey(pLogicalDevice->instance));
        bool              refused     = false;
        const bool        wine        = haveCapabilities && window.width == 0xFFFFFFFF && !zink && inWineWayland();
        const bool        onScreen    = wine && scaledByProton(*pCreateInfo); // as large as on the screen, with vkPost's filter
        const VkExtent2D  wineScreen  = wine && !onScreen ? wineWaylandSupersampled(pCreateInfo->imageExtent) : VkExtent2D{0, 0};
        const UpscaleMode upscaleMode = wineScreen.width ? UpscaleMode::Supersample : configuredUpscale(isWindowsGame(pLogicalDevice));
        const bool        larger      = upscaleMode == UpscaleMode::Supersample;
        const std::string option      = larger ? "supersampling" : "upscale";
        if (wineScreen.width)
        {
            window = wineScreen;
        }
        else if (wine)
        {
            window = upscaleMode != UpscaleMode::Off && !onScreen ? wineWaylandOutput(pCreateInfo->imageExtent) : VkExtent2D{0, 0};
        }
        else if (haveCapabilities && window.width == 0xFFFFFFFF && !zink)
        {
            // native Wayland: the window has the size the game asks for, unless that is the one vkPost told it
            WaylandUpscale&  wayland = waylandUpscales[pCreateInfo->surface];
            const VkExtent2D asked   = pCreateInfo->imageExtent;
            const bool       took    = wayland.render.width && sameExtent(asked, wayland.render); // again, without asking
            const bool       takes   = wayland.told.width && sameExtent(asked, wayland.told) && !sameExtent(asked, wayland.window);
            if ((took || takes) && upscaleMode != UpscaleMode::Off)
            {
                wayland.render = asked;
                if (takes)
                    wayland.refusals = 0;
            }
            else
            {
                if (!sameExtent(asked, wayland.window))
                    wayland.refusals = 0; // the window was resized
                else if (wayland.told.width && upscaleMode != UpscaleMode::Off)
                    wayland.refusals++;
                else if (wayland.render.width && upscaleMode != UpscaleMode::Off)
                    wayland.refusals++; // it took the size, and goes back to the window's by itself
                wayland.window = asked;
                wayland.render = {0, 0};
            }
            wayland.told = {0, 0};
            window       = wayland.window;
            refused      = wayland.refusals >= 3;
        }
        if (upscaleMode != UpscaleMode::Off)
        {
            const VkExtent2D asked = pCreateInfo->imageExtent;
            const bool       native = capabilities.currentExtent.width == 0xFFFFFFFF;
            if (zink)
            {
                // vkPost's OpenGL library does it, before Zink gets the picture
                using Asked = int (*)();
                auto asks   = reinterpret_cast<Asked>(dlsym(RTLD_DEFAULT, "vkPostGlSupersamples"));
                scaledBefore = asks && asks();
                if (!scaledBefore)
                    upscaleError = option + ": OpenGL games need vkPost's OpenGL library for it, start them with vkpost %command% (without --zink)";
            }
            else if (!haveCapabilities)
            {
                upscaleError = option + ": the size of the window isn't known";
            }
            else if (onScreen)
            {
                upscaleError = "upscale: Proton scales the picture itself here, before vkPost gets it. Start the game with vkpost %command%, so that vkPost "
                               "does it (or with WINE_DISABLE_VULKAN_FULLSCREEN_HACK=1), and set renderResolution to the game's resolution";
            }
            else if (wine && !window.width)
            {
                upscaleError = "upscale: with Proton's native Wayland mode, set the game to fullscreen at a resolution lower than the screen's, and "
                               "renderResolution to the same (it renders at " + std::to_string(asked.width) + "x" + std::to_string(asked.height) + ")";
            }
            else if (native && !wine && !waylandUpscales[pCreateInfo->surface].render.width)
            {
                // the first swapchain of a native Wayland window (of this size): the game is asked for the next one
                if (refused)
                    upscaleError = option + ": the game renders at the size of its window whatever it is told (native Wayland)";
            }
            else
            {
                const VkExtent2D size = native ? asked : upscaleRenderSize(pConfig.get(), upscaleMode, window);
                if (size.width == window.width && size.height == window.height)
                {
                    // renderScale 1.0: nothing to upscale
                }
                else if (asked.width == size.width && asked.height == size.height && larger)
                {
                    supersampled                   = true;
                    modifiedCreateInfo.imageExtent = window;
                    Logger::info("supersampling: the game renders at " + std::to_string(size.width) + "x" + std::to_string(size.height) + ", scaled down to "
                                 + std::to_string(window.width) + "x" + std::to_string(window.height));
                }
                else if (asked.width == size.width && asked.height == size.height)
                {
                    upscaled                       = true;
                    modifiedCreateInfo.imageExtent = window;
                    modifiedCreateInfo.imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; // the last pass renders into it
                    Logger::info("upscale: the game renders at " + std::to_string(size.width) + "x" + std::to_string(size.height) + ", upscaled to "
                                 + std::to_string(window.width) + "x" + std::to_string(window.height));
                    static bool hinted = false;
                    if (!hinted && !wine && isD3d(pLogicalDevice))
                    {
                        hinted = true;
                        Logger::warn("upscale: DXVK and VKD3D-Proton games render at the resolution set in the game and scale it to their "
                                     "swapchain: set the game to fullscreen at " + std::to_string(size.width) + "x" + std::to_string(size.height)
                                     + " (or renderResolution to the game's resolution), or it renders at full size anyway");
                    }
                }
                else
                {
                    upscaleError = option + ": the game didn't take the " + (larger ? "larger" : "smaller") + " size (it asked for " + std::to_string(asked.width) + "x"
                                   + std::to_string(asked.height) + ", not " + std::to_string(size.width) + "x" + std::to_string(size.height) + ")";
                }
            }
            if (!upscaleError.empty())
                Logger::warn(upscaleError);
        }

        // frames presented in between: an image more for each that vkPost holds while the game holds its own, and vsync for
        // black frames and the CRT beam simulator (each subframe for one refresh)
        const PresentationMode presentation = configuredPresentation(pConfig.get());
        if (presentation.kind != PresentationMode::None)
        {
            modifiedCreateInfo.minImageCount += presentation.extraFrames;
            if (haveCapabilities && capabilities.maxImageCount > 0)
                modifiedCreateInfo.minImageCount = std::min(modifiedCreateInfo.minImageCount, capabilities.maxImageCount);
            if (presentation.kind != PresentationMode::FrameGeneration)
                modifiedCreateInfo.presentMode = VK_PRESENT_MODE_FIFO_KHR;
            Logger::info(presentation.name() + " (" + presentation.rate() + " the game's frames)");
        }

        Logger::debug("format " + std::to_string(modifiedCreateInfo.imageFormat));

        // Auto HDR: an HDR swapchain for the game's SDR one. The game gets images of its format as always, the last pass
        // of the effects writes the HDR images (no mutable format, the application's list of view formats taken out of
        // the chain for the call).
        VkFormat        hdrFormat     = VK_FORMAT_UNDEFINED;
        VkColorSpaceKHR hdrColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        int             hdrAvailable  = chooseAutoHdr(pLogicalDevice, pCreateInfo, hdrFormat, hdrColorSpace);
        if (autoHdrFailed)
            hdrAvailable = 0;
        int             autoHdr       = autoHdrConfigured() ? hdrAvailable : 0;
        VkResult        result        = VK_ERROR_INITIALIZATION_FAILED;
        if (autoHdr)
        {
            VkSwapchainCreateInfoKHR hdrInfo = modifiedCreateInfo;
            hdrInfo.pNext                    = pCreateInfo->pNext;
            hdrInfo.imageFormat              = hdrFormat;
            hdrInfo.imageColorSpace          = hdrColorSpace;
            hdrInfo.flags &= ~VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
            hdrInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (canReadBack ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
            // the structure before the format list points past it while the swapchain is created
            VkBaseOutStructure* before = reinterpret_cast<VkBaseOutStructure*>(&hdrInfo);
            VkBaseOutStructure* list   = nullptr;
            for (auto node = reinterpret_cast<VkBaseOutStructure*>(const_cast<void*>(hdrInfo.pNext)); node; before = node, node = node->pNext)
            {
                if (node->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)
                {
                    list = node;
                    break;
                }
            }
            if (list)
                before->pNext = list->pNext;
            result = pLogicalDevice->vkd.CreateSwapchainKHR(device, &hdrInfo, pAllocator, pSwapchain);
            if (list)
                before->pNext = list;
            if (result == VK_SUCCESS)
            {
                modifiedCreateInfo = hdrInfo;
                modifiedCreateInfo.pNext = nullptr;
                Logger::info(std::string("autohdr: the window gets an HDR swapchain (") + (autoHdr == 1 ? "HDR10" : "scRGB")
                             + ") for the game's SDR picture");
                setAutoHdrMetadata(pLogicalDevice, *pSwapchain, autoHdr);
            }
            else
            {
                Logger::warn("autohdr: an HDR swapchain could not be created (" + std::to_string(result) + "), the picture stays SDR");
                autoHdr      = 0;
                hdrAvailable = 0; // not again for this one
            }
        }
        if (!autoHdr)
        {
            result = contained([&]() { return pLogicalDevice->vkd.CreateSwapchainKHR(device, &modifiedCreateInfo, pAllocator, pSwapchain); },
                               [](const std::string& what) {
                                   turnOff("creating the swapchain", what);
                                   return VK_ERROR_INITIALIZATION_FAILED;
                               });
        }
        if (result == VK_ERROR_INITIALIZATION_FAILED || result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY
            || result == VK_ERROR_FORMAT_NOT_SUPPORTED || result == VK_ERROR_FEATURE_NOT_PRESENT || result == VK_ERROR_UNKNOWN)
        {
            // maybe because of what vkPost changed: exactly as the game asked for it, without effects (the old swapchain
            // is retired by the first try)
            VkSwapchainCreateInfoKHR plainInfo = *pCreateInfo;
            plainInfo.oldSwapchain             = VK_NULL_HANDLE;
            const VkResult plain               = pLogicalDevice->vkd.CreateSwapchainKHR(device, &plainInfo, pAllocator, pSwapchain);
            if (plain == VK_SUCCESS)
                Logger::err("the driver refused the swapchain with vkPost's changes (VkResult " + std::to_string(result)
                            + "), the game gets it as it asked for it, without effects");
            return plain;
        }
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
        pLogicalSwapchain->gameExtent                                = pCreateInfo->imageExtent;
        pLogicalSwapchain->outputExtent                              = modifiedCreateInfo.imageExtent;
        pLogicalSwapchain->imageExtent                               = supersampled ? pLogicalSwapchain->outputExtent : pCreateInfo->imageExtent;
        pLogicalSwapchain->swapchainCreateInfo.imageExtent           = pLogicalSwapchain->imageExtent;
        pLogicalSwapchain->upscaled                                  = upscaled;
        pLogicalSwapchain->supersampled                              = supersampled;
        pLogicalSwapchain->upscaleError                              = upscaleError;
        pLogicalSwapchain->scaledBefore                              = scaledBefore;
        pLogicalSwapchain->protonScaled                              = onScreen || (inWine() && !inWineWayland());
        pLogicalSwapchain->presentation                              = presentation;
        pLogicalSwapchain->presentMode                               = modifiedCreateInfo.presentMode;
        pLogicalSwapchain->format                                    = pCreateInfo->imageFormat;
        pLogicalSwapchain->autoHdr                                   = autoHdr;
        pLogicalSwapchain->hdrAvailable                              = hdrAvailable != 0;
        pLogicalSwapchain->outputFormat                              = modifiedCreateInfo.imageFormat;
        pLogicalSwapchain->outputColorSpace                          = modifiedCreateInfo.imageColorSpace;
        pLogicalSwapchain->mutableFormat                             = useMutableFormat;
        pLogicalSwapchain->canReadBack                               = canReadBack;
        pLogicalSwapchain->imageCount                                = 0;
        // without vkPost the game can only have the swapchain's own images if they are what it asked for
        pLogicalSwapchain->plainImagesFit = !autoHdr && !upscaled && !supersampled && (pCreateInfo->imageUsage & ~modifiedCreateInfo.imageUsage) == 0;
        auto x11Window                                               = x11Windows.find(pCreateInfo->surface);
        pLogicalSwapchain->x11Window                                 = x11Window != x11Windows.end() ? x11Window->second : 0;

        swapchainMap[*pSwapchain] = pLogicalSwapchain;
        newestSwapchain           = *pSwapchain;

        // the record of this run
        RunRecord& record = runRecord();
        record.set("gpu", pLogicalDevice->gpuName);
        record.set("driver", pLogicalDevice->driverName);
        const bool onZink = pLogicalDevice->instance != VK_NULL_HANDLE && zinkInstances.count(GetKey(pLogicalDevice->instance));
        const bool onD3d  = pLogicalDevice->instance != VK_NULL_HANDLE && d3dInstances.count(GetKey(pLogicalDevice->instance));
        record.set("through", onZink ? "Zink (OpenGL)" : onD3d ? "DXVK or VKD3D-Proton (DirectX)" : "");
        record.set("window",
                   std::to_string(pLogicalSwapchain->outputExtent.width) + "x" + std::to_string(pLogicalSwapchain->outputExtent.height) + " "
                       + (waylandSurfaces.count(pCreateInfo->surface)       ? "Wayland"
                          : x11Windows.count(pCreateInfo->surface)          ? "X11"
                                                                            : "")
                       + (pLogicalSwapchain->outputColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ? "" : " HDR"));
        record.write();

        return result;
    }

    // the images the game renders to and everything of the effects, with the first vkGetSwapchainImagesKHR
    void buildSwapchain(LogicalSwapchain* pLogicalSwapchain, VkSwapchainKHR swapchain)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        VkDevice       device         = pLogicalDevice->device;

        VkResult result = pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &pLogicalSwapchain->imageCount, nullptr);
        ASSERT_VULKAN(result);
        pLogicalSwapchain->images.resize(pLogicalSwapchain->imageCount);
        result = pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &pLogicalSwapchain->imageCount, pLogicalSwapchain->images.data());
        ASSERT_VULKAN(result);

        // with supersampling: the larger images the application renders into, and vkPost scales down into the ones below
        if (pLogicalSwapchain->supersampled)
        {
            VkSwapchainCreateInfoKHR info   = pLogicalSwapchain->swapchainCreateInfo;
            info.imageExtent                = pLogicalSwapchain->gameExtent;
            pLogicalSwapchain->gameImages   = createFakeSwapchainImages(pLogicalDevice, info, pLogicalSwapchain->imageCount, pLogicalSwapchain->gameImageMemory);
        }

        // the images the application renders into
        pLogicalSwapchain->fakeImages = createFakeSwapchainImages(
            pLogicalDevice, pLogicalSwapchain->swapchainCreateInfo, pLogicalSwapchain->imageCount, pLogicalSwapchain->fakeImageMemory);
        Logger::debug("created fake swapchain images");

        pLogicalSwapchain->semaphores     = createSemaphores(pLogicalDevice, pLogicalSwapchain->imageCount);
        pLogicalSwapchain->fences         = createFences(pLogicalDevice, pLogicalSwapchain->imageCount, false);
        pLogicalSwapchain->fenceSubmitted = std::vector<bool>(pLogicalSwapchain->imageCount, false);
        Logger::debug("created semaphores and fences");

        // with Auto HDR and upscaling: the images Auto HDR's pass writes at the game's size, in the window's format
        if (pLogicalSwapchain->upscaled && pLogicalSwapchain->autoHdr)
        {
            VkSwapchainCreateInfoKHR info        = pLogicalSwapchain->swapchainCreateInfo;
            info.imageFormat                     = pLogicalSwapchain->outputFormat;
            info.imageUsage                      = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            pLogicalSwapchain->upscaleInputs     = createFakeSwapchainImages(pLogicalDevice, info, pLogicalSwapchain->imageCount, pLogicalSwapchain->upscaleInputMemory);
        }

        // the frames presented in between: the picture their passes read, frame generation's frames, the command buffers
        const PresentationMode& presentation = pLogicalSwapchain->presentation;
        if (presentation.kind == PresentationMode::CrtBeam || presentation.kind == PresentationMode::FrameGeneration)
        {
            VkSwapchainCreateInfoKHR info     = pLogicalSwapchain->swapchainCreateInfo;
            info.imageFormat                  = pLogicalSwapchain->outputFormat;
            info.imageExtent                  = pLogicalSwapchain->outputExtent;
            info.imageUsage                   = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            pLogicalSwapchain->presentSource  = createFakeSwapchainImages(pLogicalDevice, info, pLogicalSwapchain->imageCount, pLogicalSwapchain->presentSourceMemory);
            if (presentation.kind == PresentationMode::FrameGeneration)
                pLogicalSwapchain->generatedImages = createFakeSwapchainImages(
                    pLogicalDevice, info, pLogicalSwapchain->imageCount * presentation.extraFrames, pLogicalSwapchain->generatedMemory);
        }
        if (presentation.kind != PresentationMode::None)
        {
            const uint32_t slots = presentation.extraFrames * 3;
            std::vector<VkCommandBuffer> commandBuffers = allocateCommandBuffer(pLogicalDevice, slots);
            for (uint32_t i = 0; i < slots; i++)
            {
                LogicalSwapchain::ExtraSlot slot;
                slot.commandBuffer          = commandBuffers[i];
                VkFenceCreateInfo fenceInfo = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
                result                      = pLogicalDevice->vkd.CreateFence(pLogicalDevice->device, &fenceInfo, nullptr, &slot.fence);
                ASSERT_VULKAN(result);
                VkSemaphoreCreateInfo semaphoreInfo = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
                result                              = pLogicalDevice->vkd.CreateSemaphore(pLogicalDevice->device, &semaphoreInfo, nullptr, &slot.acquired);
                ASSERT_VULKAN(result);
                pLogicalSwapchain->extraSlots.push_back(slot);
            }
        }

        buildEffectChain(pLogicalSwapchain);

        // used while effects are toggled off: a copy, or with Auto HDR the game's SDR picture in the HDR swapchain
        if (pLogicalSwapchain->upscaled)
            pLogicalSwapchain->defaultTransfer =
                pLogicalSwapchain->autoHdr
                    ? createUpscale(pLogicalSwapchain, configuredUpscale(isWindowsGame(pLogicalDevice)), pLogicalSwapchain->upscaleInputs, createAutoHdrPass(pLogicalSwapchain, 0, false), true)
                    : createUpscale(pLogicalSwapchain, configuredUpscale(isWindowsGame(pLogicalDevice)), pLogicalSwapchain->fakeImages, nullptr, true);
        else if (pLogicalSwapchain->autoHdr)
            pLogicalSwapchain->defaultTransfer = createAutoHdrPass(pLogicalSwapchain, 0, false, nullptr, true);
        else
            pLogicalSwapchain->defaultTransfer = std::make_shared<TransferEffect>(pLogicalDevice,
                                                                                  pLogicalSwapchain->format,
                                                                                  pLogicalSwapchain->imageExtent,
                                                                                  pLogicalSwapchain->fakeImages,
                                                                                  pLogicalSwapchain->images,
                                                                                  pConfig.get());
        pLogicalSwapchain->commandBuffersNoEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);

        if (pLogicalSwapchain->supersampled)
            pLogicalSwapchain->defaultDownscale = createDownscale(pLogicalSwapchain);
        writeCommandBuffers(pLogicalDevice, {pLogicalSwapchain->defaultTransfer}, VK_NULL_HANDLE, pLogicalSwapchain->commandBuffersNoEffect,
                            VK_NULL_HANDLE, 0, true, pLogicalSwapchain->defaultDownscale);

        pLogicalSwapchain->overlay = std::make_unique<SwapchainOverlay>(pLogicalSwapchain, pLogicalSwapchain->canReadBack);
        if (!pLogicalSwapchain->overlay->supportsText())
        {
            Logger::info("on-screen messages, the before/after view and screenshots are not supported for swapchain format "
                         + std::to_string(pLogicalSwapchain->format));
        }
    }

    // The effects and their images are made when the game asks for its images. But when those can't be the swapchain's own (the
    // game renders at another size, or in SDR into an HDR swapchain) it's too late then to go on without them if that fails:
    // for these it's done right away, and if it fails the game gets a swapchain without what couldn't be set up.
    VkResult createWorkingSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSwapchainKHR* pSwapchain)
    {
        VkResult          result            = createSwapchain(device, pCreateInfo, pAllocator, pSwapchain);
        LogicalSwapchain* pLogicalSwapchain = result == VK_SUCCESS ? findSwapchain(*pSwapchain) : nullptr;
        if (!pLogicalSwapchain || pLogicalSwapchain->plainImagesFit)
            return result;
        std::string why;
        const bool  built = contained(
            [&]() {
                buildSwapchain(pLogicalSwapchain, *pSwapchain);
                return true;
            },
            [&](const std::string& what) {
                why = what;
                return false;
            });
        if (built)
            return result;

        const bool       scaled = pLogicalSwapchain->upscaled || pLogicalSwapchain->supersampled;
        const VkExtent2D window = pLogicalSwapchain->outputExtent;
        if (scaled)
        {
            failedScaling    = scalingSettings();
            failedScalingWhy = std::string(pLogicalSwapchain->supersampled ? "supersampling" : "upscale") + ": rendering at "
                               + std::to_string(pLogicalSwapchain->gameExtent.width) + "x" + std::to_string(pLogicalSwapchain->gameExtent.height)
                               + " couldn't be set up, maybe there isn't enough graphics memory (" + why + ")";
            Logger::err(failedScalingWhy);
            if (control.initialized) // (at the start the errors of the effects are shown, with this one)
                notify(failedScalingWhy, true);
        }
        if (pLogicalSwapchain->autoHdr)
        {
            autoHdrFailed = true;
            Logger::err("autohdr couldn't be set up: " + why);
        }
        if (crashHappened() || (!scaled && !pLogicalSwapchain->autoHdr))
            turnOff("setting up the effects", why);
        discard(swapchainMap[*pSwapchain]);
        swapchainMap.erase(*pSwapchain);
        LogicalDevice* pLogicalDevice = findDevice(GetKey(device));
        pLogicalDevice->vkd.DestroySwapchainKHR(device, *pSwapchain, pAllocator);
        *pSwapchain = VK_NULL_HANDLE;

        // of the size the game asked for (it was told that it's the window's), until it makes one of the window's own size
        VkSwapchainCreateInfoKHR again = *pCreateInfo;
        again.oldSwapchain             = VK_NULL_HANDLE; // the first try retired it
        result                         = createSwapchain(device, &again, pAllocator, pSwapchain);
        pLogicalSwapchain              = result == VK_SUCCESS ? findSwapchain(*pSwapchain) : nullptr;
        if (pLogicalSwapchain && scaled)
        {
            pLogicalSwapchain->wrongSize = true;
            auto wayland                 = waylandUpscales.find(pCreateInfo->surface);
            if (wayland != waylandUpscales.end())
                wayland->second.window = window;
        }
        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateSwapchainKHR(VkDevice                        device,
                                                             const VkSwapchainCreateInfoKHR* pCreateInfo,
                                                             const VkAllocationCallbacks*    pAllocator,
                                                             VkSwapchainKHR*                 pSwapchain)
    {
        scoped_lock    l(globalLock);
        VkSwapchainKHR made = VK_NULL_HANDLE;
        return caught(
            [&]() -> VkResult {
                const VkResult result = createWorkingSwapchain(device, pCreateInfo, pAllocator, &made);
                if (result == VK_SUCCESS)
                    *pSwapchain = made;
                return result;
            },
            [&](const std::string& what) -> VkResult {
                // exactly as the game asked for it, without effects
                turnOff("creating the swapchain", what);
                LogicalDevice*           pLogicalDevice = findDevice(GetKey(device));
                VkSwapchainCreateInfoKHR plain          = *pCreateInfo;
                if (made)
                {
                    auto known = swapchainMap.find(made);
                    if (known != swapchainMap.end())
                    {
                        discard(known->second);
                        swapchainMap.erase(known);
                    }
                    pLogicalDevice->vkd.DestroySwapchainKHR(device, made, pAllocator);
                    plain.oldSwapchain = VK_NULL_HANDLE; // the first try retired it
                }
                return pLogicalDevice->vkd.CreateSwapchainKHR(device, &plain, pAllocator, pSwapchain);
            });
    }

    // the images the application gets
    const std::vector<VkImage>& imagesOfGame(const LogicalSwapchain* pLogicalSwapchain)
    {
        return pLogicalSwapchain->supersampled ? pLogicalSwapchain->gameImages : pLogicalSwapchain->fakeImages;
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
            std::memcpy(pSwapchainImages, imagesOfGame(pLogicalSwapchain).data(), sizeof(VkImage) * (*pCount));
            return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
        }

        const bool built = contained(
            [&]() {
                buildSwapchain(pLogicalSwapchain, swapchain);
                return true;
            },
            [&](const std::string& what) {
                turnOff("setting up the effects", what);
                return false;
            });
        if (!built)
        {
            const bool plainImagesFit = pLogicalSwapchain->plainImagesFit;
            discard(swapchainMap[swapchain]);
            swapchainMap.erase(swapchain);
            // an HDR swapchain or one of another size isn't what the game can draw to
            return plainImagesFit ? pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, pCount, pSwapchainImages) : VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }

        *pCount = std::min<uint32_t>(*pCount, pLogicalSwapchain->imageCount);
        std::memcpy(pSwapchainImages, imagesOfGame(pLogicalSwapchain).data(), sizeof(VkImage) * (*pCount));
        return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
    }

    // Keys, presets, reload on config change and screenshot results. Runs at the start of every present.
    // Settings changed (the menu, `vkpost set`): the effects they belong to are built again, without reading the files
    void applySettings(LogicalDevice* pPresentDevice, VkQueue presentQueue)
    {
        bool                           all   = false;
        const std::vector<std::string> names = control.takeRebuild(all);
        const auto                     start = std::chrono::steady_clock::now();
        if (all)
        {
            control.applyConfig(pConfig.get());
            applyDepthCapture();
            std::vector<std::string> effectNames = getConfiguredEffects();
            const std::vector<std::string> errors = rebuildEffectChains(pPresentDevice, presentQueue, effectNames);
            if (!errors.empty())
                notify(chainSummary("settings applied: ", effectNames, errors), true);
        }
        else
        {
            for (auto& it : swapchainMap)
            {
                LogicalSwapchain* pLogicalSwapchain = it.second.get();
                if (pLogicalSwapchain->fakeImages.empty())
                    continue;
                if (!canUploadOn(pLogicalSwapchain->pLogicalDevice, pPresentDevice, presentQueue))
                {
                    pLogicalSwapchain->rebuildPending = true;
                    continue;
                }
                rebuildEffectsNamed(pLogicalSwapchain, presentQueue, names);
                for (const auto& error : pLogicalSwapchain->effectErrors)
                {
                    for (const auto& name : names)
                    {
                        if (error.rfind(name + ": ", 0) == 0)
                            control.menuMessage("failed: " + error);
                    }
                }
            }
        }
        Logger::info("settings applied in " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count())
                     + " ms");
    }

    void handleRuntimeControl(LogicalDevice* pLogicalDevice, VkQueue queue)
    {
        if (!control.initialized)
        {
            std::vector<std::string> errors;
            for (auto& it : swapchainMap)
            {
                for (const auto& error : it.second->effectErrors)
                {
                    if (std::find(errors.begin(), errors.end(), error) == errors.end())
                        errors.push_back(error);
                }
            }
            control.start(pConfig.get(), errors);
        }

        switch (control.update(pConfig.get()))
        {
            case RuntimeControl::Action::Reload: reloadConfig(pLogicalDevice, queue); break;
            case RuntimeControl::Action::NextPreset: nextPreset(pLogicalDevice, queue); break;
            case RuntimeControl::Action::Apply: applySettings(pLogicalDevice, queue); break;
            case RuntimeControl::Action::None: break;
        }

        control.reportScreenshots();
    }

    // The commands of extra frame e (0 is the first after or before the game's frame) of the game's frame in image
    // gameIndex, into the swapchain image index that vkPost acquired for it. With globalLock.
    void recordExtraFrame(LogicalSwapchain* pLogicalSwapchain, VkCommandBuffer commandBuffer, uint32_t gameIndex, uint32_t index, uint32_t e)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkResult result                    = pLogicalDevice->vkd.BeginCommandBuffer(commandBuffer, &beginInfo);
        ASSERT_VULKAN(result);

        // after the frame's own commands (the effects wrote what this reads)
        VkMemoryBarrier memoryBarrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memoryBarrier.srcAccessMask   = VK_ACCESS_MEMORY_WRITE_BIT;
        memoryBarrier.dstAccessMask   = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memoryBarrier, 0, nullptr, 0, nullptr);

        auto transition = [&](VkImage image, VkImageLayout from, VkImageLayout to) {
            VkImageMemoryBarrier barrier        = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask               = VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask               = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.oldLayout                   = from;
            barrier.newLayout                   = to;
            barrier.srcQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                       = image;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.layerCount = 1;
            pLogicalDevice->vkd.CmdPipelineBarrier(
                commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        };

        VkImage                 target = pLogicalSwapchain->images[index];
        VkImageSubresourceRange range  = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        switch (pLogicalSwapchain->presentation.kind)
        {
            case PresentationMode::BlackFrames:
            {
                transition(target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkClearColorValue black = {{0.0f, 0.0f, 0.0f, 1.0f}};
                pLogicalDevice->vkd.CmdClearColorImage(commandBuffer, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
                transition(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                break;
            }
            case PresentationMode::CrtBeam:
            {
                if (e + 1 < pLogicalSwapchain->subframePasses.size())
                    pLogicalSwapchain->subframePasses[e + 1]->applyIndices(gameIndex, index, commandBuffer);
                break;
            }
            case PresentationMode::FrameGeneration:
            {
                const size_t at = size_t(e) * pLogicalSwapchain->imageCount + gameIndex;
                if (at >= pLogicalSwapchain->generatedImages.size())
                    break;
                VkImage generated = pLogicalSwapchain->generatedImages[at];
                transition(generated, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                transition(target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageCopy copy    = {};
                copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.extent         = {pLogicalSwapchain->outputExtent.width, pLogicalSwapchain->outputExtent.height, 1};
                pLogicalDevice->vkd.CmdCopyImage(
                    commandBuffer, generated, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                transition(generated, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                transition(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
                break;
            }
            default: break;
        }
        result = pLogicalDevice->vkd.EndCommandBuffer(commandBuffer);
        ASSERT_VULKAN(result);
    }

    // Presents count frames of vkPost's own (black frames, CRT subframes, the generated frames) of the game's frame in
    // gameIndex, each in a swapchain image vkPost acquires, in the game's call of vkQueuePresentKHR (the swapchain is
    // the game's to use there) and without globalLock but to record them; spacingNs: the time after each (frame
    // generation without vsync). Returns the worst result.
    VkResult presentExtraFrames(
        LogicalDevice* pLogicalDevice, VkQueue queue, VkSwapchainKHR swapchain, uint32_t gameIndex, uint32_t count, uint64_t spacingNs = 0)
    {
        const uint64_t second = 1000000000ull;
        VkResult       worst  = VK_SUCCESS;
        for (uint32_t e = 0; e < count; e++)
        {
            LogicalSwapchain::ExtraSlot slot;
            size_t                      slotIndex = 0;
            {
                scoped_lock l(globalLock);
                LogicalSwapchain*           pLogicalSwapchain = findSwapchain(swapchain);
                if (!pLogicalSwapchain || pLogicalSwapchain->extraSlots.empty())
                    return worst;
                slotIndex = pLogicalSwapchain->nextExtraSlot++ % pLogicalSwapchain->extraSlots.size();
                slot      = pLogicalSwapchain->extraSlots[slotIndex];
            }
            // the slot's last frame is done (its command buffer and semaphore are free)
            if (pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &slot.fence, VK_TRUE, second) != VK_SUCCESS)
                return worst;
            uint32_t index    = 0;
            VkResult acquired = pLogicalDevice->vkd.AcquireNextImageKHR(pLogicalDevice->device, swapchain, second, slot.acquired, VK_NULL_HANDLE, &index);
            if (acquired == VK_TIMEOUT || acquired == VK_NOT_READY)
            {
                Logger::debug("no swapchain image for an extra frame");
                return worst;
            }
            if (acquired < 0)
                return acquired == VK_ERROR_OUT_OF_DATE_KHR ? VK_SUBOPTIMAL_KHR : acquired;
            if (acquired == VK_SUBOPTIMAL_KHR)
                worst = VK_SUBOPTIMAL_KHR;

            VkSemaphore presentSemaphore = VK_NULL_HANDLE;
            {
                scoped_lock l(globalLock);
                LogicalSwapchain*           pLogicalSwapchain = findSwapchain(swapchain);
                if (!pLogicalSwapchain || index >= pLogicalSwapchain->imageCount || slotIndex >= pLogicalSwapchain->extraSlots.size())
                    return worst;
                // our command pool can't reset single command buffers: a new one (the old one's submission is done)
                LogicalSwapchain::ExtraSlot& kept = pLogicalSwapchain->extraSlots[slotIndex];
                if (slot.commandBuffer != VK_NULL_HANDLE)
                    pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &slot.commandBuffer);
                kept.commandBuffer = VK_NULL_HANDLE;
                slot.commandBuffer = allocateCommandBuffer(pLogicalDevice, 1)[0];
                kept.commandBuffer = slot.commandBuffer;
                recordExtraFrame(pLogicalSwapchain, slot.commandBuffer, gameIndex, index, e);
                presentSemaphore                     = pLogicalSwapchain->semaphores[index];
                VkPipelineStageFlags waitStage       = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                VkSubmitInfo         submitInfo      = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submitInfo.waitSemaphoreCount        = 1;
                submitInfo.pWaitSemaphores           = &slot.acquired;
                submitInfo.pWaitDstStageMask         = &waitStage;
                submitInfo.commandBufferCount        = 1;
                submitInfo.pCommandBuffers           = &slot.commandBuffer;
                submitInfo.signalSemaphoreCount      = 1;
                submitInfo.pSignalSemaphores         = &presentSemaphore;
                // only now that nothing can fail before the submission: a fence that is waited for has to be signaled
                pLogicalDevice->vkd.ResetFences(pLogicalDevice->device, 1, &slot.fence);
                VkResult submitted = pLogicalDevice->vkd.QueueSubmit(queue, 1, &submitInfo, slot.fence);
                kept.submitted     = submitted == VK_SUCCESS;
                if (submitted != VK_SUCCESS)
                    return submitted;
            }
            VkPresentInfoKHR presentInfo   = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            presentInfo.waitSemaphoreCount = 1;
            presentInfo.pWaitSemaphores    = &presentSemaphore;
            presentInfo.swapchainCount     = 1;
            presentInfo.pSwapchains        = &swapchain;
            presentInfo.pImageIndices      = &index;
            VkResult presented             = pLogicalDevice->vkd.QueuePresentKHR(queue, &presentInfo);
            if (presented < 0)
                return presented == VK_ERROR_OUT_OF_DATE_KHR ? VK_SUBOPTIMAL_KHR : presented;
            if (presented == VK_SUBOPTIMAL_KHR)
                worst = VK_SUBOPTIMAL_KHR;
            if (spacingNs)
                std::this_thread::sleep_for(std::chrono::nanoseconds(spacingNs));
        }
        return worst;
    }

    // the refresh rate of the swapchain's screen for adaptive frame generation: refreshRate, else the monitor's (X11 and
    // XWayland: the one the window is on; Wayland: the fastest screen), else 60. With globalLock.
    double refreshRateFor(LogicalSwapchain* pLogicalSwapchain, uint64_t now)
    {
        const double configured = pConfig->getOption<float>("refreshRate", 0.0f);
        if (configured > 0.0)
            return std::clamp(configured, 24.0, 1000.0);
        if (pLogicalSwapchain->refreshHz > 0.0 && now - pLogicalSwapchain->refreshCheckNs < 10000000000ull)
            return pLogicalSwapchain->refreshHz;
        pLogicalSwapchain->refreshCheckNs = now;
        double found                      = 0.0;
#if VKPOST_XCB
        if (pLogicalSwapchain->x11Window)
            found = x11::refreshRateOf(pLogicalSwapchain->x11Window);
#endif
#if VKPOST_WAYLAND
        if (found <= 0.0)
            found = waylandRefreshRate();
#endif
        if (found <= 0.0)
        {
            static bool told = false;
            if (!told)
                Logger::info("frame generation: the screen's refresh rate is unknown, 60 Hz is taken (refreshRate = 144 sets it)");
            told = true;
            found = 60.0;
        }
        if (std::fabs(found - pLogicalSwapchain->refreshHz) > 0.5)
            Logger::info("frame generation: the screen shows " + std::to_string(int(std::lround(found))) + " frames a second");
        pLogicalSwapchain->refreshHz = found;
        return found;
    }

    // depthCapture, see below
    void updateDepth(LogicalSwapchain* pLogicalSwapchain);
    bool depthBarriers(LogicalSwapchain* pLogicalSwapchain, uint32_t index, VkCommandBuffer& before, VkCommandBuffer& after);

    // how far a present got when something in it fails
    struct PresentProgress
    {
        std::vector<VkSemaphore> semaphores; // what the present waits for, once submitted
        bool                     submitted = false;
        bool                     presented = false;
        VkResult                 result    = VK_SUCCESS;
        VkExtent2D               wineWindow   = {0, 0}; // for wineWindowFrame(): the game's picture
        bool                     wineOnScreen = false;
    };

    // vkPost's work of a frame and the present, with the effects
    VkResult presentFrame(VkQueue queue, const VkPresentInfoKHR* pPresentInfo, PresentProgress& progress)
    {
        std::unique_lock<OwnedMutex> lock(globalLock);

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

        control.setWindow(logicalSwapchains[0]->x11Window, logicalSwapchains[0]->outputExtent.width, logicalSwapchains[0]->outputExtent.height);
        if (protonFilterWanted && pLogicalDevice->instance != VK_NULL_HANDLE && !zinkInstances.count(GetKey(pLogicalDevice->instance)))
        {
            progress.wineWindow   = logicalSwapchains[0]->gameExtent;
            progress.wineOnScreen = logicalSwapchains[0]->protonScaled;
        }
        handleRuntimeControl(pLogicalDevice, queue);

#if VKPOST_XCB
        // a window that moved to a monitor with another screen profile gets its effects again, looked at every 2 s
        for (LogicalSwapchain* pLogicalSwapchain : logicalSwapchains)
        {
            const uint64_t now = nowNs();
            if (!pLogicalSwapchain->x11Window || now - pLogicalSwapchain->monitorCheckNs < 2000000000ull)
                continue;
            pLogicalSwapchain->monitorCheckNs = now;
            const std::string monitor         = x11::monitorOf(pLogicalSwapchain->x11Window);
            if (!monitor.empty() && monitor != pLogicalSwapchain->monitor
                && screenProfileFile(pConfig.get(), monitor) != screenProfileFile(pConfig.get(), pLogicalSwapchain->monitor))
            {
                Logger::info("the window is on " + monitor + " now, with another screen profile");
                pLogicalSwapchain->rebuildPending = true;
            }
        }
#endif

        // the config changed while another device or queue family presented
        for (LogicalSwapchain* pLogicalSwapchain : logicalSwapchains)
        {
            if (pLogicalSwapchain->rebuildPending)
            {
                rebuildEffectChain(pLogicalSwapchain,
                                   canUploadOn(pLogicalSwapchain->pLogicalDevice, pLogicalDevice, queue) ? queue
                                                                                                        : pLogicalSwapchain->pLogicalDevice->queue);
            }
        }

        // the performance mode, by the frame rate of the first window
        control.updatePerformance(nowNs());
        for (LogicalSwapchain* pLogicalSwapchain : logicalSwapchains)
            leaveOutEffects(pLogicalSwapchain);

        // the depth buffer the effects read this frame (depthCapture), once per device
        for (size_t i = 0; i < logicalSwapchains.size(); i++)
        {
            const bool first = std::none_of(logicalSwapchains.begin(), logicalSwapchains.begin() + i, [&](LogicalSwapchain* other) {
                return other->pLogicalDevice == logicalSwapchains[i]->pLogicalDevice;
            });
            if (first)
                updateDepth(logicalSwapchains[i]);
        }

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
        LogicalSwapchain*            screenshotSwapchain = nullptr;
        for (size_t i = 0; i < logicalSwapchains.size(); i++)
        {
            LogicalSwapchain* pLogicalSwapchain = logicalSwapchains[i];
            uint32_t          index             = imageIndices[i];

            // usually already signaled: the presentation engine released the image, so our last submission for it is done
            if (pLogicalSwapchain->fenceSubmitted[index])
            {
                VkResult result =
                    pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &pLogicalSwapchain->fences[index], VK_TRUE, UINT64_MAX);
                ASSERT_VULKAN(result);
            }

            const bool effectsActive = control.effectsActive();
            // Auto HDR's pass draws the left part of the split view itself (the overlay's copy can't: another format)
            if (pLogicalSwapchain->autoHdrPass)
                pLogicalSwapchain->autoHdrPass->setSplit(control.splitView && effectsActive ? std::clamp(control.splitPosition, 0.0f, 1.0f) : -1.0f);

            // only now the per-image data (e.g. ReShade uniforms) of this image index isn't read by the GPU anymore
            for (auto& effect : pLogicalSwapchain->effects)
            {
                effect->updateEffect(index);
            }

            // RetroArch shaders record their commands for each frame
            if (effectsActive
                && std::any_of(pLogicalSwapchain->effects.begin(), pLogicalSwapchain->effects.end(), [](const auto& e) { return e->recordsEveryFrame(); }))
            {
                rerecordEffectCommandBuffer(pLogicalSwapchain, index);
            }
            if (i == 0 && control.wantsTimings())
            {
                readEffectTimes(pLogicalSwapchain, index, effectsActive);
            }

            // one-time work of effects that haven't run yet (ReShade techniques that only fill textures), before the effects
            VkCommandBuffer setupCommands = VK_NULL_HANDLE;
            if (effectsActive
                && std::any_of(pLogicalSwapchain->effects.begin(), pLogicalSwapchain->effects.end(), [](const auto& e) { return e->needsSetup(); }))
            {
                if (pLogicalSwapchain->setupCommandBuffer != VK_NULL_HANDLE)
                {
                    pLogicalSwapchain->waitForSubmissions(); // the previous one-time work may still run
                    pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &pLogicalSwapchain->setupCommandBuffer);
                    pLogicalSwapchain->setupCommandBuffer = VK_NULL_HANDLE;
                }
                setupCommands = allocateCommandBuffer(pLogicalDevice, 1)[0];
                VkCommandBufferBeginInfo beginInfo = {};
                beginInfo.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                beginInfo.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                VkResult result                    = pLogicalDevice->vkd.BeginCommandBuffer(setupCommands, &beginInfo);
                ASSERT_VULKAN(result);
                for (auto& effect : pLogicalSwapchain->effects)
                {
                    if (effect->needsSetup())
                    {
                        effect->recordSetup(index, setupCommands);
                    }
                }
                result = pLogicalDevice->vkd.EndCommandBuffer(setupCommands);
                ASSERT_VULKAN(result);
                pLogicalSwapchain->setupCommandBuffer = setupCommands;
            }

            if (index < pLogicalSwapchain->timestampsPending.size())
            {
                pLogicalSwapchain->timestampsPending[index] = effectsActive && pLogicalSwapchain->timestampPool != VK_NULL_HANDLE;
            }

            // the depth buffer readable for the effects (and their one-time work) and given back after them
            VkCommandBuffer depthBefore = VK_NULL_HANDLE;
            VkCommandBuffer depthAfter  = VK_NULL_HANDLE;
            const bool      readsDepth  = effectsActive && depthBarriers(pLogicalSwapchain, index, depthBefore, depthAfter);
            if (readsDepth)
            {
                commandBuffers.push_back(depthBefore);
            }
            if (setupCommands != VK_NULL_HANDLE)
            {
                commandBuffers.push_back(setupCommands);
            }
            commandBuffers.push_back(effectsActive ? pLogicalSwapchain->commandBuffersEffect[index]
                                                   : pLogicalSwapchain->commandBuffersNoEffect[index]);
            if (readsDepth)
            {
                commandBuffers.push_back(depthAfter);
            }
            presentSemaphores.push_back(pLogicalSwapchain->semaphores[index]);
            fences.push_back(pLogicalSwapchain->fences[index]);

            // messages, before/after view and screenshots, after the effects
            if (pLogicalSwapchain->overlay)
            {
                OverlayFrame frame;
                frame.message  = control.visibleMessage();
                frame.pointer  = control.pointer.drawn;
                frame.pointerX = control.pointer.x;
                frame.pointerY = control.pointer.y;
                frame.position = control.osdPosition;
                frame.scale    = control.osdScale;
                frame.split    = control.splitView && effectsActive;
                frame.splitAt  = control.splitPosition;
                if (control.hdrCalibration)
                {
                    frame.calibration     = control.hdrCalibration;
                    frame.calibrationNits = control.hdrCalibration == 1 ? control.hdrScreenPeak : control.hdrScreenPaperWhite;
                    if (!pLogicalSwapchain->overlay->supportsCalibration() && !pLogicalSwapchain->calibrationTold)
                    {
                        pLogicalSwapchain->calibrationTold = true;
                        control.menuMessage("the HDR calibration needs an HDR picture: an HDR game, or autohdr in the effects");
                        notify("hdrCalibration: needs an HDR game, or autohdr in the effects", true);
                    }
                }
                else
                {
                    pLogicalSwapchain->calibrationTold = false;
                }
                if (control.screenshotRequested && !screenshotSwapchain)
                {
                    if (pLogicalSwapchain->overlay->supportsScreenshots())
                    {
                        frame.screenshot         = true;
                        frame.screenshotOriginal = control.screenshotOriginal;
                        screenshotSwapchain      = pLogicalSwapchain;
                        // Auto HDR: the picture with the effects before its pass, in SDR like the original (an HDR frame
                        // saved as an SDR PNG would only show its highlights clipped)
                        if (pLogicalSwapchain->autoHdr)
                            frame.screenshotSource = effectsActive && index < pLogicalSwapchain->autoHdrInputs.size()
                                                         ? pLogicalSwapchain->autoHdrInputs[index]
                                                         : pLogicalSwapchain->fakeImages[index];
                    }
                    else
                    {
                        notify("screenshots are not supported for this swapchain", true);
                    }
                    control.screenshotRequested = false;
                }
                VkCommandBuffer overlayCommands = pLogicalSwapchain->overlay->record(index, frame);
                if (overlayCommands != VK_NULL_HANDLE)
                {
                    commandBuffers.push_back(overlayCommands);
                }
                else if (screenshotSwapchain == pLogicalSwapchain)
                {
                    screenshotSwapchain = nullptr; // couldn't be recorded, e.g. out of memory
                }
            }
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
        progress.semaphores             = presentSemaphores;

        // only now that nothing can fail before the submission: a fence that is waited for has to be signaled
        pLogicalDevice->vkd.ResetFences(pLogicalDevice->device, uint32_t(fences.size()), fences.data());
        for (size_t i = 0; i < logicalSwapchains.size(); i++)
            logicalSwapchains[i]->fenceSubmitted[imageIndices[i]] = true;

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
        progress.submitted = true;

        if (screenshotSwapchain)
        {
            // the copy is in this submission: wait for it (one frame of delay, only when a screenshot is taken)
            // and write the PNG on another thread
            vr = pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &fences[0], VK_TRUE, UINT64_MAX);
            std::vector<uint8_t> processed, original;
            if (vr == VK_SUCCESS && screenshotSwapchain->overlay->readScreenshot(processed, control.screenshotOriginal ? &original : nullptr))
            {
                // the screenshot is of the swapchain image, the original of the game's (another format with Auto HDR)
                const VkExtent2D  extent     = screenshotSwapchain->overlay->screenshotExtent();
                const VkExtent2D  gameSize   = screenshotSwapchain->imageExtent;
                const std::string base       = makeScreenshotPath(control.screenshotDir, pConfig->getAppName(), "");
                // with Auto HDR, the SDR picture before its pass (in the game's format), if it could be read
                const bool gameFormat = screenshotSwapchain->overlay->screenshotIsGameFormat();
                ScreenshotWriter::queue(std::move(processed),
                                        extent.width,
                                        extent.height,
                                        gameFormat ? screenshotSwapchain->format : screenshotSwapchain->outputFormat,
                                        gameFormat ? screenshotSwapchain->swapchainCreateInfo.imageColorSpace : screenshotSwapchain->outputColorSpace,
                                        base,
                                        control.screenshotOptions(false));
                if (!original.empty())
                {
                    std::string originalPath = base.substr(0, base.size() - 4) + "_original.png";
                    ScreenshotWriter::queue(std::move(original),
                                            gameSize.width,
                                            gameSize.height,
                                            screenshotSwapchain->format,
                                            screenshotSwapchain->swapchainCreateInfo.imageColorSpace,
                                            originalPath,
                                            control.screenshotOptions(true));
                }
            }
            if (vr != VK_SUCCESS)
            {
                return vr;
            }
        }

        VkPresentInfoKHR presentInfo   = *pPresentInfo;
        presentInfo.waitSemaphoreCount = presentSemaphores.size();
        presentInfo.pWaitSemaphores    = presentSemaphores.data();

        // maxFrameLatency: the game may start its next frame only once the GPU finished the frame of maxFrameLatency - 1
        // presents ago (1: this one), so that no frames wait in a queue and add input lag. Its fence signals once vkPost's
        // work for it is done, which waits for the game's; an image isn't presented again before as many frames as the
        // swapchain has images, so the fence is still that frame's
        VkFence latencyFence = VK_NULL_HANDLE;
        if (control.maxFrameLatency > 0 && !logicalSwapchains.empty())
        {
            LogicalSwapchain* first = logicalSwapchains[0];
            first->latencyImages.push_back(imageIndices[0]);
            const size_t frames = std::min<size_t>(size_t(control.maxFrameLatency), std::max<size_t>(first->imageCount - 1, 1));
            while (first->latencyImages.size() > frames)
                first->latencyImages.pop_front();
            if (first->latencyImages.size() == frames && first->fenceSubmitted[first->latencyImages.front()])
                latencyFence = first->fences[first->latencyImages.front()];
        }

        // the frames vkPost presents between the game's: one swapchain in the present, effects on, and our commands may run
        // on the present queue
        VkSwapchainKHR   extraSwapchain = VK_NULL_HANDLE;
        PresentationMode extraMode;
        uint32_t         gameIndex  = 0;
        uint64_t         halfFrame  = 0; // frame generation without vsync: the time between its frames and the game's
        uint32_t         extraCount = 0;
        // (frame generation: not on the frame of a screenshot, which is shown without a frame before it; none while the HDR
        // calibration's pattern is shown)
        if (logicalSwapchains.size() == 1 && pPresentInfo->swapchainCount == 1 && control.effectsActive() && !control.hdrCalibration
            && logicalSwapchains[0]->presentation.kind != PresentationMode::None && submitQueue == queue
            && !(screenshotSwapchain && logicalSwapchains[0]->presentation.kind == PresentationMode::FrameGeneration))
        {
            LogicalSwapchain* pLogicalSwapchain = logicalSwapchains[0];
            extraSwapchain                      = pPresentInfo->pSwapchains[0];
            extraMode                           = pLogicalSwapchain->presentation;
            gameIndex                           = imageIndices[0];
            const uint64_t now                  = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            pLogicalSwapchain->lastIntervalNs = 0.0;
            if (pLogicalSwapchain->lastPresentNs)
            {
                const double interval             = double(now - pLogicalSwapchain->lastPresentNs);
                pLogicalSwapchain->lastIntervalNs = interval;
                pLogicalSwapchain->frameNs = pLogicalSwapchain->frameNs > 0.0 ? 0.9 * pLogicalSwapchain->frameNs + 0.1 * interval : interval;
            }
            pLogicalSwapchain->lastPresentNs = now;
            const bool vsync = pLogicalSwapchain->presentMode == VK_PRESENT_MODE_FIFO_KHR || pLogicalSwapchain->presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR;
            extraCount       = extraMode.kind == PresentationMode::FrameGeneration ? pLogicalSwapchain->generatedFrames : extraMode.extraFrames;
            if (extraMode.kind == PresentationMode::FrameGeneration && !vsync)
                halfFrame = uint64_t(std::min(pLogicalSwapchain->frameNs / double(extraCount + 1), 50e6));
            // adaptive frame generation: the game's own time for a frame (the time between its presents without what vkPost's
            // presents took, the fps limiter's waits count as the game's) against the screen's refresh rate, looked at every
            // second; another number of frames builds its passes again
            if (extraMode.kind == PresentationMode::FrameGeneration && extraMode.adaptive && !control.limiter.background())
            {
                if (pLogicalSwapchain->lastIntervalNs > 0.0)
                {
                    const double game              = std::max(pLogicalSwapchain->lastIntervalNs - double(pLogicalSwapchain->ownPresentNs), 5e5);
                    pLogicalSwapchain->gameFrameNs = pLogicalSwapchain->gameFrameNs > 0.0 ? 0.9 * pLogicalSwapchain->gameFrameNs + 0.1 * game : game;
                }
                if (now - pLogicalSwapchain->adaptiveCheckNs > 1000000000ull && pLogicalSwapchain->gameFrameNs > 0.0)
                {
                    pLogicalSwapchain->adaptiveCheckNs = now;
                    const double   refresh             = refreshRateFor(pLogicalSwapchain, now);
                    const uint32_t current             = pLogicalSwapchain->generatedFrames + 1;
                    const uint32_t wanted = adaptiveFrameRate(pLogicalSwapchain->gameFrameNs, refresh, extraMode.extraFrames + 1, current);
                    Logger::debug("adaptive frame generation: the game's frame " + std::to_string(pLogicalSwapchain->gameFrameNs / 1e6) + " ms, "
                                  + std::to_string(refresh) + " Hz, " + std::to_string(current) + "x now, " + std::to_string(wanted) + "x fits");
                    if (wanted != current)
                    {
                        Logger::info("adaptive frame generation: " + std::to_string(wanted) + "x (the game makes "
                                     + std::to_string(int(std::lround(1e9 / pLogicalSwapchain->gameFrameNs))) + " frames a second, the screen shows "
                                     + std::to_string(int(std::lround(refresh))) + ")");
                        pLogicalSwapchain->adaptiveFrames = wanted;
                        pLogicalSwapchain->rebuildPending = true;
                    }
                }
            }
        }

        // vkQueuePresentKHR can block for a long time with vsync, don't keep other threads waiting meanwhile
        lock.unlock();

        // fpsLimit: the frame waits before it is shown (late) or the game before it renders the next one (early)
        // each window has its own pace (a present of several swapchains goes by the first)
        const bool     early  = control.limiter.early();
        const uint64_t window = pPresentInfo->swapchainCount ? uint64_t(pPresentInfo->pSwapchains[0]) : 0;
        if (!early)
            control.limiter.wait(window);
        // frame generation: its frame first, the game's half a frame later (with vsync, the next refresh)
        VkResult       extraResult = VK_SUCCESS;
        const uint64_t ownStart    = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (extraSwapchain != VK_NULL_HANDLE && extraMode.kind == PresentationMode::FrameGeneration && extraCount)
            extraResult = presentExtraFrames(pLogicalDevice, queue, extraSwapchain, gameIndex, extraCount, halfFrame);
        VkResult presented = pLogicalDevice->vkd.QueuePresentKHR(queue, &presentInfo);
        progress.presented = true;
        progress.result    = presented;
        // black frames and CRT subframes after the game's frame
        if (extraSwapchain != VK_NULL_HANDLE && extraMode.kind != PresentationMode::FrameGeneration && presented >= 0)
            extraResult = presentExtraFrames(pLogicalDevice, queue, extraSwapchain, gameIndex, extraCount);
        if (presented == VK_SUCCESS && extraResult != VK_SUCCESS)
            presented = extraResult;
        if (extraSwapchain != VK_NULL_HANDLE && extraMode.adaptive)
        {
            const uint64_t              ownEnd = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            scoped_lock relock(globalLock);
            if (LogicalSwapchain* pLogicalSwapchain = findSwapchain(extraSwapchain))
                pLogicalSwapchain->ownPresentNs = ownEnd - ownStart;
        }
        if (latencyFence != VK_NULL_HANDLE)
            pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &latencyFence, VK_TRUE, 1000000000);
        if (early)
            control.limiter.wait(window);
        // autohdr was turned on or off: the swapchain that fits is made when the game creates its swapchain again, which it
        // does for VK_SUBOPTIMAL_KHR (the frame was shown)
        if (presented == VK_SUCCESS)
        {
            // the swapchains are looked up again: another thread may have destroyed one meanwhile
            scoped_lock relock(globalLock);
            for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++)
            {
                LogicalSwapchain* pLogicalSwapchain = findSwapchain(pPresentInfo->pSwapchains[i]);
                if (pLogicalSwapchain && pLogicalSwapchain->recreateRequested)
                {
                    // the first time with a message; games that only make a new swapchain later (some only on
                    // VK_ERROR_OUT_OF_DATE_KHR, or after a while) are asked again after 120 frames or two seconds, and from
                    // the third time with VK_ERROR_OUT_OF_DATE_KHR (games like vkcube only make a new one for
                    // VK_SUBOPTIMAL_KHR when the window's size changed; the frame was shown all the same)
                    LogicalSwapchain& chain = *pLogicalSwapchain;
                    const auto        now   = std::chrono::steady_clock::now();
                    if (chain.recreateAsked == 0 && !chain.recreateMessage.empty())
                        notify(chain.recreateMessage);
                    if (chain.recreateAsked == 0 || ++chain.recreatePresents >= 120 || now - chain.recreateAskedAt >= std::chrono::seconds(2))
                    {
                        presented              = chain.recreateAsked >= 2 ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUBOPTIMAL_KHR;
                        chain.recreatePresents = 0;
                        chain.recreateAskedAt  = now;
                        chain.recreateAsked++;
                        if (presented == VK_ERROR_OUT_OF_DATE_KHR)
                            outOfDate = (uint64_t) pPresentInfo->pSwapchains[i];
                    }
                }
            }
        }
        return presented;
    }

    // The rest of a present that failed in presentFrame, and the presents after it: the game's picture as it is, with the
    // commands that were made along with the swapchain
    VkResult presentPlain(VkQueue queue, const VkPresentInfoKHR* pPresentInfo, PresentProgress& progress)
    {
        if (progress.presented)
            return progress.result;
        std::unique_lock<OwnedMutex> lock(globalLock);
        LogicalDevice*               pLogicalDevice = findDevice(GetKey(queue));
        if (!progress.submitted)
        {
            std::vector<VkCommandBuffer> commandBuffers;
            std::vector<VkSemaphore>     semaphores;
            std::vector<VkFence>         fences;
            for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++)
            {
                LogicalSwapchain* pLogicalSwapchain = findSwapchain(pPresentInfo->pSwapchains[i]);
                const uint32_t    index             = pPresentInfo->pImageIndices[i];
                if (!pLogicalSwapchain || index >= pLogicalSwapchain->commandBuffersNoEffect.size())
                    continue;
                // (a second at most after a crash, which may have been in the submission)
                if (pLogicalSwapchain->fenceSubmitted[index])
                    pLogicalDevice->vkd.WaitForFences(
                        pLogicalDevice->device, 1, &pLogicalSwapchain->fences[index], VK_TRUE, crashHappened() ? 1000000000ull : UINT64_MAX);
                commandBuffers.push_back(pLogicalSwapchain->commandBuffersNoEffect[index]);
                semaphores.push_back(pLogicalSwapchain->semaphores[index]);
                fences.push_back(pLogicalSwapchain->fences[index]);
                pLogicalSwapchain->fenceSubmitted[index] = true;
            }
            if (commandBuffers.empty())
            {
                lock.unlock();
                return pLogicalDevice->vkd.QueuePresentKHR(queue, pPresentInfo);
            }
            auto          family      = pLogicalDevice->queueFamilies.find(queue);
            const VkQueue submitQueue = family != pLogicalDevice->queueFamilies.end() && family->second == pLogicalDevice->queueFamilyIndex ? queue : pLogicalDevice->queue;
            const std::vector<VkPipelineStageFlags> waitStages(pPresentInfo->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            VkSubmitInfo                            submitInfo = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submitInfo.waitSemaphoreCount                      = pPresentInfo->waitSemaphoreCount;
            submitInfo.pWaitSemaphores                         = pPresentInfo->pWaitSemaphores;
            submitInfo.pWaitDstStageMask                       = waitStages.data();
            submitInfo.commandBufferCount                      = uint32_t(commandBuffers.size());
            submitInfo.pCommandBuffers                         = commandBuffers.data();
            submitInfo.signalSemaphoreCount                    = uint32_t(semaphores.size());
            submitInfo.pSignalSemaphores                       = semaphores.data();
            pLogicalDevice->vkd.ResetFences(pLogicalDevice->device, uint32_t(fences.size()), fences.data());
            VkResult result = pLogicalDevice->vkd.QueueSubmit(submitQueue, 1, &submitInfo, fences[0]);
            for (size_t i = 1; i < fences.size() && result == VK_SUCCESS; i++)
                result = pLogicalDevice->vkd.QueueSubmit(submitQueue, 0, nullptr, fences[i]);
            if (result != VK_SUCCESS)
                return result; // the device is lost: the game's to handle
            progress.semaphores = std::move(semaphores);
            progress.submitted  = true;
        }
        lock.unlock();

        VkPresentInfoKHR presentInfo   = *pPresentInfo;
        presentInfo.waitSemaphoreCount = uint32_t(progress.semaphores.size());
        presentInfo.pWaitSemaphores    = progress.semaphores.data();
        return pLogicalDevice->vkd.QueuePresentKHR(queue, &presentInfo);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
    {
        // a crash in the thread that writes the screenshots turns vkPost off as well
        if (crashHappened())
            turnedOff = true;

        PresentProgress progress;
        bool            plain  = turnedOff;
        VkResult        result = VK_SUCCESS;
        if (!plain)
            result = contained([&]() { return presentFrame(queue, pPresentInfo, progress); },
                               [&](const std::string& what) {
                                   globalLock.unlockIfMine();
                                   turnOff("presenting a frame", what);
                                   plain = true;
                                   return VK_SUCCESS;
                               });
        if (plain)
            result = presentPlain(queue, pPresentInfo, progress);
        // (without the lock: Wine has locks of its own)
        if (progress.wineWindow.width && !plain)
            contained(
                [&]() {
                    if (const std::string message = wineWindowFrame(progress.wineWindow.width, progress.wineWindow.height, progress.wineOnScreen); !message.empty())
                    {
                        scoped_lock l(globalLock);
                        notify(message);
                    }
                },
                [](const std::string& what) { turnOff("looking at the game's window", what); });
        watchForEnd();
        return result;
    }

    // (without the lock: the game may wait here for an image)
    VKAPI_ATTR VkResult VKAPI_CALL vkPost_AcquireNextImageKHR(
        VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t* pImageIndex)
    {
        if (isOutOfDate(swapchain))
            return VK_ERROR_OUT_OF_DATE_KHR;
        return findHookDevice(GetKey(device))->vkd.AcquireNextImageKHR(device, swapchain, timeout, semaphore, fence, pImageIndex);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_AcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR* pAcquireInfo, uint32_t* pImageIndex)
    {
        if (isOutOfDate(pAcquireInfo->swapchain))
            return VK_ERROR_OUT_OF_DATE_KHR;
        return findHookDevice(GetKey(device))->vkd.AcquireNextImage2KHR(device, pAcquireInfo, pImageIndex);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* pAllocator)
    {
        if (!swapchain)
            return;
        isOutOfDate(swapchain); // (another one can get its number)

        scoped_lock l(globalLock);
        // we need to delete the infos of the oldswapchain

        Logger::trace("vkDestroySwapchainKHR " + convertToString(swapchain));
        LogicalSwapchain* pLogicalSwapchain = findSwapchain(swapchain);
        if (pLogicalSwapchain)
        {
            discard(swapchainMap[swapchain]);
            swapchainMap.erase(swapchain);
        }
        if (!crashHappened())
        {
            control.limiter.forget(uint64_t(swapchain));
            // no window left to show the menu in
            if (swapchainMap.empty())
                control.releaseInput();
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

    // The effects read another depth image (or none): waits until our command buffers don't use the old one anymore,
    // replaces our view of it and records the effect command buffers again. With globalLock.
    void setDepthImage(LogicalDevice* pLogicalDevice, const DepthTracker::Choice& choice)
    {
        for (auto& it : swapchainMap)
        {
            if (it.second->pLogicalDevice == pLogicalDevice)
                it.second->waitForSubmissions();
        }
        if (pLogicalDevice->depthImageView != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, pLogicalDevice->depthImageView, nullptr);
            pLogicalDevice->depthImageView = VK_NULL_HANDLE;
        }
        pLogicalDevice->depthImage  = choice.image;
        pLogicalDevice->depthFormat = choice.format;
        pLogicalDevice->depthLayout = choice.layout;
        if (choice.image != VK_NULL_HANDLE)
        {
            pLogicalDevice->depthImageView =
                createImageViews(pLogicalDevice, choice.format, {choice.image}, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT)[0];
            Logger::info("depth buffer: " + std::to_string(choice.extent.width) + "x" + std::to_string(choice.extent.height) + " "
                         + depthFormatName(choice.format) + ", used by " + std::to_string(choice.uses)
                         + " render passes in the last frame, left in " + layoutName(choice.layout));
        }
        else
        {
            Logger::info("depth buffer: none");
        }
        updateDepthForSwapchains(pLogicalDevice);
    }

    // depthBeforeClear: an image for the depth the game clears in the middle of a frame
    void createDepthCopy(LogicalDevice* pLogicalDevice, const DepthTracker::Choice& choice)
    {
        LogicalDevice::DepthCopy copy;
        // once: also when it fails, not again in every frame
        pLogicalDevice->depthCopies[choice.image] = copy;
        caught(
            [&]() {
                copy.image = createImages(pLogicalDevice,
                                          1,
                                          {choice.extent.width, choice.extent.height, 1},
                                          choice.format,
                                          VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                          copy.memory)[0];
                pLogicalDevice->depthCopies[choice.image] = copy;
                pLogicalDevice->depthTracker.setCopyImage(choice.image, copy.image);
                Logger::info("the game clears its depth buffer before the end of the frame: the effects get the depth from before that");
            },
            [&](const std::string& what) { Logger::warn("no copy of the depth buffer from before the game clears it: " + what); });
    }

    // When the game presents (with globalLock): the depth buffer the effects of this swapchain read, if they read one
    void updateDepth(LogicalSwapchain* pLogicalSwapchain)
    {
        if (!depthHooksEnabled)
            return;
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        // chosen also while depthCapture is off, so that the choice is ready when it is turned on
        DepthTracker::Choice choice = pLogicalDevice->depthTracker.choose(pLogicalSwapchain->gameExtent, depthCaptureOn && pLogicalSwapchain->usesDepth);
        if (!depthCaptureOn)
            choice = {};
        if (choice.needsCopy && !pLogicalDevice->depthCopies.count(choice.image))
            createDepthCopy(pLogicalDevice, choice);
        if (choice.copy != VK_NULL_HANDLE)
        {
            choice.image  = choice.copy;
            choice.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; // recordDepthCopy leaves it in that
        }
        if (choice.image != pLogicalDevice->depthImage)
            setDepthImage(pLogicalDevice, choice);
        pLogicalDevice->depthLayout = choice.layout;
    }

    // The command buffers of image index that make the depth buffer readable for the effects and give it back to the game,
    // recorded again if the depth buffer or the layout the game leaves it in changed; their last submission is done.
    // false: the effects don't read depth or there is no depth buffer.
    bool depthBarriers(LogicalSwapchain* pLogicalSwapchain, uint32_t index, VkCommandBuffer& before, VkCommandBuffer& after)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;
        if (!pLogicalSwapchain->usesDepth || pLogicalDevice->depthImageView == VK_NULL_HANDLE)
            return false;
        if (pLogicalSwapchain->depthCommandBuffers.empty())
        {
            pLogicalSwapchain->depthCommandBuffers = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount * 2);
            pLogicalSwapchain->depthRecorded.assign(pLogicalSwapchain->imageCount, {VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
        }
        before = pLogicalSwapchain->depthCommandBuffers[2 * index];
        after  = pLogicalSwapchain->depthCommandBuffers[2 * index + 1];
        const std::pair<VkImage, VkImageLayout> state = {pLogicalDevice->depthImage, pLogicalDevice->depthLayout};
        if (pLogicalSwapchain->depthRecorded[index] != state)
        {
            // recorded again: new ones (our command pool can't reset single command buffers), the old ones are done
            pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 2, &pLogicalSwapchain->depthCommandBuffers[2 * index]);
            std::vector<VkCommandBuffer> fresh               = allocateCommandBuffer(pLogicalDevice, 2);
            pLogicalSwapchain->depthCommandBuffers[2 * index]     = before = fresh[0];
            pLogicalSwapchain->depthCommandBuffers[2 * index + 1] = after  = fresh[1];
            recordDepthBarrier(pLogicalDevice, before, pLogicalDevice->depthImage, pLogicalDevice->depthFormat, pLogicalDevice->depthLayout, true);
            recordDepthBarrier(pLogicalDevice, after, pLogicalDevice->depthImage, pLogicalDevice->depthFormat, pLogicalDevice->depthLayout, false);
            pLogicalSwapchain->depthRecorded[index] = state;
        }
        return true;
    }

    // The depth hooks: they find the game's depth buffer (depth_tracker.hpp). Installed with depthCapture or
    // depthCaptureLive, see depthHooksEnabled.

    // The usage vkPost needs an image like this to have, 0 if it can't be a depth buffer the effects read: sampled, and
    // to copy from with depthBeforeClear. Everything that states the usage of such an image (memory requirements without
    // an image, imageless framebuffers) must state it too.
    VkImageUsageFlags depthUsage(LogicalDevice* pLogicalDevice, const VkImageCreateInfo& info)
    {
        if (!DepthTracker::isCandidate(info))
            return 0;
        VkFormatProperties properties = {};
        pLogicalDevice->vki.GetPhysicalDeviceFormatProperties(pLogicalDevice->physicalDevice, info.format, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
            return 0;
        return VK_IMAGE_USAGE_SAMPLED_BIT | (drawHooksEnabled ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    }

    // Records the copy of a depth image, before the command that ends what is in it. The image is back in its layout then.
    void recordDepthCopy(LogicalDevice* pLogicalDevice, VkCommandBuffer commandBuffer, const DepthTracker::Copy& copy)
    {
        // as for the effects: a game with separate layouts for depth and stencil may have the stencil in another one
        const bool               depthOnlyLayout = copy.layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL || copy.layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
        const VkImageAspectFlags stencil         = isStencilFormat(copy.format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0;

        VkImageMemoryBarrier barriers[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
        for (auto& barrier : barriers)
        {
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.subresourceRange    = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        }
        barriers[0].image = copy.image;
        if (!depthOnlyLayout)
            barriers[0].subresourceRange.aspectMask |= stencil;
        barriers[1].image = copy.target;
        barriers[1].subresourceRange.aspectMask |= stencil;

        const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        barriers[0].srcAccessMask      = VK_ACCESS_MEMORY_WRITE_BIT;
        barriers[0].dstAccessMask      = VK_ACCESS_TRANSFER_READ_BIT;
        barriers[0].oldLayout          = copy.layout;
        barriers[0].newLayout          = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        // what the last frame's copy had isn't needed, once the effects have read it
        barriers[1].srcAccessMask = 0;
        barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barriers[1].oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[1].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer, all, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

        VkImageCopy region    = {};
        region.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        region.extent         = {copy.extent.width, copy.extent.height, 1};
        pLogicalDevice->vkd.CmdCopyImage(commandBuffer,
                                         copy.image,
                                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         copy.target,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                         1,
                                         &region);

        barriers[0].srcAccessMask = 0;
        barriers[0].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        std::swap(barriers[0].oldLayout, barriers[0].newLayout);
        barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barriers[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
        barriers[1].oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[1].newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, all, 0, 0, nullptr, 0, nullptr, 2, barriers);
    }

    // What vkPost notes about the game's calls. An error in it is vkPost's own: it turns itself off, and the game's call is made
    template<typename F>
    void beside(F&& f)
    {
        caught([&]() { f(); }, [](const std::string& what) { turnOff("looking at one of the game's calls", what); });
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateImage(VkDevice                     device,
                                                      const VkImageCreateInfo*     pCreateInfo,
                                                      const VkAllocationCallbacks* pAllocator,
                                                      VkImage*                     pImage)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        if (const VkImageUsageFlags usage = depthUsage(pLogicalDevice, *pCreateInfo))
        {
            // the effects read it in shaders
            VkImageCreateInfo createInfo = *pCreateInfo;
            createInfo.usage |= usage;
            VkResult result = pLogicalDevice->vkd.CreateImage(device, &createInfo, pAllocator, pImage);
            if (result == VK_SUCCESS)
            {
                beside([&]() {
                    Logger::debug("depth image " + std::to_string(pCreateInfo->extent.width) + "x" + std::to_string(pCreateInfo->extent.height) + " "
                                  + depthFormatName(pCreateInfo->format));
                    pLogicalDevice->depthTracker.imageCreated(*pImage, createInfo);
                });
                return result;
            }
            if ((pCreateInfo->usage & usage) == usage)
                return result; // the same as the game's, its own error
            // the driver doesn't allow it for this image: as the game asked
        }
        return pLogicalDevice->vkd.CreateImage(device, pCreateInfo, pAllocator, pImage);
    }

    // memory requirements of an image before it is created (VKD3D-Proton): of the image vkPost will create
    template<typename Function>
    void deviceImageMemoryRequirements(LogicalDevice*                         pLogicalDevice,
                                       Function                               function,
                                       VkDevice                               device,
                                       const VkDeviceImageMemoryRequirements* pInfo,
                                       VkMemoryRequirements2*                 pMemoryRequirements)
    {
        if (const VkImageUsageFlags usage = pInfo->pCreateInfo ? depthUsage(pLogicalDevice, *pInfo->pCreateInfo) : 0)
        {
            VkImageCreateInfo createInfo = *pInfo->pCreateInfo;
            createInfo.usage |= usage;
            VkDeviceImageMemoryRequirements info = *pInfo;
            info.pCreateInfo                     = &createInfo;
            function(device, &info, pMemoryRequirements);
            return;
        }
        function(device, pInfo, pMemoryRequirements);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_GetDeviceImageMemoryRequirements(VkDevice                               device,
                                                                       const VkDeviceImageMemoryRequirements* pInfo,
                                                                       VkMemoryRequirements2*                 pMemoryRequirements)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        deviceImageMemoryRequirements(pLogicalDevice, pLogicalDevice->vkd.GetDeviceImageMemoryRequirements, device, pInfo, pMemoryRequirements);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_GetDeviceImageMemoryRequirementsKHR(VkDevice                               device,
                                                                          const VkDeviceImageMemoryRequirements* pInfo,
                                                                          VkMemoryRequirements2*                 pMemoryRequirements)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        deviceImageMemoryRequirements(pLogicalDevice, pLogicalDevice->vkd.GetDeviceImageMemoryRequirementsKHR, device, pInfo, pMemoryRequirements);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* pAllocator)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        if (image != VK_NULL_HANDLE && pLogicalDevice->depthTracker.follows(image))
            beside([&]() {
                // with globalLock: a present can't choose it at the same time
                scoped_lock l(globalLock);
                auto        copy = pLogicalDevice->depthCopies.find(image);
                const bool  hasCopy = copy != pLogicalDevice->depthCopies.end();
                if (pLogicalDevice->depthImage == image || (hasCopy && copy->second.image != VK_NULL_HANDLE && pLogicalDevice->depthImage == copy->second.image))
                {
                    // the effect command buffers may still read it, wait for them and stop using it first
                    setDepthImage(pLogicalDevice, {});
                }
                pLogicalDevice->depthTracker.imageDestroyed(image);
                if (hasCopy && !turnedOff)
                {
                    // the game's command buffers that copy the image are done, or it couldn't destroy it
                    pLogicalDevice->vkd.DestroyImage(device, copy->second.image, nullptr);
                    pLogicalDevice->vkd.FreeMemory(device, copy->second.memory, nullptr);
                    pLogicalDevice->depthCopies.erase(copy);
                }
            });
        pLogicalDevice->vkd.DestroyImage(device, image, pAllocator);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateImageView(VkDevice                     device,
                                                          const VkImageViewCreateInfo* pCreateInfo,
                                                          const VkAllocationCallbacks* pAllocator,
                                                          VkImageView*                 pView)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        VkResult       result         = pLogicalDevice->vkd.CreateImageView(device, pCreateInfo, pAllocator, pView);
        if (result == VK_SUCCESS)
            beside([&]() { pLogicalDevice->depthTracker.viewCreated(*pView, pCreateInfo->image); });
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks* pAllocator)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        if (imageView != VK_NULL_HANDLE)
            beside([&]() { pLogicalDevice->depthTracker.viewDestroyed(imageView); });
        pLogicalDevice->vkd.DestroyImageView(device, imageView, pAllocator);
    }

    // the layout each depth attachment ends in, and whether the depth is stored
    template<typename Attachment>
    void renderPassCreated(LogicalDevice* pLogicalDevice, VkRenderPass renderPass, const Attachment* pAttachments, uint32_t count)
    {
        std::vector<VkImageLayout>         finalLayouts(count, VK_IMAGE_LAYOUT_UNDEFINED);
        std::vector<bool>                  stored(count, false);
        std::vector<VkSampleCountFlagBits> samples(count, VK_SAMPLE_COUNT_1_BIT);
        std::vector<DepthTracker::DepthLoad> loads(count);
        bool                               anyDepth = false;
        for (uint32_t i = 0; i < count; i++)
        {
            samples[i] = pAttachments[i].samples;
            if (isDepthFormat(pAttachments[i].format))
            {
                finalLayouts[i] = pAttachments[i].finalLayout;
                stored[i]       = pAttachments[i].storeOp == VK_ATTACHMENT_STORE_OP_STORE;
                loads[i].loaded = pAttachments[i].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && pAttachments[i].initialLayout != VK_IMAGE_LAYOUT_UNDEFINED;
                loads[i].layout = pAttachments[i].initialLayout;
                anyDepth        = true;
            }
        }
        if (anyDepth)
            pLogicalDevice->depthTracker.renderPassCreated(renderPass, std::move(finalLayouts), std::move(stored), std::move(samples), std::move(loads));
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateRenderPass(VkDevice                      device,
                                                           const VkRenderPassCreateInfo* pCreateInfo,
                                                           const VkAllocationCallbacks*  pAllocator,
                                                           VkRenderPass*                 pRenderPass)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        VkResult       result         = pLogicalDevice->vkd.CreateRenderPass(device, pCreateInfo, pAllocator, pRenderPass);
        if (result == VK_SUCCESS)
            beside([&]() { renderPassCreated(pLogicalDevice, *pRenderPass, pCreateInfo->pAttachments, pCreateInfo->attachmentCount); });
        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateRenderPass2(VkDevice                       device,
                                                            const VkRenderPassCreateInfo2* pCreateInfo,
                                                            const VkAllocationCallbacks*   pAllocator,
                                                            VkRenderPass*                  pRenderPass)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        VkResult       result         = pLogicalDevice->vkd.CreateRenderPass2(device, pCreateInfo, pAllocator, pRenderPass);
        if (result == VK_SUCCESS)
            beside([&]() { renderPassCreated(pLogicalDevice, *pRenderPass, pCreateInfo->pAttachments, pCreateInfo->attachmentCount); });
        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateRenderPass2KHR(VkDevice                       device,
                                                               const VkRenderPassCreateInfo2* pCreateInfo,
                                                               const VkAllocationCallbacks*   pAllocator,
                                                               VkRenderPass*                  pRenderPass)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        VkResult       result         = pLogicalDevice->vkd.CreateRenderPass2KHR(device, pCreateInfo, pAllocator, pRenderPass);
        if (result == VK_SUCCESS)
            beside([&]() { renderPassCreated(pLogicalDevice, *pRenderPass, pCreateInfo->pAttachments, pCreateInfo->attachmentCount); });
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroyRenderPass(VkDevice device, VkRenderPass renderPass, const VkAllocationCallbacks* pAllocator)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        if (renderPass != VK_NULL_HANDLE)
            beside([&]() { pLogicalDevice->depthTracker.renderPassDestroyed(renderPass); });
        pLogicalDevice->vkd.DestroyRenderPass(device, renderPass, pAllocator);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateFramebuffer(VkDevice                       device,
                                                            const VkFramebufferCreateInfo* pCreateInfo,
                                                            const VkAllocationCallbacks*   pAllocator,
                                                            VkFramebuffer*                 pFramebuffer)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        const bool     imageless      = pCreateInfo->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT;

        // An imageless framebuffer states the usage of its images, which must be what they were created with: the depth
        // images got SAMPLED usage. VkFramebufferAttachmentsCreateInfo is the only structure that extends
        // VkFramebufferCreateInfo, it is replaced by a copy when it comes first.
        VkFramebufferCreateInfo                       createInfo = *pCreateInfo;
        VkFramebufferAttachmentsCreateInfo            attachmentsInfo;
        std::vector<VkFramebufferAttachmentImageInfo> imageInfos;
        auto                                          first = static_cast<const VkBaseInStructure*>(pCreateInfo->pNext);
        if (imageless && first && first->sType == VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO)
            beside([&]() {
                attachmentsInfo = *reinterpret_cast<const VkFramebufferAttachmentsCreateInfo*>(first);
                imageInfos.assign(attachmentsInfo.pAttachmentImageInfos, attachmentsInfo.pAttachmentImageInfos + attachmentsInfo.attachmentImageInfoCount);
                bool changed = false;
                for (uint32_t i = 0; i < imageInfos.size(); i++)
                {
                    VkFramebufferAttachmentImageInfo& attachment = imageInfos[i];
                    VkImageCreateInfo                 image      = {};
                    image.sType                                  = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                    image.flags                                  = attachment.flags;
                    image.imageType                              = VK_IMAGE_TYPE_2D;
                    image.format      = attachment.viewFormatCount ? attachment.pViewFormats[0] : VK_FORMAT_UNDEFINED;
                    image.extent      = {attachment.width, attachment.height, 1};
                    image.mipLevels   = 1;
                    image.arrayLayers = attachment.layerCount;
                    image.samples     = pLogicalDevice->depthTracker.attachmentSamples(pCreateInfo->renderPass, i);
                    image.tiling      = VK_IMAGE_TILING_OPTIMAL;
                    image.usage       = attachment.usage;
                    const VkImageUsageFlags usage = depthUsage(pLogicalDevice, image);
                    changed                       = changed || (attachment.usage | usage) != attachment.usage;
                    attachment.usage |= usage;
                }
                if (changed)
                {
                    attachmentsInfo.pAttachmentImageInfos = imageInfos.data();
                    createInfo.pNext                      = &attachmentsInfo;
                }
            });
        VkResult result = pLogicalDevice->vkd.CreateFramebuffer(device, &createInfo, pAllocator, pFramebuffer);
        if (result == VK_SUCCESS)
            beside([&]() {
                pLogicalDevice->depthTracker.framebufferCreated(*pFramebuffer, imageless, pCreateInfo->pAttachments, pCreateInfo->attachmentCount);
            });
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks* pAllocator)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        if (framebuffer != VK_NULL_HANDLE)
            beside([&]() { pLogicalDevice->depthTracker.framebufferDestroyed(framebuffer); });
        pLogicalDevice->vkd.DestroyFramebuffer(device, framebuffer, pAllocator);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_BeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo* pBeginInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            pLogicalDevice->depthTracker.beginCommandBuffer(commandBuffer, pBeginInfo->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT);
        });
        return pLogicalDevice->vkd.BeginCommandBuffer(commandBuffer, pBeginInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdBeginRenderPass(VkCommandBuffer              commandBuffer,
                                                         const VkRenderPassBeginInfo* pRenderPassBegin,
                                                         VkSubpassContents            contents)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            if (const auto copy = pLogicalDevice->depthTracker.beginRenderPass(commandBuffer, *pRenderPassBegin))
                recordDepthCopy(pLogicalDevice, commandBuffer, copy);
        });
        pLogicalDevice->vkd.CmdBeginRenderPass(commandBuffer, pRenderPassBegin, contents);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdBeginRenderPass2(VkCommandBuffer              commandBuffer,
                                                          const VkRenderPassBeginInfo* pRenderPassBegin,
                                                          const VkSubpassBeginInfo*    pSubpassBeginInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            if (const auto copy = pLogicalDevice->depthTracker.beginRenderPass(commandBuffer, *pRenderPassBegin))
                recordDepthCopy(pLogicalDevice, commandBuffer, copy);
        });
        pLogicalDevice->vkd.CmdBeginRenderPass2(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdBeginRenderPass2KHR(VkCommandBuffer              commandBuffer,
                                                             const VkRenderPassBeginInfo* pRenderPassBegin,
                                                             const VkSubpassBeginInfo*    pSubpassBeginInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            if (const auto copy = pLogicalDevice->depthTracker.beginRenderPass(commandBuffer, *pRenderPassBegin))
                recordDepthCopy(pLogicalDevice, commandBuffer, copy);
        });
        pLogicalDevice->vkd.CmdBeginRenderPass2KHR(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            if (const auto copy = pLogicalDevice->depthTracker.beginRendering(commandBuffer, *pRenderingInfo))
                recordDepthCopy(pLogicalDevice, commandBuffer, copy);
        });
        pLogicalDevice->vkd.CmdBeginRendering(commandBuffer, pRenderingInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            if (const auto copy = pLogicalDevice->depthTracker.beginRendering(commandBuffer, *pRenderingInfo))
                recordDepthCopy(pLogicalDevice, commandBuffer, copy);
        });
        pLogicalDevice->vkd.CmdBeginRenderingKHR(commandBuffer, pRenderingInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdPipelineBarrier(VkCommandBuffer              commandBuffer,
                                                         VkPipelineStageFlags         srcStageMask,
                                                         VkPipelineStageFlags         dstStageMask,
                                                         VkDependencyFlags            dependencyFlags,
                                                         uint32_t                     memoryBarrierCount,
                                                         const VkMemoryBarrier*       pMemoryBarriers,
                                                         uint32_t                     bufferMemoryBarrierCount,
                                                         const VkBufferMemoryBarrier* pBufferMemoryBarriers,
                                                         uint32_t                     imageMemoryBarrierCount,
                                                         const VkImageMemoryBarrier*  pImageMemoryBarriers)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            for (uint32_t i = 0; i < imageMemoryBarrierCount; i++)
            {
                const VkImageMemoryBarrier& barrier = pImageMemoryBarriers[i];
                if (const auto copy = pLogicalDevice->depthTracker.barrier(
                        commandBuffer, barrier.image, barrier.subresourceRange.aspectMask, barrier.newLayout, barrier.oldLayout))
                    recordDepthCopy(pLogicalDevice, commandBuffer, copy);
            }
        });
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               srcStageMask,
                                               dstStageMask,
                                               dependencyFlags,
                                               memoryBarrierCount,
                                               pMemoryBarriers,
                                               bufferMemoryBarrierCount,
                                               pBufferMemoryBarriers,
                                               imageMemoryBarrierCount,
                                               pImageMemoryBarriers);
    }

    void dependencyBarriers(LogicalDevice* pLogicalDevice, VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo)
    {
        for (uint32_t i = 0; i < pDependencyInfo->imageMemoryBarrierCount; i++)
        {
            const VkImageMemoryBarrier2& barrier = pDependencyInfo->pImageMemoryBarriers[i];
            if (const auto copy = pLogicalDevice->depthTracker.barrier(
                    commandBuffer, barrier.image, barrier.subresourceRange.aspectMask, barrier.newLayout, barrier.oldLayout))
                recordDepthCopy(pLogicalDevice, commandBuffer, copy);
        }
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdPipelineBarrier2(VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() { dependencyBarriers(pLogicalDevice, commandBuffer, pDependencyInfo); });
        pLogicalDevice->vkd.CmdPipelineBarrier2(commandBuffer, pDependencyInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdPipelineBarrier2KHR(VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() { dependencyBarriers(pLogicalDevice, commandBuffer, pDependencyInfo); });
        pLogicalDevice->vkd.CmdPipelineBarrier2KHR(commandBuffer, pDependencyInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdExecuteCommands(VkCommandBuffer        commandBuffer,
                                                         uint32_t               commandBufferCount,
                                                         const VkCommandBuffer* pCommandBuffers)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() { pLogicalDevice->depthTracker.executeCommands(commandBuffer, commandBufferCount, pCommandBuffers); });
        pLogicalDevice->vkd.CmdExecuteCommands(commandBuffer, commandBufferCount, pCommandBuffers);
    }

    // ---- depthBeforeClear (drawHooksEnabled): the draws, and the clears that aren't the start of a render pass

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdClearDepthStencilImage(VkCommandBuffer                 commandBuffer,
                                                                VkImage                         image,
                                                                VkImageLayout                   imageLayout,
                                                                const VkClearDepthStencilValue* pDepthStencil,
                                                                uint32_t                        rangeCount,
                                                                const VkImageSubresourceRange*  pRanges)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        if (std::any_of(pRanges, pRanges + rangeCount, [](const auto& range) { return (range.aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT) && range.baseMipLevel == 0; }))
            beside([&]() {
                if (const auto copy = pLogicalDevice->depthTracker.clearImage(commandBuffer, image, imageLayout))
                    recordDepthCopy(pLogicalDevice, commandBuffer, copy);
            });
        pLogicalDevice->vkd.CmdClearDepthStencilImage(commandBuffer, image, imageLayout, pDepthStencil, rangeCount, pRanges);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdClearAttachments(VkCommandBuffer          commandBuffer,
                                                          uint32_t                 attachmentCount,
                                                          const VkClearAttachment* pAttachments,
                                                          uint32_t                 rectCount,
                                                          const VkClearRect*       pRects)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        if (std::any_of(pAttachments, pAttachments + attachmentCount, [](const auto& a) { return a.aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT; }))
            beside([&]() {
                if (const auto copy = pLogicalDevice->depthTracker.clearAttachment(commandBuffer, rectCount, pRects))
                {
                    // a copy can't be made inside of a rendering: it ends, and goes on with what it had
                    const auto begin = pLogicalDevice->vkd.CmdBeginRendering ? pLogicalDevice->vkd.CmdBeginRendering : pLogicalDevice->vkd.CmdBeginRenderingKHR;
                    const auto end   = pLogicalDevice->vkd.CmdBeginRendering ? pLogicalDevice->vkd.CmdEndRendering : pLogicalDevice->vkd.CmdEndRenderingKHR;
                    end(commandBuffer);
                    recordDepthCopy(pLogicalDevice, commandBuffer, copy);
                    begin(commandBuffer, &copy.rendering->info);
                }
            });
        pLogicalDevice->vkd.CmdClearAttachments(commandBuffer, attachmentCount, pAttachments, rectCount, pRects);
    }

    VKAPI_ATTR void VKAPI_CALL
    vkPost_CmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() { pLogicalDevice->depthTracker.draw(commandBuffer, uint64_t(vertexCount) * instanceCount); });
        pLogicalDevice->vkd.CmdDraw(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdDrawIndexed(VkCommandBuffer commandBuffer,
                                                     uint32_t        indexCount,
                                                     uint32_t        instanceCount,
                                                     uint32_t        firstIndex,
                                                     int32_t         vertexOffset,
                                                     uint32_t        firstInstance)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() { pLogicalDevice->depthTracker.draw(commandBuffer, uint64_t(indexCount) * instanceCount); });
        pLogicalDevice->vkd.CmdDrawIndexed(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }

    // Draws whose size only the GPU knows: engines draw the world with them, with a few thousand vertices each. The most a
    // draw with a count from the GPU may do is no guess for what it does, so it isn't taken for more than this.
    constexpr uint64_t indirectVertices = 3000;
    constexpr uint32_t indirectDraws    = 100;

    // the draws with a buffer of parameters: name, parameters, arguments, how many there can be
#define VKPOST_INDIRECT_DRAWS(X) \
    X(CmdDrawIndirect, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s), (cb, b, o, n, s), n) \
    X(CmdDrawIndexedIndirect, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s), (cb, b, o, n, s), n) \
    VKPOST_COUNTED_DRAWS(X, CmdDrawIndirectCount) \
    VKPOST_COUNTED_DRAWS(X, CmdDrawIndirectCountKHR) \
    VKPOST_COUNTED_DRAWS(X, CmdDrawIndirectCountAMD) \
    VKPOST_COUNTED_DRAWS(X, CmdDrawIndexedIndirectCount) \
    VKPOST_COUNTED_DRAWS(X, CmdDrawIndexedIndirectCountKHR) \
    VKPOST_COUNTED_DRAWS(X, CmdDrawIndexedIndirectCountAMD)
#define VKPOST_COUNTED_DRAWS(X, name) \
    X(name, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkBuffer cbuf, VkDeviceSize co, uint32_t n, uint32_t s), (cb, b, o, cbuf, co, n, s), std::min(n, indirectDraws))
#define VKPOST_DRAW_HOOK(name, parameters, arguments, count) \
    VKAPI_ATTR void VKAPI_CALL vkPost_##name parameters \
    { \
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(cb)); \
        beside([&]() { pLogicalDevice->depthTracker.draw(cb, (count) * indirectVertices); }); \
        pLogicalDevice->vkd.name arguments; \
    }
    VKPOST_INDIRECT_DRAWS(VKPOST_DRAW_HOOK)
#ifdef VK_EXT_mesh_shader
    VKPOST_DRAW_HOOK(CmdDrawMeshTasksEXT, (VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z), (cb, x, y, z), uint64_t(x) * y * z / 30 + 1)
    VKPOST_DRAW_HOOK(CmdDrawMeshTasksIndirectEXT, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s), (cb, b, o, n, s), n)
    VKPOST_COUNTED_DRAWS(VKPOST_DRAW_HOOK, CmdDrawMeshTasksIndirectCountEXT)
#endif

    // VK_EXT_multi_draw (DXVK): several draws at once
    template<typename Draw, typename Vertices>
    uint64_t multiDrawVertices(uint32_t count, const Draw* pDraws, uint32_t stride, uint32_t instances, Vertices vertices)
    {
        uint64_t all = 0;
        for (uint32_t i = 0; i < count; i++)
            all += vertices(*reinterpret_cast<const Draw*>(reinterpret_cast<const char*>(pDraws) + size_t(i) * stride));
        return all * instances;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdDrawMultiEXT(VkCommandBuffer           commandBuffer,
                                                      uint32_t                  drawCount,
                                                      const VkMultiDrawInfoEXT* pVertexInfo,
                                                      uint32_t                  instanceCount,
                                                      uint32_t                  firstInstance,
                                                      uint32_t                  stride)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            pLogicalDevice->depthTracker.draw(
                commandBuffer, multiDrawVertices(drawCount, pVertexInfo, stride, instanceCount, [](const auto& d) { return d.vertexCount; }));
        });
        pLogicalDevice->vkd.CmdDrawMultiEXT(commandBuffer, drawCount, pVertexInfo, instanceCount, firstInstance, stride);
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_CmdDrawMultiIndexedEXT(VkCommandBuffer                  commandBuffer,
                                                             uint32_t                         drawCount,
                                                             const VkMultiDrawIndexedInfoEXT* pIndexInfo,
                                                             uint32_t                         instanceCount,
                                                             uint32_t                         firstInstance,
                                                             uint32_t                         stride,
                                                             const int32_t*                   pVertexOffset)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(commandBuffer));
        beside([&]() {
            pLogicalDevice->depthTracker.draw(
                commandBuffer, multiDrawVertices(drawCount, pIndexInfo, stride, instanceCount, [](const auto& d) { return d.indexCount; }));
        });
        pLogicalDevice->vkd.CmdDrawMultiIndexedEXT(commandBuffer, drawCount, pIndexInfo, instanceCount, firstInstance, stride, pVertexOffset);
    }

    // what has to end in the rendering it began in, what a rendering forgets when it ends, and the end of render passes
#define VKPOST_SCOPE_HOOK(name, parameters, arguments, note) \
    VKAPI_ATTR void VKAPI_CALL vkPost_##name parameters \
    { \
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(cb)); \
        beside([&]() { pLogicalDevice->depthTracker.note; }); \
        pLogicalDevice->vkd.name arguments; \
    }
    VKPOST_SCOPE_HOOK(CmdBeginQuery, (VkCommandBuffer cb, VkQueryPool p, uint32_t q, VkQueryControlFlags f), (cb, p, q, f), scope(cb, true))
    VKPOST_SCOPE_HOOK(CmdEndQuery, (VkCommandBuffer cb, VkQueryPool p, uint32_t q), (cb, p, q), scope(cb, false))
    VKPOST_SCOPE_HOOK(CmdBeginQueryIndexedEXT, (VkCommandBuffer cb, VkQueryPool p, uint32_t q, VkQueryControlFlags f, uint32_t i), (cb, p, q, f, i), scope(cb, true))
    VKPOST_SCOPE_HOOK(CmdEndQueryIndexedEXT, (VkCommandBuffer cb, VkQueryPool p, uint32_t q, uint32_t i), (cb, p, q, i), scope(cb, false))
    VKPOST_SCOPE_HOOK(CmdBeginConditionalRenderingEXT, (VkCommandBuffer cb, const VkConditionalRenderingBeginInfoEXT* i), (cb, i), scope(cb, true))
    VKPOST_SCOPE_HOOK(CmdEndConditionalRenderingEXT, (VkCommandBuffer cb), (cb), scope(cb, false))
    VKPOST_SCOPE_HOOK(CmdBeginTransformFeedbackEXT,
                      (VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBuffer* b, const VkDeviceSize* o),
                      (cb, f, n, b, o),
                      scope(cb, true))
    VKPOST_SCOPE_HOOK(CmdEndTransformFeedbackEXT,
                      (VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBuffer* b, const VkDeviceSize* o),
                      (cb, f, n, b, o),
                      scope(cb, false))
    VKPOST_SCOPE_HOOK(CmdEndRenderPass, (VkCommandBuffer cb), (cb), endPass(cb))
    VKPOST_SCOPE_HOOK(CmdEndRenderPass2, (VkCommandBuffer cb, const VkSubpassEndInfo* i), (cb, i), endPass(cb))
    VKPOST_SCOPE_HOOK(CmdEndRenderPass2KHR, (VkCommandBuffer cb, const VkSubpassEndInfo* i), (cb, i), endPass(cb))
    VKPOST_SCOPE_HOOK(CmdEndRendering, (VkCommandBuffer cb), (cb), endPass(cb))
    VKPOST_SCOPE_HOOK(CmdEndRenderingKHR, (VkCommandBuffer cb), (cb), endPass(cb))
#ifdef VK_KHR_dynamic_rendering_local_read
    VKPOST_SCOPE_HOOK(CmdSetRenderingAttachmentLocationsKHR, (VkCommandBuffer cb, const VkRenderingAttachmentLocationInfoKHR* i), (cb, i), renderingStateSet(cb))
    VKPOST_SCOPE_HOOK(CmdSetRenderingInputAttachmentIndicesKHR, (VkCommandBuffer cb, const VkRenderingInputAttachmentIndexInfoKHR* i), (cb, i), renderingStateSet(cb))
#endif
#ifdef VK_VERSION_1_4
    VKPOST_SCOPE_HOOK(CmdSetRenderingAttachmentLocations, (VkCommandBuffer cb, const VkRenderingAttachmentLocationInfo* i), (cb, i), renderingStateSet(cb))
    VKPOST_SCOPE_HOOK(CmdSetRenderingInputAttachmentIndices, (VkCommandBuffer cb, const VkRenderingInputAttachmentIndexInfo* i), (cb, i), renderingStateSet(cb))
#endif

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_QueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(queue));
        beside([&]() {
            for (uint32_t i = 0; i < submitCount; i++)
                pLogicalDevice->depthTracker.submitted(pSubmits[i].pCommandBuffers, pSubmits[i].commandBufferCount);
        });
        return pLogicalDevice->vkd.QueueSubmit(queue, submitCount, pSubmits, fence);
    }

    void submitted2(LogicalDevice* pLogicalDevice, uint32_t submitCount, const VkSubmitInfo2* pSubmits)
    {
        std::vector<VkCommandBuffer> commandBuffers;
        for (uint32_t i = 0; i < submitCount; i++)
        {
            commandBuffers.clear();
            for (uint32_t j = 0; j < pSubmits[i].commandBufferInfoCount; j++)
                commandBuffers.push_back(pSubmits[i].pCommandBufferInfos[j].commandBuffer);
            pLogicalDevice->depthTracker.submitted(commandBuffers.data(), static_cast<uint32_t>(commandBuffers.size()));
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_QueueSubmit2(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2* pSubmits, VkFence fence)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(queue));
        beside([&]() { submitted2(pLogicalDevice, submitCount, pSubmits); });
        return pLogicalDevice->vkd.QueueSubmit2(queue, submitCount, pSubmits, fence);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_QueueSubmit2KHR(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2* pSubmits, VkFence fence)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(queue));
        beside([&]() { submitted2(pLogicalDevice, submitCount, pSubmits); });
        return pLogicalDevice->vkd.QueueSubmit2KHR(queue, submitCount, pSubmits, fence);
    }

    // Only in Wine and Proton with supersampling (protonFilterWanted): the shader that scales the game's picture down to its X11 window is replaced
    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateShaderModule(VkDevice                        device,
                                                             const VkShaderModuleCreateInfo* pCreateInfo,
                                                             const VkAllocationCallbacks*    pAllocator,
                                                             VkShaderModule*                 pShaderModule)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        bool           made           = false;
        if (!turnedOff && isProtonScaleShader(pCreateInfo->pCode, pCreateInfo->codeSize))
            beside([&]() {
                scoped_lock l(globalLock);
                if (parseSupersampling(pConfig->getOption<std::string>("supersampling", "off")).on())
                {
                    const float                 sharpness  = pConfig->getOption<float>("supersamplingSharpness", 0.7f);
                    const std::vector<uint32_t> code       = protonScaleShader(sharpness);
                    VkShaderModuleCreateInfo    createInfo = *pCreateInfo;
                    createInfo.codeSize                    = code.size() * sizeof(uint32_t);
                    createInfo.pCode                       = code.data();
                    made = pLogicalDevice->vkd.CreateShaderModule(device, &createInfo, pAllocator, pShaderModule) == VK_SUCCESS;
                    if (made)
                    {
                        static bool told = false;
                        if (!told)
                            Logger::info("supersampling: vkPost's filter scales the game's picture down, instead of Proton's");
                        told = true;
                        // Proton makes it right after the swapchain that it's for
                        LogicalSwapchain* pLogicalSwapchain = findSwapchain(newestSwapchain);
                        if (pLogicalSwapchain)
                            pLogicalSwapchain->protonSharpness = sharpness;
                        // on Wayland not every version does it: this one does, and its swapchain must not be scaled again
                        protonScalesOnWayland |= inWineWayland();
                        if (pLogicalSwapchain && pLogicalSwapchain->supersampled && protonScalesOnWayland)
                        {
                            Logger::info("supersampling: Proton scales the picture to the screen here, so vkPost doesn't do it again");
                            pLogicalSwapchain->wrongSize         = true;
                            pLogicalSwapchain->recreateMessage   = "";
                            pLogicalSwapchain->recreateRequested = true;
                            pLogicalSwapchain->recreatePresents  = 0;
                            pLogicalSwapchain->recreateAsked     = 0;
                        }
                    }
                }
            });
        if (made)
            return VK_SUCCESS;
        return pLogicalDevice->vkd.CreateShaderModule(device, pCreateInfo, pAllocator, pShaderModule);
    }

    // anisotropicFiltering, textureLodBias (textureHooksEnabled): the samplers the game makes
    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateSampler(VkDevice                     device,
                                                        const VkSamplerCreateInfo*   pCreateInfo,
                                                        const VkAllocationCallbacks* pAllocator,
                                                        VkSampler*                   pSampler)
    {
        LogicalDevice*      pLogicalDevice = findHookDevice(GetKey(device));
        VkSamplerCreateInfo info           = *pCreateInfo;
        if (!turnedOff && applyTextureSettings(info, pLogicalDevice->textures, pLogicalDevice->maxAnisotropy, pLogicalDevice->maxLodBias)
            && pLogicalDevice->vkd.CreateSampler(device, &info, pAllocator, pSampler) == VK_SUCCESS)
            return VK_SUCCESS;
        return pLogicalDevice->vkd.CreateSampler(device, pCreateInfo, pAllocator, pSampler);
    }

    // the same for VK_EXT_descriptor_heap, with which DXVK 3 and VKD3D-Proton make no samplers: they are written into memory
    VKAPI_ATTR VkResult VKAPI_CALL vkPost_WriteSamplerDescriptorsEXT(VkDevice                     device,
                                                                     uint32_t                     samplerCount,
                                                                     const VkSamplerCreateInfo*   pSamplers,
                                                                     const VkHostAddressRangeEXT* pDescriptors)
    {
        LogicalDevice* pLogicalDevice = findHookDevice(GetKey(device));
        bool           written        = false;
        if (!turnedOff)
            beside([&]() {
                std::vector<VkSamplerCreateInfo> infos(pSamplers, pSamplers + samplerCount);
                bool                             changed = false;
                for (VkSamplerCreateInfo& info : infos)
                    changed = applyTextureSettings(info, pLogicalDevice->textures, pLogicalDevice->maxAnisotropy, pLogicalDevice->maxLodBias) || changed;
                written = changed && pLogicalDevice->vkd.WriteSamplerDescriptorsEXT(device, samplerCount, infos.data(), pDescriptors) == VK_SUCCESS;
            });
        return written ? VK_SUCCESS : pLogicalDevice->vkd.WriteSamplerDescriptorsEXT(device, samplerCount, pSamplers, pDescriptors);
    }

    // Upscaling: the game is told that the window is smaller (renderScale, renderResolution), so it renders at that size, or
    // larger for supersampling;
    // the swapchain gets the window's size (vkPost_CreateSwapchainKHR). On X11 and XWayland that size is known; on native
    // Wayland the game chooses it, see WaylandUpscale.
    void scaleSurfaceCapabilities(void* instanceKey, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR& capabilities)
    {
        scoped_lock l(globalLock);
        // not for OpenGL games on Zink: their picture has the size of the window; and once vkPost turned itself off, new
        // swapchains are the game's own
        if (zinkInstances.count(instanceKey) || turnedOff)
            return;
        const UpscaleMode mode = configuredUpscale(inWine() || d3dInstances.count(instanceKey) != 0);
        if (capabilities.currentExtent.width == 0xFFFFFFFF)
        {
            // native Wayland: only the size for the swapchain it was asked to make
            auto wayland = waylandUpscales.find(surface);
            if (wayland == waylandUpscales.end() || !wayland->second.told.width)
                return;
            capabilities.currentExtent  = wayland->second.told;
            capabilities.minImageExtent = wayland->second.told;
            capabilities.maxImageExtent = wayland->second.told;
            return;
        }
        if (mode == UpscaleMode::Off || capabilities.currentExtent.width == 0 || capabilities.currentExtent.height == 0)
            return;
        const VkExtent2D size       = upscaleRenderSize(pConfig.get(), mode, capabilities.currentExtent);
        capabilities.currentExtent  = size;
        capabilities.minImageExtent = size;
        capabilities.maxImageExtent = size;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice          physicalDevice,
                                                                                VkSurfaceKHR              surface,
                                                                                VkSurfaceCapabilitiesKHR* pSurfaceCapabilities)
    {
        InstanceDispatch dispatch;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(physicalDevice)];
        }
        VkResult result = dispatch.GetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, pSurfaceCapabilities);
        if (result == VK_SUCCESS)
            beside([&]() { scaleSurfaceCapabilities(GetKey(physicalDevice), surface, *pSurfaceCapabilities); });
        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_GetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice                       physicalDevice,
                                                                                 const VkPhysicalDeviceSurfaceInfo2KHR* pSurfaceInfo,
                                                                                 VkSurfaceCapabilities2KHR*             pSurfaceCapabilities)
    {
        InstanceDispatch dispatch;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(physicalDevice)];
        }
        if (!dispatch.GetPhysicalDeviceSurfaceCapabilities2KHR)
            return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkResult result = dispatch.GetPhysicalDeviceSurfaceCapabilities2KHR(physicalDevice, pSurfaceInfo, pSurfaceCapabilities);
        if (result == VK_SUCCESS)
            beside([&]() { scaleSurfaceCapabilities(GetKey(physicalDevice), pSurfaceInfo->surface, pSurfaceCapabilities->surfaceCapabilities); });
        return result;
    }

    // The window of a surface that was made. false: no memory for it, vkPost doesn't know it then (the game has its surface)
    template<typename F>
    bool rememberWindow(F&& remember)
    {
        scoped_lock l(globalLock);
        return caught(
            [&]() {
                remember();
                return true;
            },
            [](const std::string&) { return false; });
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
        [[maybe_unused]] bool known = false;
        if (result == VK_SUCCESS)
            known = rememberWindow([&]() {
                Logger::remember("window: native Wayland");
#if VKPOST_WAYLAND
                waylandSurfaces[*pSurface] = pCreateInfo->display;
#endif
            });
#if VKPOST_WAYLAND
        if (known)
        {
            // outside of the global lock, this does two round trips to the compositor
            if (!turnedOff)
                contained([&]() { setWaylandDisplay(pCreateInfo->display); },
                          [](const std::string& what) { turnOff("listening to the window's keyboard", what); });
        }
#endif
        return result;
    }

    // A game that draws with Vulkan: vkPost's OpenGL library, which the launcher loads into every game, has told it that its
    // X11 screen is larger (supersampling). That's for OpenGL, here the swapchain is
    void leaveScreenToVulkan(VkInstance instance)
    {
        {
            scoped_lock l(globalLock);
            if (zinkInstances.count(GetKey(instance)))
                return;
        }
        using Notify = void (*)();
        if (auto notify = reinterpret_cast<Notify>(dlsym(RTLD_DEFAULT, "vkPostGlVulkanWindow")))
            notify();
    }

    // the X11 window of a surface, for the mouse in the settings menu and the monitor it is on
    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateXlibSurfaceKHR(VkInstance                        instance,
                                                               const VkXlibSurfaceCreateInfoKHR* pCreateInfo,
                                                               const VkAllocationCallbacks*      pAllocator,
                                                               VkSurfaceKHR*                     pSurface)
    {
        InstanceDispatch dispatch;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(instance)];
        }
        if (!dispatch.CreateXlibSurfaceKHR)
            return VK_ERROR_EXTENSION_NOT_PRESENT;
        leaveScreenToVulkan(instance);
        VkResult result = dispatch.CreateXlibSurfaceKHR(instance, pCreateInfo, pAllocator, pSurface);
        if (result == VK_SUCCESS)
            rememberWindow([&]() {
                Logger::remember("window: X11 (Xlib)");
                x11Windows[*pSurface] = uint32_t(pCreateInfo->window);
            });
        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkPost_CreateXcbSurfaceKHR(VkInstance                       instance,
                                                              const VkXcbSurfaceCreateInfoKHR* pCreateInfo,
                                                              const VkAllocationCallbacks*     pAllocator,
                                                              VkSurfaceKHR*                    pSurface)
    {
        InstanceDispatch dispatch;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(instance)];
        }
        if (!dispatch.CreateXcbSurfaceKHR)
            return VK_ERROR_EXTENSION_NOT_PRESENT;
        leaveScreenToVulkan(instance);
        VkResult result = dispatch.CreateXcbSurfaceKHR(instance, pCreateInfo, pAllocator, pSurface);
        if (result == VK_SUCCESS)
            rememberWindow([&]() {
                Logger::remember("window: X11 (xcb)");
                x11Windows[*pSurface] = pCreateInfo->window;
            });
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkPost_DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* pAllocator)
    {
        InstanceDispatch dispatch;
        wl_display*      releaseDisplay = nullptr;
        {
            scoped_lock l(globalLock);
            dispatch = instanceDispatchMap[GetKey(instance)];
            x11Windows.erase(surface);
            waylandUpscales.erase(surface);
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
        if (releaseDisplay && !crashHappened())
        {
            contained([&]() { releaseWaylandDisplay(releaseDisplay); }, [](const std::string& what) { turnOff("closing a window", what); });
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
        // the same version as in the layer manifest (vulkan_api_version in meson.build)
        pProperties->specVersion = VK_MAKE_API_VERSION(0, VKPOST_VULKAN_API_MAJOR, VKPOST_VULKAN_API_MINOR, VKPOST_VULKAN_API_PATCH);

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

    template<>
    constexpr bool runsAgain<&vkPost_CreateInstance> = true;
    template<>
    constexpr bool runsAgain<&vkPost_CreateDevice> = true;
    template<>
    constexpr bool runsAgain<&vkPost_GetSwapchainImagesKHR> = true;
} // namespace vkPost

extern "C"
{ // these are the entry points for the layer, so they need to be c-linkeable

    VK_POST_EXPORT PFN_vkVoidFunction VKAPI_CALL vkPost_GetDeviceProcAddr(VkDevice device, const char* pName);
    VK_POST_EXPORT PFN_vkVoidFunction VKAPI_CALL vkPost_GetInstanceProcAddr(VkInstance instance, const char* pName);

    // an error in one of them never leaves vkPost (guarded.hpp)
#define VKPOST_HOOK(func) \
    []() { \
        static constexpr char name[] = "vk" #func; \
        return (PFN_vkVoidFunction) &vkPost::Guarded<&vkPost::vkPost_##func, name>::call; \
    }()
#define GETPROCADDR(func) \
    if (!std::strcmp(pName, "vk" #func)) \
        return VKPOST_HOOK(func);
    /*
    Return our funktions for the funktions we want to intercept
    the macro takes the name and returns our vkPost_##func, if the name is equal
    */

    // vkGetDeviceProcAddr needs to behave like vkGetInstanceProcAddr thanks to some games
    // When vkPost is bypassed for the application only the functions every layer needs are intercepted.
#define INTERCEPT_CALLS \
    /* instance chain functions we intercept */ \
    if (!std::strcmp(pName, "vkGetInstanceProcAddr")) \
        return (PFN_vkVoidFunction) & vkPost_GetInstanceProcAddr; \
    GETPROCADDR(EnumerateInstanceLayerProperties); \
    GETPROCADDR(EnumerateInstanceExtensionProperties); \
    GETPROCADDR(CreateInstance); \
    GETPROCADDR(DestroyInstance); \
\
    /* device chain functions we intercept*/ \
    if (!std::strcmp(pName, "vkGetDeviceProcAddr")) \
        return (PFN_vkVoidFunction) & vkPost_GetDeviceProcAddr; \
    GETPROCADDR(EnumerateDeviceLayerProperties); \
    GETPROCADDR(EnumerateDeviceExtensionProperties); \
    GETPROCADDR(CreateDevice); \
    GETPROCADDR(DestroyDevice); \
\
    if (!vkPost::bypassEnabled) \
    { \
        INTERCEPT_EFFECT_CALLS \
    }

#define INTERCEPT_EFFECT_CALLS \
    if (vkPost::protonFilterWanted) \
    { \
        GETPROCADDR(CreateShaderModule); \
    } \
    if (vkPost::textureHooksEnabled) \
    { \
        GETPROCADDR(CreateSampler); \
    } \
    GETPROCADDR(CreateWaylandSurfaceKHR); \
    GETPROCADDR(CreateXlibSurfaceKHR); \
    GETPROCADDR(CreateXcbSurfaceKHR); \
    GETPROCADDR(DestroySurfaceKHR); \
    GETPROCADDR(CreateSwapchainKHR); \
    GETPROCADDR(GetPhysicalDeviceSurfaceCapabilitiesKHR); \
    GETPROCADDR(GetPhysicalDeviceSurfaceCapabilities2KHR); \
    GETPROCADDR(GetSwapchainImagesKHR); \
    GETPROCADDR(AcquireNextImageKHR); \
    GETPROCADDR(QueuePresentKHR); \
    GETPROCADDR(DestroySwapchainKHR); \
\
    if (vkPost::depthHooksEnabled) \
    { \
        GETPROCADDR(CreateImage); \
        GETPROCADDR(DestroyImage); \
        GETPROCADDR(CreateImageView); \
        GETPROCADDR(DestroyImageView); \
        GETPROCADDR(CreateRenderPass); \
        GETPROCADDR(DestroyRenderPass); \
        GETPROCADDR(CreateFramebuffer); \
        GETPROCADDR(DestroyFramebuffer); \
        GETPROCADDR(BeginCommandBuffer); \
        GETPROCADDR(CmdBeginRenderPass); \
        GETPROCADDR(CmdPipelineBarrier); \
        GETPROCADDR(CmdExecuteCommands); \
        GETPROCADDR(QueueSubmit); \
    } \
    if (vkPost::drawHooksEnabled) \
    { \
        GETPROCADDR(CmdDraw); \
        GETPROCADDR(CmdDrawIndexed); \
        GETPROCADDR(CmdDrawIndirect); \
        GETPROCADDR(CmdDrawIndexedIndirect); \
        GETPROCADDR(CmdClearAttachments); \
        GETPROCADDR(CmdClearDepthStencilImage); \
        GETPROCADDR(CmdBeginQuery); \
        GETPROCADDR(CmdEndQuery); \
        GETPROCADDR(CmdEndRenderPass); \
    }

// the depth hooks of Vulkan 1.2 and 1.3 and extensions, only if the device has them (games check the pointers)
#define GETPROCADDR_IF_SUPPORTED(func) \
    if (!std::strcmp(pName, "vk" #func)) \
        return pLogicalDevice->vkd.func ? VKPOST_HOOK(func) : nullptr;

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
            if (!pLogicalDevice)
                return nullptr;
            if (!vkPost::bypassEnabled)
            {
                GETPROCADDR_IF_SUPPORTED(AcquireNextImage2KHR);
            }
            if (vkPost::textureHooksEnabled)
            {
                GETPROCADDR_IF_SUPPORTED(WriteSamplerDescriptorsEXT);
            }
            if (vkPost::depthHooksEnabled)
            {
                GETPROCADDR_IF_SUPPORTED(CreateRenderPass2);
                GETPROCADDR_IF_SUPPORTED(CreateRenderPass2KHR);
                GETPROCADDR_IF_SUPPORTED(CmdBeginRenderPass2);
                GETPROCADDR_IF_SUPPORTED(CmdBeginRenderPass2KHR);
                GETPROCADDR_IF_SUPPORTED(CmdBeginRendering);
                GETPROCADDR_IF_SUPPORTED(CmdBeginRenderingKHR);
                GETPROCADDR_IF_SUPPORTED(CmdPipelineBarrier2);
                GETPROCADDR_IF_SUPPORTED(CmdPipelineBarrier2KHR);
                GETPROCADDR_IF_SUPPORTED(QueueSubmit2);
                GETPROCADDR_IF_SUPPORTED(QueueSubmit2KHR);
                GETPROCADDR_IF_SUPPORTED(GetDeviceImageMemoryRequirements);
                GETPROCADDR_IF_SUPPORTED(GetDeviceImageMemoryRequirementsKHR);
            }
            if (vkPost::drawHooksEnabled)
            {
                GETPROCADDR_IF_SUPPORTED(CmdEndRenderPass2);
                GETPROCADDR_IF_SUPPORTED(CmdEndRenderPass2KHR);
                GETPROCADDR_IF_SUPPORTED(CmdEndRendering);
                GETPROCADDR_IF_SUPPORTED(CmdEndRenderingKHR);
                GETPROCADDR_IF_SUPPORTED(CmdDrawIndirectCount);
                GETPROCADDR_IF_SUPPORTED(CmdDrawIndirectCountKHR);
                GETPROCADDR_IF_SUPPORTED(CmdDrawIndirectCountAMD);
                GETPROCADDR_IF_SUPPORTED(CmdDrawIndexedIndirectCount);
                GETPROCADDR_IF_SUPPORTED(CmdDrawIndexedIndirectCountKHR);
                GETPROCADDR_IF_SUPPORTED(CmdDrawIndexedIndirectCountAMD);
                GETPROCADDR_IF_SUPPORTED(CmdDrawMultiEXT);
                GETPROCADDR_IF_SUPPORTED(CmdDrawMultiIndexedEXT);
                GETPROCADDR_IF_SUPPORTED(CmdBeginQueryIndexedEXT);
                GETPROCADDR_IF_SUPPORTED(CmdEndQueryIndexedEXT);
                GETPROCADDR_IF_SUPPORTED(CmdBeginConditionalRenderingEXT);
                GETPROCADDR_IF_SUPPORTED(CmdEndConditionalRenderingEXT);
                GETPROCADDR_IF_SUPPORTED(CmdBeginTransformFeedbackEXT);
                GETPROCADDR_IF_SUPPORTED(CmdEndTransformFeedbackEXT);
#ifdef VK_EXT_mesh_shader
                GETPROCADDR_IF_SUPPORTED(CmdDrawMeshTasksEXT);
                GETPROCADDR_IF_SUPPORTED(CmdDrawMeshTasksIndirectEXT);
                GETPROCADDR_IF_SUPPORTED(CmdDrawMeshTasksIndirectCountEXT);
#endif
#ifdef VK_KHR_dynamic_rendering_local_read
                GETPROCADDR_IF_SUPPORTED(CmdSetRenderingAttachmentLocationsKHR);
                GETPROCADDR_IF_SUPPORTED(CmdSetRenderingInputAttachmentIndicesKHR);
#endif
#ifdef VK_VERSION_1_4
                GETPROCADDR_IF_SUPPORTED(CmdSetRenderingAttachmentLocations);
                GETPROCADDR_IF_SUPPORTED(CmdSetRenderingInputAttachmentIndices);
#endif
            }
            return pLogicalDevice->vkd.GetDeviceProcAddr(device, pName);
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
