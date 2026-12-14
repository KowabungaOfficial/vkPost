#pragma once

#include <cstdint>
#include <string>

namespace vkPost
{
    uint32_t convertToKeySymX11(const std::string& key);

    // Fills keymap (32 bytes) with the current key state, returns false if X11 isn't available.
    bool queryKeymapX11(char keymap[32]);
    bool isKeySymPressedX11(const char keymap[32], uint32_t keySym);
} // namespace vkPost
