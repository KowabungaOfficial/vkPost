// The entry points of libvkpost-gl.so, loaded into OpenGL applications with LD_PRELOAD (see the vkpost launcher):
// glXSwapBuffers and eglSwapBuffers apply the effects before the real swap. Applications that load OpenGL themselves
// (SDL, Wine, ...) get these functions from glXGetProcAddress, eglGetProcAddress or dlsym, which are hooked too.
// wl_display_disconnect is one of them because vkPost listens to the keyboard on the application's connection, and exit
// because the driver takes itself apart in it. qsort is where Wine sorts the list of screen resolutions that a Windows game
// can choose from: supersampling adds one there.

#include <atomic>
#include <initializer_list>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>

#include <dlfcn.h>
#include <link.h>
#include <unistd.h>

#include "gl_runtime.hpp"
#include "logger.hpp"
#include "program_end.hpp"
#include "supersampled_modes.hpp"

#define VKPOST_EXPORT extern "C" __attribute__((visibility("default")))
// dlsym can be called before vkPost's library is initialized, e.g. by AddressSanitizer or ThreadSanitizer while they start
// up (in the sanitizer builds of the tests): the dlsym path is never instrumented
#if defined(__SANITIZE_THREAD__)
#define VKPOST_NO_SANITIZE __attribute__((no_sanitize("address", "undefined", "thread")))
#else
#define VKPOST_NO_SANITIZE __attribute__((no_sanitize("address", "undefined")))
#endif

namespace
{
    // GLX and EGL types, without their headers
    using Display     = void;
    using GLXDrawable = unsigned long;
    using GLXContext  = void*;
    using EGLDisplay  = void*;
    using EGLSurface  = void*;
    using EGLContext  = void*;
    using EGLBoolean  = unsigned int;
    using EGLint      = int32_t;
    using EGLenum     = unsigned int;
    using EGLAttrib   = intptr_t;

    constexpr int     GLX_WIDTH                = 0x801D;
    constexpr int     GLX_HEIGHT               = 0x801E;
    constexpr EGLint  EGL_HEIGHT               = 0x3056;
    constexpr EGLint  EGL_WIDTH                = 0x3057;
    constexpr EGLint  EGL_DRAW                 = 0x3059;
    constexpr EGLenum EGL_PLATFORM_WAYLAND_KHR = 0x31D8;
    constexpr EGLint  EGL_BUFFER_AGE_EXT       = 0x313D; // also EGL_BUFFER_AGE_KHR
    constexpr int     GLX_BACK_BUFFER_AGE_EXT  = 0x20F4;

    using DlsymFn = void* (*) (void*, const char*);

    // glibc's dlsym; ours replaces it for the application. Atomic builtins instead of std::atomic here: those would be
    // functions of their own, instrumented in sanitizer builds.
    VKPOST_NO_SANITIZE void* realDlsym(void* handle, const char* name)
    {
        static DlsymFn real     = nullptr;
        DlsymFn        function = __atomic_load_n(&real, __ATOMIC_RELAXED);
        if (!function)
        {
            // dlsym moved to libc with version GLIBC_2.34, before it was in libdl with the architecture's first version
            static const char* const versions[] = {"GLIBC_2.34", "GLIBC_2.2.5", "GLIBC_2.17", "GLIBC_2.0"};
            for (const char* version : versions)
            {
                function = reinterpret_cast<DlsymFn>(dlvsym(RTLD_NEXT, "dlsym", version));
                if (function)
                    break;
            }
            if (!function)
            {
                return nullptr;
            }
            __atomic_store_n(&real, function, __ATOMIC_RELAXED);
        }
        return function(handle, name);
    }

    // The library of a function that vkPost keeps isn't unloaded anymore: applications that end their window system and start it
    // again (SDL) close the OpenGL libraries, and get them at another place in memory the next time
    VKPOST_NO_SANITIZE void keepLoaded(void* function)
    {
        Dl_info info = {};
        if (function && dladdr(function, &info) && info.dli_fname)
            dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
    }

    // a function of the window system library, if the application has loaded it
    void* findReal(const char* name, std::initializer_list<const char*> libraries)
    {
        void* function = realDlsym(RTLD_NEXT, name);
        for (const char* library : libraries)
        {
            if (function)
                break;
            // already loaded by the application, maybe with RTLD_LOCAL so that RTLD_NEXT doesn't see it
            if (void* handle = dlopen(library, RTLD_LAZY | RTLD_NOLOAD))
            {
                function = realDlsym(handle, name);
                dlclose(handle);
            }
        }
        return function;
    }

