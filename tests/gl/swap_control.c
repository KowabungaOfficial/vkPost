// A driver that waits for the screen (vsync), for the tests: Mesa's software renderer doesn't. Preloaded behind vkPost's library
// it says that GLX has the extensions of SWAP_CONTROL ("ext", "mesa", "sgi"), and prints what it's asked for: "interval N", and
// "frame N MS" with every picture that gets to the screen (N: how many refreshes of it it would wait for; MS: when). EGL's is
// always there.
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int current = 1; // (the default)

static void set(const char* how, int interval)
{
    current = interval;
    printf("interval %s %d\n", how, interval);
}

static void frame(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    printf("frame %d %.1f\n", current, 1e3 * (double) now.tv_sec + 1e-6 * (double) now.tv_nsec);
}

__attribute__((visibility("default"))) void glXSwapIntervalEXT(Display* display, unsigned long drawable, int interval)
{
    XWindowAttributes attributes;
    // (an error of X's ends the program if it isn't a window)
    XGetWindowAttributes(display, drawable, &attributes);
    set("ext", interval);
}

__attribute__((visibility("default"))) int glXSwapIntervalMESA(unsigned interval)
{
    set("mesa", (int) interval);
    return 0;
}

__attribute__((visibility("default"))) int glXGetSwapIntervalMESA(void)
{
    return current;
}

__attribute__((visibility("default"))) int glXSwapIntervalSGI(int interval)
{
    if (interval <= 0)
        return 1; // GLX_BAD_VALUE
    set("sgi", interval);
    return 0;
}

static int has(const char* what)
{
    const char* way = getenv("SWAP_CONTROL");
    return way && strstr(way, what) != NULL;
}

__attribute__((visibility("default"))) void* glXGetProcAddressARB(const unsigned char* name)
{
    const char* const n = (const char*) name;
    // (they're there whatever the driver can do, like Mesa's)
    if (!strcmp(n, "glXSwapIntervalEXT"))
        return (void*) &glXSwapIntervalEXT;
    if (!strcmp(n, "glXSwapIntervalMESA"))
        return (void*) &glXSwapIntervalMESA;
    if (!strcmp(n, "glXGetSwapIntervalMESA"))
        return (void*) &glXGetSwapIntervalMESA;
    if (!strcmp(n, "glXSwapIntervalSGI"))
        return (void*) &glXSwapIntervalSGI;
    return ((void* (*) (const unsigned char*) ) dlsym(RTLD_NEXT, "glXGetProcAddressARB"))(name);
}

__attribute__((visibility("default"))) void* glXGetProcAddress(const unsigned char* name)
{
    return glXGetProcAddressARB(name);
}

__attribute__((visibility("default"))) const char* glXQueryExtensionsString(Display* display, int screen)
{
    static char text[16384];
    const char* real = ((const char* (*) (Display*, int) ) dlsym(RTLD_NEXT, "glXQueryExtensionsString"))(display, screen);
    snprintf(text, sizeof(text), "%s%s%s%s", real, has("ext") ? " GLX_EXT_swap_control GLX_EXT_swap_control_tear" : "", has("mesa") ? " GLX_MESA_swap_control" : "",
             has("sgi") ? " GLX_SGI_swap_control" : "");
    return text;
}

__attribute__((visibility("default"))) void glXQueryDrawable(Display* display, unsigned long drawable, int attribute, unsigned* value)
{
    if (attribute == 0x20F1 && has("ext")) // GLX_SWAP_INTERVAL_EXT
        *value = (unsigned) current;
    else
        ((void (*)(Display*, unsigned long, int, unsigned*)) dlsym(RTLD_NEXT, "glXQueryDrawable"))(display, drawable, attribute, value);
}

__attribute__((visibility("default"))) unsigned eglSwapInterval(void* display, int interval)
{
    set("egl", interval);
    return ((unsigned (*)(void*, int)) dlsym(RTLD_NEXT, "eglSwapInterval"))(display, interval);
}

// (a screen without shared memory)
__attribute__((visibility("default"))) int XPutImage(Display* display, Drawable drawable, GC gc, XImage* image, int x, int y, int toX, int toY, unsigned width, unsigned height)
{
    frame();
    return ((int (*)(Display*, Drawable, GC, XImage*, int, int, int, int, unsigned, unsigned)) dlsym(RTLD_NEXT, "XPutImage"))(display, drawable, gc, image, x, y, toX, toY, width,
                                                                                                                             height);
}

typedef struct
{
    unsigned int sequence;
} Cookie; // (libxcb's)

__attribute__((visibility("default"))) Cookie xcb_put_image(void* c, unsigned char format, unsigned drawable, unsigned gc, unsigned short width, unsigned short height, short x,
                                                            short y, unsigned char pad, unsigned char depth, unsigned length, const unsigned char* data)
{
    frame();
    return ((Cookie(*)(void*, unsigned char, unsigned, unsigned, unsigned short, unsigned short, short, short, unsigned char, unsigned char, unsigned, const unsigned char*)) dlsym(
        RTLD_NEXT, "xcb_put_image"))(c, format, drawable, gc, width, height, x, y, pad, depth, length, data);
}
