#include "x11_client.hpp"

#include "logger.hpp"

#include <xcb/xcb.h>

#include <dlfcn.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

// libxcb is loaded with dlopen: vkPost loads into every game, also on systems without X11. Its RandR and XInput
// libraries are optional (no monitor names, no mouse wheel without them); their few requests are declared here, the
// structures are those of the X protocol, which don't change.

namespace vkPost::x11
{
    namespace
    {
        struct RandrMonitorInfo
        {
            xcb_atom_t name;
            uint8_t    primary;
            uint8_t    automatic;
            uint16_t   nOutput;
            int16_t    x, y;
            uint16_t   width, height;
            uint32_t   widthMm, heightMm;
        };
        struct RandrMonitorIterator
        {
            RandrMonitorInfo* data;
            int               rem;
            int               index;
        };
        struct RandrGetMonitorsCookie
        {
            unsigned int sequence;
        };
        struct RandrGetMonitorsReply
        {
            uint8_t         response_type;
            uint8_t         pad0;
            uint16_t        sequence;
            uint32_t        length;
            xcb_timestamp_t timestamp;
            uint32_t        nMonitors;
            uint32_t        nOutputs;
            uint8_t         pad1[12];
        };
        struct RandrCookie
        {
            unsigned int sequence;
        };
        struct RandrScreenResourcesReply
        {
            uint8_t         response_type;
            uint8_t         pad0;
            uint16_t        sequence;
            uint32_t        length;
            xcb_timestamp_t timestamp;
            xcb_timestamp_t config_timestamp;
            uint16_t        num_crtcs;
            uint16_t        num_outputs;
            uint16_t        num_modes;
            uint16_t        names_len;
            uint8_t         pad1[8];
        };
        struct RandrModeInfo
        {
            uint32_t id;
            uint16_t width, height;
            uint32_t dot_clock;
            uint16_t hsync_start, hsync_end, htotal, hskew;
            uint16_t vsync_start, vsync_end, vtotal;
            uint16_t name_len;
            uint32_t mode_flags;
        };
        struct RandrCrtcInfoReply
        {
            uint8_t         response_type;
            uint8_t         status;
            uint16_t        sequence;
            uint32_t        length;
            xcb_timestamp_t timestamp;
            int16_t         x, y;
            uint16_t        width, height;
            uint32_t        mode;
            uint16_t        rotation, rotations;
            uint16_t        num_outputs, num_possible_outputs;
        };
        constexpr uint32_t RandrModeInterlace  = 16;
        constexpr uint32_t RandrModeDoubleScan = 32;
        struct XiQueryVersionCookie
        {
            unsigned int sequence;
        };
        struct XiQueryVersionReply
        {
            uint8_t  response_type;
            uint8_t  pad0;
            uint16_t sequence;
            uint32_t length;
            uint16_t major_version;
            uint16_t minor_version;
            uint8_t  pad1[20];
        };
        struct XiEventMask
        {
            uint16_t deviceid;
            uint16_t mask_len; // in 32-bit words
            uint32_t mask;
        };
        constexpr uint16_t XiAllMasterDevices = 1;
        constexpr uint16_t XiRawButtonPress   = 15;
        constexpr uint16_t XiRawButtonRelease = 16;

        struct Library
        {
            void* xcb    = nullptr;
            void* randr  = nullptr;
            void* xinput = nullptr;

            decltype(&xcb_connect)                     connect                     = nullptr;
            decltype(&xcb_connection_has_error)        connection_has_error        = nullptr;
            decltype(&xcb_disconnect)                  disconnect                  = nullptr;
            decltype(&xcb_flush)                       flush                       = nullptr;
            decltype(&xcb_get_setup)                   get_setup                   = nullptr;
            decltype(&xcb_setup_roots_iterator)        setup_roots_iterator        = nullptr;
            decltype(&xcb_generate_id)                 generate_id                 = nullptr;
            decltype(&xcb_get_maximum_request_length)  get_maximum_request_length  = nullptr;
            decltype(&xcb_poll_for_event)              poll_for_event              = nullptr;
            decltype(&xcb_wait_for_event)              wait_for_event              = nullptr;
            decltype(&xcb_request_check)               request_check               = nullptr;
            decltype(&xcb_get_extension_data)          get_extension_data          = nullptr;
            decltype(&xcb_query_pointer)               query_pointer               = nullptr;
            decltype(&xcb_query_pointer_reply)         query_pointer_reply         = nullptr;
            decltype(&xcb_get_geometry)                get_geometry                = nullptr;
            decltype(&xcb_get_geometry_reply)          get_geometry_reply          = nullptr;
            decltype(&xcb_translate_coordinates)       translate_coordinates       = nullptr;
            decltype(&xcb_translate_coordinates_reply) translate_coordinates_reply = nullptr;
            decltype(&xcb_get_atom_name)               get_atom_name               = nullptr;
            decltype(&xcb_get_atom_name_reply)         get_atom_name_reply         = nullptr;
            decltype(&xcb_get_atom_name_name)          get_atom_name_name          = nullptr;
            decltype(&xcb_get_atom_name_name_length)   get_atom_name_name_length   = nullptr;
            decltype(&xcb_intern_atom)                 intern_atom                 = nullptr;
            decltype(&xcb_intern_atom_reply)           intern_atom_reply           = nullptr;
            decltype(&xcb_get_property)                get_property                = nullptr;
            decltype(&xcb_get_property_reply)          get_property_reply          = nullptr;
            decltype(&xcb_get_property_value)          get_property_value          = nullptr;
            decltype(&xcb_get_property_value_length)   get_property_value_length   = nullptr;
            decltype(&xcb_create_window)               create_window               = nullptr;
            decltype(&xcb_destroy_window)              destroy_window              = nullptr;
            decltype(&xcb_change_window_attributes)    change_window_attributes    = nullptr;
            decltype(&xcb_change_property)             change_property             = nullptr;
            decltype(&xcb_set_selection_owner)         set_selection_owner         = nullptr;
            decltype(&xcb_get_selection_owner)         get_selection_owner         = nullptr;
            decltype(&xcb_get_selection_owner_reply)   get_selection_owner_reply   = nullptr;
            decltype(&xcb_send_event)                  send_event                  = nullptr;
            decltype(&xcb_get_file_descriptor)         get_file_descriptor         = nullptr;
            decltype(&xcb_get_input_focus)             get_input_focus             = nullptr;
            decltype(&xcb_get_input_focus_reply)       get_input_focus_reply       = nullptr;
            decltype(&xcb_query_tree)                  query_tree                  = nullptr;
            decltype(&xcb_query_tree_reply)            query_tree_reply            = nullptr;
            decltype(&xcb_get_keyboard_mapping)        get_keyboard_mapping        = nullptr;
            decltype(&xcb_get_keyboard_mapping_reply)  get_keyboard_mapping_reply  = nullptr;
            decltype(&xcb_grab_key)                    grab_key                    = nullptr;
            decltype(&xcb_grab_key_checked)            grab_key_checked            = nullptr;
            decltype(&xcb_ungrab_key)                  ungrab_key                  = nullptr;
            decltype(&xcb_ungrab_keyboard)             ungrab_keyboard             = nullptr;
            decltype(&xcb_map_window)                  map_window                  = nullptr;
            decltype(&xcb_create_pixmap)               create_pixmap               = nullptr;
            decltype(&xcb_free_pixmap)                 free_pixmap                 = nullptr;
            decltype(&xcb_create_gc)                   create_gc                   = nullptr;
            decltype(&xcb_change_gc)                   change_gc                   = nullptr;
            decltype(&xcb_free_gc)                     free_gc                     = nullptr;
            decltype(&xcb_poly_fill_rectangle)         poly_fill_rectangle         = nullptr;
            decltype(&xcb_create_cursor)               create_cursor               = nullptr;
            decltype(&xcb_free_cursor)                 free_cursor                 = nullptr;

