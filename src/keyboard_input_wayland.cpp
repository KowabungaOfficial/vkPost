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
#define wl_display_connect (*vkpost_wl_display_connect)
#define wl_display_disconnect (*vkpost_wl_display_disconnect)
#define wl_display_roundtrip (*vkpost_wl_display_roundtrip)
#define wl_display_prepare_read (*vkpost_wl_display_prepare_read)
#define wl_display_dispatch_pending (*vkpost_wl_display_dispatch_pending)
#define wl_registry_interface (*vkpost_wl_registry_interface)
#define wl_seat_interface (*vkpost_wl_seat_interface)
#define wl_keyboard_interface (*vkpost_wl_keyboard_interface)
#define wl_pointer_interface (*vkpost_wl_pointer_interface)
#define wl_data_device_manager_interface (*vkpost_wl_data_device_manager_interface)
#define wl_data_device_interface (*vkpost_wl_data_device_interface)
#define wl_data_source_interface (*vkpost_wl_data_source_interface)
#define wl_output_interface (*vkpost_wl_output_interface)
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

#include <algorithm>
#include <csignal>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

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
    const wl_interface* vkpost_wl_pointer_interface  = nullptr;
    const wl_interface* vkpost_wl_data_device_manager_interface = nullptr;
    const wl_interface* vkpost_wl_data_device_interface         = nullptr;
    const wl_interface* vkpost_wl_data_source_interface         = nullptr;
    const wl_interface* vkpost_wl_output_interface              = nullptr;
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
            ok &= VKPOST_LOAD(wl, wl_display_connect);
            ok &= VKPOST_LOAD(wl, wl_display_disconnect);
            ok &= VKPOST_LOAD(wl, wl_display_roundtrip);
            ok &= VKPOST_LOAD(wl, wl_display_prepare_read);
            ok &= VKPOST_LOAD(wl, wl_display_dispatch_pending);
            ok &= VKPOST_LOAD(wl, wl_registry_interface);
            ok &= VKPOST_LOAD(wl, wl_seat_interface);
            ok &= VKPOST_LOAD(wl, wl_keyboard_interface);
            ok &= VKPOST_LOAD(wl, wl_pointer_interface);
            ok &= VKPOST_LOAD(wl, wl_data_device_manager_interface);
            ok &= VKPOST_LOAD(wl, wl_data_device_interface);
            ok &= VKPOST_LOAD(wl, wl_data_source_interface);
            ok &= VKPOST_LOAD(wl, wl_output_interface);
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

        // Everything here is made on the game's connection, which the game knows nothing about. Only objects whose events
        // the game never gets to see belong here: the compositor names every wl_output of a connection in the
        // wl_surface.enter of the game's own surfaces, and games look up their data of that wl_output without a check
        // (GE-Proton's Wayland driver crashed on it). What needs other objects makes a connection of its own (Screens).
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

            // the mouse: over one of the game's surfaces, where, and the clicks and wheel steps since the last poll
            wl_pointer* pointer       = nullptr;
            bool        pointerInside = false;
            double      pointerX = 0.0, pointerY = 0.0;
            int         leftClicks = 0, rightClicks = 0;
            int         wheelSteps = 0;   // from axis_discrete
            double      wheelValue = 0.0; // from axis, for compositors without discrete steps
            bool        discrete   = false;

            // the clipboard: the serial of the latest input event (set_selection needs one), the offer of vkPost's PNG.
            // Bound with the first screenshot that goes into the clipboard, few games ever need it
            uint32_t                              dataManagerName = 0; // the global's, 0: the compositor has none
            wl_data_device_manager*               dataManager     = nullptr;
            wl_data_device*                       dataDevice  = nullptr;
            wl_data_source*                       source      = nullptr;
            std::shared_ptr<std::vector<uint8_t>> png;
            uint32_t                              serial = 0;
        };

        // the screens and the refresh rates of their current modes, for adaptive frame generation: on a connection of
        // vkPost's own (see WaylandKeyboard), made when the refresh rate is asked for
        struct Screens
        {
            struct Screen
            {
                wl_output* output;
                uint32_t   name; // the global's
                int32_t    refresh; // mHz
                int32_t    width = 0, height = 0; // pixels, as it is mounted
                bool       turned = false;        // by 90 degrees
            };
            wl_display*         display  = nullptr;
            wl_registry*        registry = nullptr;
            std::vector<Screen> screens;
        };

        std::mutex      waylandMutex;
        WaylandKeyboard wayland;
        Screens         screens;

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

        void keyboardEnter(void*, wl_keyboard*, uint32_t serial, wl_surface*, wl_array* keys)
        {
            wayland.serial = serial;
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

        void keyboardKey(void*, wl_keyboard*, uint32_t serial, uint32_t, uint32_t key, uint32_t state)
        {
            wayland.serial = serial;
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

        void pointerEnter(void*, wl_pointer*, uint32_t serial, wl_surface*, wl_fixed_t x, wl_fixed_t y)
        {
            wayland.serial        = serial;
            wayland.pointerInside = true;
            wayland.pointerX      = wl_fixed_to_double(x);
            wayland.pointerY      = wl_fixed_to_double(y);
        }

        void pointerLeave(void*, wl_pointer*, uint32_t, wl_surface*)
        {
            wayland.pointerInside = false;
        }

        void pointerMotion(void*, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y)
        {
            wayland.pointerX = wl_fixed_to_double(x);
            wayland.pointerY = wl_fixed_to_double(y);
        }

        void pointerButton(void*, wl_pointer*, uint32_t serial, uint32_t, uint32_t button, uint32_t state)
        {
            wayland.serial = serial;
            if (state != WL_POINTER_BUTTON_STATE_PRESSED)
                return;
            // BTN_LEFT, BTN_RIGHT of linux/input-event-codes.h
            wayland.leftClicks += button == 0x110;
            wayland.rightClicks += button == 0x111;
        }

        void pointerAxis(void*, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t value)
        {
            if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
                wayland.wheelValue += wl_fixed_to_double(value);
        }

        void pointerFrame(void*, wl_pointer*)
        {
        }

        void pointerAxisSource(void*, wl_pointer*, uint32_t)
        {
        }

        void pointerAxisStop(void*, wl_pointer*, uint32_t, uint32_t)
        {
        }

        void pointerAxisDiscrete(void*, wl_pointer*, uint32_t axis, int32_t steps)
        {
            if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
                return;
            wayland.discrete = true;
            wayland.wheelSteps += steps;
        }

        // the events up to version 5 of wl_seat, which is what is bound
        wl_pointer_listener makePointerListener()
        {
            wl_pointer_listener listener = {};
            listener.enter               = pointerEnter;
            listener.leave               = pointerLeave;
            listener.motion              = pointerMotion;
            listener.button              = pointerButton;
            listener.axis                = pointerAxis;
            listener.frame               = pointerFrame;
            listener.axis_source         = pointerAxisSource;
            listener.axis_stop           = pointerAxisStop;
            listener.axis_discrete       = pointerAxisDiscrete;
            return listener;
        }
        const wl_pointer_listener pointerListener = makePointerListener();

        // the clipboard's offers of other applications aren't read: each is destroyed when it comes
        void dataOffer(void*, wl_data_device*, wl_data_offer* offer)
        {
            wl_data_offer_destroy(offer);
        }

        void dataEnter(void*, wl_data_device*, uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t, wl_data_offer*)
        {
        }

        void dataLeave(void*, wl_data_device*)
        {
        }

        void dataMotion(void*, wl_data_device*, uint32_t, wl_fixed_t, wl_fixed_t)
        {
        }

        void dataDrop(void*, wl_data_device*)
        {
        }

        void dataSelection(void*, wl_data_device*, wl_data_offer*)
        {
        }

        const wl_data_device_listener dataDeviceListener = {dataOffer, dataEnter, dataLeave, dataMotion, dataDrop, dataSelection};

        void sourceTarget(void*, wl_data_source*, const char*)
        {
        }

        // an application pastes: the PNG goes into its pipe from a thread of its own (it may read slowly)
        void sourceSend(void*, wl_data_source*, const char* mimeType, int32_t fd)
        {
            if (std::string(mimeType) != "image/png" || !wayland.png)
            {
                close(fd);
                return;
            }
            // libwayland calls this: no exception may leave it (no thread to be had)
            try
            {
                std::thread(
                    [fd](std::shared_ptr<std::vector<uint8_t>> png) {
                        // an application that closes its end before it read everything mustn't kill the game with SIGPIPE
                        // (it goes to the writing thread): blocked here, write() fails with EPIPE instead
                        sigset_t brokenPipe;
                        sigemptyset(&brokenPipe);
                        sigaddset(&brokenPipe, SIGPIPE);
                        pthread_sigmask(SIG_BLOCK, &brokenPipe, nullptr);
                        size_t written = 0;
                        while (written < png->size())
                        {
                            const ssize_t n = write(fd, png->data() + written, png->size() - written);
                            if (n < 0 && errno == EINTR)
                                continue;
                            if (n <= 0)
                                break;
                            written += size_t(n);
                        }
                        close(fd);
                        // the SIGPIPE of a failed write is taken out, not left for later
                        const timespec now = {};
                        while (sigtimedwait(&brokenPipe, nullptr, &now) == SIGPIPE)
                        {
                        }
                    },
                    wayland.png)
                    .detach();
            }
            catch (const std::exception& e)
            {
                close(fd);
                Logger::err(std::string("can't paste the screenshot: ") + e.what());
            }
        }

        // another application has the clipboard now
        void sourceCancelled(void*, wl_data_source* source)
        {
            wl_data_source_destroy(source);
            if (wayland.source == source)
                wayland.source = nullptr;
        }

        const wl_data_source_listener sourceListener = {sourceTarget, sourceSend, sourceCancelled};

        void outputGeometry(void*, wl_output* output, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t transform)
        {
            for (Screens::Screen& screen : screens.screens)
                if (screen.output == output)
                    screen.turned = transform & 1; // 90, 270 and both flipped
        }

        void outputMode(void*, wl_output* output, uint32_t flags, int32_t width, int32_t height, int32_t refresh)
        {
            if (!(flags & WL_OUTPUT_MODE_CURRENT))
                return;
            for (Screens::Screen& screen : screens.screens)
            {
                if (screen.output != output)
                    continue;
                screen.width   = width;
                screen.height  = height;
                screen.refresh = refresh;
            }
        }

        void outputDone(void*, wl_output*)
        {
        }

        void outputScale(void*, wl_output*, int32_t)
        {
        }

        // the events up to version 2 of wl_output, which is what is bound
        wl_output_listener makeOutputListener()
        {
            wl_output_listener listener = {};
            listener.geometry           = outputGeometry;
            listener.mode               = outputMode;
            listener.done               = outputDone;
            listener.scale              = outputScale;
            return listener;
        }
        const wl_output_listener outputListener = makeOutputListener();

        void seatCapabilities(void*, wl_seat* seat, uint32_t capabilities)
        {
            const bool hasPointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
            if (hasPointer && !wayland.pointer)
            {
                wayland.pointer = wl_seat_get_pointer(seat);
                wl_pointer_add_listener(wayland.pointer, &pointerListener, nullptr);
            }
            else if (!hasPointer && wayland.pointer)
            {
                wl_pointer_destroy(wayland.pointer);
                wayland.pointer       = nullptr;
                wayland.pointerInside = false;
            }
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
            else if (!wayland.dataManagerName && std::string(interface) == wl_data_device_manager_interface.name)
            {
                wayland.dataManagerName = name;
            }
        }

        void registryGlobalRemove(void*, wl_registry*, uint32_t name)
        {
            if (name == wayland.dataManagerName)
                wayland.dataManagerName = 0;
        }

        const wl_registry_listener registryListener = {
            registryGlobal,
            registryGlobalRemove,
        };

        // the registry of the connection for the screens
        void screenAdded(void*, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
        {
            if (std::string(interface) != wl_output_interface.name || screens.screens.size() >= 16)
                return;
            auto* output = static_cast<wl_output*>(wl_registry_bind(registry, name, &wl_output_interface, version < 2 ? version : 2));
            screens.screens.push_back({output, name, 0, 0, 0, false});
            wl_output_add_listener(output, &outputListener, nullptr);
        }

        void screenRemoved(void*, wl_registry*, uint32_t name)
        {
            for (size_t i = 0; i < screens.screens.size(); i++)
            {
                if (screens.screens[i].name != name)
                    continue;
                wl_output_destroy(screens.screens[i].output);
                screens.screens.erase(screens.screens.begin() + ptrdiff_t(i));
                return;
            }
        }

        const wl_registry_listener screensRegistryListener = {
            screenAdded,
            screenRemoved,
        };

        void closeScreens()
        {
            if (!screens.display)
                return;
            for (Screens::Screen& screen : screens.screens)
                wl_output_destroy(screen.output);
            if (screens.registry)
                wl_registry_destroy(screens.registry);
            wl_display_disconnect(screens.display);
            screens = Screens();
        }

        // connects the first time (two round trips), later only reads what changed, without waiting. False without a
        // connection
        bool updateScreens()
        {
            if (!screens.display)
            {
                // a WAYLAND_SOCKET is one connection that the game was given, it isn't vkPost's to take
                if (getenv("WAYLAND_SOCKET") || !(screens.display = wl_display_connect(nullptr)))
                    return false;
                screens.registry = wl_display_get_registry(screens.display);
                wl_registry_add_listener(screens.registry, &screensRegistryListener, nullptr);
                // first round trip: the globals, second: the screens' modes
                if (wl_display_roundtrip(screens.display) < 0 || wl_display_roundtrip(screens.display) < 0)
                {
                    closeScreens();
                    return false;
                }
                return true;
            }

            bool ok = true;
            while (ok && wl_display_prepare_read(screens.display) != 0)
                ok = wl_display_dispatch_pending(screens.display) >= 0;
            if (ok)
            {
                wl_display_flush(screens.display);
                pollfd fd = {wl_display_get_fd(screens.display), POLLIN, 0};
                if (poll(&fd, 1, 0) > 0)
                    ok = wl_display_read_events(screens.display) >= 0;
                else
                    wl_display_cancel_read(screens.display);
                ok = ok && wl_display_dispatch_pending(screens.display) >= 0;
            }
            // the compositor is gone or ended the connection: the next call connects again
            if (!ok)
                closeScreens();
            return ok;
        }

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
        if (wayland.pointer)
            wl_pointer_destroy(wayland.pointer);
        if (wayland.source)
            wl_data_source_destroy(wayland.source);
        if (wayland.dataDevice)
            wl_data_device_destroy(wayland.dataDevice);
        if (wayland.dataManager)
            wl_data_device_manager_destroy(wayland.dataManager);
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
        closeScreens();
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

    double waylandRefreshRate()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        // an X11 game has its screen's refresh rate from the X server
        if (!wayland.display || !updateScreens())
            return 0.0;
        int32_t fastest = 0;
        for (const Screens::Screen& screen : screens.screens)
            fastest = std::max(fastest, screen.refresh);
        return fastest / 1000.0;
    }

    bool waylandScreenSize(uint32_t& width, uint32_t& height)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || !updateScreens())
            return false;
        width = height = 0;
        for (const Screens::Screen& screen : screens.screens)
        {
            const uint32_t w = uint32_t(std::max(screen.turned ? screen.height : screen.width, 0));
            const uint32_t h = uint32_t(std::max(screen.turned ? screen.width : screen.height, 0));
            if (uint64_t(w) * h > uint64_t(width) * height)
                width = w, height = h;
        }
        return width > 0 && height > 0;
    }

    bool hasWaylandDisplay()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        return wayland.display != nullptr;
    }

    bool pollWaylandPointer(PointerState& state)
    {
        state = PointerState();
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || !wayland.pointer)
            return false;
        readEvents();
        state.inside      = wayland.pointerInside;
        state.x           = int32_t(wayland.pointerX);
        state.y           = int32_t(wayland.pointerY);
        state.leftClicks  = wayland.leftClicks;
        state.rightClicks = wayland.rightClicks;
        // up is negative on Wayland; a step of a wheel without discrete steps is 10 (libinput's)
        state.wheel = wayland.discrete ? -wayland.wheelSteps : -int(wayland.wheelValue / 10.0);
        if (!wayland.discrete)
            wayland.wheelValue -= -state.wheel * 10.0;
        wayland.leftClicks = wayland.rightClicks = wayland.wheelSteps = 0;
        if (!state.inside)
            state.leftClicks = state.rightClicks = state.wheel = 0;
        return true;
    }

    bool copyPngWayland(std::vector<uint8_t> png, std::string& error)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || !wayland.seat || !wayland.dataManagerName)
        {
            error = wayland.display ? "the compositor has no clipboard (wl_data_device_manager)" : "no Wayland connection";
            return false;
        }
        if (!wayland.serial)
        {
            error = "the game's window hasn't had the keyboard or the mouse yet";
            return false;
        }
        if (!wayland.dataDevice)
        {
            wayland.dataManager = static_cast<wl_data_device_manager*>(
                wl_registry_bind(wayland.registry, wayland.dataManagerName, &wl_data_device_manager_interface, 1));
            wayland.dataDevice = wl_data_device_manager_get_data_device(wayland.dataManager, wayland.seat);
            wl_data_device_add_listener(wayland.dataDevice, &dataDeviceListener, nullptr);
        }
        wayland.png = std::make_shared<std::vector<uint8_t>>(std::move(png));
        if (wayland.source)
            wl_data_source_destroy(wayland.source);
        wayland.source = wl_data_device_manager_create_data_source(wayland.dataManager);
        wl_data_source_add_listener(wayland.source, &sourceListener, nullptr);
        wl_data_source_offer(wayland.source, "image/png");
        wl_data_device_set_selection(wayland.dataDevice, wayland.source, wayland.serial);
        wl_display_flush(wayland.display);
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
