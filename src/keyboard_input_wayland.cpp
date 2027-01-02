#include "keyboard_input_wayland.hpp"

#include "logger.hpp"
#include "wayland_hold.hpp"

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
#define wl_callback_interface (*vkpost_wl_callback_interface)
#define wl_seat_interface (*vkpost_wl_seat_interface)
#define wl_keyboard_interface (*vkpost_wl_keyboard_interface)
#define wl_pointer_interface (*vkpost_wl_pointer_interface)
#define wl_data_device_manager_interface (*vkpost_wl_data_device_manager_interface)
#define wl_data_device_interface (*vkpost_wl_data_device_interface)
#define wl_data_source_interface (*vkpost_wl_data_source_interface)
#define wl_output_interface (*vkpost_wl_output_interface)
#define wl_compositor_interface (*vkpost_wl_compositor_interface)
#define wl_surface_interface (*vkpost_wl_surface_interface)
#define xkb_context_new (*vkpost_xkb_context_new)
#define xkb_context_unref (*vkpost_xkb_context_unref)
#define xkb_keymap_new_from_buffer (*vkpost_xkb_keymap_new_from_buffer)
#define xkb_keymap_unref (*vkpost_xkb_keymap_unref)
#define xkb_keymap_key_get_syms_by_level (*vkpost_xkb_keymap_key_get_syms_by_level)
#define xkb_keymap_num_layouts (*vkpost_xkb_keymap_num_layouts)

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
#include <atomic>
#include <chrono>
#include <csignal>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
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
    const wl_interface* vkpost_wl_callback_interface = nullptr;
    const wl_interface* vkpost_wl_seat_interface     = nullptr;
    const wl_interface* vkpost_wl_keyboard_interface = nullptr;
    const wl_interface* vkpost_wl_pointer_interface  = nullptr;
    const wl_interface* vkpost_wl_data_device_manager_interface = nullptr;
    const wl_interface* vkpost_wl_data_device_interface         = nullptr;
    const wl_interface* vkpost_wl_data_source_interface         = nullptr;
    const wl_interface* vkpost_wl_output_interface              = nullptr;
    const wl_interface* vkpost_wl_compositor_interface          = nullptr;
    const wl_interface* vkpost_wl_surface_interface             = nullptr;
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

        // xdg-output-unstable-v1: the size of a screen in the units of the surfaces' positions
        extern const wl_interface* const xdgOutputTypes[];
        const wl_message   xdgOutputManagerRequests[] = {{"destroy", "", nullptr}, {"get_xdg_output", "no", const_cast<const wl_interface**>(xdgOutputTypes)}};
        const wl_message   xdgOutputRequests[]        = {{"destroy", "", nullptr}};
        const wl_message   xdgOutputEvents[]          = {{"logical_position", "ii", const_cast<const wl_interface**>(xdgOutputTypes + 2)},
                                                         {"logical_size", "ii", const_cast<const wl_interface**>(xdgOutputTypes + 2)},
                                                         {"done", "", nullptr},
                                                         {"name", "2s", const_cast<const wl_interface**>(xdgOutputTypes + 2)},
                                                         {"description", "2s", const_cast<const wl_interface**>(xdgOutputTypes + 2)}};
        const wl_interface xdgOutputManagerInterface  = {"zxdg_output_manager_v1", 3, 2, xdgOutputManagerRequests, 0, nullptr};
        const wl_interface xdgOutputInterface         = {"zxdg_output_v1", 3, 1, xdgOutputRequests, 5, xdgOutputEvents};
        const wl_interface* const xdgOutputTypes[]    = {&xdgOutputInterface, nullptr, nullptr, nullptr};

        void* waylandLibrary = nullptr;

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
            ok &= VKPOST_LOAD(wl, wl_callback_interface);
            ok &= VKPOST_LOAD(wl, wl_seat_interface);
            ok &= VKPOST_LOAD(wl, wl_keyboard_interface);
            ok &= VKPOST_LOAD(wl, wl_pointer_interface);
            ok &= VKPOST_LOAD(wl, wl_data_device_manager_interface);
            ok &= VKPOST_LOAD(wl, wl_data_device_interface);
            ok &= VKPOST_LOAD(wl, wl_data_source_interface);
            ok &= VKPOST_LOAD(wl, wl_output_interface);
            ok &= VKPOST_LOAD(wl, wl_compositor_interface);
            ok &= VKPOST_LOAD(wl, wl_surface_interface);
            ok &= VKPOST_LOAD(xkb, xkb_context_new);
            ok &= VKPOST_LOAD(xkb, xkb_context_unref);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_new_from_buffer);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_unref);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_key_get_syms_by_level);
            ok &= VKPOST_LOAD(xkb, xkb_keymap_num_layouts);
            if (!ok)
            {
                Logger::warn("libwayland-client or libxkbcommon is too old, Wayland key bindings are not available");
                return false;
            }
            waylandLibrary = wl;
            loaded         = 1;
            return true;
        }