            xcb_extension_t* randr_id                                                                                                     = nullptr;
            RandrGetMonitorsCookie (*randr_get_monitors)(xcb_connection_t*, xcb_window_t, uint8_t)                                        = nullptr;
            RandrGetMonitorsReply* (*randr_get_monitors_reply)(xcb_connection_t*, RandrGetMonitorsCookie, xcb_generic_error_t**)          = nullptr;
            RandrMonitorIterator (*randr_get_monitors_monitors_iterator)(const RandrGetMonitorsReply*)                                    = nullptr;
            void (*randr_monitor_info_next)(RandrMonitorIterator*)                                                                        = nullptr;
            RandrCookie (*randr_get_screen_resources_current)(xcb_connection_t*, xcb_window_t)                                            = nullptr;
            RandrScreenResourcesReply* (*randr_get_screen_resources_current_reply)(xcb_connection_t*, RandrCookie, xcb_generic_error_t**) = nullptr;
            uint32_t* (*randr_get_screen_resources_current_crtcs)(const RandrScreenResourcesReply*)                                       = nullptr;
            RandrModeInfo* (*randr_get_screen_resources_current_modes)(const RandrScreenResourcesReply*)                                  = nullptr;
            RandrCookie (*randr_get_crtc_info)(xcb_connection_t*, uint32_t, xcb_timestamp_t)                                              = nullptr;
            RandrCrtcInfoReply* (*randr_get_crtc_info_reply)(xcb_connection_t*, RandrCookie, xcb_generic_error_t**)                       = nullptr;

            xcb_extension_t* input_id                                                                                            = nullptr;
            XiQueryVersionCookie (*input_xi_query_version)(xcb_connection_t*, uint16_t, uint16_t)                                = nullptr;
            XiQueryVersionReply* (*input_xi_query_version_reply)(xcb_connection_t*, XiQueryVersionCookie, xcb_generic_error_t**) = nullptr;
            xcb_void_cookie_t (*input_xi_select_events_checked)(xcb_connection_t*, xcb_window_t, uint16_t, const XiEventMask*)   = nullptr;
        };

        template<typename T>
        bool load(void* library, const char* name, T& pointer)
        {
            void* symbol = library ? dlsym(library, name) : nullptr;
            std::memcpy(&pointer, &symbol, sizeof(void*));
            return symbol != nullptr;
        }

