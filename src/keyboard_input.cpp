#include "keyboard_input.hpp"

#include "logger.hpp"

#include <chrono>
#include <cstring>
#include <sstream>

// TODO build without X11
#ifndef VKPOST_X11
#define VKPOST_X11 1
#endif

#if VKPOST_X11
#include "keyboard_input_x11.hpp"
#endif

#if VKPOST_WAYLAND
#include "keyboard_input_wayland.hpp"
#endif

namespace vkPost
{
    KeyBinding parseKeyBinding(const std::string& keys)
    {
        KeyBinding binding;
        binding.name = keys;

        if (keys.empty() || keys == "none" || keys == "None" || keys == "off")
        {
            return binding;
        }

        std::stringstream stream(keys);
        std::string       key;
        while (std::getline(stream, key, '+'))
        {
            if (key.empty())
            {
                continue;
            }
#if VKPOST_X11
            uint32_t keySym = convertToKeySymX11(key);
#else
            uint32_t keySym = 0;
#endif
            if (!keySym)
            {
                Logger::err("unknown key \"" + key + "\" in \"" + keys + "\", the key binding is disabled");
                binding.keySyms.clear();
                return binding;
            }
            binding.keySyms.push_back(keySym);
        }
        return binding;
    }

    void KeyboardState::update()
    {
        // Querying the keymap is a round trip to the X server. Polling at ~120 Hz is plenty for key presses
        // and avoids hundreds of round trips per second at high frame rates.
        const uint64_t now =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (lastPollNs != 0 && now - lastPollNs < 8000000)
        {
            return;
        }
        lastPollNs = now;

#if VKPOST_X11
        if (!queryKeymapX11(keymap))
        {
            std::memset(keymap, 0, sizeof(keymap));
        }
#endif
#if VKPOST_WAYLAND
        pollWaylandKeyboard();
#endif
    }

    bool KeyboardState::isPressed(const KeyBinding& binding) const
    {
        if (!binding.valid())
        {
            return false;
        }
        for (uint32_t keySym : binding.keySyms)
        {
            // X11 for X11 and XWayland windows (all Proton/Wine games by default), Wayland for native Wayland windows
            bool pressed = false;
#if VKPOST_X11
            pressed = pressed || isKeySymPressedX11(keymap, keySym);
#endif
#if VKPOST_WAYLAND
            pressed = pressed || isKeySymPressedWayland(keySym);
#endif
            if (!pressed)
            {
                return false;
            }
        }
        return true;
    }
} // namespace vkPost
