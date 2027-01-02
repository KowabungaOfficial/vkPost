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
    // whether it is that one; without a lock
    bool usesWaylandDisplay(wl_display* display);

    // whether a native Wayland game's display is known (it made a Wayland surface)
    bool hasWaylandDisplay();

    // the refresh rate (Hz) of the fastest screen of the compositor (the game's surface could be on any), 0 if unknown.
    // Asked for on a connection of vkPost's own, never on the game's: its surfaces would be told about vkPost's screens
    double waylandRefreshRate();

    // the size in pixels of the largest screen, false if unknown (asked for like the refresh rate)
    bool waylandScreenSize(uint32_t& width, uint32_t& height);
    // the sizes of all screens
    struct WaylandScreenSize
    {
        uint32_t width = 0, height = 0;
        double   unit = 1.0; // pixels of a unit of the surfaces: the screen's scale
    };
    std::vector<WaylandScreenSize> waylandScreenSizes();

    // a surface on the game's connection that is never shown (wl_surface), nullptr if there's no connection
    void* waylandHiddenSurface();
    void  destroyWaylandSurface(void* surface);

    // whether one of the game's windows has the keyboard focus: 1 or 0, -1 if that isn't known (no Wayland display, or none of
    // them ever had it)
    int waylandFocus();

    // reads pending Wayland events, returns false if no Wayland display is known
    bool pollWaylandKeyboard();

    bool isKeySymPressedWayland(uint32_t keySym);

    // The mouse over the game's surfaces, as a position in its image of width x height, the clicks and wheel steps since the
    // last poll. When the game has locked the mouse and holdWaylandInput() is on, its movements move a pointer that vkPost
    // has to draw. False if no Wayland display is known or the seat has no pointer.
    bool pollWaylandPointer(PointerState& state, uint32_t width, uint32_t height);

    // While the menu is open: its keys (X11 key symbols) and the mouse don't reach the game (see wayland_hold.hpp), and the
    // mouse has a pointer over the game's window even if the game hides it. Called every frame, with the size of the image
    // the menu is drawn on. menuKey: the symbols of the key that opens and closes it: what was pressed before it is the
    // game's, also when it all came at once (a slow frame).
    void holdWaylandInput(const std::vector<uint32_t>& keySyms, const std::vector<uint32_t>& menuKey, uint32_t width, uint32_t height);
    // the game gets them again: what comes after the menu key that closed it
    void releaseWaylandInput(const std::vector<uint32_t>& menuKey);
    // the same after a crash: no locks, no memory
    void dropWaylandInput();

    // Offers this PNG as the clipboard's image/png (wl_data_device) until another application takes the clipboard.
    // False with why not.
    bool copyPngWayland(std::vector<uint8_t> png, std::string& error);
} // namespace vkPost