        // nullptr without libxcb
        const Library* library()
        {
            static std::once_flag once;
            static Library        lib;
            static bool           ok = false;
            std::call_once(once, [] {
                lib.xcb = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
                if (!lib.xcb)
                    return;
#define VKPOST_LOAD_XCB(name) ok &= load(lib.xcb, "xcb_" #name, lib.name)
                ok = true;
                VKPOST_LOAD_XCB(connect);
                VKPOST_LOAD_XCB(connection_has_error);
                VKPOST_LOAD_XCB(disconnect);
                VKPOST_LOAD_XCB(flush);
                VKPOST_LOAD_XCB(get_setup);
                VKPOST_LOAD_XCB(setup_roots_iterator);
                VKPOST_LOAD_XCB(generate_id);
                VKPOST_LOAD_XCB(get_maximum_request_length);
                VKPOST_LOAD_XCB(poll_for_event);
                VKPOST_LOAD_XCB(wait_for_event);
                VKPOST_LOAD_XCB(request_check);
                VKPOST_LOAD_XCB(get_extension_data);
                VKPOST_LOAD_XCB(query_pointer);
                VKPOST_LOAD_XCB(query_pointer_reply);
                VKPOST_LOAD_XCB(get_geometry);
                VKPOST_LOAD_XCB(get_geometry_reply);
                VKPOST_LOAD_XCB(translate_coordinates);
                VKPOST_LOAD_XCB(translate_coordinates_reply);
                VKPOST_LOAD_XCB(get_atom_name);
                VKPOST_LOAD_XCB(get_atom_name_reply);
                VKPOST_LOAD_XCB(get_atom_name_name);
                VKPOST_LOAD_XCB(get_atom_name_name_length);
                VKPOST_LOAD_XCB(intern_atom);
                VKPOST_LOAD_XCB(intern_atom_reply);
                VKPOST_LOAD_XCB(get_property);
                VKPOST_LOAD_XCB(get_property_reply);
                VKPOST_LOAD_XCB(get_property_value);
                VKPOST_LOAD_XCB(get_property_value_length);
                VKPOST_LOAD_XCB(create_window);
                VKPOST_LOAD_XCB(destroy_window);
                VKPOST_LOAD_XCB(change_window_attributes);
                VKPOST_LOAD_XCB(change_property);
                VKPOST_LOAD_XCB(set_selection_owner);
                VKPOST_LOAD_XCB(get_selection_owner);
                VKPOST_LOAD_XCB(get_selection_owner_reply);
                VKPOST_LOAD_XCB(send_event);
                VKPOST_LOAD_XCB(get_file_descriptor);
                VKPOST_LOAD_XCB(get_input_focus);
                VKPOST_LOAD_XCB(get_input_focus_reply);
                VKPOST_LOAD_XCB(query_tree);
                VKPOST_LOAD_XCB(query_tree_reply);
                VKPOST_LOAD_XCB(get_keyboard_mapping);
                VKPOST_LOAD_XCB(get_keyboard_mapping_reply);
                VKPOST_LOAD_XCB(grab_key);
                VKPOST_LOAD_XCB(grab_key_checked);
                VKPOST_LOAD_XCB(ungrab_key);
                VKPOST_LOAD_XCB(ungrab_keyboard);
                VKPOST_LOAD_XCB(map_window);
                VKPOST_LOAD_XCB(create_pixmap);
                VKPOST_LOAD_XCB(free_pixmap);
                VKPOST_LOAD_XCB(create_gc);
                VKPOST_LOAD_XCB(change_gc);
                VKPOST_LOAD_XCB(free_gc);
                VKPOST_LOAD_XCB(poly_fill_rectangle);
                VKPOST_LOAD_XCB(create_cursor);
                VKPOST_LOAD_XCB(free_cursor);
#undef VKPOST_LOAD_XCB
                if (!ok)
                {
                    Logger::debug("libxcb is missing functions, no mouse in the menu, monitor names and clipboard on X11");
                    return;
                }
                lib.randr = dlopen("libxcb-randr.so.0", RTLD_NOW | RTLD_LOCAL);
                if (!(load(lib.randr, "xcb_randr_id", lib.randr_id) && load(lib.randr, "xcb_randr_get_monitors", lib.randr_get_monitors)
                      && load(lib.randr, "xcb_randr_get_monitors_reply", lib.randr_get_monitors_reply)
                      && load(lib.randr, "xcb_randr_get_monitors_monitors_iterator", lib.randr_get_monitors_monitors_iterator)
                      && load(lib.randr, "xcb_randr_monitor_info_next", lib.randr_monitor_info_next)))
                    lib.randr_id = nullptr;
                // the refresh rate (optional)
                if (!(load(lib.randr, "xcb_randr_get_screen_resources_current", lib.randr_get_screen_resources_current)
                      && load(lib.randr, "xcb_randr_get_screen_resources_current_reply", lib.randr_get_screen_resources_current_reply)
                      && load(lib.randr, "xcb_randr_get_screen_resources_current_crtcs", lib.randr_get_screen_resources_current_crtcs)
                      && load(lib.randr, "xcb_randr_get_screen_resources_current_modes", lib.randr_get_screen_resources_current_modes)
                      && load(lib.randr, "xcb_randr_get_crtc_info", lib.randr_get_crtc_info)
                      && load(lib.randr, "xcb_randr_get_crtc_info_reply", lib.randr_get_crtc_info_reply)))
                    lib.randr_get_screen_resources_current = nullptr;
                lib.xinput = dlopen("libxcb-xinput.so.0", RTLD_NOW | RTLD_LOCAL);
                if (!(load(lib.xinput, "xcb_input_id", lib.input_id) && load(lib.xinput, "xcb_input_xi_query_version", lib.input_xi_query_version)
                      && load(lib.xinput, "xcb_input_xi_query_version_reply", lib.input_xi_query_version_reply)
                      && load(lib.xinput, "xcb_input_xi_select_events_checked", lib.input_xi_select_events_checked)))
                    lib.input_id = nullptr;
            });
            return ok ? &lib : nullptr;
        }

        // a connection of vkPost's own, and the root window of its screen
        struct Connection
        {
            xcb_connection_t* c    = nullptr;
            xcb_window_t      root = 0;
        };

        bool connect(const Library* x, Connection& connection)
        {
            const char* display = std::getenv("DISPLAY");
            if (!x || !display || !*display)
                return false;
            int               screen = 0;
            xcb_connection_t* c      = x->connect(display, &screen);
            if (!c || x->connection_has_error(c))
            {
                if (c)
                    x->disconnect(c);
                return false;
            }
            // the first screen's root window: games are on it (more than one X screen is rare today)
            xcb_screen_iterator_t it = x->setup_roots_iterator(x->get_setup(c));
            connection.c             = c;
            connection.root          = it.data ? it.data->root : 0;
            return connection.root != 0;
        }

        std::mutex mutex; // the connection below and the pointer's state
        Connection main;
        int        mainState = 0; // 0 not tried, 1 connected, -1 failed

        // XInput 2 raw button events, selected while the menu polls the mouse
        int     xiState   = 0; // 0 not tried, 1 available, -1 not
        uint8_t xiOpcode  = 0;
        bool    xiOn      = false;
        bool    leftDown  = false; // without XInput 2: the buttons at the last poll
        bool    rightDown = false;

        // what the game doesn't get while the menu is open (holdInput)
        struct Held
        {
            xcb_window_t              game      = 0; // the game's window: given, or found
            xcb_window_t              overlay   = 0; // an invisible window over it, which gets the mouse
            xcb_window_t              keysOn    = 0; // the window with the keyboard focus its keys are taken from
            xcb_window_t              lastFocus = 0;
            std::vector<xcb_keycode_t> keys;
            uint64_t                  checkedNs = 0;
        };
        Held             held;
        std::atomic<int> heldSocket{-1}; // for dropInput()

        // with the lock
        const Library* mainConnection()
        {
            const Library* x = library();
            if (mainState == 0)
            {
                mainState = connect(x, main) ? 1 : -1;
                if (mainState < 0)
                    Logger::debug("no X11 connection for the mouse, monitor names and the clipboard");
            }
            return mainState > 0 ? x : nullptr;
        }

