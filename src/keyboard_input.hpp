#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    // A key or a key combination such as "Home" or "Control_L+F10".
    // Key names are X11 keysym names (see /usr/include/X11/keysymdef.h without the XK_ prefix).
    struct KeyBinding
    {
        std::string           name;
        std::vector<uint32_t> keySyms;

        bool valid() const
        {
            return !keySyms.empty();
        }
    };

    KeyBinding parseKeyBinding(const std::string& keys);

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
