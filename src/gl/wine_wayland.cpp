#include "wine_wayland.hpp"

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
        bool              larger = false;  // than on the screen
        bool              failed = false;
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

    // how large a window of this size is on the screen
    bool onScreen(int& width, int& height)
    {
#if VKPOST_WAYLAND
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
        if (found == windows().end() || !found->second.larger || found->second.failed || !windowsScreen(width, height, desktopWidth, desktopHeight))
            return false;
        told   = found->second.told;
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
    if (own || !wineScale::wanted())
        return create(surface, width, height);
    const wineWayland::Size told   = {width, height};
    const bool              larger = onScreen(width, height);
    void* const             window = create(surface, width, height);
    if (window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        windows()[reinterpret_cast<unsigned long>(window)] = {told, larger, false};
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
        const bool              larger = onScreen(width, height);
        std::lock_guard<std::mutex> lock(mutex);
        if (const auto found = windows().find(reinterpret_cast<unsigned long>(window)); found != windows().end())
        {
            found->second.told   = told;
            found->second.larger = larger;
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
