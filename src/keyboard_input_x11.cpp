#include "keyboard_input_x11.hpp"

#include "logger.hpp"

#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <memory>
#include <functional>

#include <unistd.h>
#include <cstring>
#include <cstdlib>

namespace vkPost
{
    namespace
    {
        Display* getDisplay()
        {
            static int usesX11 = -1;

            static std::unique_ptr<Display, std::function<void(Display*)>> display;

            if (usesX11 < 0)
            {
                const char* disVar = getenv("DISPLAY");
                if (!disVar || !std::strcmp(disVar, ""))
                {
                    usesX11 = 0;
                    Logger::info("DISPLAY is not set, key bindings are not available (native Wayland is not supported for key input yet)");
                }
                else
                {
                    Display* d = XOpenDisplay(disVar);
                    if (!d)
                    {
                        usesX11 = 0;
                        Logger::warn(std::string("could not open X11 display ") + disVar + ", key bindings are not available");
                    }
                    else
                    {
                        display = std::unique_ptr<Display, std::function<void(Display*)>>(d, [](Display* d) { XCloseDisplay(d); });
                        usesX11 = 1;
                        Logger::debug("X11 support");
                    }
                }
            }

            return usesX11 ? display.get() : nullptr;
        }
    } // namespace

    uint32_t convertToKeySymX11(const std::string& key)
    {
        // XStringToKeysym only works on the static keysym table and doesn't need a display connection
        return (uint32_t) XStringToKeysym(key.c_str());
    }

    bool queryKeymapX11(char keymap[32])
    {
        Display* display = getDisplay();
        if (!display)
        {
            return false;
        }

        XQueryKeymap(display, keymap);
        return true;
    }

    bool isKeySymPressedX11(const char keymap[32], uint32_t keySym)
    {
        Display* display = getDisplay();
        if (!display)
        {
            return false;
        }

        KeyCode keyCode = XKeysymToKeycode(display, (KeySym) keySym);
        if (!keyCode)
        {
            return false;
        }

        return !!(keymap[keyCode >> 3] & (1 << (keyCode & 7)));
    }

} // namespace vkPost