        // with the lock: raw button events on (or off)
        void selectRawButtons(const Library* x, bool on)
        {
            if (xiState == 0)
            {
                xiState = -1;
                if (x->input_id)
                {
                    const xcb_query_extension_reply_t* extension = x->get_extension_data(main.c, x->input_id);
                    if (extension && extension->present)
                    {
                        XiQueryVersionReply* version = x->input_xi_query_version_reply(main.c, x->input_xi_query_version(main.c, 2, 1), nullptr);
                        if (version && (version->major_version > 2 || (version->major_version == 2 && version->minor_version >= 1)))
                        {
                            xiState  = 1;
                            xiOpcode = extension->major_opcode;
                        }
                        std::free(version);
                    }
                }
                Logger::debug(xiState > 0 ? "mouse clicks and the wheel with XInput 2 raw events" : "no XInput 2: mouse clicks only, no wheel");
            }
            if (xiState < 0 || on == xiOn)
                return;
            XiEventMask          mask  = {XiAllMasterDevices, 1, on ? (1u << XiRawButtonPress) | (1u << XiRawButtonRelease) : 0u};
            xcb_generic_error_t* error = x->request_check(main.c, x->input_xi_select_events_checked(main.c, main.root, 1, &mask));
            if (error)
            {
                std::free(error);
                xiState = -1;
                return;
            }
            xiOn = on;
        }

        // With the lock: while one of the menu's keys is down, the X server gives vkPost all keys. The others are the
        // game's: it would think that a key it saw going down is held forever.
        void passOn(const Library* x, xcb_generic_event_t* event)
        {
            const uint8_t type = event->response_type & 0x7f;
            if ((type != XCB_KEY_PRESS && type != XCB_KEY_RELEASE) || !held.keysOn)
                return;
            auto* key = reinterpret_cast<xcb_key_press_event_t*>(event);
            if (std::find(held.keys.begin(), held.keys.end(), key->detail) != held.keys.end())
                return;
            key->response_type = type;
            key->event         = held.keysOn;
            key->child         = 0;
            x->send_event(main.c, 1, held.keysOn, type == XCB_KEY_PRESS ? XCB_EVENT_MASK_KEY_PRESS : XCB_EVENT_MASK_KEY_RELEASE,
                          reinterpret_cast<const char*>(key));
        }

        // with the lock: the window's size and its position on the root window, false if it is gone
        bool geometry(const Library* x, xcb_window_t window, int32_t& rootX, int32_t& rootY, uint32_t& width, uint32_t& height)
        {
            xcb_get_geometry_reply_t* g = x->get_geometry_reply(main.c, x->get_geometry(main.c, window), nullptr);
            if (!g)
                return false;
            width  = g->width;
            height = g->height;
            std::free(g);
            xcb_translate_coordinates_reply_t* t =
                x->translate_coordinates_reply(main.c, x->translate_coordinates(main.c, window, main.root, 0, 0), nullptr);
            if (!t)
                return false;
            rootX = t->dst_x;
            rootY = t->dst_y;
            std::free(t);
            return true;
        }
    } // namespace

