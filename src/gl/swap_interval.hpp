#pragma once

namespace vkPost::gl
{
    // How many refreshes of the screen the game's frames wait for (vsync): black frames and the CRT beam need each of theirs to
    // be shown for exactly one, whatever the game wants, and generated frames are spaced out by vkPost if there is no vsync.
    namespace swapInterval
    {
        // The game sets it. True: it's vkPost's now, the game's is for later
        bool asked(int interval);
        // The game asks for it. True: it's vkPost's now, and interval becomes the game's
        bool games(int& interval);
        // as it is for the window that is shown and current; 1 if that isn't known, the default of GLX and EGL
        int  now(void* display, unsigned long window, bool egl);
        // one refresh for each frame of this window, until release()
        void hold(void* display, unsigned long window, bool egl);
        void release(void* display, unsigned long window, bool egl);
    } // namespace swapInterval
} // namespace vkPost::gl
