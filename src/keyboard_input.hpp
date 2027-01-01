#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    // A key or a key combination such as "Home" or "Control_L+F10".
    // Key names are X11 keysym names (see /usr/include/X11/keysymdef.h without the XK_ prefix), in any letter case, and the
    // usual other ones: Ctrl, Shift, Alt, PageUp, PageDown, Del, Ins, Esc, Enter, PrintScreen, Numpad1, ...
    struct KeyBinding
    {
        std::string           name;
        std::vector<uint32_t> keySyms;

        bool valid() const
        {
            return !keySyms.empty();
        }
        // whether the other one has all of its keys and more: F10 of Control_L+F10
        bool isPartOf(const KeyBinding& other) const;
    };

    KeyBinding parseKeyBinding(const std::string& keys);
    // whether all of its keys have names that there are (parseKeyBinding says so in the log if not)
    bool isKeyBinding(const std::string& keys);

    // The mouse over the game's window, for the settings menu: where it is and what was clicked since the last poll
    struct PointerState
    {
        bool    inside = false; // over the game's window
        int32_t x = 0, y = 0;   // in the pixels of the game's swapchain image
        int     leftClicks  = 0;
        int     rightClicks = 0;
        int     wheel       = 0; // steps up (+) and down (-)
        bool    drawn       = false; // vkPost has to draw the pointer: the compositor doesn't show one where the mouse is
    };

    // Reads the keyboard state once; call update() once per frame and then query any number of bindings.
    class KeyboardState
    {
    public:
        void update();
        bool isPressed(const KeyBinding& binding) const;

    private:
        char     keymap[32] = {};
        uint64_t lastPollNs = 0;
    };
} // namespace vkPost
