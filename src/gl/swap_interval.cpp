#include "swap_interval.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include "real_function.hpp"

#include <X11/Xlib.h> // last: its macros are in everybody's way
#undef None

namespace vkPost::gl::swapInterval
{
    namespace
    {
        constexpr int unknown = -1000; // (GLX_EXT_swap_control_tear has intervals below 0)

        std::atomic<int>           wanted{unknown}; // the last one the game set
        std::atomic<unsigned long> held{0};        // the window it's vkPost's for
        std::atomic<int>           before{unknown};

        RealFunction real_ext{"glXSwapIntervalEXT", GLX}, real_mesa{"glXSwapIntervalMESA", GLX}, real_sgi{"glXSwapIntervalSGI", GLX}, real_getMesa{"glXGetSwapIntervalMESA", GLX},
            real_query{"glXQueryDrawable", GLX}, real_egl{"eglSwapInterval", EGL}, real_getProc{"glXGetProcAddressARB", GLX},
            real_extensions{"glXQueryExtensionsString", GLX};

        void* glx(RealFunction& function)
        {
            if (void* found = function.get())
                return found;
            const auto get   = reinterpret_cast<void* (*) (const char*)>(real_getProc.get());
            void*      found = get ? get(function.name) : nullptr;
            if (found)
                function.offer(found);
            return found;
        }

        // what the driver has: it gives addresses also for functions that it can't do anything with, and some crash then
        enum Way
        {
            None,
            Mesa,
            Ext,
            Sgi,
        };
        Way way(void* display)
        {
            static std::atomic<int> known{-1};
            if (const int found = known.load(std::memory_order_relaxed); found >= 0)
                return Way(found);
            const auto        query  = reinterpret_cast<const char* (*) (void*, int)>(real_extensions.get());
            const char* const text   = query && display ? query(display, DefaultScreen(static_cast<Display*>(display))) : nullptr;
            const auto        has    = [&](const char* name) {
                const size_t length = std::strlen(name);
                for (const char* at = text; at && (at = std::strstr(at, name)); at += length)
                    if ((at == text || at[-1] == ' ') && (at[length] == ' ' || !at[length]))
                        return true;
                return false;
            };
            const Way found = has("GLX_MESA_swap_control") && glx(real_mesa) && glx(real_getMesa) ? Mesa
                              : has("GLX_EXT_swap_control") && glx(real_ext)                     ? Ext
                              : has("GLX_SGI_swap_control") && glx(real_sgi)                     ? Sgi
                                                                                                 : None;
            known.store(found, std::memory_order_relaxed);
            return found;
        }

        void set(void* display, unsigned long window, bool egl, int interval)
        {
            if (egl)
            {
                if (const auto setEgl = reinterpret_cast<unsigned (*)(void*, int)>(real_egl.get()))
                    setEgl(display, interval);
                return;
            }
            switch (way(display))
            {
                case Mesa: reinterpret_cast<int (*)(unsigned)>(glx(real_mesa))(unsigned(std::max(interval, 0))); break;
                case Ext: reinterpret_cast<void (*)(void*, unsigned long, int)>(glx(real_ext))(display, window, interval); break;
                case Sgi:
                    if (interval > 0)
                        reinterpret_cast<int (*)(int)>(glx(real_sgi))(interval);
                    break;
                default: break;
            }
        }
    } // namespace

    bool asked(int interval)
    {
        wanted.store(interval, std::memory_order_relaxed);
        return held.load(std::memory_order_relaxed) != 0;
    }

    bool games(int& interval)
    {
        if (!held.load(std::memory_order_relaxed))
            return false;
        const int asked = wanted.load(std::memory_order_relaxed);
        interval        = asked != unknown ? asked : before.load(std::memory_order_relaxed);
        return true;
    }

    int now(void* display, unsigned long window, bool egl)
    {
        if (const int asked = wanted.load(std::memory_order_relaxed); asked != unknown)
            return asked;
        if (egl)
            return 1;
        switch (way(display))
        {
            case Mesa: return reinterpret_cast<int (*)()>(glx(real_getMesa))();
            case Ext:
            {
                constexpr int swapIntervalExt = 0x20F1;
                unsigned      value           = 1;
                if (const auto query = reinterpret_cast<int (*)(void*, unsigned long, int, unsigned*)>(real_query.get()))
                    query(display, window, swapIntervalExt, &value);
                return int(value);
            }
            case Sgi: return 1;
            default: return 0; // (a driver that can't wait for the screen)
        }
    }

    void hold(void* display, unsigned long window, bool egl)
    {
        const unsigned long last = held.load(std::memory_order_relaxed);
        if (last == window)
            return;
        if (!last)
            before = now(display, window, egl);
        set(display, window, egl, 1);
        held.store(window, std::memory_order_relaxed);
    }

    void release(void* display, unsigned long window, bool egl)
    {
        if (held.load(std::memory_order_relaxed) != window)
            return;
        held.store(0, std::memory_order_relaxed);
        const int asked = wanted.load(std::memory_order_relaxed);
        set(display, window, egl, asked != unknown ? asked : before.load(std::memory_order_relaxed));
    }
} // namespace vkPost::gl::swapInterval
