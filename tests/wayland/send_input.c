// Keys and a mouse for a Wayland compositor without any (sway's headless backend): reads commands from its standard input
// and sends them with zwp_virtual_keyboard_v1 and zwlr_virtual_pointer_v1, or to KWin with org_kde_kwin_fake_input (which
// it only has with KWIN_WAYLAND_NO_PERMISSION_CHECKS=1). The devices stay until the input ends.
//
//   down KEY | up KEY | key KEY       KEY: an evdev key code (102: Home, 103: Up, 108: Down, 30: a) with the default layout
//   move DX DY | at X Y WIDTH HEIGHT  a movement, or a place on the screen
//   button CODE 1|0 | click [CODE]    272: left, 273: right
//   wheel STEPS | sleep MS | done TEXT  prints "done" when everything before it was sent
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

// the two protocols, as much of them as is used (virtual-keyboard-unstable-v1, wlr-virtual-pointer-unstable-v1)
static const struct wl_interface* none[8];
static const struct wl_message    keyboardRequests[] = {{"keymap", "uhu", none}, {"key", "uuu", none}, {"modifiers", "uuuu", none}, {"destroy", "", none}};
static const struct wl_interface  keyboardInterface  = {"zwp_virtual_keyboard_v1", 1, 4, keyboardRequests, 0, NULL};
static const struct wl_interface* keyboardTypes[]    = {NULL, &keyboardInterface};
static const struct wl_message    keyboardManagerRequests[] = {{"create_virtual_keyboard", "on", keyboardTypes}};
static const struct wl_interface  keyboardManagerInterface  = {"zwp_virtual_keyboard_manager_v1", 1, 1, keyboardManagerRequests, 0, NULL};
static const struct wl_message    pointerRequests[] = {{"motion", "uff", none}, {"motion_absolute", "uuuuu", none}, {"button", "uuu", none}, {"axis", "uuf", none},
                                                       {"frame", "", none}, {"axis_source", "u", none}, {"axis_stop", "uu", none}, {"axis_discrete", "uufi", none},
                                                       {"destroy", "", none}};
static const struct wl_interface  pointerInterface  = {"zwlr_virtual_pointer_v1", 1, 9, pointerRequests, 0, NULL};
static const struct wl_interface* pointerTypes[]    = {NULL, &pointerInterface};
static const struct wl_message    pointerManagerRequests[] = {{"create_virtual_pointer", "?on", pointerTypes}, {"destroy", "", none}};
static const struct wl_interface  pointerManagerInterface  = {"zwlr_virtual_pointer_manager_v1", 1, 2, pointerManagerRequests, 0, NULL};

// KDE's fake-input
static const struct wl_message   fakeRequests[] = {{"authenticate", "ss", none}, {"pointer_motion", "ff", none}, {"button", "uu", none}, {"axis", "uf", none},
                                                   {"touch_down", "2uff", none}, {"touch_motion", "2uff", none}, {"touch_up", "2u", none}, {"touch_cancel", "2", none},
                                                   {"touch_frame", "2", none}, {"pointer_motion_absolute", "3ff", none}, {"keyboard_key", "4uu", none}};
static const struct wl_interface fakeInterface  = {"org_kde_kwin_fake_input", 4, 11, fakeRequests, 0, NULL};

static struct wl_seat*  seat;
static struct wl_proxy *keyboardManager, *pointerManager, *fake;

