#include "wine_wayland.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>

#include "config.hpp"
#include "logger.hpp"
#include "real_function.hpp"
#include "supersampled_modes.hpp"
#include "supersampling.hpp"
#include "wine_scale.hpp"
#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

using namespace vkPost;
using namespace vkPost::gl;

namespace
{
    RealFunction real_create{"wl_egl_window_create", WAYLAND_EGL};
    RealFunction real_destroy{"wl_egl_window_destroy", WAYLAND_EGL};
    RealFunction real_resize{"wl_egl_window_resize", WAYLAND_EGL};

    using Create  = void* (*) (void*, int, int);
    using Destroy = void (*)(void*);
    using Resize  = void (*)(void*, int, int, int, int);

    struct Window
    {
        wineWayland::Size told;            // the game's
        bool              other  = false;  // than on the screen
        bool              failed = false;
        uint64_t          mode   = 0;      // the resolution that the desktop had then
    };
    std::mutex                                 mutex;
    std::unordered_map<unsigned long, Window>& windows()
    {
        static auto* const all = new std::unordered_map<unsigned long, Window>(); // (never freed: games draw until the very end)
        return *all;
    }
    std::atomic<int>  count{0};
    thread_local bool own = false; // vkPost's own

    const Supersampling& supersampling()
    {
        static const Supersampling value = parseSupersampling(Config(true, "").getOption<std::string>("supersampling", "off"));
        return value;
    }

    // the resolution that the program gave the desktop
    uint64_t desktopMode()
    {
        uint32_t width = 0, height = 0;
        windowsMode(width, height);
        return uint64_t(width) << 32 | height;
    }

    // how large a window of this size is on the screen, false if that's the same or not known
    bool onScreen(int& width, int& height)
    {
#if VKPOST_WAYLAND
        if (wineScale::upscales())
        {
            // in fullscreen with a resolution of the game's own (the driver doesn't change the screen's)
            uint32_t screenWidth = 0, screenHeight = 0;
            if (width <= 0 || height <= 0 || desktopMode() != (uint64_t(uint32_t(width)) << 32 | uint32_t(height)) || !waylandScreenSize(screenWidth, screenHeight))
                return false;
            const double times = std::min(double(screenWidth) / width, double(screenHeight) / height);
            if (times < 1.01)
                return false;
            width  = int(std::lround(width * times));
            height = int(std::lround(height * times));
            return true;
        }
        uint32_t screenWidth = 0, screenHeight = 0, desktopWidth = 0, desktopHeight = 0, w = uint32_t(width), h = uint32_t(height);
        if (width <= 0 || height <= 0 || !windowsScreen(screenWidth, screenHeight, desktopWidth, desktopHeight))
            return false;
        // a screen that has a scale shows windows larger, and its compositor knows best how large
        if (w != desktopWidth || h != desktopHeight)
            for (const WaylandScreenSize& screen : waylandScreenSizes())
                if (std::abs(screen.unit - 1.0) > 0.01)
                    return false;
        if (!supersampledOnScreen(supersampling(), screenWidth, screenHeight, desktopWidth, desktopHeight, w, h))
            return false;
        width  = int(w);
        height = int(h);
        return true;
#else
        (void) width;
        (void) height;
        return false;
#endif
    }
} // namespace

namespace vkPost::gl::wineWayland
{
    bool any()
    {
        return count.load(std::memory_order_relaxed) > 0;
    }

