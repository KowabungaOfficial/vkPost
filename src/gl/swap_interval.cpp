#include "swap_interval.hpp"

#include <atomic>
#include <cstdint>

#include "real_function.hpp"

namespace vkPost::gl::swapInterval
{
    namespace
    {
        constexpr int unknown = -1000; // (GLX_EXT_swap_control_tear has intervals below 0)

        std::atomic<int>           games{unknown}; // the last one the game set
        std::atomic<unsigned long> held{0};        // the window it's vkPost's for
        int                        before = unknown;

        RealFunction real_ext{"glXSwapIntervalEXT", GLX}, real_mesa{"glXSwapIntervalMESA", GLX}, real_sgi{"glXSwapIntervalSGI", GLX}, real_getMesa{"glXGetSwapIntervalMESA", GLX},
            real_query{"glXQueryDrawable", GLX}, real_egl{"eglSwapInterval", EGL}, real_getProc{"glXGetProcAddressARB", GLX};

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

        void set(void* display, unsigned long window, bool egl, int interval)
        {
            if (egl)
            {
                if (const auto setEgl = reinterpret_cast<unsigned (*)(void*, int)>(real_egl.get()))
                    setEgl(display, interval);
            }
            // (Mesa gives an address for every name: its own extension first, which needs no answer from the X server)
            else if (const auto mesa = reinterpret_cast<int (*)(unsigned)>(glx(real_mesa)); mesa && interval >= 0 && reinterpret_cast<int (*)()>(glx(real_getMesa)))
            {
                mesa(unsigned(interval));
            }
            else if (const auto ext = reinterpret_cast<void (*)(void*, unsigned long, int)>(glx(real_ext)))
            {
                ext(display, window, interval);
            }
            else if (const auto sgi = reinterpret_cast<int (*)(int)>(glx(real_sgi)); sgi && interval > 0)
            {
                sgi(interval);
            }
        }
    } // namespace

    bool asked(int interval)
    {
        games.store(interval, std::memory_order_relaxed);
        return held.load(std::memory_order_relaxed) != 0;
    }

    int now(void* display, unsigned long window, bool egl)
    {
        if (const int asked = games.load(std::memory_order_relaxed); asked != unknown)
            return asked;
        if (egl)
            return 1;
        constexpr int swapIntervalExt = 0x20F1;
        unsigned      value           = 1;
        if (const auto query = reinterpret_cast<int (*)(void*, unsigned long, int, unsigned*)>(real_query.get()); query && glx(real_ext))
            query(display, window, swapIntervalExt, &value);
        return int(value);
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
        const int asked = games.load(std::memory_order_relaxed);
        set(display, window, egl, asked != unknown ? asked : before);
    }
} // namespace vkPost::gl::swapInterval
