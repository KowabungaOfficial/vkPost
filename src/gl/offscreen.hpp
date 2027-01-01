#pragma once

#include <cstdint>

namespace vkPost::gl
{
    // Supersampling for OpenGL games made for Linux, the part that OpenGL sees. A game draws into its window: here into a
    // picture off the screen (a pbuffer) instead that has as many pixels as the game thinks its window has. It's the
    // context's default framebuffer like the window's was, so the game's OpenGL notices nothing: only the functions of GLX and
    // EGL that name a window are vkPost's. When the game shows a frame, the window becomes the one that's drawn into, the
    // picture the one that's read from, and vkPost scales it down.
    namespace offscreen
    {
        using GetProcAddress = void* (*) (const char*);

        // whether any window of this program may be drawn larger (cheap)
        bool active();

        // A frame that is shown. While it exists the window is current for drawing and the picture for reading
        struct Frame
        {
            void*         display  = nullptr; // Display* or EGLDisplay
            unsigned long window   = 0;       // GLX: what to show, a GLXWindow. EGL: the surface
            unsigned long picture  = 0, read = 0; // what the game draws into and reads from, current again after it
            void*         context  = nullptr;
            bool          egl      = false;
            uint32_t      width = 0, height = 0;             // of the window
            uint32_t      gameWidth = 0, gameHeight = 0;     // of the game's picture, from the lower left corner of it
            bool          viewportKept = false;
            int           viewport[4]  = {};
        };
        // False: the game draws into the window itself
        bool beginFrame(void* display, unsigned long drawable, bool egl, Frame& frame);
        // Scales the game's picture into the window without vkPost's shaders: with an OpenGL that is too old for them, or after
        // vkPost turned itself off
        void scaleSimply(const Frame& frame);
        // Before the window is shown. overlay: another library is asked to do it, which may draw into the window or record it:
        // it finds the window current for reading as well
        void beforeShow(Frame& frame, bool overlay);
        void endFrame(Frame& frame);
        // After a frame that beginFrame() said no to. A window that is to be larger, but is current itself: the call that made it
        // current went to another library, not to vkPost. The picture becomes current now, or if that doesn't last, the game gets
        // to know the window's real size
        void adopt(void* display, unsigned long drawable, bool egl);

        void displayCloses(void* display);
        void windowGoes(unsigned long window);
        void contextDestroyed(void* context);
        // an EGL display of X11: a native window is an X window there
        void eglDisplayIsX11(void* display);

        // The game asks for the size of a window: the real one in, what it's told out. False: it's what it is
        bool tellSize(void* display, unsigned long drawable, bool egl, int& width, int& height);
        // the drawable that is really shown for a window of the game (GLX)
        unsigned long shown(void* display, unsigned long drawable);

        // The hook for one of GLX's or EGL's functions that name a window, nullptr if there is none
        void* hookFor(const char* name, void* real);
    } // namespace offscreen
} // namespace vkPost::gl
