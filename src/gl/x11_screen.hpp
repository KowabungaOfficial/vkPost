#pragma once

#include <cstdint>

namespace vkPost::gl
{
    // Supersampling for OpenGL games made for Linux, the part that the game sees: its X11 screen and windows are larger than
    // they are (see larger_screen.hpp). A game asks for sizes and gets its mouse and window events from libX11 and its
    // extension libraries, whose functions vkPost's library has in their place; the graphics driver asks the X server
    // itself and gets the real ones. What the game draws is as large as it thinks its window is, see offscreen.hpp.
    //
    // It's decided when a program connects to the X server: with `supersampling` on, in a program that knows OpenGL and that
    // didn't draw with Vulkan the last time. Connections of toolkits (GTK, Qt) stay as they are. Games that would open a
    // Wayland window use X11 instead.
    namespace x11screen
    {
        // whether any connection of this program has a larger screen (cheap)
        bool active();
        // A program looks for its window system, from this address: it asks for the kind of session, or connects to the Wayland
        // compositor. True: it's one that gets a larger screen, which is there on X11 only (XWayland), so there's no Wayland for
        // it. Not if it can't use X11, or didn't the last time
        bool useX11(const void* caller, bool connects);

        // whether this Display* is one of them
        bool isConnection(void* display);
        // why this program doesn't have one, for the log: "" if it isn't known, nullptr if it's in the log already
        const char* whyNot();

        struct Size
        {
            int width = 0, height = 0;
        };
        // Whether OpenGL is to draw larger into this X window (of a connection with a larger screen, or of an own one of
        // EGL's: display is nullptr then). told: the window's size as the game knows it; screen: the size of its screen
        bool larger(void* display, unsigned long window, Size& told, Size& screen);
        // the game asked OpenGL for the window's size: the real one in, what it's told out
        void tellSize(unsigned long window, int& width, int& height);
        // OpenGL can't draw larger into it: the window is what it is from now on, and the game gets to know its real size
        void giveUp(unsigned long window);
        // the game draws with Vulkan, where supersampling is done by the Vulkan layer: the screen is what it is
        void vulkanWindow();

        // The hook for one of these functions, nullptr if there is none
        void* hookFor(const char* name, void* real);
    } // namespace x11screen
} // namespace vkPost::gl