#undef VKPOST_LOAD

        uint64_t nowNs()
        {
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        }

        // cursor-shape-v1 (wayland-protocols' staging/cursor-shape): the compositor draws one of its own pointers
        extern const wl_interface* const cursorShapeTypes[];
        const wl_message                 cursorShapeManagerRequests[] = {{"destroy", "", nullptr}, {"get_pointer", "no", const_cast<const wl_interface**>(cursorShapeTypes)}};
        const wl_message                 cursorShapeDeviceRequests[]  = {{"destroy", "", nullptr}, {"set_shape", "uu", const_cast<const wl_interface**>(cursorShapeTypes + 2)}};
        const wl_interface               cursorShapeManagerInterface  = {"wp_cursor_shape_manager_v1", 1, 2, cursorShapeManagerRequests, 0, nullptr};
        const wl_interface               cursorShapeDeviceInterface   = {"wp_cursor_shape_device_v1", 1, 2, cursorShapeDeviceRequests, 0, nullptr};
        // (libwayland's wl_pointer isn't linked: requests aren't checked against it)
        const wl_interface* const cursorShapeTypes[] = {&cursorShapeDeviceInterface, nullptr, nullptr, nullptr};
        constexpr uint32_t        cursorShapeDefault = 1; // the arrow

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
            std::string        keymapText; // what keymap was made of
            std::map<uint32_t, std::vector<uint32_t>> keyCodes; // of the symbols that were asked for (codesOfSymbol)
            int                focused = -1;    // one of the game's surfaces has the focus; -1: none had it yet
            std::set<uint32_t> pressedKeyCodes; // evdev key codes of the keys that are down
            // keys pressed between the last two polls, so that a tap shorter than a frame still counts as one press, and
            // since the last one
            std::set<uint32_t> tappedKeyCodes, newTaps;
            // the serial of the last press of each key, and the latest one of any event when the keyboard was polled before
            std::map<uint32_t, uint32_t> pressSerials;
            uint32_t                     serialBefore = 0, serialPolled = 0;

            // the mouse: over one of the game's surfaces, where, and the clicks and wheel steps since the last poll
            wl_pointer* pointer       = nullptr;
            bool        pointerInside = false;
            uint32_t    enterSerial   = 0;
            wl_surface* enterSurface  = nullptr;
            double      pointerX = 0.0, pointerY = 0.0;
            int         leftClicks = 0, rightClicks = 0;
            int         wheelSteps = 0;   // from axis_discrete
            double      wheelValue = 0.0; // from axis, for compositors without discrete steps
            bool        discrete   = false;

            // the clipboard: the serial of the latest input event (set_selection needs one), the offer of vkPost's PNG.
            // Bound with the first screenshot that goes into the clipboard, few games ever need it
            uint32_t                              dataManagerName = 0; // the global's, 0: the compositor has none
            uint32_t                              compositorName  = 0;
            wl_compositor*                        compositor      = nullptr; // for surfaces that are never shown
            wl_data_device_manager*               dataManager     = nullptr;
            wl_data_device*                       dataDevice  = nullptr;
            wl_data_source*                       source      = nullptr;
            std::shared_ptr<std::vector<uint8_t>> png;
            uint32_t                              serial = 0;

            // what the game doesn't get while the menu is open (wayland_hold.hpp)
            int       holdUsable = -1; // -1: not tried yet, 0: this libwayland can't be used, 1: it can
            bool      held       = false;
            uint64_t  scannedNs  = 0;
            uint32_t  keymaps = 0, heldKeymap = 0; // how many keymaps there were, the one the menu's keys were looked up in
            // the pointer while the game has locked the mouse: vkPost draws it and moves it by the mouse's movements
            bool   lockedPointer = false;
            bool   placed        = false; // where it starts is known
            double lockedX = 0.0, lockedY = 0.0;
            // Else it's the compositor's arrow, over the game's window. vkPost draws one too if the compositor can't, or if it
            // isn't sure where on the image the mouse is: the image can have more pixels than the surface has units (a screen
            // with a scale), and only the game knows how many
            double    imageScale  = 1.0; // the pixels of a unit
            double    farthestX = 0.0, farthestY = 0.0; // the largest positions the mouse has had in this window
            uint32_t  imageWidth = 0, imageHeight = 0;  // the image's size then
            bool      ownArrow    = false;
            uint32_t  cursorShapeName    = 0; // the global's, 0: the compositor has none
            wl_proxy* cursorShapeManager = nullptr;
            wl_proxy* cursorShapeDevice  = nullptr;
            uint32_t  shapeSerial        = 0; // the enter event the game's pointer image was replaced for, 0: it wasn't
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
                int32_t    scale = 1;             // rounded up, for compositors without xdg-output
                wl_proxy*  xdgOutput    = nullptr;
                int32_t    logicalWidth = 0, logicalHeight = 0; // in the units of the surfaces, as it is looked at

                uint32_t shownWidth() const
                {
                    return uint32_t(std::max(turned ? height : width, 0));
                }
                uint32_t shownHeight() const
                {
                    return uint32_t(std::max(turned ? width : height, 0));
                }
                // the pixels of a unit
                double unit() const
                {
                    return logicalWidth > 0 && width > 0 ? double(shownWidth()) / logicalWidth : std::max(scale, 1);
                }
            };
            wl_display*         display          = nullptr;
            wl_registry*        registry         = nullptr;
            wl_proxy*           xdgOutputManager = nullptr;
            std::vector<Screen> screens;
        };

        std::mutex      waylandMutex;
        WaylandKeyboard wayland;
        std::atomic<wl_display*> usedDisplay{nullptr}; // wayland.display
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
            // compositors send the same one again and again (for each keyboard the game makes, and when another keyboard is
            // used), and reading it takes a few milliseconds
            const std::string_view text(map, strnlen(map, size));
            if (wayland.keymap && text == wayland.keymapText)
            {
                munmap(map, size);
                return;
            }
            xkb_keymap* keymap =
                xkb_keymap_new_from_buffer(wayland.context, text.data(), text.size(), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
            if (keymap)
                wayland.keymapText = text;
            munmap(map, size);
            if (keymap)
            {
                xkb_keymap_unref(wayland.keymap);
                wayland.keymap = keymap;
                wayland.keymaps++;
                wayland.keyCodes.clear();
            }
        }

        void keyboardEnter(void*, wl_keyboard*, uint32_t serial, wl_surface*, wl_array* keys)
        {
            wayland.serial  = serial;
            wayland.focused = 1;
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
            wayland.focused = 0;
            wayland.pressedKeyCodes.clear();
            wayland.tappedKeyCodes.clear();
            wayland.newTaps.clear();
        }

        void keyboardKey(void*, wl_keyboard*, uint32_t serial, uint32_t, uint32_t key, uint32_t state)
        {
            wayland.serial = serial;
            if (state == WL_KEYBOARD_KEY_STATE_PRESSED)
            {
                wayland.pressedKeyCodes.insert(key);
                wayland.newTaps.insert(key);
                wayland.pressSerials[key] = serial;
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

        void pointerIsAt(wl_fixed_t x, wl_fixed_t y)
        {
            wayland.pointerX  = wl_fixed_to_double(x);
            wayland.pointerY  = wl_fixed_to_double(y);
            wayland.farthestX = std::max(wayland.farthestX, wayland.pointerX);
            wayland.farthestY = std::max(wayland.farthestY, wayland.pointerY);
        }

        void pointerEnter(void*, wl_pointer*, uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y)
        {
            wayland.serial        = serial;
            wayland.enterSerial   = serial;
            if (surface != wayland.enterSurface)
                wayland.farthestX = wayland.farthestY = 0.0;
            wayland.enterSurface  = surface;
            wayland.pointerInside = true;
            pointerIsAt(x, y);
        }

        void pointerLeave(void*, wl_pointer*, uint32_t, wl_surface*)
        {
            wayland.pointerInside = false;
        }

        void pointerMotion(void*, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y)
        {
            pointerIsAt(x, y);
            // it moves: not locked (anymore)
            wayland.lockedPointer = false;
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

        void outputScale(void*, wl_output* output, int32_t scale)
        {
            for (Screens::Screen& screen : screens.screens)
                if (screen.output == output)
                    screen.scale = scale;
        }

        void logicalPosition(void*, wl_proxy*, int32_t, int32_t)
        {
        }

        void logicalSize(void*, wl_proxy* xdgOutput, int32_t width, int32_t height)
        {
            for (Screens::Screen& screen : screens.screens)
                if (screen.xdgOutput == xdgOutput)
                    screen.logicalWidth = width, screen.logicalHeight = height;
        }

        void logicalDone(void*, wl_proxy*)
        {
        }

        void logicalName(void*, wl_proxy*, const char*)
        {
        }

        struct
        {
            void (*position)(void*, wl_proxy*, int32_t, int32_t) = logicalPosition;
            void (*size)(void*, wl_proxy*, int32_t, int32_t)     = logicalSize;
            void (*done)(void*, wl_proxy*)                       = logicalDone;
            void (*name)(void*, wl_proxy*, const char*)          = logicalName;
            void (*description)(void*, wl_proxy*, const char*)   = logicalName;
        } xdgOutputListener;

        // the xdg-output of the screens that don't have one yet
        void askLogicalSizes()
        {
            for (Screens::Screen& screen : screens.screens)
            {
                if (screen.xdgOutput || !screens.xdgOutputManager)
                    continue;
                screen.xdgOutput = wl_proxy_marshal_flags(
                    screens.xdgOutputManager, 1, &xdgOutputInterface, wl_proxy_get_version(screens.xdgOutputManager), 0, nullptr, screen.output);
                if (screen.xdgOutput)
                    wl_proxy_add_listener(screen.xdgOutput, reinterpret_cast<void (**)()>(&xdgOutputListener), nullptr);
            }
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

        void destroyCursorShape()
        {
            // (request 0 of both: destroy)
            for (wl_proxy** proxy : {&wayland.cursorShapeDevice, &wayland.cursorShapeManager})
            {
                if (*proxy)
                    wl_proxy_marshal_flags(*proxy, 0, nullptr, wl_proxy_get_version(*proxy), WL_MARSHAL_FLAG_DESTROY);
                *proxy = nullptr;
            }
            wayland.shapeSerial = 0;
        }

        // the compositor's arrow for the mouse over the game's window; false if the compositor can't
        bool showArrow()
        {
            if (!wayland.cursorShapeName)
                return false;
            if (!wayland.cursorShapeDevice)
            {
                wayland.cursorShapeManager =
                    static_cast<wl_proxy*>(wl_registry_bind(wayland.registry, wayland.cursorShapeName, &cursorShapeManagerInterface, 1));
                if (wayland.cursorShapeManager)
                    wayland.cursorShapeDevice = wl_proxy_marshal_flags(
                        wayland.cursorShapeManager, 1, &cursorShapeDeviceInterface, 1, 0, nullptr, reinterpret_cast<wl_proxy*>(wayland.pointer));
                if (!wayland.cursorShapeDevice)
                    return false;
            }
            wl_proxy_marshal_flags(wayland.cursorShapeDevice, 1, nullptr, 1, 0, wayland.enterSerial, cursorShapeDefault);
            return true;
        }

        // the game's pointer image makes room for the compositor's arrow, or for the one that vkPost draws
        void replaceCursor(bool drawn)
        {
            wayland.ownArrow = drawn || !showArrow();
            if (wayland.ownArrow)
                wl_pointer_set_cursor(wayland.pointer, wayland.enterSerial, nullptr, 0, 0);
            wayland.shapeSerial = wayland.enterSerial;
        }

        void seatCapabilities(void*, wl_seat* seat, uint32_t capabilities)
        {
            const bool hasPointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
            if (hasPointer && !wayland.pointer)
            {
                wayland.pointer = wl_seat_get_pointer(seat);
                wl_pointer_add_listener(wayland.pointer, &pointerListener, waylandHold::ownMark());
            }
            else if (!hasPointer && wayland.pointer)
            {
                destroyCursorShape();
                wl_pointer_destroy(wayland.pointer);
                wayland.pointer       = nullptr;
                wayland.pointerInside = false;
            }
            bool hasKeyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
            if (hasKeyboard && !wayland.keyboard)
            {
                wayland.keyboard = wl_seat_get_keyboard(seat);
                wl_keyboard_add_listener(wayland.keyboard, &keyboardListener, waylandHold::ownMark());
            }
            else if (!hasKeyboard && wayland.keyboard)
            {
                wl_keyboard_destroy(wayland.keyboard);
                wayland.keyboard = nullptr;
                wayland.pressedKeyCodes.clear();
                wayland.tappedKeyCodes.clear();
                wayland.newTaps.clear();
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
            else if (!wayland.compositorName && std::string(interface) == wl_compositor_interface.name)
            {
                wayland.compositorName = name;
            }
            else if (!wayland.cursorShapeName && std::string(interface) == cursorShapeManagerInterface.name)
            {
                wayland.cursorShapeName = name;
            }
        }

        void registryGlobalRemove(void*, wl_registry*, uint32_t name)
        {
            if (name == wayland.dataManagerName)
                wayland.dataManagerName = 0;
            if (name == wayland.cursorShapeName)
                wayland.cursorShapeName = 0;
        }

        const wl_registry_listener registryListener = {
            registryGlobal,
            registryGlobalRemove,
        };

        // the registry of the connection for the screens
        void screenAdded(void*, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
        {
            if (!screens.xdgOutputManager && std::string(interface) == xdgOutputManagerInterface.name)
            {
                screens.xdgOutputManager = static_cast<wl_proxy*>(wl_registry_bind(registry, name, &xdgOutputManagerInterface, 1));
                return;
            }
            if (std::string(interface) != wl_output_interface.name || screens.screens.size() >= 16)
                return;
            Screens::Screen screen = {};
            screen.output          = static_cast<wl_output*>(wl_registry_bind(registry, name, &wl_output_interface, version < 2 ? version : 2));
            screen.name            = name;
            screens.screens.push_back(screen);
            wl_output_add_listener(screen.output, &outputListener, nullptr);
        }

        void destroyScreen(Screens::Screen& screen)
        {
            if (screen.xdgOutput) // request 0: destroy
                wl_proxy_marshal_flags(screen.xdgOutput, 0, nullptr, wl_proxy_get_version(screen.xdgOutput), WL_MARSHAL_FLAG_DESTROY);
            wl_output_destroy(screen.output);
        }

        void screenRemoved(void*, wl_registry*, uint32_t name)
        {
            for (size_t i = 0; i < screens.screens.size(); i++)
            {
                if (screens.screens[i].name != name)
                    continue;
                destroyScreen(screens.screens[i]);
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
                destroyScreen(screen);
            if (screens.xdgOutputManager)
                wl_proxy_marshal_flags(
                    screens.xdgOutputManager, 0, nullptr, wl_proxy_get_version(screens.xdgOutputManager), WL_MARSHAL_FLAG_DESTROY);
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
                // first round trip: the globals, second: the screens' modes and sizes
                bool ok = wl_display_roundtrip(screens.display) >= 0;
                if (ok)
                    askLogicalSizes();
                ok = ok && wl_display_roundtrip(screens.display) >= 0;
                if (!ok)
                    closeScreens();
                return ok;
            }

            bool ok = true;
            askLogicalSizes();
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
                // (it fails when the connection is broken, and what waits in the queue stays there)
                if (wl_display_dispatch_queue_pending(wayland.display, wayland.queue) < 0)
                {
                    return;
                }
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

        // vkPost's own objects on the game's connection that are there now
        std::vector<wl_proxy*> ownObjects()
        {
            std::vector<wl_proxy*> own;
            for (void* object : std::initializer_list<void*>{wayland.registry, wayland.seat, wayland.keyboard, wayland.pointer})
                if (object)
                    own.push_back(static_cast<wl_proxy*>(object));
            return own;
        }

        // The evdev codes of the keys with a symbol: those that have it without Shift, so that F12 is F12 also while Shift is
        // held; else (a digit of the number pad, a letter when the first of the layouts is a Russian one) those that have it in
        // another layout, and then with Shift, as X11 finds them.
        const std::vector<uint32_t>& codesOfSymbol(uint32_t keySym)
        {
            const auto known = wayland.keyCodes.find(keySym);
            if (known != wayland.keyCodes.end())
                return known->second;
            std::vector<uint32_t> codes;
            const uint32_t        layouts = wayland.keymap ? std::min(xkb_keymap_num_layouts(wayland.keymap), 8u) : 0;
            for (uint32_t level = 0; level < 2 && codes.empty(); level++)
            {
                for (uint32_t layout = 0; layout < layouts && codes.empty(); layout++)
                {
                    for (uint32_t code = 0; code < 0x300; code++)
                    {
                        const xkb_keysym_t* syms  = nullptr;
                        const int           count = xkb_keymap_key_get_syms_by_level(wayland.keymap, code + 8, layout, level, &syms);
                        if (std::find(syms, syms + std::max(count, 0), keySym) != syms + std::max(count, 0))
                            codes.push_back(code);
                    }
                }
            }
            return wayland.keyCodes[keySym] = std::move(codes);
        }

        // the codes of the keys that have one of the symbols
        std::vector<uint32_t> keyCodesOf(const std::vector<uint32_t>& keySyms)
        {
            std::vector<uint32_t> codes;
            for (uint32_t keySym : keySyms)
                for (uint32_t code : codesOfSymbol(keySym))
                    if (std::find(codes.begin(), codes.end(), code) == codes.end())
                        codes.push_back(code);
            return codes;
        }

        // The serial of the press that opened or closed the menu just now; if it wasn't its key (a controller, vkpost menu),
        // the one of the latest event
        uint32_t serialOfMenuKey(const std::vector<uint32_t>& menuKey)
        {
            bool     found  = false;
            uint32_t latest = 0;
            for (uint32_t code : keyCodesOf(menuKey))
            {
                const auto press = wayland.pressSerials.find(code);
                if (press != wayland.pressSerials.end() && int32_t(press->second - wayland.serialBefore) > 0
                    && (!found || int32_t(press->second - latest) > 0))
                {
                    found  = true;
                    latest = press->second;
                }
            }
            return found ? latest : wayland.serial;
        }

        // How many pixels of an image of that size a unit of the surface has. The compositor may scale a window up (a screen
        // with a scale: more pixels than units) and the game may let it scale the image (a lower resolution in fullscreen:
        // fewer), and neither tells vkPost. False if it is a guess: then the largest one that fits where the mouse has been,
        // so that it gets everywhere.
        bool findImageScale(uint32_t width, uint32_t height, double& scale)
        {
            scale = 1.0;
            if (!updateScreens() || !width || !height)
                return true;
            auto fits = [&](double candidate) {
                return wayland.farthestX * candidate <= width + 1.0 && wayland.farthestY * candidate <= height + 1.0;
            };
            bool   sure = false, ambiguous = false;
            double best = 0.0;
            for (const Screens::Screen& screen : screens.screens)
            {
                const double unit = screen.unit();
                if (fits(unit))
                    best = std::max(best, unit);
                if (screen.shownWidth() == width && screen.shownHeight() == height && fits(unit))
                    sure = true;
                // a game that doesn't know about scales, in fullscreen, or a window that happens to have that size
                else if (unit != 1.0 && uint32_t(screen.logicalWidth) == width && uint32_t(screen.logicalHeight) == height)
                    ambiguous = true;
            }
            if (fits(1.0))
                best = std::max(best, 1.0);
            // it has been outside of the image: a lower resolution, scaled to the screen
            for (const Screens::Screen& screen : screens.screens)
                if (best == 0.0 && screen.logicalWidth > 0 && fits(double(width) / screen.logicalWidth))
                    best = double(width) / screen.logicalWidth;
            scale = best > 0.0 ? best : std::min(width / std::max(wayland.farthestX, 1.0), height / std::max(wayland.farthestY, 1.0));
            return sure && !ambiguous;
        }
    } // namespace

    void holdWaylandInput(const std::vector<uint32_t>& keySyms, const std::vector<uint32_t>& menuKey, uint32_t width, uint32_t height)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || wayland.holdUsable == 0)
            return;
        if (wayland.holdUsable < 0)
        {
            wl_callback* callback = wl_display_sync(wayland.wrapper);
            wayland.holdUsable    = callback && waylandHold::attach(waylandLibrary, wayland.display, ownObjects(), reinterpret_cast<wl_proxy*>(callback));
            if (callback)
                wl_callback_destroy(callback);
            if (!wayland.holdUsable)
                return;
        }
        // the game may make new objects while the menu is open: a keyboard is plugged in, or the mouse is locked
        const uint64_t now   = nowNs();
        const bool     first = !wayland.held;
        if (!first && now - wayland.scannedNs < 100000000 && wayland.keymaps == wayland.heldKeymap && wayland.shapeSerial == wayland.enterSerial)
            return;
        if (first || wayland.keymaps != wayland.heldKeymap)
        {
            wayland.heldKeymap = wayland.keymaps;
            waylandHold::begin(keyCodesOf(keySyms), serialOfMenuKey(menuKey));
        }
        wayland.scannedNs       = now;
        const bool wasLocked    = waylandHold::pointerLocked();
        const int  objects      = waylandHold::update(ownObjects());
        if (first)
        {
            wayland.held   = true;
            wayland.placed = false;
            Logger::debug("the menu's keys and the mouse are kept from " + std::to_string(objects) + " of the game's Wayland objects");
        }
        if (!waylandHold::pointerLocked())
            wayland.lockedPointer = false;
        else if (first || !wasLocked)
            wayland.lockedPointer = true;
        if (width != wayland.imageWidth || height != wayland.imageHeight)
        {
            if (wayland.imageWidth)
                wayland.farthestX = wayland.pointerX, wayland.farthestY = wayland.pointerY;
            wayland.imageWidth  = width;
            wayland.imageHeight = height;
        }
        if (wayland.pointer && wayland.pointerInside && !wayland.lockedPointer)
        {
            const bool sure = findImageScale(width, height, wayland.imageScale);
            replaceCursor(!sure);
            wl_display_flush(wayland.display);
        }
    }

    void releaseWaylandInput(const std::vector<uint32_t>& menuKey)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.held)
            return;
        wayland.held = false;
        waylandHold::end(serialOfMenuKey(menuKey));
        // the game doesn't know about the arrow
        if (wayland.shapeSerial && wayland.shapeSerial == wayland.enterSerial && wayland.pointerInside)
            waylandHold::restoreCursor(
                wayland.enterSerial, wayland.enterSurface, wl_fixed_from_double(wayland.pointerX), wl_fixed_from_double(wayland.pointerY));
        wayland.shapeSerial   = 0;
        wayland.lockedPointer = false;
        wayland.ownArrow      = false;
        wayland.imageScale    = 1.0;
    }

    void dropWaylandInput()
    {
        waylandHold::drop();
    }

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
        usedDisplay.store(display, std::memory_order_release);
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
        if (wayland.holdUsable > 0)
            waylandHold::detach();
        destroyCursorShape();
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
        if (wayland.compositor)
            wl_compositor_destroy(wayland.compositor);
        if (wayland.registry)
            wl_registry_destroy(wayland.registry);
        if (wayland.wrapper)
            wl_proxy_wrapper_destroy(wayland.wrapper);
        if (wayland.queue)
            wl_event_queue_destroy(wayland.queue);
        xkb_keymap_unref(wayland.keymap);
        xkb_context_unref(wayland.context);
        wayland = WaylandKeyboard();
        usedDisplay.store(nullptr, std::memory_order_release);
        closeScreens();
        Logger::debug("released Wayland display");
    }

    bool usesWaylandDisplay(wl_display* display)
    {
        return usedDisplay.load(std::memory_order_acquire) == display;
    }

    int waylandFocus()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display)
            return -1;
        readEvents();
        return wayland.focused;
    }

    bool pollWaylandKeyboard()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display)
        {
            return false;
        }
        readEvents();
        // (the mouse's poll reads the keyboard's events too)
        wayland.tappedKeyCodes.swap(wayland.newTaps);
        wayland.newTaps.clear();
        wayland.serialBefore = wayland.serialPolled;
        wayland.serialPolled = wayland.serial;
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
            const uint32_t w = screen.shownWidth(), h = screen.shownHeight();
            if (uint64_t(w) * h > uint64_t(width) * height)
                width = w, height = h;
        }
        return width > 0 && height > 0;
    }

    std::vector<WaylandScreenSize> waylandScreenSizes()
    {
        std::lock_guard<std::mutex>    lock(waylandMutex);
        std::vector<WaylandScreenSize> sizes;
        if (wayland.display && updateScreens())
            for (const Screens::Screen& screen : screens.screens)
                sizes.push_back({screen.shownWidth(), screen.shownHeight(), screen.unit()});
        return sizes;
    }

    void* waylandHiddenSurface()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || !wayland.registry || !wayland.compositorName)
            return nullptr;
        if (!wayland.compositor)
            wayland.compositor = static_cast<wl_compositor*>(wl_registry_bind(wayland.registry, wayland.compositorName, &wl_compositor_interface, 1));
        return wayland.compositor ? wl_compositor_create_surface(wayland.compositor) : nullptr;
    }

    void destroyWaylandSurface(void* surface)
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (surface && wayland.display) // (else it went with the connection)
            wl_surface_destroy(static_cast<wl_surface*>(surface));
    }

    bool hasWaylandDisplay()
    {
        std::lock_guard<std::mutex> lock(waylandMutex);
        return wayland.display != nullptr;
    }

    bool pollWaylandPointer(PointerState& state, uint32_t width, uint32_t height)
    {
        state = PointerState();
        std::lock_guard<std::mutex> lock(waylandMutex);
        if (!wayland.display || !wayland.pointer)
            return false;
        readEvents();
        state.inside      = wayland.pointerInside;
        state.x           = int32_t(wayland.pointerX);
        state.y           = int32_t(wayland.pointerY);
        if (wayland.held)
        {
            double dx = 0.0, dy = 0.0;
            waylandHold::takeMotion(dx, dy);
            if (wayland.lockedPointer && state.inside && width && height)
            {
                // it starts in the menu's corner of the screen, and is as fast as on a screen of 1080 lines
                if (!wayland.placed)
                {
                    wayland.placed  = true;
                    wayland.lockedX = width / 4.0;
                    wayland.lockedY = height / 4.0;
                }
                const double speed = std::max(1.0, height / 1080.0);
                wayland.lockedX    = std::clamp(wayland.lockedX + dx * speed, 0.0, double(width - 1));
                wayland.lockedY    = std::clamp(wayland.lockedY + dy * speed, 0.0, double(height - 1));
                state.x            = int32_t(wayland.lockedX);
                state.y            = int32_t(wayland.lockedY);
                state.drawn        = true;
            }
            else if (width && height)
            {
                state.x     = std::clamp(int32_t(wayland.pointerX * wayland.imageScale), 0, int32_t(width - 1));
                state.y     = std::clamp(int32_t(wayland.pointerY * wayland.imageScale), 0, int32_t(height - 1));
                state.drawn = state.inside && wayland.ownArrow;
            }
        }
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
        const std::vector<uint32_t>& codes = codesOfSymbol(keySym);
        for (const std::set<uint32_t>* keyCodes : {&wayland.pressedKeyCodes, &wayland.tappedKeyCodes})
            if (std::any_of(codes.begin(), codes.end(), [&](uint32_t code) { return keyCodes->count(code) > 0; }))
                return true;
        return false;
    }
} // namespace vkPost
