// A library that has glXMakeCurrent like some overlays do, and asks OpenGL's own for it instead of vkPost's: preloaded before
// vkPost's library it keeps the game's windows from it (tests/run-gl-supersampling-tests.sh). With BETWEEN=each it also makes
// the game's window current again after every frame.

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

typedef void* (*Dlsym)(void*, const char*);

// the C library's own: vkPost has one, too
static Dlsym look(void)
{
    static const char* const versions[] = {"GLIBC_2.34", "GLIBC_2.2.5", "GLIBC_2.17", "GLIBC_2.0"};
    void*                    libc       = dlopen("libc.so.6", RTLD_LAZY);
    void*                    libdl      = dlopen("libdl.so.2", RTLD_LAZY);
    for (int i = 0; i < 4; i++)
    {
        void* found = libc ? dlvsym(libc, "dlsym", versions[i]) : NULL;
        if (!found && libdl)
            found = dlvsym(libdl, "dlsym", versions[i]);
        if (found)
            return (Dlsym) found;
    }
    return NULL;
}

static void* real(const char* name)
{
    return look()(dlopen("libGL.so.1", RTLD_LAZY), name);
}

int glXMakeCurrent(void* display, unsigned long drawable, void* context)
{
    static int (*next)(void*, unsigned long, void*);
    if (!next)
        next = (int (*)(void*, unsigned long, void*)) real("glXMakeCurrent");
    return next(display, drawable, context);
}

void glXSwapBuffers(void* display, unsigned long drawable)
{
    static void (*next)(void*, unsigned long);
    static void* (*context)(void);
    if (!next)
    {
        next    = (void (*)(void*, unsigned long)) look()(RTLD_NEXT, "glXSwapBuffers");
        context = (void* (*) (void) ) real("glXGetCurrentContext");
    }
    void* current = context();
    next(display, drawable);
    const char* each = getenv("BETWEEN");
    if (each && !strcmp(each, "each"))
        glXMakeCurrent(display, drawable, current);
}
