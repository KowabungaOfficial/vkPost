// The OpenGL runtime: per context an effect chain that processes the back buffer right before the swap, in the
// application's context with its state saved and restored, plus the controls the Vulkan layer has (keys, presets,
// reloading, messages, before/after view, screenshots), shared with it through runtime_control.cpp.

#include "gl_runtime.hpp"

#include <cmath>

#include "../early_clear.hpp"
#include "disk_cache.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gl_common.hpp"
#include "presentation.hpp"
#include "gl_state.hpp"
#include "icc_profile.hpp"
#include "translations.hpp"

#include "config.hpp"
#include "config_paths.hpp"
#include "guarded.hpp"
#include "logger.hpp"
#include "number_text.hpp"
#include "pixels.hpp"
#include "program_end.hpp"
#include "reshade_common.hpp"
#include "run_record.hpp"
#include "runtime_control.hpp"
#include "screenshot.hpp"
#include "supersampling.hpp"
#include "wine_scale.hpp"
#include "x11_client.hpp"
#include "x11_screen.hpp"
#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

namespace vkPost
{
    Logger Logger::s_instance;
}

namespace vkPost::gl
{
    // the framebuffer objects the application drew into since the last call, on this thread (see framebufferBound)
    std::vector<uint32_t> takeRecentFramebuffers();

    // depthBeforeClear: what this thread drew into a framebuffer since the last frame, after the last clear of its depth
    // and, at most, before one
    struct DepthCount
    {
        uint32_t framebuffer     = 0;
        uint64_t vertices        = 0;
        uint64_t clearedVertices = 0;
    };
    void setThreadWantsDepthClears(bool wants);
    // the count of a framebuffer; all of them start again
    DepthCount takeDepthCount(uint32_t framebuffer);

    namespace
    {
        constexpr const char* presentVertexShader = R"glsl(
void main()
{
    gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
}
)glsl";

