#include "keyboard_input.hpp"

#include "logger.hpp"
#include "number_text.hpp"

#include <algorithm>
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
    namespace
    {
        // The name X11 has for a key that people call something else: Ctrl, PageUp, Esc, ... (in lower case, without _, - and
        // spaces)
        std::string keyNamed(const std::string& name)
        {
            static const std::pair<const char*, const char*> names[] = {
                {"ctrl", "Control_L"},       {"control", "Control_L"},    {"lctrl", "Control_L"},     {"leftctrl", "Control_L"},  {"ctrll", "Control_L"},
                {"rctrl", "Control_R"},      {"rightctrl", "Control_R"},  {"ctrlr", "Control_R"},     {"shift", "Shift_L"},       {"lshift", "Shift_L"},
                {"leftshift", "Shift_L"},    {"rshift", "Shift_R"},       {"rightshift", "Shift_R"},  {"alt", "Alt_L"},           {"lalt", "Alt_L"},
                {"leftalt", "Alt_L"},        {"ralt", "Alt_R"},           {"rightalt", "Alt_R"},      {"super", "Super_L"},       {"win", "Super_L"},
                {"windows", "Super_L"},      {"meta", "Super_L"},         {"pageup", "Prior"},        {"pgup", "Prior"},          {"pagedown", "Next"},
                {"pgdown", "Next"},          {"pgdn", "Next"},            {"del", "Delete"},          {"ins", "Insert"},          {"esc", "Escape"},
                {"enter", "Return"},         {"spacebar", "space"},       {"printscreen", "Print"},   {"prtscr", "Print"},        {"prtscn", "Print"},
                {"prtsc", "Print"},          {"bksp", "BackSpace"},       {"backspace", "BackSpace"}, {"capslock", "Caps_Lock"},  {"numlock", "Num_Lock"},
                {"scrolllock", "Scroll_Lock"}, {"scrlk", "Scroll_Lock"},
            };
            std::string plain;
            for (char c : lowerCase(name))
                if (c != '_' && c != '-' && !isBlank(c))
                    plain += c;
            for (const auto& [other, key] : names)
                if (plain == other)
                    return key;
            for (const char* pad : {"numpad", "keypad", "num", "kp"})
            {
                const size_t length = std::strlen(pad);
                if (plain.size() == length + 1 && plain.compare(0, length, pad) == 0 && plain[length] >= '0' && plain[length] <= '9')
                    return std::string("KP_") + plain[length];
            }
            return {};
        }

        uint32_t keySymNamed(const std::string& name)
        {
#if VKPOST_X11
            // a letter is its key, with Shift or without
            if (name.size() == 1)
                if (const uint32_t keySym = convertToKeySymX11(lowerCase(name)))
                    return keySym;
            if (const uint32_t keySym = convertToKeySymX11(name))
                return keySym;
            if (const std::string key = keyNamed(name); !key.empty())
                return convertToKeySymX11(key);
            // in another letter case: home, F12 as f12, control_l, space as Space
            std::string capitals = lowerCase(name);
            bool        first    = true;
            for (char& c : capitals)
            {
                if (first && c >= 'a' && c <= 'z')
                    c = char(c - 'a' + 'A');
                first = c == '_';
            }
            if (const uint32_t keySym = convertToKeySymX11(capitals))
                return keySym;
            return convertToKeySymX11(lowerCase(name));
#else
            (void) name;
            return 0;
#endif
        }
    } // namespace

    bool KeyBinding::isPartOf(const KeyBinding& other) const
    {
        return valid() && other.keySyms.size() > keySyms.size()
               && std::all_of(keySyms.begin(), keySyms.end(), [&](uint32_t key) { return std::find(other.keySyms.begin(), other.keySyms.end(), key) != other.keySyms.end(); });
    }

    bool isKeyBinding(const std::string& keys)
    {
        std::stringstream stream(keys);
        std::string       key;
        bool              any = false;
        while (std::getline(stream, key, '+'))
        {
            if (key.empty())
                continue;
            if (!keySymNamed(key))
                return false;
            any = true;
        }
        return any;
    }

    KeyBinding parseKeyBinding(const std::string& keys)
    {
        KeyBinding binding;
        binding.name = keys;

        if (const std::string no = lowerCase(keys); no.empty() || no == "none" || no == "off")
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
            const uint32_t keySym = keySymNamed(key);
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
