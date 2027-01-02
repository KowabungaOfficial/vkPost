#pragma once

// The functions behind the ones that vkPost's library has in their place (LD_PRELOAD): OpenGL's, and the window system's

#include <cstddef>

#define VKPOST_EXPORT extern "C" __attribute__((visibility("default")))
// dlsym can be called before vkPost's library is initialized, e.g. by AddressSanitizer or ThreadSanitizer while they start
// up (in the sanitizer builds of the tests): the dlsym path is never instrumented
#if defined(__SANITIZE_THREAD__)
#define VKPOST_NO_SANITIZE __attribute__((no_sanitize("address", "undefined", "thread")))
#else
#define VKPOST_NO_SANITIZE __attribute__((no_sanitize("address", "undefined")))
#endif

namespace vkPost::gl
{
    // glibc's dlsym; vkPost's replaces it for the application
    void* realDlsym(void* handle, const char* name);

    // dlsym(RTLD_NEXT, name) from this address, with glibc's answer to vkPost's own call: that's the next one behind vkPost's
    // library. If the one that asks was loaded after it (an overlay, preloaded too), then function becomes the next one behind
    // that one (nullptr: there is none), and the result is true: vkPost's hook or its own function would only call it again
    bool nextFor(const void* caller, const char* name, void*& function);

    // The library of a function that vkPost keeps isn't unloaded anymore: applications that end their window system and start it
    // again (SDL) close the OpenGL libraries, and get them at another place in memory the next time
    void keepLoaded(void* function);

    enum Library
    {
        GLX,
        EGL,
        WAYLAND,
        WAYLAND_EGL,
        X11,
        XEXT,
        XRANDR,
        XINERAMA,
        XVIDMODE,
        XINPUT,
        XFIXES,
        X11XCB,
    };

    // A real function behind a hook; set when the application looks it up, else found on first use
    struct RealFunction
    {
        const char* name;
        Library     library;
        void*       function = nullptr; // accessed with atomic builtins

        // nullptr if the application hasn't loaded its library
        void* get();
        void  offer(void* f);
    };

    struct Hook
    {
        const char*   name;
        void*         hook;
        RealFunction* real;
    };

    // The hook for a name of the table, with the real one the application found recorded; nullptr if there is none
    VKPOST_NO_SANITIZE inline void* hookOf(const Hook& hook, void* real)
    {
        // dlsym(RTLD_DEFAULT, ...) finds the hook itself (vkPost is loaded first): that's no real function
        if (real != hook.hook)
            hook.real->offer(real);
        return hook.hook;
    }
} // namespace vkPost::gl
