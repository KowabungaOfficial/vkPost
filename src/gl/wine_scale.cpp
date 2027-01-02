#include "wine_scale.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include <link.h>

#include "config.hpp"
#include "gl_runtime.hpp"
#include "program_end.hpp"
#include "real_function.hpp"
#include "runtime_control.hpp"
#include "supersampling.hpp"
#include "upscaling.hpp"
#include "wine_window.hpp"

namespace vkPost::gl::wineScale
{
    namespace
    {
        constexpr unsigned TRIANGLE_STRIP = 0x0005, TEXTURE_2D = 0x0DE1, COLOR_BUFFER_BIT = 0x4000, LINEAR = 0x2601, VIEWPORT = 0x0BA2, TEXTURE_BINDING_2D = 0x8069,
                           DRAW_FRAMEBUFFER_BINDING = 0x8CA6, READ_FRAMEBUFFER_BINDING = 0x8CAA, TEXTURE_WIDTH = 0x1000, TEXTURE_HEIGHT = 0x1001,
                           TEXTURE_MIN_FILTER = 0x2801, TEXTURE_MAG_FILTER = 0x2800;

        using Blit = void (*)(int, int, int, int, int, int, int, int, unsigned, unsigned);
        using Draw = void (*)(unsigned, int, int);
        std::atomic<void*> nextBlit{nullptr}, nextDraw{nullptr};

        RealFunction real_glXGetCurrentContext{"glXGetCurrentContext", GLX};
        RealFunction real_glXGetProcAddressARB{"glXGetProcAddressARB", GLX};
        RealFunction real_eglGetCurrentContext{"eglGetCurrentContext", EGL};
        RealFunction real_eglGetProcAddress{"eglGetProcAddress", EGL};

        void* glxFunction(const char* name)
        {
            return reinterpret_cast<void* (*) (const unsigned char*)>(real_glXGetProcAddressARB.get())(reinterpret_cast<const unsigned char*>(name));
        }
        void* eglFunction(const char* name)
        {
            return reinterpret_cast<void* (*) (const char*)>(real_eglGetProcAddress.get())(name);
        }

        // the current context, and how to get its functions
        struct Current
        {
            void*                     context = nullptr;
            Functions::GetProcAddress get     = nullptr;

            Current()
            {
                // (Proton uses one or the other, GLX by default on X11)
                if (auto egl = reinterpret_cast<void* (*) ()>(real_eglGetCurrentContext.get()); egl && real_eglGetProcAddress.get())
                    if ((context = egl()))
                        get = eglFunction;
                if (auto glx = reinterpret_cast<void* (*) ()>(real_glXGetCurrentContext.get()); !context && glx && real_glXGetProcAddressARB.get())
                    if ((context = glx()))
                        get = glxFunction;
            }
            template<typename Function>
            Function function(const char* name) const
            {
                return reinterpret_cast<Function>(get(name));
            }
        };

        // Whether a call comes from the part of Wine that shows windows: not from the game, whose calls take another way
        bool fromWine(const void* caller)
        {
            struct Range
            {
                uintptr_t from = 0, to = 0;
            };
            // (they are never unloaded; looked up again until one is there)
            static std::atomic<uintptr_t> known[6] = {}; // from and to of win32u.so, winex11.so and winewayland.so
            const uintptr_t               address   = reinterpret_cast<uintptr_t>(caller);
            static std::atomic<int>       looked{0};
            for (int again = 0; again < 2; again++)
            {
                for (int i = 0; i < 6; i += 2)
                    if (address >= known[i] && address < known[i + 1])
                        return true;
                if (looked.load(std::memory_order_relaxed) >= 3 || again)
                    return false;
                looked++;
                dl_iterate_phdr(
                    [](dl_phdr_info* info, size_t, void*) {
                        static constexpr const char* names[] = {"/win32u.so", "/winex11.so", "/winewayland.so"};
                        const char*                  slash   = info->dlpi_name ? std::strrchr(info->dlpi_name, '/') : nullptr;
                        for (int i = 0; slash && i < 3; i++)
                        {
                            if (std::strcmp(slash, names[i]) != 0)
                                continue;
                            uintptr_t from = ~uintptr_t(0), to = 0;
                            for (int part = 0; part < info->dlpi_phnum; part++)
                                if (info->dlpi_phdr[part].p_type == PT_LOAD)
                                {
                                    from = std::min<uintptr_t>(from, info->dlpi_addr + info->dlpi_phdr[part].p_vaddr);
                                    to   = std::max<uintptr_t>(to, info->dlpi_addr + info->dlpi_phdr[part].p_vaddr + info->dlpi_phdr[part].p_memsz);
                                }
                            known[2 * i + 1] = to;
                            known[2 * i]     = from;
                        }
                        return 0;
                    },
                    nullptr);
            }
            return false;
        }

        // whether a picture of the game's size is vkPost's to scale to this one
        bool scales(int width, int height, int gameWidth, int gameHeight)
        {
            if (width <= 0 || height <= 0 || gameWidth <= 0 || gameHeight <= 0 || (width == gameWidth && height == gameHeight))
                return false;
            return supersamples() ? width <= gameWidth && height <= gameHeight : width >= gameWidth && height >= gameHeight;
        }