    // the real functions behind the hooks; set when the application looks them up, else found on first use
    enum Library
    {
        GLX,
        EGL,
        WAYLAND,
    };
    struct RealFunction
    {
        const char* name;
        Library     library;
        void*       function = nullptr; // accessed with atomic builtins

        void* get()
        {
            void* f = __atomic_load_n(&function, __ATOMIC_RELAXED);
            if (!f)
            {
                if (library == WAYLAND)
                    f = findReal(name, {"libwayland-client.so.0"});
                else if (library == EGL)
                    f = findReal(name, {"libEGL.so.1", "libEGL.so"});
                else
                    f = findReal(name, {"libGLX.so.0", "libGL.so.1", "libGL.so"});
                keepLoaded(f);
                __atomic_store_n(&function, f, __ATOMIC_RELAXED);
            }
            return f;
        }

        VKPOST_NO_SANITIZE void offer(void* f)
        {
            void* expected = nullptr;
            if (__atomic_compare_exchange_n(&function, &expected, f, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                keepLoaded(f);
        }
    };

    // whether a function is OpenGL's own, not one of another library that was preloaded (MangoHud, Steam's overlay)
    bool ofOpenGL(void* function)
    {
        Dl_info         info   = {};
        const ElfW(Sym)* symbol = nullptr;
        if (!dladdr1(function, &info, reinterpret_cast<void**>(const_cast<ElfW(Sym)**>(&symbol)), RTLD_DL_SYMENT) || !info.dli_fname)
            return true;
        // (a game's library may have a variable with that name: its pointer to the function)
        if (symbol && (symbol->st_info & 0xf) != STT_FUNC && (symbol->st_info & 0xf) != STT_GNU_IFUNC)
            return true;
        const char* slash = std::strrchr(info.dli_fname, '/');
        const char* file  = slash ? slash + 1 : info.dli_fname;
        for (const char* start : {"libGL", "libEGL", "libOpenGL"})
            if (std::strncmp(file, start, std::strlen(start)) == 0)
                return true;
        return false;
    }

    // Shows the frame. An application that looks the function up gets vkPost's, and vkPost OpenGL's: another library that was
    // preloaded after vkPost would never be asked. The frame goes through it, so that MangoHud is drawn over the effects.
    struct SwapFunction : RealFunction
    {
        void* next = nullptr; // accessed with atomic builtins

        void* after()
        {
            // it called vkPost again, instead of OpenGL: that's what it wanted
            if (inside)
                return openGL();
            void* f = __atomic_load_n(&next, __ATOMIC_RELAXED);
            if (!f)
            {
                f = realDlsym(RTLD_NEXT, name);
                if (!f || ofOpenGL(f))
                    f = get();
                __atomic_store_n(&next, f, __ATOMIC_RELAXED);
            }
            return f;
        }

        void* openGL()
        {
            void* f = get();
            if (!f || ofOpenGL(f))
                return f;
            static const char* const egl[] = {"libEGL.so.1", "libEGL.so", nullptr};
            static const char* const glx[] = {"libGLX.so.0", "libGL.so.1", "libGL.so", nullptr};
            for (const char* const* names = library == EGL ? egl : glx; const char* file = *names; names++)
            {
                if (void* handle = dlopen(file, RTLD_LAZY | RTLD_NOLOAD))
                {
                    void* found = realDlsym(handle, name);
                    dlclose(handle);
                    if (found)
                        return found;
                }
            }
            return nullptr;
        }

        // this thread shows a frame of vkPost's: what it calls isn't another one
        static thread_local bool inside;
        struct Showing
        {
            const bool first = !inside;
            Showing()
            {
                inside = true;
            }
            ~Showing()
            {
                if (first)
                    inside = false;
            }
        };
    };
    thread_local bool SwapFunction::inside = false;

    SwapFunction realGlXSwapBuffers{{"glXSwapBuffers", GLX}};
    RealFunction realGlBindFramebuffer{"glBindFramebuffer", GLX};
    RealFunction realGlBindFramebufferEXT{"glBindFramebufferEXT", GLX};
    RealFunction realGlXGetProcAddress{"glXGetProcAddress", GLX};
    RealFunction realGlXGetProcAddressARB{"glXGetProcAddressARB", GLX};
    RealFunction realGlXDestroyContext{"glXDestroyContext", GLX};
    RealFunction realGlXGetCurrentContext{"glXGetCurrentContext", GLX};
    RealFunction realGlXGetCurrentDrawable{"glXGetCurrentDrawable", GLX};
    RealFunction realGlXQueryDrawable{"glXQueryDrawable", GLX};
    SwapFunction realEglSwapBuffers{{"eglSwapBuffers", EGL}};
    SwapFunction realEglSwapBuffersWithDamageKHR{{"eglSwapBuffersWithDamageKHR", EGL}};
    SwapFunction realEglSwapBuffersWithDamageEXT{{"eglSwapBuffersWithDamageEXT", EGL}};
    RealFunction realEglGetProcAddress{"eglGetProcAddress", EGL};
    RealFunction realEglGetDisplay{"eglGetDisplay", EGL};
    RealFunction realEglGetPlatformDisplay{"eglGetPlatformDisplay", EGL};
    RealFunction realEglGetPlatformDisplayEXT{"eglGetPlatformDisplayEXT", EGL};
    RealFunction realEglDestroyContext{"eglDestroyContext", EGL};
    RealFunction realEglGetCurrentContext{"eglGetCurrentContext", EGL};
    RealFunction realEglGetCurrentSurface{"eglGetCurrentSurface", EGL};
    RealFunction realEglQuerySurface{"eglQuerySurface", EGL};
    RealFunction realEglSetDamageRegionKHR{"eglSetDamageRegionKHR", EGL};
    RealFunction realWlDisplayDisconnect{"wl_display_disconnect", WAYLAND};

    template<typename T>
    T as(void* function)
    {
        return reinterpret_cast<T>(function);
    }

    // loads OpenGL functions for vkPost's own use
    void* glxProcAddress(const char* name)
    {
        void* getProcAddress = realGlXGetProcAddressARB.get();
        if (!getProcAddress)
            getProcAddress = realGlXGetProcAddress.get();
        return getProcAddress ? as<void* (*) (const unsigned char*)>(getProcAddress)(reinterpret_cast<const unsigned char*>(name)) : nullptr;
    }

    void* eglProcAddress(const char* name)
    {
        void* getProcAddress = realEglGetProcAddress.get();
        return getProcAddress ? as<void* (*) (const char*)>(getProcAddress)(name) : nullptr;
    }

    void beforeGlxSwap(Display* display, GLXDrawable drawable)
    {
        try
        {
            if (!vkPost::gl::enabled())
                return;
            auto getCurrentContext  = as<GLXContext (*)()>(realGlXGetCurrentContext.get());
            auto getCurrentDrawable = as<GLXDrawable (*)()>(realGlXGetCurrentDrawable.get());
            auto queryDrawable      = as<int (*)(Display*, GLXDrawable, int, unsigned int*)>(realGlXQueryDrawable.get());
            if (!getCurrentContext || !getCurrentDrawable || !queryDrawable)
                return;
            GLXContext context = getCurrentContext();
            // the effects are drawn in the application's context, which has to be current with this drawable
            if (!context || getCurrentDrawable() != drawable)
                return;
            unsigned int width = 0, height = 0;
            queryDrawable(display, drawable, GLX_WIDTH, &width);
            queryDrawable(display, drawable, GLX_HEIGHT, &height);
            vkPost::gl::beforeSwap(context, width, height, glxProcAddress);
        }
        catch (const std::exception& e)
        {
            vkPost::Logger::err(std::string("vkPost: ") + e.what());
        }
    }

    void beforeEglSwap(EGLDisplay display, EGLSurface surface)
    {
        try
        {
            if (!vkPost::gl::enabled())
                return;
            auto getCurrentContext = as<EGLContext (*)()>(realEglGetCurrentContext.get());
            auto getCurrentSurface = as<EGLSurface (*)(EGLint)>(realEglGetCurrentSurface.get());
            auto querySurface      = as<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint*)>(realEglQuerySurface.get());
            if (!getCurrentContext || !getCurrentSurface || !querySurface)
                return;
            EGLContext context = getCurrentContext();
            if (!context || getCurrentSurface(EGL_DRAW) != surface)
                return;
            EGLint width = 0, height = 0;
            querySurface(display, surface, EGL_WIDTH, &width);
            querySurface(display, surface, EGL_HEIGHT, &height);
            if (width > 0 && height > 0)
                vkPost::gl::beforeSwap(context, uint32_t(width), uint32_t(height), eglProcAddress);
        }
        catch (const std::exception& e)
        {
            vkPost::Logger::err(std::string("vkPost: ") + e.what());
        }
    }

