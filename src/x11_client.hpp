#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "keyboard_input.hpp"

namespace vkPost
{
    // vkPost's own connection to the X server (libxcb, loaded at run time, so that vkPost works without it): the mouse
    // over the game's window, the monitor it is on and the clipboard. Thread safe. Errors of requests (a window that is
    // gone) are answered on this connection only and never reach the game's Xlib error handler.
    namespace x11
    {
        // whether the connection could be made ($DISPLAY set, libxcb there)
        bool available();

        // the mouse over window (an X window, 0: the deepest window under the mouse that has the image's size), with
        // positions scaled to an image of width x height. Clicks and the wheel are counted with XInput 2 raw events
        // while this is called (the menu is open), else (no XInput 2) clicks are seen when a button is down at a poll.
        // False without X11.
        bool pollPointer(uint32_t window, uint32_t width, uint32_t height, PointerState& state);
        // stops counting clicks (the menu was closed): the next pollPointer() starts again with none
        void stopPointer();

        // While the menu is open: its keys (X11 key symbols) and the mouse over window (as for pollPointer()) don't reach
        // the game, and the mouse has a pointer there even if the game hides it. Called every frame, it follows the
        // keyboard focus. What it can't take away: the mouse from a game that holds it itself (the camera of a
        // first-person game), raw events (XInput 2), and keys the window manager has for itself.
        void holdInput(uint32_t window, uint32_t width, uint32_t height, const std::vector<uint32_t>& keySyms);
        // the game gets them again
        void releaseInput();
        // The same after a crash: no locks, no memory. The connection can't be used after it.
        void dropInput();

        // Whether the game has the keyboard focus: 1, or 0 when another program or nobody has it, -1 if that isn't known.
        // window: the game's X window, or another thing of the connection that it was made with (0: unknown, then it's the
        // program that says it's this process).
        int hasFocus(uint32_t window);

        // the name of the monitor (RandR, e.g. "DP-1") the middle of the window is on, "" if unknown
        std::string monitorOf(uint32_t window);

        // the size of the primary monitor, or the first one; false if unknown
        bool monitorSize(uint32_t& width, uint32_t& height);

        // the refresh rate (Hz) of the monitor the window's middle is on (RandR), or the fastest one's; 0 if unknown
        double refreshRateOf(uint32_t window);

        // Owns the clipboard with this PNG (image/png) until another application takes it. False with why not.
        bool copyPng(std::vector<uint8_t> png, std::string& error);
    } // namespace x11
} // namespace vkPost
