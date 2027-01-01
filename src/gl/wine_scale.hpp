#pragma once

namespace vkPost::gl
{
    // Supersampling in OpenGL games for Windows, on X11 (and XWayland). Proton lets the game draw into a framebuffer object
    // and scales that to the window by itself: with glBlitFramebuffer, or while it applies a gamma ramp, with a draw call. Both
    // look at four of the game's pixels at most. vkPost's filter takes their place, with supersamplingSharpness: Proton gets
    // these two functions from vkPost, and the calls that scale a larger picture into the window are vkPost's.
    // (On Wayland the compositor would scale it, see offscreen.hpp)
    namespace wineScale
    {
        // whether this is a Windows program with supersampling on
        bool wanted();
        // The hook for one of the two, nullptr if there is none. next: what the game is to get
        void* hookFor(const char* name, void* next);
        // a Windows game shows a picture of this size: its window may have to become larger (wine_window.hpp)
        void frame(unsigned width, unsigned height);
    } // namespace wineScale
} // namespace vkPost::gl