    // a native display of eglGetDisplay is a Wayland display if it starts with a pointer to wl_display_interface
    void checkWaylandDisplay(void* native)
    {
        void* interface = realDlsym(RTLD_DEFAULT, "wl_display_interface");
        if (native && interface && *static_cast<void**>(native) == interface)
        {
            vkPost::gl::useWaylandDisplay(static_cast<wl_display*>(native));
        }
    }

    // the hook for a function the application looks up (nullptr if there is none), recording the real one it found
    VKPOST_NO_SANITIZE void* hookFor(const char* name, void* real);

    // the application may opt out of the dlsym hook with VKPOST_GL_DLSYM=0
    VKPOST_NO_SANITIZE bool hookDlsym()
    {
        // 0 unknown, 1 hook, 2 don't
        static int hook  = 0;
        int        value = __atomic_load_n(&hook, __ATOMIC_RELAXED);
        if (!value)
        {
            const char* setting = std::getenv("VKPOST_GL_DLSYM");
            value               = (setting && setting[0] == '0') ? 2 : 1;
            __atomic_store_n(&hook, value, __ATOMIC_RELAXED);
        }
        return value == 1;
    }
} // namespace

VKPOST_EXPORT void glXSwapBuffers(Display* display, GLXDrawable drawable)
{
    auto real = as<void (*)(Display*, GLXDrawable)>(realGlXSwapBuffers.after());
    const SwapFunction::Showing showing;
    if (showing.first)
    {
        beforeGlxSwap(display, drawable);
        vkPost::gl::limitFrame(false, uint64_t(drawable));
    }
    if (real)
        real(display, drawable);
    if (showing.first)
        vkPost::gl::limitFrame(true, uint64_t(drawable));
}

// The effects write the whole back buffer, so after a swap it holds vkPost's picture, not the application's: one that draws
// only what changed since then (with the buffer age, as browsers and compositors do) would put the effects on what's
// left again and again. With the effects in use, the age is 0, "unknown", and the application draws everything.
VKPOST_EXPORT void glXQueryDrawable(Display* display, GLXDrawable drawable, int attribute, unsigned int* value)
{
    auto real = as<void (*)(Display*, GLXDrawable, int, unsigned int*)>(realGlXQueryDrawable.get());
    if (real)
        real(display, drawable, attribute, value);
    if (attribute == GLX_BACK_BUFFER_AGE_EXT && value && vkPost::gl::enabled())
        *value = 0;
}

VKPOST_EXPORT void glXDestroyContext(Display* display, GLXContext context)
{
    vkPost::gl::contextDestroyed(context);
    if (auto real = as<void (*)(Display*, GLXContext)>(realGlXDestroyContext.get()))
        real(display, context);
}

VKPOST_EXPORT void* glXGetProcAddressARB(const unsigned char* name)
{
    auto real = as<void* (*) (const unsigned char*)>(realGlXGetProcAddressARB.get());
    if (!real)
        real = as<void* (*) (const unsigned char*)>(realGlXGetProcAddress.get());
    void* function = real ? real(name) : nullptr;
    if (function && name)
    {
        if (void* hook = hookFor(reinterpret_cast<const char*>(name), function))
            return hook;
    }
    return function;
}

VKPOST_EXPORT void* glXGetProcAddress(const unsigned char* name)
{
    return glXGetProcAddressARB(name);
}

VKPOST_EXPORT EGLBoolean eglSwapBuffers(EGLDisplay display, EGLSurface surface)
{
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLSurface)>(realEglSwapBuffers.after());
    const SwapFunction::Showing showing;
    if (showing.first)
    {
        beforeEglSwap(display, surface);
        vkPost::gl::limitFrame(false, uint64_t(uintptr_t(surface)));
    }
    const EGLBoolean result = real ? real(display, surface) : 0;
    if (showing.first)
        vkPost::gl::limitFrame(true, uint64_t(uintptr_t(surface)));
    return result;
}

