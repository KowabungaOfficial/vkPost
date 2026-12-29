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

        // the name of the monitor (RandR, e.g. "DP-1") the middle of the window is on, "" if unknown
        std::string monitorOf(uint32_t window);

        // the refresh rate (Hz) of the monitor the window's middle is on (RandR), or the fastest one's; 0 if unknown
        double refreshRateOf(uint32_t window);

        // Owns the clipboard with this PNG (image/png) until another application takes it. False with why not.
        bool copyPng(std::vector<uint8_t> png, std::string& error);
    } // namespace x11
} // namespace vkPost
