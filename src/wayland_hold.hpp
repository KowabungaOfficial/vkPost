#pragma once

#include <cstdint>
#include <vector>

struct wl_display;
struct wl_proxy;
struct wl_surface;

namespace vkPost
{
    // While the settings menu is open in a native Wayland window, its keys and the mouse don't reach the game.
    //
    // Wayland has nothing like X11's grabs: the compositor sends the events of a connection to every wl_keyboard and
    // wl_pointer that was made on it, the game's and vkPost's. But the game's are objects in this process, and
    // libwayland-client calls what the game set for them (a table of functions, or one dispatcher function). vkPost puts
    // its own in between, for the events that matter only: they are forwarded, or while the menu is open swallowed.
    //
    // libwayland-client has no function that lists a connection's objects, so they are read from its table, with vkPost's
    // own objects as the test that everything is where it is expected (it hasn't moved in any version of libwayland).
    // Memory is read through the kernel, which fails instead of crashing. If anything looks different, nothing is changed
    // and the game gets its events as before. Nothing is touched before the menu is opened for the first time.
    namespace waylandHold
    {
        // The user data of vkPost's own keyboards and pointers: another vkPost in the process (the Vulkan layer and the OpenGL
        // library may both be there) knows by it that they aren't the game's. Else each would keep the other's menu from its keys
        void* ownMark();

        // The connection, vkPost's own objects on it that exist already (at least two, never held back) and libwayland-client
        // (dlopen). callback: a wl_callback without a listener on a queue of vkPost's, which is used up. False if this
        // libwayland can't be used.
        bool attach(void* library, wl_display* display, const std::vector<wl_proxy*>& own, wl_proxy* callback);
        // the connection is about to go
        void detach();

        // Finds the game's keyboards, pointers and relative pointers and puts vkPost in between (again: it may have made
        // new ones). own: as for attach(). The number of them that are held.
        int update(const std::vector<wl_proxy*>& own);

        // From now on these keys (evdev key codes), the buttons, the wheel and the movements of the mouse don't reach the
        // game. A key or button that was down before is still released for the game, and what the compositor sent up to the
        // event with this serial still reaches it (0: not known). Called again, it only changes the keys.
        void begin(const std::vector<uint32_t>& keyCodes, uint32_t serial);
        // The game gets them again, but not what the compositor sent up to the event with this serial: the game may read
        // the press that closed the menu only now. The release of what was swallowed doesn't reach it either.
        void end(uint32_t serial);
        bool active();
        // the same after a crash: no locks, no memory
        void drop();

        // whether the game has locked the mouse (it stays where it is and only its movements count, as in first-person games)
        bool pointerLocked();
        // how far the mouse was moved since the last call, from the movements that didn't reach the game
        void takeMotion(double& x, double& y);

        // vkPost has changed the mouse's pointer image, which the game doesn't know: with the next event of the mouse the
        // game is told that the mouse left and came back (at this position, 24.8 fixed point), and sets its own again
        void restoreCursor(uint32_t enterSerial, wl_surface* surface, int32_t x, int32_t y);
    } // namespace waylandHold
} // namespace vkPost