VKPOST_EXPORT EGLBoolean eglSwapBuffersWithDamageKHR(EGLDisplay display, EGLSurface surface, const EGLint* rects, EGLint count)
{
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLSurface, const EGLint*, EGLint)>(realEglSwapBuffersWithDamageKHR.after());
    const SwapFunction::Showing showing;
    if (!showing.first)
        return real ? real(display, surface, rects, count) : 0;
    beforeEglSwap(display, surface);
    vkPost::gl::limitFrame(false, uint64_t(uintptr_t(surface)));
    // the effects change the whole image: the damage is everything
    const EGLBoolean result = real ? real(display, surface, rects, 0) : 0;
    vkPost::gl::limitFrame(true, uint64_t(uintptr_t(surface)));
    return result;
}

VKPOST_EXPORT EGLBoolean eglSwapBuffersWithDamageEXT(EGLDisplay display, EGLSurface surface, const EGLint* rects, EGLint count)
{
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLSurface, const EGLint*, EGLint)>(realEglSwapBuffersWithDamageEXT.after());
    const SwapFunction::Showing showing;
    if (!showing.first)
        return real ? real(display, surface, rects, count) : 0;
    beforeEglSwap(display, surface);
    vkPost::gl::limitFrame(false, uint64_t(uintptr_t(surface)));
    // the effects change the whole image: the damage is everything
    const EGLBoolean result = real ? real(display, surface, rects, 0) : 0;
    vkPost::gl::limitFrame(true, uint64_t(uintptr_t(surface)));
    return result;
}

