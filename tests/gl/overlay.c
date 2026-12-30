// A library like MangoHud's for OpenGL, for the tests of vkPost next to one: preloaded, it has the functions that show a frame
// and does something before the real ones (it prints "overlay: N frames" at the end, and what the picture's middle was for
// the last one).
//
//   OVERLAY_CALLS=next     the real one is the next one after this library (Steam's overlay)
//   OVERLAY_CALLS=opengl   it is taken from OpenGL's library (MangoHud)
//   OVERLAY_CALLS=first    it is what a program would get: vkPost's when that is before this library

#define _GNU_SOURCE
#include <dlfcn.h>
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