static void onGlobal(void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
{
    if (strcmp(interface, "wl_seat") == 0 && !seat)
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    else if (strcmp(interface, keyboardManagerInterface.name) == 0)
        keyboardManager = wl_registry_bind(registry, name, &keyboardManagerInterface, 1);
    else if (strcmp(interface, pointerManagerInterface.name) == 0)
        pointerManager = wl_registry_bind(registry, name, &pointerManagerInterface, 1);
    else if (strcmp(interface, fakeInterface.name) == 0 && version >= 4)
        fake = wl_registry_bind(registry, name, &fakeInterface, 4);
}
static void onGlobalRemove(void* data, struct wl_registry* registry, uint32_t name) {}
static const struct wl_registry_listener registryListener = {onGlobal, onGlobalRemove};

static uint32_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t) (t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

// the same commands for KWin
static int sendToKwin(struct wl_display* display)
{
    char line[256];
    wl_proxy_marshal_flags(fake, 0, NULL, 4, 0, "vkPost's tests", "a keyboard and a mouse");
    while (fgets(line, sizeof(line), stdin))
    {
        char      word[32];
        double    a = 0, b = 0;
        const int count = sscanf(line, "%31s %lf %lf", word, &a, &b);
        if (count < 1)
            continue;
        const int key = strcmp(word, "key") == 0, click = strcmp(word, "click") == 0;
        const uint32_t button = count < 2 ? 272 : (uint32_t) a;
        if (key || strcmp(word, "down") == 0)
            wl_proxy_marshal_flags(fake, 10, NULL, 4, 0, (uint32_t) a, (uint32_t) 1);
        if (click)
            wl_proxy_marshal_flags(fake, 2, NULL, 4, 0, button, (uint32_t) 1);
        if (key || click)
        {
            wl_display_roundtrip(display);
            usleep(60000);
        }
        if (key || strcmp(word, "up") == 0)
            wl_proxy_marshal_flags(fake, 10, NULL, 4, 0, (uint32_t) a, (uint32_t) 0);
        if (click)
            wl_proxy_marshal_flags(fake, 2, NULL, 4, 0, button, (uint32_t) 0);
        if (strcmp(word, "move") == 0)
            wl_proxy_marshal_flags(fake, 1, NULL, 4, 0, wl_fixed_from_double(a), wl_fixed_from_double(b));
        else if (strcmp(word, "at") == 0)
            wl_proxy_marshal_flags(fake, 9, NULL, 4, 0, wl_fixed_from_double(a), wl_fixed_from_double(b));
        else if (strcmp(word, "button") == 0)
            wl_proxy_marshal_flags(fake, 2, NULL, 4, 0, (uint32_t) a, (uint32_t) b);
        else if (strcmp(word, "wheel") == 0)
            wl_proxy_marshal_flags(fake, 3, NULL, 4, 0, (uint32_t) 0, wl_fixed_from_double(15 * a));
        else if (strcmp(word, "sleep") == 0)
            usleep((useconds_t) (a * 1000));
        else if (strcmp(word, "done") == 0)
        {
            printf("%s", line);
            fflush(stdout);
        }
        if (wl_display_roundtrip(display) < 0)
        {
            fprintf(stderr, "the connection is broken\n");
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    struct wl_display* display = wl_display_connect(NULL);
    if (!display)
    {
        fprintf(stderr, "no Wayland display\n");
        return 1;
    }
    struct wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registryListener, NULL);
    wl_display_roundtrip(display);
    if (fake)
        return sendToKwin(display);
    if (!seat || !keyboardManager || !pointerManager)
    {
        fprintf(stderr, "the compositor has no virtual keyboard or pointer\n");
        return 1;
    }
    struct wl_proxy* keyboard = wl_proxy_marshal_flags(keyboardManager, 0, &keyboardInterface, 1, 0, seat, NULL);
    struct wl_proxy* pointer  = wl_proxy_marshal_flags(pointerManager, 0, &pointerInterface, 1, 0, NULL, NULL);

    struct xkb_context* context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap*  keymap  = xkb_keymap_new_from_names(context, &(struct xkb_rule_names){.layout = "us"}, XKB_KEYMAP_COMPILE_NO_FLAGS);
    char*               text    = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    const size_t        size    = strlen(text) + 1;
    const int           fd      = memfd_create("keymap", MFD_CLOEXEC);
    if (write(fd, text, size) != (ssize_t) size)
        return 1;
    wl_proxy_marshal_flags(keyboard, 0, NULL, 1, 0, (uint32_t) 1, fd, (uint32_t) size);
    wl_display_roundtrip(display);

    char line[256];
    while (fgets(line, sizeof(line), stdin))
    {
        char   word[32];
        double a = 0, b = 0, c = 0, d = 0;
        const int count = sscanf(line, "%31s %lf %lf %lf %lf", word, &a, &b, &c, &d);
        if (count < 1)
            continue;
        const int click = strcmp(word, "click") == 0;
        if (strcmp(word, "down") == 0 || strcmp(word, "key") == 0)
            wl_proxy_marshal_flags(keyboard, 1, NULL, 1, 0, ms(), (uint32_t) a, (uint32_t) 1);
        if (strcmp(word, "key") == 0)
        {
            wl_display_roundtrip(display);
            usleep(60000);
        }
        if (strcmp(word, "up") == 0 || strcmp(word, "key") == 0)
            wl_proxy_marshal_flags(keyboard, 1, NULL, 1, 0, ms(), (uint32_t) a, (uint32_t) 0);
        if (strcmp(word, "move") == 0)
            wl_proxy_marshal_flags(pointer, 0, NULL, 1, 0, ms(), wl_fixed_from_double(a), wl_fixed_from_double(b));
        else if (strcmp(word, "at") == 0)
            wl_proxy_marshal_flags(pointer, 1, NULL, 1, 0, ms(), (uint32_t) a, (uint32_t) b, (uint32_t) c, (uint32_t) d);
        else if (strcmp(word, "button") == 0 || click)
            wl_proxy_marshal_flags(pointer, 2, NULL, 1, 0, ms(), (uint32_t) (click && count < 2 ? 272 : a), (uint32_t) (click ? 1 : b));
        else if (strcmp(word, "wheel") == 0)
        {
            wl_proxy_marshal_flags(pointer, 5, NULL, 1, 0, (uint32_t) 0);
            wl_proxy_marshal_flags(pointer, 7, NULL, 1, 0, ms(), (uint32_t) 0, wl_fixed_from_double(15 * a), (int32_t) a);
        }
        else if (strcmp(word, "sleep") == 0)
            usleep((useconds_t) (a * 1000));
        else if (strcmp(word, "done") == 0)
        {
            printf("%s", line);
            fflush(stdout);
        }
        wl_proxy_marshal_flags(pointer, 4, NULL, 1, 0);
        if (click)
        {
            wl_display_roundtrip(display);
            usleep(60000);
            wl_proxy_marshal_flags(pointer, 2, NULL, 1, 0, ms(), (uint32_t) (count < 2 ? 272 : a), (uint32_t) 0);
            wl_proxy_marshal_flags(pointer, 4, NULL, 1, 0);
        }
        if (wl_display_roundtrip(display) < 0)
        {
            fprintf(stderr, "the connection is broken\n");
            return 1;
        }
    }
    return 0;
}