        // the chain's images are top down, the default framebuffer bottom up: flipped while copying, texel for pixel
        constexpr const char* presentFragmentShader = R"glsl(
layout(binding = 0) uniform sampler2D image;
layout(location = 0) out vec4 color;
void main()
{
    ivec2 size = textureSize(image, 0);
    color = texelFetch(image, ivec2(int(gl_FragCoord.x), size.y - 1 - int(gl_FragCoord.y)), 0);
}
)glsl";

        // texture units the effects may use: up to 16 samplers of a ReShade pass, the LUT at 8
        constexpr int textureUnits = 16;

        struct NamedEffect
        {
            std::string             name;
            std::unique_ptr<Effect> effect;
        };

        // per context
        struct ContextState
        {
            bool        usable = false;
            std::string unusableReason;
            std::string skipReason; // unusable, but on purpose (not an error)
            bool        onlyScales = false; // supersampling with Zink: the effects are the Vulkan layer's
            Device      device;
            StateBlock  state;
            GLuint      presentProgram  = 0;
            GLuint      readFramebuffer = 0;

            // the chain, for the size and format of the drawable
            uint32_t                 width  = 0;
            uint32_t                 height = 0;
            GLenum                   format = GL_NONE;
            bool                     built  = false;
            Image                    images[2];
            uint32_t                 windowWidth = 0, windowHeight = 0; // the same as the chain's, but with upscaling
            bool                     hudMask = false;    // the alpha of the chain's picture says where the HUD is
            Upscaler                 upscaler, originalUpscaler;
            Image                    upscaled, originalUpscaled; // of the window's size
            Downscaler               downscaler;         // supersampling
            Downscaler               wineDownscaler;     // for scaleForWine(), which comes before the chain is made: not a part of it
            Upscaler                 wineUpscaler;
            Image                    wineGame;
            Image                    scaled;             // what comes out of that one
            uint32_t                 gameWidth = 0, gameHeight = 0; // of the game's picture: the window's, without supersampling
            Image                    original;           // without effects, for the before/after view and screenshots
            Image                    multisampleResolve; // for multisampled default framebuffers
            Image                    text;               // on-screen messages
            std::vector<NamedEffect> effects;
            std::vector<std::string> errors;

            // the frames of vkPost's own between the game's (presentation.hpp)
            PresentationMode                     presentation;
            std::vector<std::unique_ptr<Effect>> frameMakers;      // the generated frames, or the beam's subframes
            Image                                madeFrame;        // what one of them has drawn
            uint32_t                             frameFormat = GL_NONE, framesWidth = 0, framesHeight = 0;
            bool                                 framesHudMask = false;
            uint32_t                             generatedFrames = 0; // now, with the adaptive mode
            const Image*                         shownPicture = nullptr; // this frame's, images[] or upscaled
            std::string                          shownMessage;
            std::deque<int>                      nextFrames; // what is still to be shown: a maker's number, or one of these
            static constexpr int                 gameFrame = -1, blackFrame = -2;
            bool                                 extraEveryOne = false, extraBlack = false;
            uint64_t                             lastFrameNs = 0, ownNs = 0, adaptiveCheckNs = 0, refreshCheckNs = 0;
            double                               frameNs = 0.0, gameFrameNs = 0.0, refreshHz = 0.0;
            GLenum                               backBuffer = GL_BACK;

            // maxFrameLatency: fences after the last frames, the oldest first
            std::deque<GLsync> latencyFences;

            // GPU times: timestamps before the effects and after each, for the last frames (a ring, read when a slot is
            // used again, so that reading never waits for the GPU)
            // depth capture: a copy of the depth buffer of the frame, of its format
            bool        depthCapture     = false;
            Image       depth;
            GLenum      depthFormat      = GL_NONE;
            Image       depthResolve;               // multisampled depth buffers are resolved into this first
            GLenum      depthResolveFormat = GL_NONE;
            GLuint      depthFramebuffer = 0;
            GLuint      depthReadFramebuffer = 0;   // reads the resolved copy
            std::string depthSource;                // where the depth came from, logged when it changes
            // depthBeforeClear: the application clears the picture's depth and draws something else after it, and the
            // framebuffer whose depth was copied before that in this frame (-1: none)
            EarlyClear  earlyClear;
            int64_t     earlyFramebuffer = -1;
            GLint       windowSamples    = 0;

            static constexpr int     timestampFrames = 4;
            std::vector<GLuint>      timestampQueries;
            size_t                   timestampsPerFrame = 0;
            int                      timestampFrame     = 0;
            bool                     timestampIssued[timestampFrames] = {};
            std::vector<std::string> timestampNames[timestampFrames];
        };

        OwnedMutex                                               mutex;
        std::shared_ptr<Config>                                  config;
        std::atomic<bool>                                        bypassed{false}; // in the config, vkPost failed, or the program is about to end
        std::atomic<int>                                         swapping{0}; // the threads that swap a frame with effects right now
        thread_local bool                                        swaps = false; // this one does
        RuntimeControl                                           control;
        std::unordered_map<void*, std::unique_ptr<ContextState>> contexts;

        void initConfig()
        {
            static std::once_flag once;
            std::call_once(once, []() {
                contained(
                    []() {
                        config   = std::make_shared<Config>();
                        setUpCrashGuard(config.get());
                        bypassed = isBypassed(config.get());
                        Logger::info("OpenGL application: " + config->getAppName());
                        if (bypassed)
                        {
                            Logger::info("vkPost is bypassed for " + config->getAppName() + " (bypass/bypassApps in the config)");
                        }
                        std::string preset = config->getOption<std::string>("preset", "");
                        if (!preset.empty() && !config->setActivePreset(preset))
                        {
                            Logger::warn("preset " + preset + " is not defined in the config");
                        }
                    },
                    [](const std::string& what) { turnOff("reading the config", what); });
            });
        }

        // VKPOST_GL_HIDE_EXTENSIONS=GL_A,GL_B: vkPost acts as if the context didn't have them (tests the paths for drivers
        // without them)
        bool hiddenExtension(const char* name)
        {
            static const std::string hidden = [] {
                const char* value = std::getenv("VKPOST_GL_HIDE_EXTENSIONS");
                return value ? "," + std::string(value) + "," : std::string();
            }();
            return !hidden.empty() && hidden.find("," + std::string(name) + ",") != std::string::npos;
        }

        bool hasExtension(Functions& gl, const char* name)
        {
            if (hiddenExtension(name))
                return false;
            GLint count = 0;
            gl.GetIntegerv(GL_NUM_EXTENSIONS, &count);
            for (GLint i = 0; i < count; i++)
            {
                const char* extension = reinterpret_cast<const char*>(gl.GetStringi(GL_EXTENSIONS, i));
                if (extension && std::strcmp(extension, name) == 0)
                    return true;
            }
            return false;
        }

        // the context's functions and version; false (with a reason) if vkPost can't work with it. larger: supersampling
        bool initContext(ContextState& state, Functions::GetProcAddress getProcAddress, bool larger)
        {
            Functions&  gl      = *state.device;
            const char* missing = nullptr;

            auto        getString = reinterpret_cast<const GLubyte* (*) (GLenum)>(getProcAddress("glGetString"));
            const char* version   = getString ? reinterpret_cast<const char*>(getString(GL_VERSION)) : nullptr;
            if (!version)
            {
                state.unusableReason = "no OpenGL version";
                return false;
            }
            const bool es = std::strstr(version, "OpenGL ES") != nullptr;
            if (!gl.load(getProcAddress, &missing, es))
            {
                state.unusableReason = std::string("the OpenGL function ") + missing + " is missing";
                return false;
            }
            gl.GetIntegerv(GL_MAJOR_VERSION, &state.device.major);
            gl.GetIntegerv(GL_MINOR_VERSION, &state.device.minor);
            state.device.es             = es;
            state.device.getProcAddress = getProcAddress;
            if (es)
            {
                // OpenGL ES 3.2 has what vkPost uses of OpenGL 4.3, partly as extensions (the addresses can exist without
                // them, so only what the context lists is used)
                if (state.device.major < 3 || (state.device.major == 3 && state.device.minor < 2))
                {
                    state.unusableReason = std::string("vkPost needs OpenGL ES 3.2, the context has ") + version;
                    return false;
                }
                // the functions of the extensions, by the names of the extension the context has: Mesa hands out a stub
                // that does nothing for every name, so the address alone says nothing
                auto lookup = [&](const char* name) { return getProcAddress(name); };
                gl.TextureView = reinterpret_cast<decltype(gl.TextureView)>(
                    hasExtension(gl, "GL_OES_texture_view")   ? lookup("glTextureViewOES")
                    : hasExtension(gl, "GL_EXT_texture_view") ? lookup("glTextureViewEXT")
                                                              : nullptr);
                gl.ClipControl = reinterpret_cast<decltype(gl.ClipControl)>(
                    hasExtension(gl, "GL_EXT_clip_control") ? lookup("glClipControlEXT") : nullptr);
                const bool timerQueries = hasExtension(gl, "GL_EXT_disjoint_timer_query");
                gl.QueryCounter =
                    reinterpret_cast<decltype(gl.QueryCounter)>(timerQueries ? lookup("glQueryCounterEXT") : nullptr);
                gl.GetQueryObjectui64v =
                    reinterpret_cast<decltype(gl.GetQueryObjectui64v)>(timerQueries ? lookup("glGetQueryObjectui64vEXT") : nullptr);
                if (!gl.QueryCounter || !gl.GetQueryObjectui64v)
                    gl.QueryCounter = nullptr;
                gl.GetTextureLevelParameteriv = nullptr;
                state.device.srgbControl      = hasExtension(gl, "GL_EXT_sRGB_write_control");
                state.device.norm16           = hasExtension(gl, "GL_EXT_texture_norm16");
                state.device.imageFormats     = hasExtension(gl, "GL_NV_image_formats");
                state.device.compatibility    = false;
            }
            else
            {
                if (state.device.major < 4 || (state.device.major == 4 && state.device.minor < 3))
                {
                    state.unusableReason = std::string("vkPost needs OpenGL 4.3, the context has ") + version;
                    return false;
                }
                if (state.device.major == 4 && state.device.minor < 5)
                {
                    gl.ClipControl = nullptr; // only from OpenGL 4.5 on (the address can exist without the function)
                }
                GLint profile = 0;
                gl.GetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
                state.device.compatibility = (profile & GL_CONTEXT_COMPATIBILITY_PROFILE_BIT) || !(profile & GL_CONTEXT_CORE_PROFILE_BIT);
            }
            state.state.setEs(es, state.device.srgbControl);
            const char* vendor         = reinterpret_cast<const char*>(gl.GetString(GL_VENDOR));
            const char* renderer       = reinterpret_cast<const char*>(gl.GetString(GL_RENDERER));
            state.device.vendor        = vendor ? vendor : "";
            state.device.renderer      = renderer ? renderer : "";
            state.device.version       = version;
            Logger::info(std::string(es ? "" : "OpenGL ") + version + " (" + state.device.renderer + ", "
                         + (es ? "OpenGL ES" : state.device.compatibility ? "compatibility profile" : "core profile")
                         + (es && !gl.TextureView ? ", no texture views: sRGB reads and writes are linear" : "") + ")");
            if (zinkHandledByVulkanLayer() && state.device.renderer.find("zink") != std::string::npos)
            {
                state.skipReason = "this OpenGL context runs on Vulkan (Zink), vkPost's Vulkan layer applies the effects";
                state.onlyScales = larger;
                return larger;
            }
            return true;
        }

        // objects that live as long as the context (created with the state saved)
        void createContextObjects(ContextState& state)
        {
            Device&    device = state.device;
            Functions& gl     = *device;
            gl.GenVertexArrays(1, &device.emptyVao);
            gl.GenFramebuffers(1, &device.framebuffer);
            gl.GenFramebuffers(1, &state.readFramebuffer);
            gl.GenSamplers(1, &device.linearSampler);
            gl.SamplerParameteri(device.linearSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl.SamplerParameteri(device.linearSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl.SamplerParameteri(device.linearSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl.SamplerParameteri(device.linearSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl.SamplerParameteri(device.linearSampler, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            // compiled programs are kept on disk, if the driver can give them out
            GLint formats = 0;
            gl.GetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
            if (formats > 0 && shaderCacheEnabled(config.get()))
            {
                device.binaryFormats.resize(formats);
                gl.GetIntegerv(GL_PROGRAM_BINARY_FORMATS, device.binaryFormats.data());
                device.programCacheDir = cacheDirectory("opengl");
            }
            state.presentProgram = createProgram(device, presentVertexShader, presentFragmentShader, "", "vkPost present");
        }

        void destroyFrameMakers(ContextState& state)
        {
            for (auto& maker : state.frameMakers)
                maker->destroy(state.device);
            state.frameMakers.clear();
            state.nextFrames.clear();
            state.shownPicture    = nullptr;
            state.generatedFrames = 0;
            state.frameFormat     = GL_NONE;
            destroyImage(state.device, state.madeFrame);
        }

        void destroyChain(ContextState& state)
        {
            for (auto& effect : state.effects)
            {
                effect.effect->destroy(state.device);
            }
            state.effects.clear();
            state.errors.clear();
            if (!state.timestampQueries.empty())
            {
                state.device->DeleteQueries(static_cast<GLsizei>(state.timestampQueries.size()), state.timestampQueries.data());
                state.timestampQueries.clear();
            }
            for (bool& issued : state.timestampIssued)
                issued = false;
            destroyFrameMakers(state);
            state.upscaler.destroy(state.device);
            state.originalUpscaler.destroy(state.device);
            for (Image* image : {&state.images[0], &state.images[1], &state.original, &state.multisampleResolve, &state.text, &state.depth,
                                 &state.depthResolve, &state.upscaled, &state.originalUpscaled})
            {
                destroyImage(state.device, *image);
            }
            for (GLuint* framebuffer : {&state.depthFramebuffer, &state.depthReadFramebuffer})
            {
                if (*framebuffer)
                    state.device->DeleteFramebuffers(1, framebuffer);
                *framebuffer = 0;
            }
            state.downscaler.destroy(state.device);
            state.device.depthTexture = 0;
            state.built = false;
        }

        // the settings of the effects of a context, for the settings menu and `vkpost settings`
        std::vector<Setting> collectSettings(ContextState& state)
        {
            std::vector<Setting>     result;
            std::vector<std::string> seen;
            for (const auto& name : getConfiguredEffects(config.get()))
            {
                if (std::find(seen.begin(), seen.end(), name) != seen.end())
                    continue;
                seen.push_back(name);
                const std::string builtin = builtinEffectName(config.get(), name);
                if (!builtin.empty())
                {
                    for (auto& setting : builtinSettings(config.get(), name, builtin))
                        result.push_back(std::move(setting));
                    continue;
                }
                for (const auto& effect : state.effects)
                {
                    if (effect.name == name && effect.effect->settings())
                    {
                        result.insert(result.end(), effect.effect->settings()->begin(), effect.effect->settings()->end());
                        break;
                    }
                }
            }
            for (auto& setting : generalSettings(config.get()))
            {
                // (Windows games find a larger desktop, see supersampled_modes.hpp, and choose themselves how small they render)
                if (inWine() && (setting.key.compare(0, 13, "supersampling") == 0 || setting.key == "renderScale"))
                    continue;
                if (setting.key != "hdrCalibration") // (there is no HDR here)
                    result.push_back(std::move(setting));
            }
            return result;
        }

        // the effects of the config, and the screen profile last for an SDR picture
        std::vector<std::string> chainOf(GLenum format)
        {
            const auto configured = getConfiguredEffects(config.get());
            return format == GL_RGBA16F ? configured : withScreenProfile(config.get(), configured, "");
        }

        // the effects of the config; one that fails to load is left out (and reported), the game keeps running
        // for `vkpost doctor` and the settings app: what this game runs with
        void recordRun(ContextState& state)
        {
            RunRecord& record = runRecord();
            record.start(config.get(), "opengl");
            record.set("gpu", state.device.renderer);
            record.set("driver", state.device.version);
            record.set("window", std::to_string(state.windowWidth) + "x" + std::to_string(state.windowHeight));
            std::vector<std::string> names;
            for (const auto& effect : state.effects)
                names.push_back(effect.name);
            record.setChain(config.get(), names, state.errors, control.configProblems(config.get()));
        }

        void setPerformanceChain(ContextState& state)
        {
            std::vector<std::string> names;
            for (const auto& effect : state.effects)
                names.push_back(effect.name);
            control.setPerformanceChain(config.get(), names);
        }

        void buildChain(ContextState& state, uint32_t width, uint32_t height, GLenum format)
        {
            destroyChain(state);
            state.width        = width;
            state.height       = height;
            state.format       = format;
            state.depthCapture = config->getOption<bool>("depthCapture", false);
            state.depthFormat  = GL_NONE;
            state.depthResolveFormat = GL_NONE;
            for (Image& image : state.images)
            {
                image = createImage(state.device, format, width, height);
            }
            for (const auto& name : chainOf(format))
            {
                if (bypassed) // the program ends: finish() waits for this
                    break;
                try
                {
                    state.effects.push_back({name, createEffect(state.device, config.get(), name, width, height, format)});
                    watchForEnd(true);
                    Logger::debug("created effect " + name);
                }
                catch (const std::exception& e)
                {
                    Logger::err("effect \"" + name + "\" could not be loaded and is skipped: " + e.what());
                    state.errors.push_back(name + ": " + e.what());
                }
            }
            // the built-in effects after hud keep the alpha as it is, a shader may write anything there
            state.hudMask = false;
            for (const auto& effect : state.effects)
            {
                const std::string builtin = builtinEffectName(config.get(), effect.name);
                state.hudMask             = builtin == "hud" || (state.hudMask && !builtin.empty());
            }
            state.built = true;
            watchForEnd(true);
            control.setSettings(collectSettings(state));
            setPerformanceChain(state);
            recordRun(state);
        }

        // Builds the effects of these names again (their settings changed), keeps the others
        void rebuildEffectsNamed(ContextState& state, const std::vector<std::string>& names)
        {
            for (const auto& name : names)
            {
                state.errors.erase(std::remove_if(state.errors.begin(), state.errors.end(), [&](const std::string& e) { return e.rfind(name + ": ", 0) == 0; }),
                                   state.errors.end());
            }
            // an effect that failed before isn't in the chain: then all of it is built again, in the configured order
            const auto configured = chainOf(state.format);
            size_t     present    = 0;
            for (const auto& name : configured)
                present += std::any_of(state.effects.begin(), state.effects.end(), [&](const auto& e) { return e.name == name; }) ? 1 : 0;
            if (present != configured.size())
            {
                buildChain(state, state.width, state.height, state.format);
                return;
            }
            for (auto& effect : state.effects)
            {
                if (std::find(names.begin(), names.end(), effect.name) == names.end())
                    continue;
                // RetroArch parameters change without building the effect again
                if (effect.effect->updateSettings(config.get()))
                    continue;
                effect.effect->destroy(state.device);
                effect.effect.reset();
                try
                {
                    effect.effect = createEffect(state.device, config.get(), effect.name, state.width, state.height, state.format);
                }
                catch (const std::exception& e)
                {
                    Logger::err("effect \"" + effect.name + "\" could not be loaded and is skipped: " + e.what());
                    state.errors.push_back(effect.name + ": " + e.what());
                    control.menuMessage("failed: " + effect.name + ": " + e.what());
                }
            }
            // the ones that failed now are left out
            state.effects.erase(std::remove_if(state.effects.begin(), state.effects.end(), [](const auto& e) { return !e.effect; }), state.effects.end());
            control.setSettings(collectSettings(state));
            setPerformanceChain(state);
            recordRun(state);
        }

        std::vector<std::string> allErrors()
        {
            std::vector<std::string> errors;
            for (auto& [context, state] : contexts)
            {
                for (const auto& error : state->errors)
                {
                    if (std::find(errors.begin(), errors.end(), error) == errors.end())
                        errors.push_back(error);
                }
            }
            return errors;
        }

        // the default framebuffer's color format: what the chain's images are made of
        GLenum defaultFramebufferFormat(Functions& gl, GLenum colorBuffer)
        {
            GLint redBits = 8, componentType = GL_NONE;
            gl.GetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, colorBuffer, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &redBits);
            gl.GetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, colorBuffer, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
            if (componentType == GL_FLOAT)
                return GL_RGBA16F;
            if (redBits == 10)
                return GL_RGB10_A2;
            return GL_RGBA8;
        }

        // the format of a copy that a multisampled default framebuffer resolves into: OpenGL ES only resolves into the same
        // format, and a window without alpha is RGB8 there (desktop OpenGL converts)
        GLenum resolveFormat(Functions& gl, bool es, GLenum colorBuffer, GLenum chainFormat)
        {
            if (!es || chainFormat != GL_RGBA8)
                return chainFormat;
            GLint redBits = 8, alphaBits = 8;
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, colorBuffer, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &redBits);
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, colorBuffer, GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE, &alphaBits);
            if (alphaBits == 0)
                return redBits == 5 ? GL_RGB565 : GL_RGB8;
            return chainFormat;
        }

        // the part of the source at x, y of the destination
        void blitImage(ContextState& state, const Image& source, const Image& destination, int32_t x, int32_t y, const BoxSpan& part)
        {
            Functions& gl = *state.device;
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, state.readFramebuffer);
            gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source.texture, 0);
            gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, state.device.framebuffer);
            for (GLuint i = 0; i < 8; i++)
            {
                gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, i == 0 ? destination.texture : 0, 0);
            }
            gl.FramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
            const GLenum drawBuffer = GL_COLOR_ATTACHMENT0;
            gl.DrawBuffers(1, &drawBuffer);
            const GLint x0 = GLint(part.x), y0 = GLint(part.y), x1 = GLint(part.x + part.width), y1 = GLint(part.y + part.height);
            gl.BlitFramebuffer(x0, y0, x1, y1, x + x0, y + y0, x + x1, y + y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }

        // reads an image of the chain as RGBA8, top row first
        std::vector<uint8_t> readImage(ContextState& state, const Image& image)
        {
            Functions& gl = *state.device;
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, state.readFramebuffer);
            gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image.texture, 0);
            gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
            std::vector<uint8_t> pixels(size_t(image.width) * image.height * 4);
            gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
            gl.ReadPixels(0, 0, image.width, image.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
            return pixels;
        }

        // the message and the labels of the before/after view, like the Vulkan layer's overlay
        void drawText(ContextState& state, const Image& target, const std::string& message, bool split)
        {
            Functions&     gl     = *state.device;
            const uint32_t width  = target.width;
            const uint32_t height = target.height;
            const uint32_t scale  = control.osdScale ? control.osdScale : std::max(1u, (height + 270) / 540);
            const int32_t  margin = int32_t(12 * scale);

            struct Box
            {
                TextBox box;
                int32_t x, y;
            };
            std::vector<Box> boxes;
            const uint32_t   maxColumns = std::max<uint32_t>(4, (width > uint32_t(2 * margin) ? width - 2 * margin : 0) / (8 * scale));
            if (!message.empty())
            {
                Box b;
                b.box       = layoutText(message, scale, std::min<uint32_t>(maxColumns, 96), true);
                bool right  = control.osdPosition.find("right") != std::string::npos;
                bool bottom = control.osdPosition.find("bottom") != std::string::npos;
                b.x         = right ? int32_t(width) - int32_t(b.box.width) - margin : margin;
                b.y         = bottom ? int32_t(height) - int32_t(b.box.height) - margin : margin;
                boxes.push_back(std::move(b));
            }
            if (split)
            {
                int32_t splitX = int32_t(control.splitPosition * width);
                Box     left;
                left.box = layoutText("original", scale);
                left.x   = splitX - int32_t(left.box.width) - margin;
                left.y   = int32_t(height) - int32_t(left.box.height) - margin;
                boxes.push_back(std::move(left));
                Box right;
                right.box = layoutText(std::string(1, TextTitle) + "vkPost", scale);
                right.x   = splitX + margin;
                right.y   = int32_t(height) - int32_t(right.box.height) - margin;
                boxes.push_back(std::move(right));
            }

            if (control.pointer.drawn)
                boxes.push_back({pointerBox(height), control.pointer.x, control.pointer.y});

            for (const auto& b : boxes)
            {
                if (b.box.width == 0 || b.box.height == 0)
                    continue;
                if (state.text.width != b.box.width || state.text.height != b.box.height)
                {
                    destroyImage(state.device, state.text);
                    state.text = createImage(state.device, GL_RGBA8, b.box.width, b.box.height);
                }
                const std::vector<uint8_t> pixels = packTextBox(b.box, VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
                gl.ActiveTexture(GL_TEXTURE0);
                gl.BindTexture(GL_TEXTURE_2D, state.text.texture);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, b.box.width, b.box.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
                gl.BindTexture(GL_TEXTURE_2D, 0);
                // the images are top down, so are the boxes: no flip. The parts without the rounded corners.
                for (const BoxSpan& span : opaqueSpans(b.box))
                    blitImage(state, state.text, target, b.x, b.y, span);
            }
        }

        // the before/after view: the left part from the image without effects, and a divider
        void drawSplit(ContextState& state, const Image& original, const Image& target)
        {
            Functions&     gl     = *state.device;
            const uint32_t splitX = std::min(target.width, uint32_t(std::clamp(control.splitPosition, 0.0f, 1.0f) * target.width));
            if (splitX > 0)
            {
                gl.CopyImageSubData(
                    original.texture, GL_TEXTURE_2D, 0, 0, 0, 0, target.texture, GL_TEXTURE_2D, 0, 0, 0, 0, splitX, target.height, 1);
            }
            // red with a white edge on both sides, like the Vulkan layer's
            const uint32_t dividerWidth = std::max(1u, (target.height + 270) / 540) + 2;
            if (target.width >= dividerWidth)
            {
                const int32_t dividerX = std::clamp(int32_t(splitX) - int32_t(dividerWidth / 2), 0, int32_t(target.width - dividerWidth));
                bindRenderTargets(state.device, {target.texture}, target.width, target.height);
                gl.Enable(GL_SCISSOR_TEST);
                const GLfloat edge[] = {palette::text[0], palette::text[1], palette::text[2], 1.0f};
                const GLfloat red[]  = {palette::red[0], palette::red[1], palette::red[2], 1.0f};
                gl.Scissor(dividerX, 0, dividerWidth, target.height);
                gl.ClearBufferfv(GL_COLOR, 0, edge);
                gl.Scissor(dividerX + 1, 0, dividerWidth - 2, target.height);
                gl.ClearBufferfv(GL_COLOR, 0, red);
                gl.Disable(GL_SCISSOR_TEST);
            }
        }

        void handleControls(ContextState& state)
        {
            if (!control.initialized)
            {
                control.api = "opengl";
                control.start(config.get(), allErrors());
            }

            control.setWindow(0, state.windowWidth, state.windowHeight); // the window under the mouse that has the drawable's size
            const RuntimeControl::Action action = control.update(config.get());
            if (action == RuntimeControl::Action::Reload || action == RuntimeControl::Action::NextPreset)
            {
                std::string prefix;
                if (action == RuntimeControl::Action::Reload)
                {
                    config->reload();
                    const std::string preset = config->getActivePreset();
                    prefix                   = "config reloaded" + (preset.empty() ? std::string() : " [" + preset + "]") + ": ";
                }
                else
                {
                    const PresetSwitch preset = switchPreset(config.get(), control.takePresetRequest());
                    if (!preset.switched)
                    {
                        control.notify(preset.error, !config->getPresetNames().empty()); // an unknown name is an error
                        control.reportScreenshots();
                        return;
                    }
                    prefix = "preset " + (preset.preset.empty() ? std::string("default") : preset.preset) + ": ";
                }
                control.applyConfig(config.get());
                // the other contexts rebuild on their next frame; this one is current and rebuilds now
                for (auto& [context, other] : contexts)
                {
                    if (other.get() != &state)
                        other->built = false;
                }
                const auto start = nowNs();
                buildChain(state, state.width, state.height, state.format);
                Logger::info("effects rebuilt in " + std::to_string((nowNs() - start) / 1000000) + " ms");
                std::vector<std::string> names;
                for (const auto& effect : state.effects)
                    names.push_back(effect.name);
                const std::vector<std::string> problems = control.configProblems(config.get());
                control.notify(chainSummary(prefix, names, state.errors, problems), !state.errors.empty() || !problems.empty());
            }
            else if (action == RuntimeControl::Action::Apply)
            {
                bool                           all   = false;
                const std::vector<std::string> names = control.takeRebuild(all);
                const auto                     start = nowNs();
                for (auto& [context, other] : contexts)
                {
                    if (other.get() != &state)
                        other->built = false;
                }
                if (all)
                {
                    control.applyConfig(config.get());
                    buildChain(state, state.width, state.height, state.format);
                }
                else
                {
                    rebuildEffectsNamed(state, names);
                }
                Logger::info("settings applied in " + std::to_string((nowNs() - start) / 1000000) + " ms");
            }
            control.reportScreenshots();
        }

        bool renderWithState(ContextState& state, uint32_t width, uint32_t height, bool larger);

        // The application's state is restored whatever happens. larger: the game's picture is state.gameWidth x gameHeight;
        // false if it didn't get into the window
        bool render(ContextState& state, uint32_t width, uint32_t height, bool larger)
        {
            Functions& gl = *state.device;
            int imageUnits = 0, textureUnitsUsed = textureUnits;
            for (const auto& named : state.effects)
            {
                imageUnits       = std::max(imageUnits, named.effect ? named.effect->imageUnits() : 0);
                textureUnitsUsed = std::max(textureUnitsUsed, named.effect ? named.effect->textureUnits() : 0);
            }
            for (const auto& maker : state.frameMakers)
                textureUnitsUsed = std::max(textureUnitsUsed, maker->textureUnits());
            state.state.capture(gl, state.device.compatibility, textureUnitsUsed, imageUnits);
            state.state.setDefaults(gl);
            const bool drawn = contained([&]() { return renderWithState(state, width, height, larger); },
                                         [](const std::string& what) {
                                             turnOff("drawing a frame", what);
                                             return false;
                                         });
            GLenum error = gl.GetError();
            if (error != GL_NO_ERROR)
            {
                static int reported = 0;
                if (reported++ < 5)
                {
                    Logger::debug("OpenGL error " + std::to_string(error) + " while applying the effects");
                }
                while (gl.GetError() != GL_NO_ERROR)
                {
                }
            }
            state.state.restore(gl);
            return drawn;
        }

        // a depth texture of a size and format, with the framebuffer that writes it
        void ensureDepthImage(ContextState& state, Image& image, GLenum& imageFormat, GLenum format, uint32_t width, uint32_t height)
        {
            Functions& gl = *state.device;
            if (imageFormat == format && image.width == width && image.height == height && image.texture)
                return;
            destroyImage(state.device, image);
            image.format = format;
            image.width  = width;
            image.height = height;
            image.levels = 1;
            gl.GenTextures(1, &image.texture);
            gl.ActiveTexture(GL_TEXTURE0);
            gl.BindTexture(GL_TEXTURE_2D, image.texture);
            gl.TexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
            gl.BindTexture(GL_TEXTURE_2D, 0);
            image.srgbView = image.texture;
            imageFormat    = format;
        }

        // the sized format of a depth attachment of the read framebuffer, GL_NONE if it has none (or one vkPost can't copy)
        GLenum depthAttachmentFormat(Functions& gl, GLenum attachment)
        {
            GLint depthBits = 0, stencilBits = 0, type = 0;
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, attachment, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits);
            // the window's depth and stencil are named apart (GL_DEPTH, GL_STENCIL) but usually one packed buffer, whose
            // multisampled copy needs the packed format (OpenGL ES checks that resolves don't change the format)
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, attachment == GL_DEPTH ? GL_STENCIL : attachment,
                                                   GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &stencilBits);
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, attachment, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
            const bool isFloat = static_cast<GLenum>(type) == GL_FLOAT;
            if (depthBits == 16 && stencilBits == 0)
                return GL_DEPTH_COMPONENT16;
            if (depthBits == 24)
                return stencilBits == 8 ? GL_DEPTH24_STENCIL8 : (stencilBits == 0 ? GL_DEPTH_COMPONENT24 : GL_NONE);
            if (depthBits == 32 && isFloat)
                return stencilBits == 8 ? GL_DEPTH32F_STENCIL8 : (stencilBits == 0 ? GL_DEPTH_COMPONENT32F : GL_NONE);
            if (depthBits == 32 && stencilBits == 0)
                return GL_DEPTH_COMPONENT32;
            return GL_NONE;
        }

        struct DepthSource
        {
            GLuint      framebuffer = 0;
            uint32_t    width = 0, height = 0;
            GLint       samples = 0;
            GLenum      format  = GL_NONE;
            std::string name;
        };

        // the depth buffer of a framebuffer (0: the window's), if it is one of the picture: of the window's aspect ratio
        bool depthSourceOf(ContextState& state, uint32_t framebuffer, uint32_t width, uint32_t height, GLint windowSamples, DepthSource& source)
        {
            Functions& gl = *state.device;
            if (framebuffer != 0)
            {
                if (!gl.IsFramebuffer(framebuffer))
                    return false;
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
                if (gl.CheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                    return false;
                GLint type = 0, name = 0, level = 0;
                gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
                if (type != GLint(GL_TEXTURE) && type != GLint(GL_RENDERBUFFER))
                    return false;
                gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
                GLint w = 0, h = 0, samples = 0;
                if (type == GLint(GL_TEXTURE))
                {
                    // the size of a texture of any kind needs direct state access, binding it needs its target
                    if (!gl.GetTextureLevelParameteriv)
                        return false;
                    gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &level);
                    gl.GetTextureLevelParameteriv(name, level, GL_TEXTURE_WIDTH, &w);
                    gl.GetTextureLevelParameteriv(name, level, GL_TEXTURE_HEIGHT, &h);
                    gl.GetTextureLevelParameteriv(name, level, GL_TEXTURE_SAMPLES, &samples);
                }
                else
                {
                    gl.BindRenderbuffer(GL_RENDERBUFFER, name);
                    gl.GetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w);
                    gl.GetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
                    gl.GetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &samples);
                }
                // shadow maps and other depth buffers aren't the picture's: the window's aspect ratio, at least half its size
                const bool aspect = w > 0 && h > 0 && std::abs(double(w) / h - double(width) / height) < 0.02 * double(width) / height;
                if (!aspect || uint32_t(w) * 2 < width)
                    return false;
                const GLenum format = depthAttachmentFormat(gl, GL_DEPTH_ATTACHMENT);
                if (format == GL_NONE)
                    return false;
                source = {framebuffer, uint32_t(w), uint32_t(h), samples, format,
                          "framebuffer object " + std::to_string(framebuffer) + " (" + std::to_string(w) + "x" + std::to_string(h) + ")"};
                return true;
            }
            // the window's depth buffer
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            GLint type = 0;
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_DEPTH, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
            if (type == GLint(GL_NONE))
                return false;
            const GLenum format = depthAttachmentFormat(gl, GL_DEPTH);
            if (format == GL_NONE)
                return false;
            source = {0, width, height, windowSamples, format, "the window"};
            return true;
        }

        // where the frame's depth buffer is: the depth attachment of a framebuffer object the application drew into last
        // that has the window's aspect ratio (games render into those and copy the picture into the window), else the
        // window's own depth buffer
        bool findDepthSource(ContextState& state, uint32_t width, uint32_t height, GLint windowSamples, DepthSource& source)
        {
            for (uint32_t framebuffer : takeRecentFramebuffers())
                if (depthSourceOf(state, framebuffer, width, height, windowSamples, source))
                    return true;
            return depthSourceOf(state, 0, width, height, windowSamples, source);
        }

        void copyDepth(ContextState& state, const DepthSource& source, uint32_t width, uint32_t height);

        // the depth the effects of this frame read: the frame's depth buffer, or the copy from before it was cleared
        void captureDepth(ContextState& state, uint32_t width, uint32_t height, GLint windowSamples)
        {
            Device& device      = state.device;
            device.depthTexture = 0;
            state.windowSamples = windowSamples;
            DepthSource source;
            if (!findDepthSource(state, width, height, windowSamples, source))
            {
                if (state.depthSource != "none")
                {
                    Logger::info("depth capture: no depth buffer found, depth is black");
                    state.depthSource = "none";
                }
                return;
            }
            if (state.depthSource != source.name)
            {
                Logger::info("depth capture: the depth buffer of " + source.name);
                state.depthSource = source.name;
            }
            const DepthCount count      = takeDepthCount(source.framebuffer);
            const bool       wasCopying = state.earlyClear.copying();
            if (config->getOption<bool>("depthBeforeClear", true))
                state.earlyClear.frame(count.clearedVertices, count.clearedVertices / 2, count.vertices);
            else
                state.earlyClear.reset();
            if (state.earlyClear.copying() && !wasCopying)
                Logger::info("the game clears its depth buffer before the end of the frame: the effects get the depth from before that");
            const bool early       = state.earlyClear.copying() && state.earlyFramebuffer == int64_t(source.framebuffer);
            state.earlyFramebuffer = -1;
            if (early)
                device.depthTexture = state.depth.texture;
            else
                copyDepth(state, source, width, height);
        }

        // copies a depth buffer into state.depth, flipped top down like the images of the chain
        void copyDepth(ContextState& state, const DepthSource& source, uint32_t width, uint32_t height)
        {
            Device&    device = state.device;
            Functions& gl     = *device;
            if (!state.depthFramebuffer)
                gl.GenFramebuffers(1, &state.depthFramebuffer);
            const bool   withStencil = source.format == GL_DEPTH24_STENCIL8 || source.format == GL_DEPTH32F_STENCIL8;
            const GLenum attachment  = withStencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
            gl.DepthMask(GL_TRUE); // the application's mask is restored afterwards

            GLuint   readFramebuffer = source.framebuffer;
            uint32_t readWidth = source.width, readHeight = source.height;
            if (source.samples > 0)
            {
                // a multisampled blit can't scale or flip: resolve at the size first
                ensureDepthImage(state, state.depthResolve, state.depthResolveFormat, source.format, source.width, source.height);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, state.depthFramebuffer);
                for (GLuint i = 0; i < 8; i++)
                    gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, 0, 0);
                gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, withStencil ? GL_DEPTH_ATTACHMENT : GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
                gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, state.depthResolve.texture, 0);
                drawBuffer(gl, GL_NONE);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, source.framebuffer);
                gl.BlitFramebuffer(0, 0, readWidth, readHeight, 0, 0, readWidth, readHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
                // read it back through a framebuffer of vkPost's own: the resolved copy
                if (!state.depthReadFramebuffer)
                    gl.GenFramebuffers(1, &state.depthReadFramebuffer);
                readFramebuffer = state.depthReadFramebuffer;
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
                for (GLuint i = 0; i < 8; i++)
                    gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, 0, 0);
                gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, withStencil ? GL_DEPTH_ATTACHMENT : GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
                gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, attachment, GL_TEXTURE_2D, state.depthResolve.texture, 0);
                gl.ReadBuffer(GL_NONE);
            }

            ensureDepthImage(state, state.depth, state.depthFormat, source.format, width, height);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, state.depthFramebuffer);
            for (GLuint i = 0; i < 8; i++)
                gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, 0, 0);
            gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, withStencil ? GL_DEPTH_ATTACHMENT : GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
            gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, state.depth.texture, 0);
            drawBuffer(gl, GL_NONE);
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
            gl.BlitFramebuffer(0, 0, readWidth, readHeight, 0, height, width, 0, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            if (readFramebuffer != 0 && readFramebuffer == state.depthReadFramebuffer)
            {
                gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, attachment, GL_TEXTURE_2D, 0, 0);
            }
            gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, 0, 0);
            device.depthTexture = state.depth.texture;
        }

        // the timestamps of this frame's slot; first the times of the frame that used the slot before, if they are there
        GLuint* beginTimestamps(ContextState& state)
        {
            Functions&   gl    = *state.device;
            const size_t count = state.effects.size() + 1;
            if (state.timestampsPerFrame != count || state.timestampQueries.empty())
            {
                if (!state.timestampQueries.empty())
                    gl.DeleteQueries(static_cast<GLsizei>(state.timestampQueries.size()), state.timestampQueries.data());
                state.timestampQueries.assign(count * ContextState::timestampFrames, 0);
                gl.GenQueries(static_cast<GLsizei>(state.timestampQueries.size()), state.timestampQueries.data());
                state.timestampsPerFrame = count;
                for (bool& issued : state.timestampIssued)
                    issued = false;
            }
            control.timingsUnavailable.clear();
            const int slot   = state.timestampFrame;
            GLuint*   stamps = &state.timestampQueries[slot * count];
            if (state.timestampIssued[slot])
            {
                GLuint available = 0;
                gl.GetQueryObjectuiv(stamps[count - 1], GL_QUERY_RESULT_AVAILABLE, &available);
                if (available)
                {
                    std::vector<GLuint64> times(count);
                    for (size_t i = 0; i < count; i++)
                        gl.GetQueryObjectui64v(stamps[i], GL_QUERY_RESULT, &times[i]);
                    std::vector<double> ms(count - 1);
                    for (size_t i = 0; i + 1 < count; i++)
                        ms[i] = static_cast<double>(times[i + 1] - times[i]) / 1e6; // nanoseconds
                    control.addTimings(state.timestampNames[slot], ms, nowNs());
                }
            }
            state.timestampIssued[slot] = true;
            state.timestampNames[slot].clear();
            for (const auto& effect : state.effects)
                state.timestampNames[slot].push_back(effect.name);
            state.timestampFrame = (slot + 1) % ContextState::timestampFrames;
            return stamps;
        }

        // copies the back buffer that is current for reading into an image, flipped (resolved first if multisampled)
        void copyBackBuffer(ContextState& state, const Image& target, GLenum colorBuffer, GLint samples)
        {
            Device&        device = state.device;
            Functions&     gl     = *device;
            const uint32_t width = target.width, height = target.height;
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            gl.ReadBuffer(colorBuffer);
            if (samples > 0)
            {
                const GLenum copyFormat = resolveFormat(gl, device.es, device.es ? GL_BACK : colorBuffer, target.format);
                if (state.multisampleResolve.width != width || state.multisampleResolve.height != height
                    || state.multisampleResolve.format != copyFormat)
                {
                    destroyImage(device, state.multisampleResolve);
                    state.multisampleResolve = createImage(device, copyFormat, width, height);
                }
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, device.framebuffer);
                gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, state.multisampleResolve.texture, 0);
                const GLenum drawBuffer = GL_COLOR_ATTACHMENT0;
                gl.DrawBuffers(1, &drawBuffer);
                gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, state.readFramebuffer);
                gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, state.multisampleResolve.texture, 0);
                gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
            }
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, device.framebuffer);
            for (GLuint i = 0; i < 8; i++)
            {
                gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, i == 0 ? target.texture : 0, 0);
            }
            gl.FramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
            const GLenum drawBuffer = GL_COLOR_ATTACHMENT0;
            gl.DrawBuffers(1, &drawBuffer);
            gl.BlitFramebuffer(0, 0, width, height, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }

        // supersampling: the game's picture into the chain's first image
        void scaleGamePicture(ContextState& state, GLenum colorBuffer, GLint samples)
        {
            const Image& target     = state.images[0];
            if (state.gameWidth == target.width && state.gameHeight == target.height) // (a window that is what it is)
                return copyBackBuffer(state, target, colorBuffer, samples);
            Downscaler&  downscaler = state.downscaler;
            const float  sharpness  = config->getOption<float>("supersamplingSharpness", 0.7f);
            if (!downscaler.fits(state.gameWidth, state.gameHeight, target.width, target.height, target.format) || downscaler.sharpness != sharpness)
            {
                downscaler.create(state.device, state.gameWidth, state.gameHeight, target.width, target.height, target.format, sharpness);
                Logger::info("supersampling: the game renders at " + std::to_string(state.gameWidth) + "x" + std::to_string(state.gameHeight) + ", the window is "
                             + std::to_string(target.width) + "x" + std::to_string(target.height));
            }
            copyBackBuffer(state, downscaler.game, colorBuffer, samples);
            downscaler.apply(state.device, target);
        }

        // The game renders fewer pixels than its window has: what it's scaled up with. (turned off while it runs, the game still
        // does, until its next start)
        UpscaleMode upscaleModeNow()
        {
            const UpscaleMode mode = parseUpscaleMode(config->getOption<std::string>("upscale", "off"));
            return mode == UpscaleMode::Off ? UpscaleMode::Bilinear : mode;
        }

        void ensureImage(ContextState& state, Image& image, GLenum format, uint32_t width, uint32_t height)
        {
            if (image.texture && image.width == width && image.height == height && image.format == format)
                return;
            destroyImage(state.device, image);
            image = createImage(state.device, format, width, height);
        }

        // a picture of the game's size into one of the window's
        void upscale(ContextState& state, Upscaler& upscaler, const Image& from, Image& to, bool hudMask)
        {
            const UpscaleMode mode      = upscaleModeNow();
            const ScaledSize  size      = {from.width, from.height, state.windowWidth, state.windowHeight};
            const float       sharpness = upscaleSharpness(config.get(), mode);
            hudMask                     = hudMask && mode == UpscaleMode::Temporal;
            if (!upscaler.fits(mode, size, from.format, sharpness, hudMask))
            {
                upscaler.create(state.device, config.get(), mode, size, from.format, sharpness, hudMask);
                if (&upscaler == &state.upscaler || &upscaler == &state.wineUpscaler)
                    Logger::info("upscaling (" + toLowerCopy(config->getOption<std::string>("upscale", "off")) + "): the game renders at " + std::to_string(size.width) + "x"
                                 + std::to_string(size.height) + ", the window is " + std::to_string(size.shownWidth) + "x" + std::to_string(size.shownHeight));
            }
            ensureImage(state, to, from.format, state.windowWidth, state.windowHeight);
            upscaler.apply(state.device, from, to);
        }

        // into the back buffer, flipped back
        void present(ContextState& state, const Image& image, GLenum colorBuffer)
        {
            Functions& gl = *state.device;
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            vkPost::gl::drawBuffer(gl, colorBuffer);
            if (state.hudMask)
            {
                // the alpha is vkPost's own: the window gets an opaque one
                const GLfloat opaque[] = {0.0f, 0.0f, 0.0f, 1.0f};
                gl.ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
                gl.ClearBufferfv(GL_COLOR, 0, opaque);
                gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
            }
            gl.Viewport(0, 0, image.width, image.height);
            gl.UseProgram(state.presentProgram);
            gl.ActiveTexture(GL_TEXTURE0);
            gl.BindTexture(GL_TEXTURE_2D, image.texture);
            gl.BindSampler(0, 0);
            gl.BindVertexArray(state.device.emptyVao);
            gl.DrawArrays(GL_TRIANGLES, 0, 3);
            if (state.hudMask)
                gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        }

        // the refresh rate of the screen, for the adaptive frame generation (as the Vulkan layer finds it)
        double refreshRate(ContextState& state, uint64_t now)
        {
            const double configured = config->getOption<float>("refreshRate", 0.0f);
            if (configured > 0.0)
                return std::clamp(configured, 24.0, 1000.0);
            if (state.refreshHz > 0.0 && now - state.refreshCheckNs < 10000000000ull)
                return state.refreshHz;
            state.refreshCheckNs = now;
            double found         = 0.0;
#if VKPOST_XCB
            found = x11::refreshRateOf(0);
#endif
#if VKPOST_WAYLAND
            if (found <= 0.0)
                found = waylandRefreshRate();
#endif
            state.refreshHz = found > 0.0 ? found : 60.0;
            return state.refreshHz;
        }

        // The frames that are shown besides this one, as the config says now. picture: this one, of the window's size
        void prepareExtraFrames(ContextState& state, const Image& picture, const std::string& message, bool screenshot)
        {
            const uint64_t now = nowNs();
            const double   took = state.lastFrameNs ? double(now - state.lastFrameNs) : 0.0;
            state.lastFrameNs  = now;
            if (took > 0.0)
                state.frameNs = state.frameNs > 0.0 ? 0.9 * state.frameNs + 0.1 * took : took;
            const PresentationMode mode = configuredPresentation(config.get());
            if (mode != state.presentation || mode.crtGamma != state.presentation.crtGamma)
            {
                destroyFrameMakers(state);
                if (mode.kind != PresentationMode::None && (mode != state.presentation))
                    Logger::info(mode.name() + " (" + mode.rate() + " the game's frames)");
                state.presentation    = mode;
                state.adaptiveCheckNs = now;
                state.gameFrameNs     = 0.0;
            }
            state.nextFrames.clear();
            if (mode.kind == PresentationMode::None || (screenshot && mode.kind == PresentationMode::FrameGeneration))
                return;

            uint32_t wanted = mode.extraFrames;
            if (mode.adaptive)
            {
                // the game's own time for a frame: without what showing vkPost's frames took
                if (took > 0.0)
                {
                    const double game = std::max(took - double(state.ownNs), 5e5);
                    state.gameFrameNs = state.gameFrameNs > 0.0 ? 0.9 * state.gameFrameNs + 0.1 * game : game;
                }
                const uint32_t current = state.frameFormat == GL_NONE ? std::min(2u, mode.extraFrames + 1) : state.generatedFrames + 1;
                wanted                 = current - 1;
                if (now - state.adaptiveCheckNs > 1000000000ull && state.gameFrameNs > 0.0 && !control.limiter.background())
                {
                    state.adaptiveCheckNs = now;
                    const double   hz     = refreshRate(state, now);
                    const uint32_t fits   = adaptiveFrameRate(state.gameFrameNs, hz, mode.extraFrames + 1, current);
                    if (fits != current)
                        Logger::info("adaptive frame generation: " + std::to_string(fits) + "x (the game makes " + std::to_string(int(std::lround(1e9 / state.gameFrameNs)))
                                     + " frames a second, the screen shows " + std::to_string(int(std::lround(hz))) + ")");
                    wanted = fits - 1;
                }
            }

            if (state.frameFormat != picture.format || state.framesWidth != picture.width || state.framesHeight != picture.height || state.framesHudMask != state.hudMask
                || state.generatedFrames != wanted)
            {
                destroyFrameMakers(state);
                state.errors.erase(std::remove_if(state.errors.begin(), state.errors.end(), [](const std::string& e) { return e.rfind("frameGeneration: ", 0) == 0; }),
                                   state.errors.end());
                state.frameFormat     = picture.format;
                state.framesWidth     = picture.width;
                state.framesHeight    = picture.height;
                state.framesHudMask   = state.hudMask;
                state.generatedFrames = wanted;
                try
                {
                    if (mode.kind == PresentationMode::CrtBeam)
                        for (uint32_t k = 0; k <= wanted; k++)
                            state.frameMakers.push_back(createBeamEffect(state.device, k, wanted + 1, mode.crtGamma, picture.format));
                    else if (mode.kind == PresentationMode::FrameGeneration)
                        for (uint32_t k = 1; k <= wanted; k++)
                            state.frameMakers.push_back(createReshadeEffect(state.device, config.get(), frameGenerationEffectName(k, wanted + 1, state.hudMask), picture.width, picture.height,
                                                                            picture.format));
                }
                catch (const std::exception& e)
                {
                    for (auto& maker : state.frameMakers)
                        maker->destroy(state.device);
                    state.frameMakers.clear();
                    Logger::err(mode.name() + " could not be set up: " + e.what());
                    state.errors.push_back("frameGeneration: " + mode.name() + ": " + e.what());
                }
            }
            state.shownPicture  = &picture;
            state.shownMessage  = message;
            state.extraEveryOne = mode.kind != PresentationMode::FrameGeneration;
            state.extraBlack    = mode.kind == PresentationMode::BlackFrames;
            if (mode.kind == PresentationMode::BlackFrames)
            {
                state.nextFrames.push_back(ContextState::gameFrame);
                state.nextFrames.insert(state.nextFrames.end(), wanted, ContextState::blackFrame);
            }
            else
            {
                for (size_t k = 0; k < state.frameMakers.size(); k++)
                    state.nextFrames.push_back(int(k));
                // the generated frames are between the last one and this one, the beam's are this one
                if (mode.kind == PresentationMode::FrameGeneration && !state.nextFrames.empty())
                    state.nextFrames.push_back(ContextState::gameFrame);
            }
        }

        // draws the first of them into the window
        void showNextFrame(ContextState& state)
        {
            const int next = state.nextFrames.front();
            state.nextFrames.pop_front();
            if (next == ContextState::blackFrame)
            {
                Functions&    gl      = *state.device;
                const GLfloat black[] = {0.0f, 0.0f, 0.0f, 1.0f};
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
                vkPost::gl::drawBuffer(gl, state.backBuffer);
                gl.ClearBufferfv(GL_COLOR, 0, black);
                return;
            }
            const Image* picture = state.shownPicture;
            if (next >= 0)
            {
                ensureImage(state, state.madeFrame, picture->format, picture->width, picture->height);
                state.frameMakers[size_t(next)]->apply(state.device, *picture, state.madeFrame);
                picture = &state.madeFrame;
                // (the message isn't moved along with the picture: it's drawn on each)
                if (state.presentation.kind == PresentationMode::FrameGeneration && !state.shownMessage.empty())
                    drawText(state, *picture, state.shownMessage, false);
            }
            else if (state.presentation.kind == PresentationMode::FrameGeneration && !state.shownMessage.empty())
            {
                drawText(state, *picture, state.shownMessage, false);
            }
            present(state, *picture, state.backBuffer);
        }

        // `supersampling`, and how small a game renders for `upscale`, are for its start: its windows and its settings are made for
        // the screen that it saw then
        void noteScreenSettings(bool larger)
        {
            static std::map<std::string, std::string> atStart, told;
            Config* c = config.get();
            if (inWine()) // (the resolution is in the game's own settings there, see supersampled_modes.hpp)
            {
                static bool was = wineScale::upscales();
                const bool  on  = parseUpscaleMode(c->getOption<std::string>("upscale", "off")) != UpscaleMode::Off;
                if (on && !was && !wineScale::upscales() && !wineScale::supersamples())
                    control.notify(tr("%1: from the next start of the game on", {"upscale"}));
                was = on;
                return;
            }
            const bool                               many = parseSupersampling(c->getOption<std::string>("supersampling", "off")).on();
            const Supersampling                      few  = many ? Supersampling() : upscaledScreen(c);
            const std::map<std::string, std::string> now  = {{"supersampling", many ? c->getOption<std::string>("supersampling") : "off"},
                                                             {"upscale", few.on() ? "on" : "off"},
                                                             {"renderScale", few.on() ? few.text() : "1"}};
            if (atStart.empty())
            {
                // (a window can become one of them after a few frames, see offscreen::adopt())
                static int frames = 0;
                const bool on     = many || few.on();
                if (!larger && on && ++frames < 10)
                    return;
                atStart = told = now;
                if (larger || !on)
                    return;
                if (const char* why = x11screen::whyNot())
                    Logger::warn(x11screen::setting() + ": not in this window: " + (*why ? why : "it wasn't opened with X11 by the game itself, SDL or GLFW"));
                return;
            }
            for (const char* option : {"supersampling", "upscale", "renderScale"})
            {
                const std::string& value = now.at(option);
                if (value == told.at(option))
                    continue;
                told[option] = value;
                // (a scale without upscaling means nothing, and with it turned on or off that's what is said)
                if (value != atStart.at(option) && !(std::strcmp(option, "renderScale") == 0 && (now.at("upscale") == "off" || atStart.at("upscale") == "off")))
                    control.notify(tr("%1: from the next start of the game on", {option}));
            }
        }

        bool renderWithState(ContextState& state, uint32_t width, uint32_t height, bool larger)
        {
            Device&    device = state.device;
            Functions& gl     = *device;

            gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
            GLboolean doubleBuffered = GL_TRUE;
            if (!device.es)
                gl.GetBooleanv(GL_DOUBLEBUFFER, &doubleBuffered);
            const GLenum colorBuffer = doubleBuffered ? GL_BACK : GL_FRONT;
            const GLenum format      = defaultFramebufferFormat(gl, device.es ? GL_BACK : doubleBuffered ? GL_BACK_LEFT : GL_FRONT_LEFT);
            GLint        samples     = 0;
            gl.GetIntegerv(GL_SAMPLE_BUFFERS, &samples);
            // upscaling: the effects work on the game's pixels, which are fewer than the window's
            const bool     upscales     = larger && (state.gameWidth < width || state.gameHeight < height);
            const uint32_t chainWidth   = upscales ? state.gameWidth : width;
            const uint32_t chainHeight  = upscales ? state.gameHeight : height;
            state.windowWidth           = width;
            state.windowHeight          = height;
            state.backBuffer            = colorBuffer;

            if (state.onlyScales)
            {
                if (!larger)
                    return true;
                ensureImage(state, state.images[0], format, chainWidth, chainHeight);
                if (upscales)
                {
                    copyBackBuffer(state, state.images[0], colorBuffer, samples);
                    upscale(state, state.upscaler, state.images[0], state.upscaled, false);
                }
                else
                {
                    scaleGamePicture(state, colorBuffer, samples);
                }
                present(state, upscales ? state.upscaled : state.images[0], colorBuffer);
                return true;
            }

            if (!state.built || state.width != chainWidth || state.height != chainHeight || state.format != format)
            {
                buildChain(state, chainWidth, chainHeight, format);
            }

            handleControls(state);
            noteScreenSettings(larger);
            control.updatePerformance(nowNs());

#if VKPOST_TESTS
            // tests/run-crash-tests.sh: a crash in the frame of that number
            static const long crashAt = std::getenv("VKPOST_TEST_GL_CRASH_AT") ? std::atol(std::getenv("VKPOST_TEST_GL_CRASH_AT")) : 0;
            static long       drawn   = 0;
            if (crashAt && ++drawn == crashAt)
            {
                int* volatile nowhere = reinterpret_cast<int*>(uintptr_t(8));
                *nowhere              = 1;
            }
#endif

            state.nextFrames.clear();
            const bool        effectsActive = control.effectsActive();
            const bool        split         = control.splitView && effectsActive;
            const bool        screenshot    = control.screenshotRequested;
            const std::string message       = control.visibleMessage();
            control.screenshotRequested     = false;

            if (!effectsActive && !screenshot && message.empty() && !larger)
            {
                return true;
            }

            // the back buffer, flipped into the chain's first image, or into the one that is scaled to it
            if (larger && !upscales)
                scaleGamePicture(state, colorBuffer, samples);
            else
                copyBackBuffer(state, state.images[0], colorBuffer, samples);

            const bool needsOriginal = std::any_of(state.effects.begin(), state.effects.end(), [](const auto& e) { return e.effect->usesOriginal(); });
            device.original          = Image();
            if ((split || (screenshot && control.screenshotOriginal) || needsOriginal) && effectsActive)
            {
                ensureImage(state, state.original, format, chainWidth, chainHeight);
                gl.CopyImageSubData(
                    state.images[0].texture, GL_TEXTURE_2D, 0, 0, 0, 0, state.original.texture, GL_TEXTURE_2D, 0, 0, 0, 0, chainWidth, chainHeight, 1);
                device.original = state.original;
            }

            // the draws and clears of the next frame count if this one's effects read depth
            setThreadWantsDepthClears(effectsActive && state.depthCapture);
            if (effectsActive && state.depthCapture)
            {
                captureDepth(state, state.gameWidth, state.gameHeight, samples);
            }
            else
            {
                device.depthTexture = 0;
            }

            int current = 0;
            if (effectsActive)
            {
                const bool timing = control.wantsTimings() && !state.effects.empty() && gl.QueryCounter;
                if (control.showTimings && !gl.QueryCounter)
                    control.timingsUnavailable = "GPU time: this OpenGL ES driver can't measure it (no GL_EXT_disjoint_timer_query)";
                GLuint*    stamps = nullptr;
                if (timing)
                {
                    stamps = beginTimestamps(state);
                    gl.QueryCounter(stamps[0], GL_TIMESTAMP);
                }
                const std::vector<bool>& paused = control.performance.paused();
                for (size_t j = 0; j < state.effects.size() && !bypassed; j++)
                {
                    // the performance mode leaves it out: the next one reads what it would have read
                    if (!(control.performance.on() && j < paused.size() && paused[j]))
                    {
                        state.effects[j].effect->apply(device, state.images[current], state.images[1 - current]);
                        current = 1 - current;
                    }
                    if (timing)
                        gl.QueryCounter(stamps[j + 1], GL_TIMESTAMP);
                }
                if (control.showTimings && state.effects.empty())
                    control.timingsUnavailable = "GPU time: no effects";
            }
            else if (control.showTimings)
            {
                control.timingsText.clear();
                control.timingsUnavailable = "GPU time: the effects are off";
            }
            if (upscales)
                upscale(state, state.upscaler, state.images[current], state.upscaled, effectsActive && state.hudMask);
            const Image& result   = upscales ? state.upscaled : state.images[current];
            const Image* original = &state.original;
            if (upscales && effectsActive && (split || (screenshot && control.screenshotOriginal)))
            {
                upscale(state, state.originalUpscaler, state.original, state.originalUpscaled, false);
                original = &state.originalUpscaled;
            }

            if (split)
            {
                drawSplit(state, *original, result);
            }
            // screenshots are taken before the message is drawn, like in the Vulkan layer
            if (screenshot)
            {
                const std::string base = makeScreenshotPath(control.screenshotDir, config->getAppName(), "");
                ScreenshotWriter::queue(
                    readImage(state, result), width, height, VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, base, control.screenshotOptions(false));
                if (control.screenshotOriginal && effectsActive)
                {
                    ScreenshotWriter::queue(readImage(state, *original),
                                            width,
                                            height,
                                            VK_FORMAT_R8G8B8A8_UNORM,
                                            VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                            base.substr(0, base.size() - 4) + "_original.png",
                                            control.screenshotOptions(true));
                }
            }

            if (effectsActive)
                prepareExtraFrames(state, result, message, screenshot);
            // (generated frames have the message drawn on them afterwards, and so has this one)
            const bool messageLater = !state.nextFrames.empty() && state.presentation.kind == PresentationMode::FrameGeneration;
            if ((!message.empty() && !messageLater) || split)
            {
                drawText(state, result, messageLater ? std::string() : message, split);
            }

            if (!state.nextFrames.empty())
                showNextFrame(state);
            else
                present(state, result, colorBuffer);
            return true;
        }
    } // namespace

    bool enabled()
    {
        initConfig();
        return !bypassed;
    }

    namespace
    {
        std::atomic<bool> zinkByVulkanLayer{false};
    } // namespace

    void vulkanLayerHandlesZink()
    {
        if (!zinkByVulkanLayer.exchange(true))
        {
            Logger::debug("vkPost's Vulkan layer is enabled for Mesa's Zink");
        }
    }

    bool zinkHandledByVulkanLayer()
    {
        return zinkByVulkanLayer.load();
    }

    namespace
    {
        // What vkPost has in an OpenGL context (current), made with its first frame; nullptr if it can't do anything there. With
        // the lock. scales: for supersampling, which also works with Zink
        ContextState* contextFor(void* context, Functions::GetProcAddress getProcAddress, bool scales, uint32_t width, uint32_t height)
        {
            initConfig();
            if (bypassed)
                return nullptr;
            auto       known = contexts.find(context);
            const bool isNew = known == contexts.end();
            if (isNew) // (made before it's put there: without memory for it there must be no empty one)
            {
                watchForEnd(true);
                known = contexts.emplace(context, std::make_unique<ContextState>()).first;
            }
            auto& slot = known->second;
            if (isNew)
            {
                slot->usable = contained([&]() { return initContext(*slot, getProcAddress, scales); },
                                         [&](const std::string& what) {
                                             turnOff("setting up an OpenGL context", what);
                                             slot->unusableReason = what;
                                             return false;
                                         });
                if (slot->usable)
                {
                    // the context's own objects, created with its state saved like everything vkPost does in it
                    Functions& gl = *slot->device;
                    slot->state.capture(gl, slot->device.compatibility, textureUnits);
                    slot->state.setDefaults(gl);
                    contained([&]() { createContextObjects(*slot); },
                              [&](const std::string& what) {
                                  slot->usable         = false;
                                  slot->unusableReason = what;
                                  if (crashHappened())
                                      turnOff("setting up an OpenGL context", what);
                              });
                    slot->state.restore(gl);
                    while (gl.GetError() != GL_NO_ERROR)
                    {
                    }
                }
                if (!bypassed && slot->device->GetString)
                {
                    auto text = [&](GLenum name) {
                        const GLubyte* value = slot->device->GetString(name);
                        return std::string(value ? reinterpret_cast<const char*>(value) : "?");
                    };
                    Logger::remember("GPU: " + text(GL_RENDERER) + ", OpenGL " + text(GL_VERSION) + ", window " + std::to_string(width) + "x" + std::to_string(height));
                }
                if (!slot->skipReason.empty())
                {
                    Logger::info(slot->skipReason);
                }
                else if (!slot->usable)
                {
                    Logger::err("vkPost can't apply effects in this OpenGL context: " + slot->unusableReason);
                    runRecord().start(config.get(), "opengl");
                    runRecord().setAll("error", {"this OpenGL context: " + slot->unusableReason});
                    runRecord().write();
                }
            }
            return slot->usable && !bypassed ? slot.get() : nullptr;
        }

        // The effects of a frame; returns the wait of maxFrameLatency, to be done without the lock. drawn: the picture is in the
        // window (supersampling)
        std::function<void()> beforeSwapLocked(void* context, uint32_t width, uint32_t height, Functions::GetProcAddress getProcAddress, uint32_t gameWidth,
                                               uint32_t gameHeight, bool& drawn)
    {
        if (!context || width == 0 || height == 0)
        {
            return nullptr;
        }
        std::lock_guard<OwnedMutex> lock(mutex);
        ContextState* slot = contextFor(context, getProcAddress, gameWidth && gameHeight, width, height);
        if (!slot)
        {
            return nullptr;
        }
        if (!swaps)
        {
            swaps = true;
            swapping++;
        }
        const bool larger = gameWidth && gameHeight;
        slot->gameWidth   = larger ? gameWidth : width;
        slot->gameHeight  = larger ? gameHeight : height;
        drawn             = render(*slot, width, height, larger);
        if (bypassed) // it failed
        {
            return nullptr;
        }

        // maxFrameLatency: a fence after this frame; the game goes on once the GPU finished the frame of maxFrameLatency - 1
        // swaps ago (1: this one), so that no frames wait in a queue and add input lag
        Functions& gl = *slot->device;
        if (control.maxFrameLatency <= 0)
        {
            for (GLsync sync : slot->latencyFences)
                gl.DeleteSync(sync);
            slot->latencyFences.clear();
            return nullptr;
        }
        if (GLsync sync = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0))
            slot->latencyFences.push_back(sync);
        if (slot->latencyFences.size() < size_t(control.maxFrameLatency))
            return nullptr;
        GLsync oldest = slot->latencyFences.front();
        slot->latencyFences.pop_front();
        auto clientWaitSync = gl.ClientWaitSync;
        auto deleteSync     = gl.DeleteSync;
        return [oldest, clientWaitSync, deleteSync] {
            clientWaitSync(oldest, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000);
            deleteSync(oldest);
        };
    }
    } // namespace

    namespace
    {
        void attach(Functions& gl, GLenum target, GLuint framebuffer, GLuint texture)
        {
            gl.BindFramebuffer(target, framebuffer);
            for (GLuint i = 0; i < 8; i++)
                gl.FramebufferTexture2D(target, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, i == 0 ? texture : 0, 0);
            gl.FramebufferRenderbuffer(target, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
            const GLenum buffer = GL_COLOR_ATTACHMENT0;
            if (target == GL_READ_FRAMEBUFFER)
                gl.ReadBuffer(buffer);
            else
                gl.DrawBuffers(1, &buffer);
        }

        bool scaleWithState(ContextState& state, const WinePicture& what)
        {
            Device&    device = state.device;
            Functions& gl     = *device;
            if (what.texture)
            {
                attach(gl, GL_READ_FRAMEBUFFER, state.readFramebuffer, what.texture);
            }
            else
            {
                gl.BindFramebuffer(GL_READ_FRAMEBUFFER, what.framebuffer);
                gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
                GLint samples = 0;
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, what.framebuffer); // (the one that is asked)
                gl.GetIntegerv(GL_SAMPLE_BUFFERS, &samples);
                if (samples > 0)
                    return false;
            }
            GLint red = 8, type = GL_NONE;
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &red);
            gl.GetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
            const GLenum format    = type == GL_FLOAT ? GL_RGBA16F : red == 10 ? GL_RGB10_A2 : GL_RGBA8;
            const auto   copyInto  = [&](const Image& image) { // (upside down, as OpenGL has it: the filters are the same both ways)
                attach(gl, GL_DRAW_FRAMEBUFFER, device.framebuffer, image.texture);
                gl.BlitFramebuffer(0, 0, what.gameWidth, what.gameHeight, 0, 0, what.gameWidth, what.gameHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            };
            if (what.gameWidth < what.width || what.gameHeight < what.height)
            {
                state.windowWidth  = what.width;
                state.windowHeight = what.height;
                ensureImage(state, state.wineGame, format, what.gameWidth, what.gameHeight);
                copyInto(state.wineGame);
                upscale(state, state.wineUpscaler, state.wineGame, state.scaled, false);
            }
            else
            {
                const float sharpness = config->getOption<float>("supersamplingSharpness", 0.7f);
                Downscaler& scaler    = state.wineDownscaler;
                if (!scaler.fits(what.gameWidth, what.gameHeight, what.width, what.height, format) || scaler.sharpness != sharpness)
                {
                    scaler.create(device, what.gameWidth, what.gameHeight, what.width, what.height, format, sharpness);
                    destroyImage(device, state.scaled);
                    state.scaled = createImage(device, format, what.width, what.height);
                    Logger::info("supersampling: the game renders at " + std::to_string(what.gameWidth) + "x" + std::to_string(what.gameHeight) + ", the window is "
                                 + std::to_string(what.width) + "x" + std::to_string(what.height));
                }
                copyInto(scaler.game);
                scaler.apply(device, state.scaled);
            }
            if (what.texture)
                return true;
            attach(gl, GL_READ_FRAMEBUFFER, state.readFramebuffer, state.scaled.texture);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            vkPost::gl::drawBuffer(gl, GL_BACK);
            gl.BlitFramebuffer(0, 0, what.width, what.height, 0, 0, what.width, what.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            return true;
        }
    } // namespace

    uint32_t scaleForWine(void* context, Functions::GetProcAddress getProcAddress, const WinePicture& what)
    {
        if (!context || !what.width || !what.height || !what.gameWidth || !what.gameHeight)
            return 0;
        std::lock_guard<OwnedMutex> lock(mutex);
        ContextState* state = contextFor(context, getProcAddress, true, what.width, what.height);
        if (!state)
            return 0;
        Functions& gl = *state->device;
        state->state.capture(gl, state->device.compatibility, textureUnits);
        state->state.setDefaults(gl);
        bool done = contained([&]() { return scaleWithState(*state, what); },
                              [](const std::string& why) {
                                  turnOff("scaling the game's picture", why);
                                  return false;
                              });
        while (gl.GetError() != GL_NO_ERROR)
            done = false;
        state->state.restore(gl);
        return !done ? 0 : what.texture ? state->scaled.texture : 1;
    }

    void notify(const std::string& message)
    {
        std::lock_guard<OwnedMutex> lock(mutex);
        if (config && !bypassed)
            control.notify(message);
    }

    namespace
    {
        // the context that has just drawn a frame, with the lock
        ContextState* drawnContext(void* context)
        {
            const auto found = contexts.find(context);
            return bypassed || found == contexts.end() || !found->second->usable ? nullptr : found->second.get();
        }
    } // namespace

    ExtraFrames extraFrames(void* context)
    {
        ExtraFrames                 extra;
        std::lock_guard<OwnedMutex> lock(mutex);
        ContextState* const         state = drawnContext(context);
        if (!state || state->nextFrames.empty())
            return extra;
        extra.count     = int(state->nextFrames.size());
        extra.everyOne  = state->extraEveryOne;
        extra.black     = state->extraBlack;
        extra.spacingNs = uint64_t(std::min(state->frameNs / double(extra.count + 1), 50e6));
        return extra;
    }

    bool nextFrame(void* context)
    {
        std::lock_guard<OwnedMutex> lock(mutex);
        ContextState* const         state = drawnContext(context);
        if (!state || state->nextFrames.empty())
            return false;
        Functions& gl    = *state->device;
        int        units = textureUnits, images = 0;
        for (const auto& maker : state->frameMakers)
        {
            units  = std::max(units, maker->textureUnits());
            images = std::max(images, maker->imageUnits());
        }
        state->state.capture(gl, state->device.compatibility, units, images);
        state->state.setDefaults(gl);
        const bool drawn = contained(
            [&]() {
                showNextFrame(*state);
                return true;
            },
            [](const std::string& what) {
                turnOff("drawing a frame between the game's", what);
                return false;
            });
        while (gl.GetError() != GL_NO_ERROR)
        {
        }
        state->state.restore(gl);
        return drawn;
    }

    void framesShown(void* context, uint64_t ns)
    {
        std::lock_guard<OwnedMutex> lock(mutex);
        if (ContextState* const state = drawnContext(context))
            state->ownNs = ns;
    }

    bool beforeSwap(void* context, uint32_t width, uint32_t height, Functions::GetProcAddress getProcAddress, uint32_t gameWidth, uint32_t gameHeight)
    {
        watchForEnd();
        bool drawn = false;
        // the wait for the GPU is done without the lock, other contexts' threads go on meanwhile
        if (std::function<void()> wait = beforeSwapLocked(context, width, height, getProcAddress, gameWidth, gameHeight, drawn))
            wait();
        return drawn;
    }

    void limitFrame(bool afterSwap, uint64_t window, uint32_t x11Drawable)
    {
        if (afterSwap && swaps)
        {
            swaps = false;
            swapping--;
            watchForEnd();
        }
        // the limiter has a lock of its own: the wait doesn't keep other contexts' threads waiting
        if (bypassed || control.limiter.early() != afterSwap)
            return;
        control.focusWindow.store(x11Drawable, std::memory_order_relaxed);
        caught([&]() { control.limiter.wait(window); }, [](const std::string&) {});
    }

    namespace
    {
        // the framebuffer objects bound for drawing since the last swap of this thread, the last one first
        thread_local uint32_t recentFramebuffers[4] = {};
        thread_local int      recentFramebufferCount = 0;
    } // namespace

    void framebufferBound(uint32_t framebuffer)
    {
        if (recentFramebufferCount > 0 && recentFramebuffers[0] == framebuffer)
            return;
        int found = recentFramebufferCount;
        for (int i = 0; i < recentFramebufferCount; i++)
            if (recentFramebuffers[i] == framebuffer)
                found = i;
        if (found == recentFramebufferCount && recentFramebufferCount < 4)
            recentFramebufferCount++;
        for (int i = std::min(found, 3); i > 0; i--)
            recentFramebuffers[i] = recentFramebuffers[i - 1];
        recentFramebuffers[0] = framebuffer;
    }

    thread_local constinit uint64_t drawnVertices = 0;

    namespace
    {
        // per thread, for the framebuffers it drew into in this frame; the last one is the bound one
        thread_local DepthCount depthCounts[8]        = {};
        thread_local int        depthCountNumber      = 0;
        thread_local uint32_t   drawFramebuffer       = 0;
        thread_local bool       threadWantsDepthClear = false; // the context of its last swap has effects that read depth

        // what was drawn since the last call was drawn into the bound framebuffer
        DepthCount& countDrawn()
        {
            int i = 0;
            while (i < depthCountNumber && depthCounts[i].framebuffer != drawFramebuffer)
                i++;
            if (i == depthCountNumber)
            {
                // more than there's room for in a frame: the picture's framebuffer is hardly the ninth one, but the last
                if (depthCountNumber == 8)
                    i = 7;
                else
                    depthCountNumber++;
                depthCounts[i]             = DepthCount();
                depthCounts[i].framebuffer = drawFramebuffer;
            }
            depthCounts[i].vertices += drawnVertices;
            drawnVertices = 0;
            return depthCounts[i];
        }
    } // namespace

    void setThreadWantsDepthClears(bool wants)
    {
        if (wants == threadWantsDepthClear)
            return;
        threadWantsDepthClear = wants;
        drawnVertices         = 0;
        depthCountNumber      = 0;
    }

    DepthCount takeDepthCount(uint32_t framebuffer)
    {
        DepthCount result;
        countDrawn();
        for (int i = 0; i < depthCountNumber; i++)
            if (depthCounts[i].framebuffer == framebuffer)
                result = depthCounts[i];
        depthCountNumber = 0;
        return result;
    }

    void drawFramebufferChanges(uint32_t framebuffer)
    {
        if (framebuffer == drawFramebuffer)
            return;
        if (threadWantsDepthClear)
            countDrawn();
        drawnVertices   = 0;
        drawFramebuffer = framebuffer;
    }

    TextureSettings textureSettingsAtStart()
    {
        static const TextureSettings settings = [] {
            TextureSettings result;
            if (!enabled())
                return result;
            Config*     c    = config.get();
            UpscaleMode mode = parseUpscaleMode(c->getOption<std::string>("upscale", "off"));
            if (parseSupersampling(c->getOption<std::string>("supersampling", "off")).on())
                mode = UpscaleMode::Off;
            uint32_t   screenWidth = 0, screenHeight = 0, width = 0, height = 0;
            const bool resolution  = configuredRenderResolution(c, width, height);
            if (inWine() && !resolution) // the player sets the resolution in the game, renderScale isn't used
                mode = UpscaleMode::Off;
#if VKPOST_XCB
            if (mode != UpscaleMode::Off && resolution)
                x11::monitorSize(screenWidth, screenHeight);
#endif
            result = textureSettings(c, upscaledTextureScale(c, mode, screenWidth));
            if (result.on())
                Logger::info("the game's textures: " + (result.anisotropy > 1.0f ? std::to_string(int(result.anisotropy)) + "x anisotropic filtering, " : std::string())
                             + "level of detail " + numberText(result.lodBias, 3));
            return result;
        }();
        return settings;
    }

    bool followsDepth()
    {
        static const bool follows = enabled() && config->getOption<bool>("depthCapture", false) && config->getOption<bool>("depthBeforeClear", true);
        return follows;
    }

    bool wantsDepthClears()
    {
        return threadWantsDepthClear;
    }

    void beforeDepthClear(void* context)
    {
        std::lock_guard<OwnedMutex> lock(mutex);
        auto                        found = contexts.find(context);
        if (bypassed || found == contexts.end() || !found->second->usable || !found->second->depthCapture)
            return;
        ContextState& state = *found->second;
        Functions&    gl    = *state.device;
        // a clear that does nothing, or only in a part of the picture (a mirror, a second player's view), isn't one
        GLboolean writes = GL_TRUE;
        gl.GetBooleanv(GL_DEPTH_WRITEMASK, &writes);
        if (!writes)
            return;
        if (gl.IsEnabled(GL_SCISSOR_TEST))
        {
            GLint box[4] = {};
            gl.GetIntegerv(GL_SCISSOR_BOX, box);
            if (uint64_t(std::max(box[2], 0)) * 2 < state.gameWidth || uint64_t(std::max(box[3], 0)) * 2 <= state.gameHeight)
                return;
        }
        DepthCount&    count    = countDrawn();
        const uint64_t vertices = count.vertices;
        count.vertices          = 0;
        count.clearedVertices   = std::max(count.clearedVertices, vertices);
        if (!state.earlyClear.copyBefore(vertices))
            return;
        contained(
            [&]() {
                crashStep("copying the depth buffer");
                state.state.capture(gl, state.device.compatibility, textureUnits);
                state.state.setDefaults(gl);
                DepthSource source;
                if (depthSourceOf(state, drawFramebuffer, state.gameWidth, state.gameHeight, state.windowSamples, source))
                {
                    copyDepth(state, source, state.gameWidth, state.gameHeight);
                    state.earlyFramebuffer = int64_t(source.framebuffer);
                }
                state.state.restore(gl);
            },
            [&](const std::string& what) { turnOff("copying the depth buffer", what); });
    }

    std::vector<uint32_t> takeRecentFramebuffers()
    {
        std::vector<uint32_t> list(recentFramebuffers, recentFramebuffers + recentFramebufferCount);
        recentFramebufferCount = 0;
        return list;
    }

    void contextDestroyed(void* context)
    {
        std::lock_guard<OwnedMutex> lock(mutex);
        auto found = contexts.find(context);
        if (found == contexts.end())
            return;
        // after a crash nobody knows what state its objects are in: they are left alone
        if (crashHappened())
            (void) found->second.release();
        contexts.erase(found);
        // no window left to show the menu in
        if (contexts.empty() && !crashHappened())
            control.releaseInput();
    }

    void finish(std::chrono::milliseconds longest)
    {
        static std::atomic<bool> done{false};
        if (done.exchange(true))
            return;
        bypassed       = true;
        const auto end = std::chrono::steady_clock::now() + longest;
        // the frame another thread is at, whose shaders may just be compiled, and its way to the screen: the driver does
        // some of its work only there
        const bool locked = mutex.lockAtEnd(longest);
        for (int i = 0; locked && i < 125 && swapping > (swaps ? 1 : 0) && std::chrono::steady_clock::now() < end; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        ScreenshotWriter::finish();
        if (!locked)
            return;
        control.end();
        mutex.unlock();
    }

    void useWaylandDisplay(wl_display* display)
    {
#if VKPOST_WAYLAND
        // called from eglGetDisplay, before the config is read
        if (!crashHappened())
            contained([&]() { setWaylandDisplay(display); }, [](const std::string& what) { turnOff("listening to the window's keyboard", what); });
#else
        (void) display;
#endif
    }

    void waylandDisplayCloses(wl_display* display)
    {
#if VKPOST_WAYLAND
        // (vkPost closes connections of its own through here, too, and holds its locks then)
        if (display && usesWaylandDisplay(display) && !crashHappened())
            contained([&]() { releaseWaylandDisplay(display); }, [](const std::string& what) { turnOff("closing a window", what); });
#else
        (void) display;
#endif
    }
} // namespace vkPost::gl

namespace vkPost
{
    void finishAtEnd(std::chrono::milliseconds longest)
    {
        gl::finish(longest);
    }

    void turnOff(const char* where, const std::string& why)
    {
        if (gl::bypassed.exchange(true))
            return;
        RuntimeControl::dropInput();
        Logger::err(std::string("vkPost failed in ") + where + ": " + why);
        const std::string log = writeCrashLog(where, why);
        Logger::err("vkPost turned itself off, the game goes on without effects" + (log.empty() ? std::string() : ". The crash log is " + log));
    }
} // namespace vkPost