VKPOST_EXPORT EGLBoolean eglQuerySurface(EGLDisplay display, EGLSurface surface, EGLint attribute, EGLint* value)
{
    auto       real   = as<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint*)>(realEglQuerySurface.get());
    EGLBoolean result = real ? real(display, surface, attribute, value) : 0;
    // as glXQueryDrawable: the back buffer has vkPost's picture, the application has to draw everything
    if (result && attribute == EGL_BUFFER_AGE_EXT && value && vkPost::gl::enabled())
        *value = 0;
    return result;
}

// EGL_KHR_partial_update: what's drawn outside the damage region is undefined, and the effects draw everything
VKPOST_EXPORT EGLBoolean eglSetDamageRegionKHR(EGLDisplay display, EGLSurface surface, EGLint* rects, EGLint count)
{
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint*, EGLint)>(realEglSetDamageRegionKHR.get());
    if (!real)
        real = as<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint*, EGLint)>(eglProcAddress("eglSetDamageRegionKHR"));
    if (!real)
        return 0;
    // no rectangles: the whole surface
    return vkPost::gl::enabled() ? real(display, surface, rects, 0) : real(display, surface, rects, count);
}

VKPOST_EXPORT EGLBoolean eglDestroyContext(EGLDisplay display, EGLContext context)
{
    vkPost::gl::contextDestroyed(context);
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLContext)>(realEglDestroyContext.get());
    return real ? real(display, context) : 0;
}

// The application closes its connection to the compositor (when it ends, or to start its window system again, as a game does
// that shows a window with settings first): vkPost's keyboard and mouse are on it
VKPOST_EXPORT void wl_display_disconnect(wl_display* display)
{
    vkPost::gl::waylandDisplayCloses(display);
    if (auto real = as<void (*)(wl_display*)>(realWlDisplayDisconnect.get()))
        real(display);
}

// The program ends, maybe in one thread while another one still draws: vkPost finishes first
VKPOST_EXPORT void exit(int code) noexcept
{
    vkPost::programEnds();
    if (auto real = as<void (*)(int)>(realDlsym(RTLD_NEXT, "exit")))
        real(code);
    _exit(code);
}

// For every program and all of its libraries, so with nothing in the way: only a call with elements of the size of a screen
// mode is looked at, and only one from Wine
VKPOST_EXPORT VKPOST_NO_SANITIZE void qsort(void* base, size_t count, size_t size, int (*compare)(const void*, const void*))
{
    using QsortFn       = void (*)(void*, size_t, size_t, int (*)(const void*, const void*));
    static QsortFn real = nullptr;
    QsortFn        sort = __atomic_load_n(&real, __ATOMIC_RELAXED);
    if (!sort)
    {
        sort = as<QsortFn>(realDlsym(RTLD_NEXT, "qsort"));
        __atomic_store_n(&real, sort, __ATOMIC_RELAXED);
    }
    if (size == vkPost::gl::screenModeSize)
        vkPost::gl::addSupersampledMode(base, count, size, __builtin_return_address(0));
    sort(base, count, size, compare);
}

// how the Vulkan layer knows that this library is here
VKPOST_EXPORT int vkPostAddsModes()
{
    return 1;
}

VKPOST_EXPORT EGLDisplay eglGetDisplay(void* native)
{
    auto real = as<EGLDisplay (*)(void*)>(realEglGetDisplay.get());
    checkWaylandDisplay(native);
    return real ? real(native) : nullptr;
}

