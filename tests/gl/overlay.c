// A library like MangoHud's for OpenGL, for the tests of vkPost next to one: preloaded, it has the functions that show a frame
// and does something before the real ones (it prints "overlay: N frames" at the end, and what the picture's middle was for
// the last one).
//
//   OVERLAY_CALLS=next     the real one is the next one after this library (Steam's overlay)
//   OVERLAY_CALLS=opengl   it is taken from OpenGL's library (MangoHud)
//   OVERLAY_CALLS=first    it is what a program would get: vkPost's when that is before this library
//
//   OVERLAY_SAVE=FOLDER    saves every picture that Mesa's software renderer puts on the screen (also those that don't come
//                          through the functions above: vkPost's black frames) as FOLDER/0000.ppm, 0001.ppm, ...

#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int           frames, depth, deepest;
static unsigned char pixel[4];

static void* real(const char* name, const char* library)
{
    const char* calls = getenv("OVERLAY_CALLS");
    if (calls && !strcmp(calls, "opengl"))
        return dlsym(dlopen(library, RTLD_LAZY), name);
    return dlsym(calls && !strcmp(calls, "first") ? RTLD_DEFAULT : RTLD_NEXT, name);
}

static void frame(void)
{
    frames++;
    if (++depth > deepest)
        deepest = depth;
    void* gl = dlopen("libGL.so.1", RTLD_LAZY);
    void (*readPixels)(int, int, int, int, unsigned, unsigned, void*) = (void (*)(int, int, int, int, unsigned, unsigned, void*)) dlsym(gl, "glReadPixels");
    if (readPixels)
        readPixels(100, 60, 1, 1, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, pixel);
}

__attribute__((destructor)) static void end(void)
{
    if (frames)
        printf("overlay: %d frames, %d deep, the last one %d,%d,%d\n", frames, deepest, pixel[0], pixel[1], pixel[2]);
    fflush(stdout);
}

__attribute__((visibility("default"))) void glXSwapBuffers(void* display, unsigned long drawable)
{
    frame();
    if (depth < 20)
        ((void (*)(void*, unsigned long)) real("glXSwapBuffers", "libGL.so.1"))(display, drawable);
    depth--;
}

__attribute__((visibility("default"))) unsigned eglSwapBuffers(void* display, void* surface)
{
    frame();
    const unsigned result = depth < 20 ? ((unsigned (*)(void*, void*)) real("eglSwapBuffers", "libEGL.so.1"))(display, surface) : 0;
    depth--;
    return result;
}

static void save(const unsigned char* data, int line, int bits, int x, int y, unsigned width, unsigned height)
{
    static int  number;
    const char* folder = getenv("OVERLAY_SAVE");
    // (not without end, whatever goes wrong: that would fill the disk)
    if (!folder || !data || bits != 32 || width < 8 || height < 8 || number >= 400)
        return;
    char name[4096];
    snprintf(name, sizeof(name), "%s/%04d.ppm", folder, number++);
    FILE* file = fopen(name, "wb");
    if (!file)
        return;
    fprintf(file, "P6 %u %u 255\n", width, height);
    for (unsigned row = 0; row < height; row++)
    {
        const unsigned char* pixels = data + (size_t) (y + (int) row) * (size_t) line + 4 * (size_t) x;
        for (unsigned i = 0; i < width; i++)
        {
            const unsigned char rgb[3] = {pixels[4 * i + 2], pixels[4 * i + 1], pixels[4 * i]};
            fwrite(rgb, 1, 3, file);
        }
    }
    fclose(file);
}

__attribute__((visibility("default"))) int XPutImage(Display* display, Drawable drawable, GC gc, XImage* image, int x, int y, int toX, int toY, unsigned width, unsigned height)
{
    save((const unsigned char*) image->data, image->bytes_per_line, image->bits_per_pixel, x, y, width, height);
    int (*put)(Display*, Drawable, GC, XImage*, int, int, int, int, unsigned, unsigned) =
        (int (*)(Display*, Drawable, GC, XImage*, int, int, int, int, unsigned, unsigned)) dlsym(RTLD_NEXT, "XPutImage");
    return put ? put(display, drawable, gc, image, x, y, toX, toY, width, height) : 0;
}

__attribute__((visibility("default"))) Bool XShmPutImage(Display* display, Drawable drawable, GC gc, XImage* image, int x, int y, int toX, int toY, unsigned width, unsigned height,
                                                         Bool event)
{
    save((const unsigned char*) image->data, image->bytes_per_line, image->bits_per_pixel, x, y, width, height);
    Bool (*put)(Display*, Drawable, GC, XImage*, int, int, int, int, unsigned, unsigned, Bool) =
        (Bool (*)(Display*, Drawable, GC, XImage*, int, int, int, int, unsigned, unsigned, Bool)) dlsym(RTLD_NEXT, "XShmPutImage");
    return put ? put(display, drawable, gc, image, x, y, toX, toY, width, height, event) : 0;
}

// EGL uses libxcb, and this function on a screen without shared memory (Xvfb -extension MIT-SHM). (A cookie is one number, and
// these types are numbers and pointers)
typedef struct
{
    unsigned int sequence;
} Cookie;

__attribute__((visibility("default"))) Cookie xcb_put_image(void* c, uint8_t format, uint32_t drawable, uint32_t gc, uint16_t width, uint16_t height, int16_t x, int16_t y,
                                                            uint8_t pad, uint8_t depth, uint32_t length, const uint8_t* data)
{
    if (length >= 4u * width * height)
        save(data, 4 * width, 32, 0, 0, width, height);
    return ((Cookie(*)(void*, uint8_t, uint32_t, uint32_t, uint16_t, uint16_t, int16_t, int16_t, uint8_t, uint8_t, uint32_t, const uint8_t*)) dlsym(RTLD_NEXT, "xcb_put_image"))(
        c, format, drawable, gc, width, height, x, y, pad, depth, length, data);
}