        void blitFramebuffer(int x, int y, int gameWidth, int gameHeight, int toX, int toY, int width, int height, unsigned mask, unsigned filter)
        {
            const Blit next = reinterpret_cast<Blit>(nextBlit.load(std::memory_order_relaxed));
            if (mask == COLOR_BUFFER_BIT && filter == LINEAR && !x && !y && !toX && !toY && scales(width, height, gameWidth, gameHeight) && fromWine(__builtin_return_address(0)))
            {
                const Current current;
                int           into = -1, from = 0;
                if (current.context)
                {
                    const auto getIntegerv = current.function<void (*)(unsigned, int*)>("glGetIntegerv");
                    getIntegerv(DRAW_FRAMEBUFFER_BINDING, &into);
                    getIntegerv(READ_FRAMEBUFFER_BINDING, &from);
                }
                if (into == 0 && from > 0)
                {
                    frame(unsigned(gameWidth), unsigned(gameHeight));
                    if (scaleForWine(current.context, current.get, {uint32_t(from), 0, uint32_t(gameWidth), uint32_t(gameHeight), uint32_t(width), uint32_t(height)}))
                        return;
                }
            }
            if (next)
                next(x, y, gameWidth, gameHeight, toX, toY, width, height, mask, filter);
        }

        void drawArrays(unsigned mode, int first, int count)
        {
            const Draw next = reinterpret_cast<Draw>(nextDraw.load(std::memory_order_relaxed));
            if (mode != TRIANGLE_STRIP || first != 0 || count != 4 || !fromWine(__builtin_return_address(0)))
            {
                if (next)
                    next(mode, first, count);
                return;
            }
            // the game's picture is a texture here, drawn into the whole window with the gamma ramp
            const Current current;
            uint32_t      scaled = 0;
            int           texture = 0;
            if (current.context)
            {
                int        into = -1, width = 0, height = 0, viewport[4] = {};
                const auto getIntegerv = current.function<void (*)(unsigned, int*)>("glGetIntegerv");
                const auto getLevel    = current.function<void (*)(unsigned, int, unsigned, int*)>("glGetTexLevelParameteriv");
                getIntegerv(DRAW_FRAMEBUFFER_BINDING, &into);
                getIntegerv(VIEWPORT, viewport);
                getIntegerv(TEXTURE_BINDING_2D, &texture);
                if (texture && getLevel)
                {
                    getLevel(TEXTURE_2D, 0, TEXTURE_WIDTH, &width);
                    getLevel(TEXTURE_2D, 0, TEXTURE_HEIGHT, &height);
                }
                if (into == 0 && !viewport[0] && !viewport[1] && scales(viewport[2], viewport[3], width, height))
                {
                    frame(unsigned(width), unsigned(height));
                    scaled = scaleForWine(current.context, current.get, {0, uint32_t(texture), uint32_t(width), uint32_t(height), uint32_t(viewport[2]), uint32_t(viewport[3])});
                }
            }
            const auto bind = scaled ? current.function<void (*)(unsigned, unsigned)>("glBindTexture") : nullptr;
            if (bind)
            {
                const auto parameter = current.function<void (*)(unsigned, unsigned, int)>("glTexParameteri");
                bind(TEXTURE_2D, scaled);
                parameter(TEXTURE_2D, TEXTURE_MIN_FILTER, LINEAR);
                parameter(TEXTURE_2D, TEXTURE_MAG_FILTER, LINEAR);
            }
            if (next)
                next(mode, first, count);
            if (bind)
                bind(TEXTURE_2D, unsigned(texture));
        }
    } // namespace

    namespace
    {
        enum class Scaling
        {
            None,
            Supersampling,
            Upscaling,
        };
        Scaling atStart()
        {
            static const Scaling scaling = []() {
                if (!inWine())
                    return Scaling::None;
                Config config(true, "");
                if (isBypassed(&config))
                    return Scaling::None;
                if (parseSupersampling(config.getOption<std::string>("supersampling", "off")).on())
                    return Scaling::Supersampling;
                return parseUpscaleMode(config.getOption<std::string>("upscale", "off")) != UpscaleMode::Off ? Scaling::Upscaling : Scaling::None;
            }();
            return scaling;
        }
    } // namespace

    bool supersamples()
    {
        return atStart() == Scaling::Supersampling;
    }

    bool upscales()
    {
        return atStart() == Scaling::Upscaling;
    }

    void* hookFor(const char* name, void* next)
    {
        const bool blit = std::strcmp(name, "glBlitFramebuffer") == 0;
        if ((!blit && std::strcmp(name, "glDrawArrays") != 0) || !next || atStart() == Scaling::None)
            return nullptr;
        // (the same one for GLX and EGL, as everywhere)
        (blit ? nextBlit : nextDraw) = next;
        return blit ? reinterpret_cast<void*>(&blitFramebuffer) : reinterpret_cast<void*>(&drawArrays);
    }

    void frame(unsigned width, unsigned height)
    {
        if (!supersamples())
            return;
        if (const std::string message = wineWindowFrame(width, height, false); !message.empty())
            notify(message);
    }
} // namespace vkPost::gl::wineScale