VKPOST_EXPORT EGLDisplay eglGetPlatformDisplay(EGLenum platform, void* native, const EGLAttrib* attributes)
{
    auto real = as<EGLDisplay (*)(EGLenum, void*, const EGLAttrib*)>(realEglGetPlatformDisplay.get());
    if (platform == EGL_PLATFORM_WAYLAND_KHR)
        vkPost::gl::useWaylandDisplay(static_cast<wl_display*>(native));
    return real ? real(platform, native, attributes) : nullptr;
}

VKPOST_EXPORT EGLDisplay eglGetPlatformDisplayEXT(EGLenum platform, void* native, const EGLint* attributes)
{
    auto real = as<EGLDisplay (*)(EGLenum, void*, const EGLint*)>(realEglGetPlatformDisplayEXT.get());
    if (platform == EGL_PLATFORM_WAYLAND_KHR)
        vkPost::gl::useWaylandDisplay(static_cast<wl_display*>(native));
    return real ? real(platform, native, attributes) : nullptr;
}

VKPOST_EXPORT void* eglGetProcAddress(const char* name)
{
    auto  real     = as<void* (*) (const char*)>(realEglGetProcAddress.get());
    void* function = real ? real(name) : nullptr;
    if (function && name)
    {
        if (void* hook = hookFor(name, function))
            return hook;
    }
    return function;
}

namespace
{
    // the current context of GLX or EGL
    void* currentContext()
    {
        if (auto glx = as<GLXContext (*)()>(realGlXGetCurrentContext.get()))
            if (GLXContext context = glx())
                return context;
        auto egl = as<EGLContext (*)()>(realEglGetCurrentContext.get());
        return egl ? egl() : nullptr;
    }
} // namespace

// depthBeforeClear: what is drawn between the clears of the depth buffer, and the clears. (The usual functions: a game
// that only draws with others is seen as one that draws nothing, and its depth is read at the end of the frame.)
#define VKPOST_GL_DRAWS(X) \
    X(glDrawArrays, (unsigned m, int f, int n), (m, f, n), n) \
    X(glDrawArraysInstanced, (unsigned m, int f, int n, int i), (m, f, n, i), uint64_t(n) * i) \
    X(glDrawArraysInstancedBaseInstance, (unsigned m, int f, int n, int i, unsigned b), (m, f, n, i, b), uint64_t(n) * i) \
    X(glDrawArraysIndirect, (unsigned m, const void* p), (m, p), 3000) \
    X(glDrawElements, (unsigned m, int n, unsigned t, const void* p), (m, n, t, p), n) \
    X(glDrawElementsBaseVertex, (unsigned m, int n, unsigned t, const void* p, int b), (m, n, t, p, b), n) \
    X(glDrawElementsInstanced, (unsigned m, int n, unsigned t, const void* p, int i), (m, n, t, p, i), uint64_t(n) * i) \
    X(glDrawElementsInstancedBaseVertex, (unsigned m, int n, unsigned t, const void* p, int i, int b), (m, n, t, p, i, b), uint64_t(n) * i) \
    X(glDrawElementsInstancedBaseInstance, (unsigned m, int n, unsigned t, const void* p, int i, unsigned b), (m, n, t, p, i, b), uint64_t(n) * i) \
    X(glDrawElementsInstancedBaseVertexBaseInstance, \
      (unsigned m, int n, unsigned t, const void* p, int i, int b, unsigned c), \
      (m, n, t, p, i, b, c), \
      uint64_t(n) * i) \
    X(glDrawElementsIndirect, (unsigned m, unsigned t, const void* p), (m, t, p), 3000) \
    X(glDrawRangeElements, (unsigned m, unsigned a, unsigned z, int n, unsigned t, const void* p), (m, a, z, n, t, p), n) \
    X(glDrawRangeElementsBaseVertex, (unsigned m, unsigned a, unsigned z, int n, unsigned t, const void* p, int b), (m, a, z, n, t, p, b), n) \
    X(glMultiDrawArrays, (unsigned m, const int* f, const int* n, int d), (m, f, n, d), sum(n, d)) \
    X(glMultiDrawElements, (unsigned m, const int* n, unsigned t, const void* const* p, int d), (m, n, t, p, d), sum(n, d)) \
    X(glMultiDrawElementsBaseVertex, (unsigned m, const int* n, unsigned t, const void* const* p, int d, const int* b), (m, n, t, p, d, b), sum(n, d)) \
    X(glMultiDrawArraysIndirect, (unsigned m, const void* p, int d, int s), (m, p, d, s), uint64_t(d) * 3000) \
    X(glMultiDrawElementsIndirect, (unsigned m, unsigned t, const void* p, int d, int s), (m, t, p, d, s), uint64_t(d) * 3000) \
    X(glBegin, (unsigned m), (m), 4) \
    X(glCallList, (unsigned l), (l), 300) \
    X(glCallLists, (int n, unsigned t, const void* p), (n, t, p), uint64_t(n) * 300)