    bool available()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return mainConnection() != nullptr;
    }

    bool pollPointer(uint32_t window, uint32_t width, uint32_t height, PointerState& state)
    {
        state = PointerState();
        std::lock_guard<std::mutex> lock(mutex);
        const Library*              x = mainConnection();
        if (!x)
            return false;
        selectRawButtons(x, true);

        // the clicks since the last poll
        int left = 0, right = 0, wheel = 0;
        while (xcb_generic_event_t* event = x->poll_for_event(main.c))
        {
            if ((event->response_type & 0x7f) == XCB_GE_GENERIC)
            {
                const auto* ge = reinterpret_cast<const xcb_ge_generic_event_t*>(event);
                if (ge->extension == xiOpcode && ge->event_type == XiRawButtonPress)
                {
                    uint32_t button;
                    std::memcpy(&button, reinterpret_cast<const uint8_t*>(event) + 16, 4);
                    left += button == 1;
                    right += button == 3;
                    wheel += button == 4 ? 1 : button == 5 ? -1 : 0;
                }
            }
            passOn(x, event);
            std::free(event);
        }

        xcb_query_pointer_reply_t* pointer = x->query_pointer_reply(main.c, x->query_pointer(main.c, main.root), nullptr);
        if (!pointer)
            return true;
        const int32_t  rootX = pointer->root_x, rootY = pointer->root_y;
        const uint16_t mask  = pointer->mask;
        xcb_window_t   under = pointer->child;
        std::free(pointer);
        if (xiState < 0)
        {
            // without raw events: a button that is down now and wasn't at the last poll
            const bool l = mask & XCB_BUTTON_MASK_1, r = mask & XCB_BUTTON_MASK_3;
            left += l && !leftDown;
            right += r && !rightDown;
            leftDown  = l;
            rightDown = r;
        }

        // the game's window, or the deepest one under the mouse
        if (window == 0)
            window = held.game;
        if (window == 0)
        {
            for (int depth = 0; under != 0 && depth < 16; depth++)
            {
                xcb_query_pointer_reply_t* child = x->query_pointer_reply(main.c, x->query_pointer(main.c, under), nullptr);
                if (!child)
                    break;
                const xcb_window_t next = child->child;
                std::free(child);
                if (next == 0)
                    break;
                under = next;
            }
            window = under;
        }
        int32_t  winX = 0, winY = 0;
        uint32_t winWidth = 0, winHeight = 0;
        if (window == 0 || !geometry(x, window, winX, winY, winWidth, winHeight) || winWidth == 0 || winHeight == 0)
            return true;
        // an unknown window is the game's if it has the size of its image
        if (window == under && (winWidth != width || winHeight != height) && width && height)
            return true;
        const int32_t inX = rootX - winX, inY = rootY - winY;
        if (inX < 0 || inY < 0 || inX >= int32_t(winWidth) || inY >= int32_t(winHeight))
            return true;
        state.inside      = true;
        state.x           = width ? int32_t(int64_t(inX) * width / winWidth) : inX;
        state.y           = height ? int32_t(int64_t(inY) * height / winHeight) : inY;
        state.leftClicks  = left;
        state.rightClicks = right;
        state.wheel       = wheel;
        return true;
    }

    void stopPointer()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (mainState <= 0)
            return;
        const Library* x = library();
        selectRawButtons(x, false);
        while (xcb_generic_event_t* event = x->poll_for_event(main.c))
        {
            passOn(x, event);
            std::free(event);
        }
        leftDown = rightDown = false;
    }

    namespace
    {
        // with the lock: the parent of a window, 0 for the root window and for one that is gone
        xcb_window_t parentOf(const Library* x, xcb_window_t window)
        {
            xcb_query_tree_reply_t* tree = x->query_tree_reply(main.c, x->query_tree(main.c, window), nullptr);
            if (!tree)
                return 0;
            const xcb_window_t parent = tree->parent;
            std::free(tree);
            return parent;
        }

        // with the lock: whether inner is outer or inside of it
        bool isWithin(const Library* x, xcb_window_t inner, xcb_window_t outer)
        {
            for (int depth = 0; inner && depth < 32; depth++)
            {
                if (inner == outer)
                    return true;
                if (inner == main.root)
                    return false;
                inner = parentOf(x, inner);
            }
            return false;
        }

        // with the lock: the deepest window under the mouse
        xcb_window_t windowUnderPointer(const Library* x)
        {
            xcb_window_t window = main.root;
            for (int depth = 0; depth < 16; depth++)
            {
                xcb_query_pointer_reply_t* pointer = x->query_pointer_reply(main.c, x->query_pointer(main.c, window), nullptr);
                const xcb_window_t         child   = pointer ? pointer->child : 0;
                std::free(pointer);
                if (!child)
                    break;
                window = child;
            }
            return window == main.root ? 0 : window;
        }

        // with the lock: the key codes of the symbols on this keyboard
        std::vector<xcb_keycode_t> keyCodes(const Library* x, const std::vector<uint32_t>& keySyms)
        {
            std::vector<xcb_keycode_t> codes;
            const xcb_setup_t*         setup = x->get_setup(main.c);
            const uint8_t              count = uint8_t(setup->max_keycode - setup->min_keycode + 1);
            xcb_get_keyboard_mapping_reply_t* map =
                x->get_keyboard_mapping_reply(main.c, x->get_keyboard_mapping(main.c, setup->min_keycode, count), nullptr);
            if (!map)
                return codes;
            // the symbols follow the reply, keysyms_per_keycode for each key: the first one is the key without Shift
            const auto* syms = reinterpret_cast<const xcb_keysym_t*>(map + 1);
            for (uint32_t i = 0; map->keysyms_per_keycode && i < count && (i + 1) * map->keysyms_per_keycode <= map->length; i++)
                if (std::find(keySyms.begin(), keySyms.end(), syms[i * map->keysyms_per_keycode]) != keySyms.end())
                    codes.push_back(xcb_keycode_t(setup->min_keycode + i));
            std::free(map);
            return codes;
        }

        // with the lock: an arrow, size pixels high
        xcb_cursor_t arrowCursor(const Library* x, uint32_t size)
        {
            static const char* const arrow[] = {
                "#",           "##",          "#.#",         "#..#",        "#...#",       "#....#",
                "#.....#",     "#......#",    "#.......#",   "#........#",  "#.....#####", "#..#..#",
                "#.# #..#",    "##  #..#",    "#    #..#",   "     #..#",   "      ##",
            };
            constexpr uint32_t rows = sizeof(arrow) / sizeof(arrow[0]);
            const uint16_t     s    = uint16_t(std::clamp(size / rows, 1u, 7u));
            const uint16_t     side = uint16_t(rows * s);
            // the border and the filling: the mask, and the filling alone is the source
            std::vector<xcb_rectangle_t> shape, filling;
            for (uint32_t y = 0; y < rows; y++)
                for (uint32_t i = 0; arrow[y][i]; i++)
                {
                    const xcb_rectangle_t cell = {int16_t(i * s), int16_t(y * s), s, s};
                    if (arrow[y][i] != ' ')
                        shape.push_back(cell);
                    if (arrow[y][i] == '.')
                        filling.push_back(cell);
                }
            const xcb_pixmap_t   source = x->generate_id(main.c), mask = x->generate_id(main.c);
            const xcb_gcontext_t gc     = x->generate_id(main.c);
            x->create_pixmap(main.c, 1, source, main.root, side, side);
            x->create_pixmap(main.c, 1, mask, main.root, side, side);
            const uint32_t zero = 0, one = 1;
            x->create_gc(main.c, gc, source, XCB_GC_FOREGROUND, &zero);
            const xcb_rectangle_t all = {0, 0, side, side};
            x->poly_fill_rectangle(main.c, source, gc, 1, &all);
            x->poly_fill_rectangle(main.c, mask, gc, 1, &all);
            x->change_gc(main.c, gc, XCB_GC_FOREGROUND, &one);
            x->poly_fill_rectangle(main.c, mask, gc, uint32_t(shape.size()), shape.data());
            x->poly_fill_rectangle(main.c, source, gc, uint32_t(filling.size()), filling.data());
            const xcb_cursor_t cursor = x->generate_id(main.c);
            x->create_cursor(main.c, cursor, source, mask, 0xffff, 0xffff, 0xffff, 0x1000, 0x1000, 0x1000, 0, 0);
            x->free_gc(main.c, gc);
            x->free_pixmap(main.c, source);
            x->free_pixmap(main.c, mask);
            return cursor;
        }

        // with the lock
        void releaseKeys(const Library* x)
        {
            for (xcb_keycode_t key : held.keys)
                if (held.keysOn)
                    x->ungrab_key(main.c, key, held.keysOn, XCB_MOD_MASK_ANY);
            held.keysOn = 0;
        }

        // with the lock: the menu's keys pressed in this window go to vkPost
        void takeKeys(const Library* x, xcb_window_t window)
        {
            releaseKeys(x);
            held.keysOn = window;
            for (xcb_keycode_t key : held.keys)
            {
                xcb_generic_error_t* error = x->request_check(
                    main.c, x->grab_key_checked(main.c, 0, window, XCB_MOD_MASK_ANY, key, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC));
                if (!error)
                    continue;
                std::free(error);
                // someone else has the key with another modifier (Super+Up): without one, with Shift and the lock keys
                for (uint16_t modifiers = 0; modifiers < 8; modifiers++)
                {
                    const uint16_t mask = uint16_t((modifiers & 1 ? XCB_MOD_MASK_SHIFT : 0) | (modifiers & 2 ? XCB_MOD_MASK_LOCK : 0)
                                                   | (modifiers & 4 ? XCB_MOD_MASK_2 : 0));
                    x->grab_key(main.c, 0, window, mask, key, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
                }
            }
        }
    } // namespace

    int hasFocus(uint32_t window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const Library*              x = mainConnection();
        if (!x)
            return -1;
        xcb_get_input_focus_reply_t* reply = x->get_input_focus_reply(main.c, x->get_input_focus(main.c), nullptr);
        if (!reply)
            return -1;
        const xcb_window_t focus = reply->focus;
        std::free(reply);
        if (focus == 1) // whatever is under the mouse: there is no window manager
            return -1;
        if (focus == 0 || focus == main.root)
            return 0;
        if (window)
        {
            // a window of the same connection has the same first bits
            if (((window ^ focus) & ~x->get_setup(main.c)->resource_id_mask) == 0 || isWithin(x, window, focus) || isWithin(x, focus, window))
                return 1;
        }
        // (Wine has more than one connection, and EGL's surfaces don't say which window is theirs)
        static xcb_atom_t processId = 0;
        if (!processId)
        {
            xcb_intern_atom_reply_t* atom = x->intern_atom_reply(main.c, x->intern_atom(main.c, 0, 11, "_NET_WM_PID"), nullptr);
            processId                     = atom ? atom->atom : 0;
            std::free(atom);
        }
        xcb_window_t at = focus;
        for (int depth = 0; processId && at && at != main.root && depth < 32; depth++)
        {
            xcb_get_property_reply_t* property = x->get_property_reply(main.c, x->get_property(main.c, 0, at, processId, XCB_ATOM_CARDINAL, 0, 1), nullptr);
            const bool                found    = property && property->format == 32 && x->get_property_value_length(property) >= 4;
            const uint32_t            process  = found ? *static_cast<const uint32_t*>(x->get_property_value(property)) : 0;
            std::free(property);
            if (found)
                return process == uint32_t(getpid()) ? 1 : 0;
            at = parentOf(x, at);
        }
        return 0;
    }

    void holdInput(uint32_t window, uint32_t width, uint32_t height, const std::vector<uint32_t>& keySyms)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const Library*              x = mainConnection();
        if (!x)
            return;
        // the focus changes rarely: 20 times a second is enough, and every time the game has a new window
        const uint64_t now =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (held.checkedNs && now - held.checkedNs < 50000000 && (window == 0 || window == held.game))
            return;
        const bool first = held.checkedNs == 0;
        held.checkedNs   = now;

        xcb_get_input_focus_reply_t* reply = x->get_input_focus_reply(main.c, x->get_input_focus(main.c), nullptr);
        if (!reply)
            return;
        const xcb_window_t focus = reply->focus; // 0: none, 1: whatever is under the mouse
        std::free(reply);

        int32_t  winX, winY;
        uint32_t winWidth = 0, winHeight = 0;
        if (window == 0 && (held.game == 0 || !geometry(x, held.game, winX, winY, winWidth, winHeight)))
        {
            // the one that has the size of the game's image: the window with the focus, or the one under the mouse
            for (xcb_window_t candidate : {focus > 1 ? focus : 0, windowUnderPointer(x)})
                if (window == 0 && candidate && geometry(x, candidate, winX, winY, winWidth, winHeight) && winWidth == width && winHeight == height)
                    window = candidate;
        }
        else if (window == 0)
        {
            window = held.game;
        }
        if (first)
        {
            held.keys = keyCodes(x, keySyms);
            heldSocket.store(x->get_file_descriptor(main.c));
        }
        if (window != held.game)
        {
            // the old one may be gone, with the window in it: an error that nobody sees
            if (held.overlay)
                x->destroy_window(main.c, held.overlay);
            held.overlay   = 0;
            held.lastFocus = 0;
            held.game      = window;
        }
        if (window && !held.overlay)
        {
            geometry(x, window, winX, winY, winWidth, winHeight);
            // over the whole window, however large it gets: clicks, the wheel and movements end there
            const xcb_cursor_t cursor   = arrowCursor(x, std::max(winHeight, 480u) / 40);
            const uint32_t     values[] = {XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION, cursor};
            held.overlay                = x->generate_id(main.c);
            x->create_window(main.c, 0, held.overlay, window, 0, 0, 32767, 32767, 0, XCB_WINDOW_CLASS_INPUT_ONLY, 0,
                             XCB_CW_EVENT_MASK | XCB_CW_CURSOR, values);
            x->map_window(main.c, held.overlay);
            x->free_cursor(main.c, cursor);
        }
        // the keys from the window that has the focus, if it is the game's: Wine gives it to the window around the one
        // that Vulkan draws into
        if (window && focus && (focus != held.lastFocus || !held.keysOn))
        {
            held.lastFocus = focus;
            if (focus == 1)
                takeKeys(x, window);
            else if (focus != held.keysOn && focus != main.root && (isWithin(x, window, focus) || isWithin(x, focus, window)))
                takeKeys(x, focus);
        }
        x->flush(main.c);
    }

    void releaseInput()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (mainState <= 0 || !held.checkedNs)
            return;
        const Library* x = library();
        releaseKeys(x);
        // the key that closed the menu is still down, and what comes until it's up is the game's
        x->ungrab_keyboard(main.c, XCB_CURRENT_TIME);
        if (held.overlay)
            x->destroy_window(main.c, held.overlay);
        x->flush(main.c);
        held = Held();
        heldSocket.store(-1);
    }

    void dropInput()
    {
        // the X server takes back what a client has when its connection ends
        const int socket = heldSocket.exchange(-1);
        if (socket >= 0)
            shutdown(socket, SHUT_RDWR);
    }

    std::string monitorOf(uint32_t window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const Library*              x = mainConnection();
        if (!x || !x->randr_id || window == 0)
            return "";
        const xcb_query_extension_reply_t* extension = x->get_extension_data(main.c, x->randr_id);
        if (!extension || !extension->present)
            return "";
        int32_t  winX = 0, winY = 0;
        uint32_t width = 0, height = 0;
        if (!geometry(x, window, winX, winY, width, height))
            return "";
        const int32_t          middleX = winX + int32_t(width / 2), middleY = winY + int32_t(height / 2);
        RandrGetMonitorsReply* reply = x->randr_get_monitors_reply(main.c, x->randr_get_monitors(main.c, main.root, 1), nullptr);
        if (!reply)
            return "";
        xcb_atom_t name = 0;
        for (RandrMonitorIterator it = x->randr_get_monitors_monitors_iterator(reply); it.rem; x->randr_monitor_info_next(&it))
        {
            const RandrMonitorInfo& m = *it.data;
            if (middleX >= m.x && middleY >= m.y && middleX < m.x + int32_t(m.width) && middleY < m.y + int32_t(m.height))
            {
                name = m.name;
                break;
            }
        }
        std::free(reply);
        if (!name)
            return "";
        xcb_get_atom_name_reply_t* atom = x->get_atom_name_reply(main.c, x->get_atom_name(main.c, name), nullptr);
        if (!atom)
            return "";
        std::string result(x->get_atom_name_name(atom), size_t(x->get_atom_name_name_length(atom)));
        std::free(atom);
        return result;
    }

    bool monitorSize(uint32_t& width, uint32_t& height)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const Library*              x = mainConnection();
        if (!x || !x->randr_id)
            return false;
        const xcb_query_extension_reply_t* extension = x->get_extension_data(main.c, x->randr_id);
        if (!extension || !extension->present)
            return false;
        RandrGetMonitorsReply* reply = x->randr_get_monitors_reply(main.c, x->randr_get_monitors(main.c, main.root, 1), nullptr);
        if (!reply)
            return false;
        bool found = false;
        for (RandrMonitorIterator it = x->randr_get_monitors_monitors_iterator(reply); it.rem; x->randr_monitor_info_next(&it))
        {
            const RandrMonitorInfo& m = *it.data;
            if (!m.width || !m.height || (found && !m.primary))
                continue;
            width  = m.width;
            height = m.height;
            found  = true;
        }
        std::free(reply);
        return found;
    }

    double refreshRateOf(uint32_t window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const Library*              x = mainConnection();
        if (!x || !x->randr_id || !x->randr_get_screen_resources_current)
            return 0.0;
        const xcb_query_extension_reply_t* extension = x->get_extension_data(main.c, x->randr_id);
        if (!extension || !extension->present)
            return 0.0;
        int32_t                    winX = 0, winY = 0;
        uint32_t                   width = 0, height = 0;
        const bool                 known   = window && geometry(x, window, winX, winY, width, height);
        const int32_t              middleX = winX + int32_t(width / 2), middleY = winY + int32_t(height / 2);
        RandrScreenResourcesReply* resources =
            x->randr_get_screen_resources_current_reply(main.c, x->randr_get_screen_resources_current(main.c, main.root), nullptr);
        if (!resources)
            return 0.0;
        const uint32_t*      crtcs = x->randr_get_screen_resources_current_crtcs(resources);
        const RandrModeInfo* modes = x->randr_get_screen_resources_current_modes(resources);
        // the CRTC the window's middle is on (without a window: the fastest one)
        double found = 0.0, fastest = 0.0;
        for (uint16_t i = 0; i < resources->num_crtcs; i++)
        {
            RandrCrtcInfoReply* crtc =
                x->randr_get_crtc_info_reply(main.c, x->randr_get_crtc_info(main.c, crtcs[i], resources->config_timestamp), nullptr);
            if (!crtc)
                continue;
            for (uint16_t m = 0; crtc->mode && m < resources->num_modes; m++)
            {
                const RandrModeInfo& mode = modes[m];
                if (mode.id != crtc->mode || !mode.htotal || !mode.vtotal)
                    continue;
                double refresh = double(mode.dot_clock) / (double(mode.htotal) * double(mode.vtotal));
                if (mode.mode_flags & RandrModeDoubleScan)
                    refresh /= 2.0;
                if (mode.mode_flags & RandrModeInterlace)
                    refresh *= 2.0;
                fastest = std::max(fastest, refresh);
                if (known && middleX >= crtc->x && middleY >= crtc->y && middleX < crtc->x + int32_t(crtc->width)
                    && middleY < crtc->y + int32_t(crtc->height))
                    found = refresh;
            }
            std::free(crtc);
        }
        std::free(resources);
        return found > 0.0 ? found : fastest;
    }

    // ---- the clipboard: a thread with a connection and a window of its own owns the CLIPBOARD selection and gives the
    // PNG to whoever asks (in pieces with the INCR protocol when it is larger than a request), until another application
    // owns the clipboard
    namespace
    {
        // the thread's connection and window are used under the mutex while running (xcb takes requests from several
        // threads); the thread sets running to false under it before it lets them go
        struct Clipboard
        {
            std::mutex                            mutex;
            std::shared_ptr<std::vector<uint8_t>> png;
            bool                                  running   = false;
            xcb_connection_t*                     c         = nullptr;
            xcb_window_t                          owner     = 0;
            xcb_atom_t                            selection = 0;
        };
        Clipboard clipboard;

        xcb_atom_t atom(const Library* x, xcb_connection_t* c, const char* name)
        {
            xcb_intern_atom_reply_t* reply = x->intern_atom_reply(c, x->intern_atom(c, 0, uint16_t(std::strlen(name)), name), nullptr);
            const xcb_atom_t         a     = reply ? reply->atom : 0;
            std::free(reply);
            return a;
        }

        void serveClipboard(const Library* x, Connection connection, xcb_window_t owner)
        {
            xcb_connection_t* c         = connection.c;
            const xcb_atom_t  targets   = atom(x, c, "TARGETS");
            const xcb_atom_t  pngType   = atom(x, c, "image/png");
            const xcb_atom_t  incr      = atom(x, c, "INCR");
            const xcb_atom_t  timestamp = atom(x, c, "TIMESTAMP");
            // a piece well below the largest request
            const size_t chunk = std::clamp<size_t>(size_t(x->get_maximum_request_length(c)) * 4 / 2, 4096, 256 * 1024);
            struct Transfer
            {
                std::shared_ptr<std::vector<uint8_t>> data;
                size_t                                offset;
            };
            std::map<std::pair<xcb_window_t, xcb_atom_t>, Transfer> transfers; // INCR transfers by requestor and property

            while (xcb_generic_event_t* event = x->wait_for_event(c))
            {
                const uint8_t type = event->response_type & 0x7f;
                if (type == XCB_SELECTION_CLEAR)
                {
                    std::free(event);
                    // another application has the clipboard now, unless a screenshot copied meanwhile took it back
                    std::lock_guard<std::mutex>      lock(clipboard.mutex);
                    xcb_get_selection_owner_reply_t* current =
                        x->get_selection_owner_reply(c, x->get_selection_owner(c, clipboard.selection), nullptr);
                    const bool ours = current && current->owner == owner;
                    std::free(current);
                    if (ours)
                        continue;
                    clipboard.running = false;
                    break;
                }
                if (type == XCB_SELECTION_REQUEST)
                {
                    const auto*                           request  = reinterpret_cast<const xcb_selection_request_event_t*>(event);
                    xcb_atom_t                            property = request->property ? request->property : request->target;
                    std::shared_ptr<std::vector<uint8_t>> data;
                    {
                        std::lock_guard<std::mutex> lock(clipboard.mutex);
                        data = clipboard.png;
                    }
                    if (request->target == targets)
                    {
                        const xcb_atom_t offered[] = {targets, timestamp, pngType};
                        x->change_property(c, XCB_PROP_MODE_REPLACE, request->requestor, property, XCB_ATOM_ATOM, 32, 3, offered);
                    }
                    else if (request->target == timestamp)
                    {
                        const uint32_t time = request->time;
                        x->change_property(c, XCB_PROP_MODE_REPLACE, request->requestor, property, XCB_ATOM_INTEGER, 32, 1, &time);
                    }
                    else if (request->target == pngType && data && data->size() <= chunk)
                    {
                        x->change_property(c, XCB_PROP_MODE_REPLACE, request->requestor, property, pngType, 8, uint32_t(data->size()), data->data());
                    }
                    else if (request->target == pngType && data)
                    {
                        // INCR: the size first, then a piece each time the requestor deleted the property
                        const uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
                        x->change_window_attributes(c, request->requestor, XCB_CW_EVENT_MASK, &mask);
                        const uint32_t size = uint32_t(data->size());
                        x->change_property(c, XCB_PROP_MODE_REPLACE, request->requestor, property, incr, 32, 1, &size);
                        transfers[{request->requestor, property}] = {data, 0};
                    }
                    else
                    {
                        property = XCB_NONE; // refused
                    }
                    xcb_selection_notify_event_t notify = {};
                    notify.response_type                = XCB_SELECTION_NOTIFY;
                    notify.time                         = request->time;
                    notify.requestor                    = request->requestor;
                    notify.selection                    = request->selection;
                    notify.target                       = request->target;
                    notify.property                     = property;
                    // a 32-byte event
                    char buffer[32] = {};
                    std::memcpy(buffer, &notify, std::min(sizeof(notify), sizeof(buffer)));
                    x->send_event(c, 0, request->requestor, XCB_EVENT_MASK_NO_EVENT, buffer);
                }
                else if (type == XCB_PROPERTY_NOTIFY)
                {
                    const auto* changed = reinterpret_cast<const xcb_property_notify_event_t*>(event);
                    auto        it      = transfers.find({changed->window, changed->atom});
                    if (changed->state == XCB_PROPERTY_DELETE && it != transfers.end())
                    {
                        Transfer&    t     = it->second;
                        const size_t piece = std::min(chunk, t.data->size() - t.offset);
                        x->change_property(
                            c, XCB_PROP_MODE_REPLACE, changed->window, changed->atom, pngType, 8, uint32_t(piece), t.data->data() + t.offset);
                        t.offset += piece;
                        if (piece == 0)
                        {
                            // the empty piece ends it
                            const uint32_t none = XCB_EVENT_MASK_NO_EVENT;
                            x->change_window_attributes(c, changed->window, XCB_CW_EVENT_MASK, &none);
                            transfers.erase(it);
                        }
                    }
                }
                std::free(event);
                x->flush(c);
            }
            {
                std::lock_guard<std::mutex> lock(clipboard.mutex);
                clipboard.running = false;
            }
            x->destroy_window(c, owner);
            x->disconnect(c);
        }
    } // namespace

    bool copyPng(std::vector<uint8_t> png, std::string& error)
    {
        const Library* x = library();
        if (!x)
        {
            error = "libxcb is not there";
            return false;
        }
        auto                        data = std::make_shared<std::vector<uint8_t>>(std::move(png));
        std::lock_guard<std::mutex> lock(clipboard.mutex);
        clipboard.png = data;
        if (clipboard.running)
        {
            // the thread that owns the clipboard gives the new image from now on; the clipboard is taken again, another
            // application may have taken it a moment ago (its SelectionClear not handled yet)
            x->set_selection_owner(clipboard.c, clipboard.owner, clipboard.selection, XCB_CURRENT_TIME);
            x->flush(clipboard.c);
            return true;
        }
        Connection connection;
        if (!connect(x, connection))
        {
            error = "no connection to the X server";
            return false;
        }
        xcb_connection_t*  c     = connection.c;
        const xcb_window_t owner = x->generate_id(c);
        x->create_window(
            c, XCB_COPY_FROM_PARENT, owner, connection.root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
        const xcb_atom_t selection = atom(x, c, "CLIPBOARD");
        x->set_selection_owner(c, owner, selection, XCB_CURRENT_TIME);
        xcb_get_selection_owner_reply_t* current = x->get_selection_owner_reply(c, x->get_selection_owner(c, selection), nullptr);
        const bool                       owns    = current && current->owner == owner;
        std::free(current);
        if (!owns)
        {
            x->destroy_window(c, owner);
            x->disconnect(c);
            error = "the X server didn't give vkPost the clipboard";
            return false;
        }
        x->flush(c);
        clipboard.running   = true;
        clipboard.c         = c;
        clipboard.owner     = owner;
        clipboard.selection = selection;
        std::thread([x, connection, owner]() {
            // an exception that leaves a thread ends the game
            try
            {
                serveClipboard(x, connection, owner);
            }
            catch (const std::exception& e)
            {
                Logger::err(std::string("the clipboard failed: ") + e.what());
            }
        }).detach();
        return true;
    }
} // namespace vkPost::x11
