#pragma once

#include <cstdint>

struct wl_display;

namespace vkPost
{
    // Native Wayland key input. The game's wl_display is taken from vkCreateWaylandSurfaceKHR; vkPost listens to the
    // keyboard of that connection on its own event queue, so it sees the keys while the game window has focus.
    void setWaylandDisplay(wl_display* display);

    // stops using the display, before the game disconnects it
    void releaseWaylandDisplay(wl_display* display);

    // reads pending Wayland events, returns false if no Wayland display is known
    bool pollWaylandKeyboard();

    bool isKeySymPressedWayland(uint32_t keySym);
} // namespace vkPost
