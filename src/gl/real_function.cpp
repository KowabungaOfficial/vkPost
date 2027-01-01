#include "real_function.hpp"

#include <initializer_list>

#include <dlfcn.h>

namespace vkPost::gl
{
    namespace
    {
        using DlsymFn = void* (*) (void*, const char*);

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
    } // namespace

    // Atomic builtins instead of std::atomic here: those would be functions of their own, instrumented in sanitizer builds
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

    VKPOST_NO_SANITIZE void keepLoaded(void* function)
    {
        Dl_info info = {};
        if (function && dladdr(function, &info) && info.dli_fname)
            dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
    }

    void* RealFunction::get()
    {
        void* f = __atomic_load_n(&function, __ATOMIC_RELAXED);
        if (!f)
        {
            switch (library)
            {
                case GLX: f = findReal(name, {"libGLX.so.0", "libGL.so.1", "libGL.so"}); break;
                case EGL: f = findReal(name, {"libEGL.so.1", "libEGL.so"}); break;
                case WAYLAND: f = findReal(name, {"libwayland-client.so.0"}); break;
                case WAYLAND_EGL: f = findReal(name, {"libwayland-egl.so.1"}); break;
                case X11: f = findReal(name, {"libX11.so.6"}); break;
                case XEXT: f = findReal(name, {"libXext.so.6"}); break;
                case XRANDR: f = findReal(name, {"libXrandr.so.2"}); break;
                case XINERAMA: f = findReal(name, {"libXinerama.so.1"}); break;
                case XVIDMODE: f = findReal(name, {"libXxf86vm.so.1"}); break;
                case XINPUT: f = findReal(name, {"libXi.so.6"}); break;
                case XFIXES: f = findReal(name, {"libXfixes.so.3"}); break;
                case X11XCB: f = findReal(name, {"libX11-xcb.so.1"}); break;
            }
            keepLoaded(f);
            __atomic_store_n(&function, f, __ATOMIC_RELAXED);
        }
        return f;
    }

    VKPOST_NO_SANITIZE void RealFunction::offer(void* f)
    {
        void* expected = nullptr;
        if (__atomic_compare_exchange_n(&function, &expected, f, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            keepLoaded(f);
    }
} // namespace vkPost::gl
