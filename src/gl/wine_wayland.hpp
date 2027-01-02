#pragma once

#include "x11_screen.hpp"

namespace vkPost::gl
{
    // Supersampling in OpenGL games for Windows with Wine's Wayland driver. The game draws into the window itself there, as large
    // as the larger Windows desktop has it, and Wine tells the compositor how large that is on the screen: the compositor would
    // scale the picture down. Here the window gets the size that it has on the screen, and the game draws into a picture of its
    // size off the screen (offscreen.hpp) that vkPost scales down with its own filter. With upscaling it's the other way round:
    // a game in fullscreen with a lower resolution than the screen's gets a window as large as it is on the screen.
    // Wine makes a window for EGL with wl_egl_window_create(), which is vkPost's, like the other functions of libwayland-egl
    namespace wineWayland
    {
        using x11screen::Size;

        // whether Wine has any of these windows (cheap)
        bool any();
        // Whether the game's picture has another size than this window (a wl_egl_window). told: as large as it draws; screen: as
        // the Windows desktop, or with upscaling as the screen
        bool larger(unsigned long window, Size& told, Size& screen);
        bool isWindow(unsigned long window);
        // it can't be done here: the window gets the game's size, and the compositor scales it
        void giveUp(unsigned long window);

        // A window that is never shown, for a picture off the screen: Wayland has no others. nullptr if it can't be made
        struct Hidden
        {
            void* window  = nullptr; // wl_egl_window
            void* surface = nullptr; // wl_surface
        };
        Hidden createHidden(int width, int height);
        void   destroyHidden(const Hidden& hidden);
    } // namespace wineWayland
} // namespace vkPost::gl