#define VKPOST_GL_DEPTH_CLEARS(X) \
    X(glClear, (unsigned mask), (mask), mask & 0x100) /* GL_DEPTH_BUFFER_BIT */ \
    X(glClearBufferfv, (unsigned b, int d, const float* v), (b, d, v), b == 0x1801) /* GL_DEPTH */ \
    X(glClearBufferfi, (unsigned b, int d, float z, int s), (b, d, z, s), b == 0x84F9) /* GL_DEPTH_STENCIL */

namespace
{
    uint64_t sum(const int* counts, int number)
    {
        uint64_t all = 0;
        for (int i = 0; i < number; i++)
            all += uint64_t(counts[i]);
        return all;
    }

#define VKPOST_GL_REAL(name, parameters, arguments, value) RealFunction real_##name{#name, GLX};
    VKPOST_GL_DRAWS(VKPOST_GL_REAL)
    VKPOST_GL_DEPTH_CLEARS(VKPOST_GL_REAL)
} // namespace

#define VKPOST_GL_DRAW(name, parameters, arguments, vertices) \
    VKPOST_EXPORT void name parameters \
    { \
        vkPost::gl::drawnVertices += uint64_t(vertices); \
        if (auto real = as<void(*) parameters>(real_##name.get())) \
            real arguments; \
    }
VKPOST_GL_DRAWS(VKPOST_GL_DRAW)

#define VKPOST_GL_CLEAR(name, parameters, arguments, clearsDepth) \
    VKPOST_EXPORT void name parameters \
    { \
        if ((clearsDepth) && vkPost::gl::wantsDepthClears()) \
            vkPost::gl::beforeDepthClear(currentContext()); \
        if (auto real = as<void(*) parameters>(real_##name.get())) \
            real arguments; \
    }
VKPOST_GL_DEPTH_CLEARS(VKPOST_GL_CLEAR)

// the framebuffers the application draws into: where the depth buffer of a frame is (depthCapture)
constexpr unsigned GL_FRAMEBUFFER_TARGET      = 0x8D40;
constexpr unsigned GL_DRAW_FRAMEBUFFER_TARGET = 0x8CA9;

VKPOST_EXPORT void glBindFramebuffer(unsigned target, unsigned framebuffer)
{
    if (target == GL_FRAMEBUFFER_TARGET || target == GL_DRAW_FRAMEBUFFER_TARGET)
        vkPost::gl::drawFramebufferChanges(framebuffer);
    if (framebuffer && (target == GL_FRAMEBUFFER_TARGET || target == GL_DRAW_FRAMEBUFFER_TARGET))
        vkPost::gl::framebufferBound(framebuffer);
    if (auto real = as<void (*)(unsigned, unsigned)>(realGlBindFramebuffer.get()))
        real(target, framebuffer);
}

VKPOST_EXPORT void glBindFramebufferEXT(unsigned target, unsigned framebuffer)
{
    if (target == GL_FRAMEBUFFER_TARGET || target == GL_DRAW_FRAMEBUFFER_TARGET)
        vkPost::gl::drawFramebufferChanges(framebuffer);
    if (framebuffer && (target == GL_FRAMEBUFFER_TARGET || target == GL_DRAW_FRAMEBUFFER_TARGET))
        vkPost::gl::framebufferBound(framebuffer);
    if (auto real = as<void (*)(unsigned, unsigned)>(realGlBindFramebufferEXT.get()))
        real(target, framebuffer);
}

// looked up by vkPost's Vulkan layer when Mesa's Zink creates a Vulkan instance, see vulkanLayerHandlesZink
VKPOST_EXPORT void vkPostGlZinkUsesVulkanLayer()
{
    vkPost::gl::vulkanLayerHandlesZink();
}

// SDL, Wine and others dlopen libGL or libEGL and dlsym the swap functions: hand out the hooks there too
VKPOST_EXPORT VKPOST_NO_SANITIZE void* dlsym(void* __restrict handle, const char* __restrict name) noexcept
{
    void* function = realDlsym(handle, name);
    if (!function || (name[0] != 'g' && name[0] != 'e' && name[0] != 'w') || !hookDlsym())
        return function;
    if (void* hook = hookFor(name, function))
        return hook;
    return function;
}

namespace
{
    struct Hook
    {
        const char*   name;
        void*         hook;
        RealFunction* real;
    };

    // the functions that are handed out instead of the real ones
    VKPOST_NO_SANITIZE void* hookFor(const char* name, void* real)
    {
        static const Hook hooks[] = {
            {"glXSwapBuffers", reinterpret_cast<void*>(&glXSwapBuffers), &realGlXSwapBuffers},
            {"glXGetProcAddressARB", reinterpret_cast<void*>(&glXGetProcAddressARB), &realGlXGetProcAddressARB},
            {"glXGetProcAddress", reinterpret_cast<void*>(&glXGetProcAddress), &realGlXGetProcAddress},
            {"glXDestroyContext", reinterpret_cast<void*>(&glXDestroyContext), &realGlXDestroyContext},
            {"eglSwapBuffers", reinterpret_cast<void*>(&eglSwapBuffers), &realEglSwapBuffers},
            {"eglSwapBuffersWithDamageKHR", reinterpret_cast<void*>(&eglSwapBuffersWithDamageKHR), &realEglSwapBuffersWithDamageKHR},
            {"eglSwapBuffersWithDamageEXT", reinterpret_cast<void*>(&eglSwapBuffersWithDamageEXT), &realEglSwapBuffersWithDamageEXT},
            {"eglGetProcAddress", reinterpret_cast<void*>(&eglGetProcAddress), &realEglGetProcAddress},
            {"eglGetDisplay", reinterpret_cast<void*>(&eglGetDisplay), &realEglGetDisplay},
            {"eglGetPlatformDisplay", reinterpret_cast<void*>(&eglGetPlatformDisplay), &realEglGetPlatformDisplay},
            {"eglGetPlatformDisplayEXT", reinterpret_cast<void*>(&eglGetPlatformDisplayEXT), &realEglGetPlatformDisplayEXT},
            {"eglDestroyContext", reinterpret_cast<void*>(&eglDestroyContext), &realEglDestroyContext},
            {"eglQuerySurface", reinterpret_cast<void*>(&eglQuerySurface), &realEglQuerySurface},
            {"eglSetDamageRegionKHR", reinterpret_cast<void*>(&eglSetDamageRegionKHR), &realEglSetDamageRegionKHR},
            {"wl_display_disconnect", reinterpret_cast<void*>(&wl_display_disconnect), &realWlDisplayDisconnect},
            {"glXQueryDrawable", reinterpret_cast<void*>(&glXQueryDrawable), &realGlXQueryDrawable},
            {"glBindFramebuffer", reinterpret_cast<void*>(&glBindFramebuffer), &realGlBindFramebuffer},
            {"glBindFramebufferEXT", reinterpret_cast<void*>(&glBindFramebufferEXT), &realGlBindFramebufferEXT},
        };
        for (const Hook& hook : hooks)
        {
            if (std::strcmp(name, hook.name) == 0)
            {
                // dlsym(RTLD_DEFAULT, ...) finds the hook itself (vkPost is loaded first): that's no real function
                if (real != hook.hook)
                    hook.real->offer(real);
                return hook.hook;
            }
        }
#define VKPOST_GL_HOOK(name, parameters, arguments, value) {#name, reinterpret_cast<void*>(&name), &real_##name},
        static const Hook drawHooks[] = {VKPOST_GL_DRAWS(VKPOST_GL_HOOK) VKPOST_GL_DEPTH_CLEARS(VKPOST_GL_HOOK)};
        if (std::strncmp(name, "glDraw", 6) != 0 && std::strncmp(name, "glMultiDraw", 11) != 0 && std::strncmp(name, "glC", 3) != 0
            && std::strcmp(name, "glBegin") != 0)
            return nullptr;
        for (const Hook& hook : drawHooks)
        {
            if (std::strcmp(name, hook.name) != 0)
                continue;
            if (real != hook.hook)
                hook.real->offer(real);
            // the application's draws only take the way through vkPost when it needs them
            return vkPost::gl::followsDepth() ? hook.hook : nullptr;
        }
        return nullptr;
    }
} // namespace
