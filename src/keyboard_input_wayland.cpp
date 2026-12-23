#include "keyboard_input_wayland.hpp"

#include "logger.hpp"

// libwayland-client and libxkbcommon are loaded at run time instead of being linked: vkPost is loaded into every
// Vulkan game and must not fail to load where they are missing, for example the 32-bit versions on an X11 system.
// Every function and interface used here, including the ones that the inline functions of wayland-client-protocol.h
// use, is redirected to a pointer that loadLibraries() fills with dlsym (the same technique as SDL).
// The headers turn the redirected function declarations into definitions of these pointers.
#define wl_display_create_queue (*vkpost_wl_display_create_queue)
#define wl_event_queue_destroy (*vkpost_wl_event_queue_destroy)
#define wl_proxy_create_wrapper (*vkpost_wl_proxy_create_wrapper)
#define wl_proxy_wrapper_destroy (*vkpost_wl_proxy_wrapper_destroy)
#define wl_proxy_set_queue (*vkpost_wl_proxy_set_queue)
#define wl_proxy_marshal_flags (*vkpost_wl_proxy_marshal_flags)
#define wl_proxy_get_version (*vkpost_wl_proxy_get_version)
#define wl_proxy_add_listener (*vkpost_wl_proxy_add_listener)
#define wl_proxy_destroy (*vkpost_wl_proxy_destroy)
#define wl_display_roundtrip_queue (*vkpost_wl_display_roundtrip_queue)
#define wl_display_prepare_read_queue (*vkpost_wl_display_prepare_read_queue)
#define wl_display_dispatch_queue_pending (*vkpost_wl_display_dispatch_queue_pending)
#define wl_display_flush (*vkpost_wl_display_flush)
#define wl_display_get_fd (*vkpost_wl_display_get_fd)
#define wl_display_read_events (*vkpost_wl_display_read_events)
#define wl_display_cancel_read (*vkpost_wl_display_cancel_read)
#define wl_registry_interface (*vkpost_wl_registry_interface)
#define wl_seat_interface (*vkpost_wl_seat_interface)
#define wl_keyboard_interface (*vkpost_wl_keyboard_interface)
#define xkb_context_new (*vkpost_xkb_context_new)
#define xkb_context_unref (*vkpost_xkb_context_unref)
#define xkb_keymap_new_from_buffer (*vkpost_xkb_keymap_new_from_buffer)
#define xkb_keymap_unref (*vkpost_xkb_keymap_unref)
#define xkb_keymap_key_get_syms_by_level (*vkpost_xkb_keymap_key_get_syms_by_level)

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wparentheses" // the parentheses of the redirected interface declarations are needed
#endif
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <cstring>
#include <mutex>
#include <set>
#include <string>

#include <dlfcn.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef WL_MARSHAL_FLAG_DESTROY
#error "wayland-client 1.20 or newer is needed"
#endif

extern "C"
{
    const wl_interface* vkpost_wl_registry_interface = nullptr;
    const wl_interface* vkpost_wl_seat_interface     = nullptr;
    const wl_interface* vkpost_wl_keyboard_interface = nullptr;
}

namespace vkPost
{
    namespace
    {
        template<typename T>
        bool loadSymbol(void* library, const char* name, T& pointer)
        {
            void* symbol = dlsym(library, name);
            if (!symbol)
            {
                Logger::debug(std::string("missing ") + name);
            }
            std::memcpy(&pointer, &symbol, sizeof(void*));
            return symbol != nullptr;
        }

#define VKPOST_LOAD(library, name) loadSymbol(library, #name, vkpost_##name)

