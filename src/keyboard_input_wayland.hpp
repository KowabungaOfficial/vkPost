#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "keyboard_input.hpp"

struct wl_display;

namespace vkPost
{
    // Native Wayland key input. The game's wl_display is taken from vkCreateWaylandSurfaceKHR; vkPost listens to the
    // keyboard of that connection on its own event queue, so it sees the keys while the game window has focus.
    void setWaylandDisplay(wl_display* display);

    // stops using the display, before the game disconnects it
    void releaseWaylandDisplay(wl_display* display);

    // whether a native Wayland game's display is known (it made a Wayland surface)
    bool hasWaylandDisplay();

    // the refresh rate (Hz) of the fastest screen of the compositor (the game's surface could be on any), 0 if unknown.
    // Asked for on a connection of vkPost's own, never on the game's: its surfaces would be told about vkPost's screens
    double waylandRefreshRate();

    // the size in pixels of the largest screen, false if unknown (asked for like the refresh rate)
    bool waylandScreenSize(uint32_t& width, uint32_t& height);

    // reads pending Wayland events, returns false if no Wayland display is known
    bool pollWaylandKeyboard();

    bool isKeySymPressedWayland(uint32_t keySym);

    // The mouse over the game's surfaces (the positions as the surface has them, its size in logical pixels), the clicks
    // and wheel steps since the last poll. False if no Wayland display is known or the seat has no pointer.
    bool pollWaylandPointer(PointerState& state);

    // Offers this PNG as the clipboard's image/png (wl_data_device) until another application takes the clipboard.
    // False with why not.
    bool copyPngWayland(std::vector<uint8_t> png, std::string& error);
} // namespace vkPost