    bool larger(unsigned long window, Size& told, Size& screen)
    {
        uint32_t                    width = 0, height = 0, desktopWidth = 0, desktopHeight = 0;
        std::lock_guard<std::mutex> lock(mutex);
        const auto                  found = windows().find(window);
        if (found == windows().end() || found->second.failed)
            return false;
        Window& w = found->second;
        if (wineScale::upscales())
        {
            // (the resolution can also change after the window's size did)
            if (w.mode != desktopMode())
            {
                w.mode   = desktopMode();
                Size now = w.told;
                w.other  = onScreen(now.width, now.height);
                if (auto resize = reinterpret_cast<Resize>(real_resize.get()))
                    resize(reinterpret_cast<void*>(window), now.width, now.height, 0, 0);
            }
#if VKPOST_WAYLAND
            if (!w.other || !waylandScreenSize(width, height))
                return false;
#endif
            told   = w.told;
            screen = {int(width), int(height)};
            return w.other;
        }
        if (!w.other || !windowsScreen(width, height, desktopWidth, desktopHeight))
            return false;
        told   = w.told;
        screen = {int(desktopWidth), int(desktopHeight)};
        return true;
    }

    bool isWindow(unsigned long window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return windows().count(window) != 0;
    }

    void giveUp(unsigned long window)
    {
        Size told;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto                  found = windows().find(window);
            if (found == windows().end() || found->second.failed)
                return;
            found->second.failed = true;
            told                 = found->second.told;
        }
        if (auto resize = reinterpret_cast<Resize>(real_resize.get()))
            resize(reinterpret_cast<void*>(window), told.width, told.height, 0, 0);
    }

    Hidden createHidden(int width, int height)
    {
        Hidden hidden;
#if VKPOST_WAYLAND
        auto create = reinterpret_cast<Create>(real_create.get());
        if (!create || !(hidden.surface = waylandHiddenSurface()))
            return {};
        own           = true;
        hidden.window = create(hidden.surface, width, height);
        own           = false;
        if (!hidden.window)
        {
            destroyWaylandSurface(hidden.surface);
            return {};
        }
#else
        (void) width;
        (void) height;
#endif
        return hidden;
    }

    void destroyHidden(const Hidden& hidden)
    {
        if (auto destroy = reinterpret_cast<Destroy>(real_destroy.get()); destroy && hidden.window)
            destroy(hidden.window);
#if VKPOST_WAYLAND
        if (hidden.surface)
            destroyWaylandSurface(hidden.surface);
#endif
    }
} // namespace vkPost::gl::wineWayland

// ---- libwayland-egl ----------------------------------------------------------------------------------------------------

VKPOST_EXPORT void* wl_egl_window_create(void* surface, int width, int height)
{
    auto create = reinterpret_cast<Create>(real_create.get());
    if (!create)
        return nullptr;
    if (own || (!wineScale::supersamples() && !wineScale::upscales()))
        return create(surface, width, height);
    const wineWayland::Size told   = {width, height};
    const bool              other  = onScreen(width, height);
    void* const             window = create(surface, width, height);
    if (window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        windows()[reinterpret_cast<unsigned long>(window)] = {told, other, false, desktopMode()};
        count++;
    }
    return window;
}

VKPOST_EXPORT void wl_egl_window_resize(void* window, int width, int height, int x, int y)
{
    auto resize = reinterpret_cast<Resize>(real_resize.get());
    if (!resize)
        return;
    if (wineWayland::any())
    {
        const wineWayland::Size told   = {width, height};
        const bool              other  = onScreen(width, height);
        std::lock_guard<std::mutex> lock(mutex);
        if (const auto found = windows().find(reinterpret_cast<unsigned long>(window)); found != windows().end())
        {
            found->second.told  = told;
            found->second.other = other;
            found->second.mode  = desktopMode();
            if (found->second.failed)
            {
                width  = told.width;
                height = told.height;
            }
        }
        else
        {
            width  = told.width;
            height = told.height;
        }
    }
    resize(window, width, height, x, y);
}

VKPOST_EXPORT void wl_egl_window_destroy(void* window)
{
    if (wineWayland::any())
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (windows().erase(reinterpret_cast<unsigned long>(window)))
            count--;
    }
    if (auto destroy = reinterpret_cast<Destroy>(real_destroy.get()))
        destroy(window);
}