        // returns true if both libraries and every symbol were found, only tries once
        bool loadLibraries()
        {
            static int loaded = -1;
            if (loaded != -1)
            {
                return loaded;
            }
            loaded = 0;

            // a game with a Wayland surface has libwayland-client loaded already, and it must be the same copy
            void* wl = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
            if (!wl)
            {
                wl = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
            }
            void* xkb = dlopen("libxkbcommon.so.0", RTLD_NOW | RTLD_LOCAL);
            if (!wl || !xkb)
            {
                Logger::warn(std::string("Wayland key bindings need ") + (wl ? "libxkbcommon.so.0" : "libwayland-client.so.0")
                             + ", which could not be loaded; keys work in X11/XWayland games");
                return false;
            }

            bool ok = true;
            ok &= VKPOST_LOAD(wl, wl_display_create_queue);
            ok &= VKPOST_LOAD(wl, wl_event_queue_destroy);
            ok &= VKPOST_LOAD(wl, wl_proxy_create_wrapper);
            ok &= VKPOST_LOAD(wl, wl_proxy_wrapper_destroy);
            ok &= VKPOST_LOAD(wl, wl_proxy_set_queue);
            ok &= VKPOST_LOAD(wl, wl_proxy_marshal_flags);
            ok &= VKPOST_LOAD(wl, wl_proxy_get_version);
            ok &= VKPOST_LOAD(wl, wl_proxy_add_listener);
            ok &= VKPOST_LOAD(wl, wl_proxy_destroy);
            ok &= VKPOST_LOAD(wl, wl_display_roundtrip_queue);
            ok &= VKPOST_LOAD(wl, wl_display_prepare_read_queue);
            ok &= VKPOST_LOAD(wl, wl_display_dispatch_queue_pending);
            ok &= VKPOST_LOAD(wl, wl_display_flush);
            ok &= VKPOST_LOAD(wl, wl_display_get_fd);
            ok &= VKPOST_LOAD(wl, wl_display_read_events);
            ok &= VKPOST_LOAD(wl, wl_display_cancel_read);
            ok &= VKPOST_LOAD(wl, wl_registry_interface);
            ok &= VKPOST_LOAD(wl, wl_seat_interface);
            ok &= VKPOST_LOAD(wl, wl_keyboard_interface);
            ok &= VKPOST_LOAD(xkb, xkb_context_new);
            ok &= VKPOST_LOAD(xkb, xkb_context_unref);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_new_from_buffer);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_unref);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_key_get_syms_by_level);
            if (!ok)
            {
                Logger::warn("libwayland-client or libxkbcommon is too old, Wayland key bindings are not available");
                return false;
            }
            loaded = 1;
            return true;
        }
#undef VKPOST_LOAD

        struct WaylandKeyboard
        {
            wl_display*        display  = nullptr;
            wl_event_queue*    queue    = nullptr;
            wl_display*        wrapper  = nullptr;
            wl_registry*       registry = nullptr;
            wl_seat*           seat     = nullptr;
            wl_keyboard*       keyboard = nullptr;
            xkb_context*       context  = nullptr;
            xkb_keymap*        keymap   = nullptr;
            std::set<uint32_t> pressedKeyCodes; // evdev key codes of the keys that are down
            // keys pressed since the last poll, so that a tap shorter than a frame still counts as one press
            std::set<uint32_t> tappedKeyCodes;
        };

        std::mutex      waylandMutex;
        WaylandKeyboard wayland;

        void keyboardKeymap(void*, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size)
        {
            if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1)
            {
                close(fd);
                return;
            }
            char* map = static_cast<char*>(mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0));
            close(fd);
            if (map == MAP_FAILED)
            {
                return;
            }
            xkb_keymap* keymap = xkb_keymap_new_from_buffer(
                wayland.context, map, strnlen(map, size), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
            munmap(map, size);
            if (keymap)
            {
                xkb_keymap_unref(wayland.keymap);
                wayland.keymap = keymap;
            }
        }

        void keyboardEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array* keys)
        {
            wayland.pressedKeyCodes.clear();
            // wl_array_for_each doesn't compile as C++
            const uint32_t* pressed = static_cast<const uint32_t*>(keys->data);
            for (size_t i = 0; i < keys->size / sizeof(uint32_t); i++)
            {
                wayland.pressedKeyCodes.insert(pressed[i]);
            }
        }

        void keyboardLeave(void*, wl_keyboard*, uint32_t, wl_surface*)
        {
            wayland.pressedKeyCodes.clear();
            wayland.tappedKeyCodes.clear();
        }

        void keyboardKey(void*, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state)
        {
            if (state == WL_KEYBOARD_KEY_STATE_PRESSED)
            {
                wayland.pressedKeyCodes.insert(key);
                wayland.tappedKeyCodes.insert(key);
            }
            else
            {
                wayland.pressedKeyCodes.erase(key);
            }
        }

        void keyboardModifiers(void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)
        {
        }

        void keyboardRepeatInfo(void*, wl_keyboard*, int32_t, int32_t)
        {
        }

        const wl_keyboard_listener keyboardListener = {
            keyboardKeymap,
            keyboardEnter,
            keyboardLeave,
            keyboardKey,
            keyboardModifiers,
            keyboardRepeatInfo,
        };

        void seatCapabilities(void*, wl_seat* seat, uint32_t capabilities)
        {
            bool hasKeyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
            if (hasKeyboard && !wayland.keyboard)
            {
                wayland.keyboard = wl_seat_get_keyboard(seat);
                wl_keyboard_add_listener(wayland.keyboard, &keyboardListener, nullptr);
            }
            else if (!hasKeyboard && wayland.keyboard)
            {
                wl_keyboard_destroy(wayland.keyboard);
                wayland.keyboard = nullptr;
                wayland.pressedKeyCodes.clear();
                wayland.tappedKeyCodes.clear();
            }
        }

        void seatName(void*, wl_seat*, const char*)
        {
        }

        const wl_seat_listener seatListener = {
            seatCapabilities,
            seatName,
        };

        void registryGlobal(void*, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
        {
            // the first seat is the one with the keyboard on practically every system
            if (!wayland.seat && std::string(interface) == wl_seat_interface.name)
            {
                uint32_t bindVersion = version < 5 ? version : 5;
                wayland.seat         = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, bindVersion));
                wl_seat_add_listener(wayland.seat, &seatListener, nullptr);
            }
        }

        void registryGlobalRemove(void*, wl_registry*, uint32_t)
        {
        }

        const wl_registry_listener registryListener = {
            registryGlobal,
            registryGlobalRemove,
        };

        // reads events from the socket without blocking, coordinated with the game's own reading of the same connection
        void readEvents()
        {
            while (wl_display_prepare_read_queue(wayland.display, wayland.queue) != 0)
            {
                wl_display_dispatch_queue_pending(wayland.display, wayland.queue);
            }
            wl_display_flush(wayland.display);

            pollfd fd = {wl_display_get_fd(wayland.display), POLLIN, 0};
            if (poll(&fd, 1, 0) > 0)
            {
                wl_display_read_events(wayland.display);
            }
            else
            {
                wl_display_cancel_read(wayland.display);
            }
            wl_display_dispatch_queue_pending(wayland.display, wayland.queue);
        }
    } // namespace

    void setWaylandDisplay(wl_display* display)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!display || wayland.display || !loadLibraries())
        {
            return;
        }

        wayland.context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        if (!wayland.context)
        {
            Logger::warn("could not create a xkbcommon context, Wayland key bindings are not available");
            return;
        }

        wayland.display = display;
        wayland.queue   = wl_display_create_queue(display);
        // our objects are created on our own queue, so the game never dispatches our events and the other way round
        wayland.wrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(display));
        wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wayland.wrapper), wayland.queue);
        wayland.registry = wl_display_get_registry(wayland.wrapper);
        wl_registry_add_listener(wayland.registry, &registryListener, nullptr);

        // first round trip: globals (the seat), second: the seat capabilities (the keyboard) and the keymap
        wl_display_roundtrip_queue(display, wayland.queue);
        wl_display_roundtrip_queue(display, wayland.queue);

        Logger::info(wayland.keyboard ? "using Wayland key input" : "no Wayland keyboard found");
    }

    void releaseWaylandDisplay(wl_display* display)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!display || wayland.display != display)
        {
            return;
        }
        if (wayland.keyboard)
            wl_keyboard_destroy(wayland.keyboard);
        if (wayland.seat)
            wl_seat_destroy(wayland.seat);
        if (wayland.registry)
            wl_registry_destroy(wayland.registry);
        if (wayland.wrapper)
            wl_proxy_wrapper_destroy(wayland.wrapper);
        if (wayland.queue)
            wl_event_queue_destroy(wayland.queue);
        xkb_keymap_unref(wayland.keymap);
        xkb_context_unref(wayland.context);
        wayland = WaylandKeyboard();
        Logger::debug("released Wayland display");
    }

    bool pollWaylandKeyboard()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display)
        {
            return false;
        }
        wayland.tappedKeyCodes.clear();
        readEvents();
        return true;
    }

    bool isKeySymPressedWayland(uint32_t keySym)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || !wayland.keymap)
        {
            return false;
        }
        auto matches = [keySym](uint32_t keyCode) {
            // compare with the symbol of the first shift level, so that e.g. F12 still matches while Shift is held
            const xkb_keysym_t* syms  = nullptr;
            int                 count = xkb_keymap_key_get_syms_by_level(wayland.keymap, keyCode + 8, 0, 0, &syms);
            for (int i = 0; i < count; i++)
            {
                if (syms[i] == keySym)
                {
                    return true;
                }
            }
            return false;
        };
        for (const std::set<uint32_t>* keyCodes : {&wayland.pressedKeyCodes, &wayland.tappedKeyCodes})
        {
            for (uint32_t keyCode : *keyCodes)
            {
                if (matches(keyCode))
                {
                    return true;
                }
            }
        }
        return false;
    }
} // namespace vkPost
