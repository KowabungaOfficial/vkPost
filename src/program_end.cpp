#include "program_end.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <thread>

#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>

// vkPost's global objects aren't destroyed when the program ends.
//
// Games call exit() while another thread is still drawing, and some destroy their Vulkan device only in the destructor of
// a global object, which runs after the ones of a library that was loaded later. Both ended in vkPost with its tables gone,
// and the game crashed when it was quit.
//
// The compiler registers the destructor of every global object with __cxa_atexit(). This one is only for this library
// (hidden: nothing else sees it) and does nothing. The memory goes with the process. What has to be done is in
// finishAtEnd().
extern "C" __attribute__((visibility("hidden"))) int __cxa_atexit(void (*)(void*), void*, void*) noexcept
{
    return 0;
}

namespace vkPost
{
    namespace
    {
        std::atomic<pid_t> watched{0};
        std::atomic<int>   longestAtEnd{2000}; // milliseconds

        // When the library is unloaded, or for a program that never drew. The driver may be gone already, and a thread that is
        // in it may never come back: nothing is waited for
        __attribute__((destructor)) void atUnload()
        {
            finishAtEnd(std::chrono::milliseconds(0));
        }

        void atExit(void*)
        {
            programEnds();
        }

        pid_t threadId()
        {
            return pid_t(syscall(SYS_gettid));
        }
    } // namespace

    void programEnds()
    {
        // (a child that the program forked has no other threads and nothing to finish)
        if (watched.load() == getpid())
            finishAtEnd(std::chrono::milliseconds(longestAtEnd));
    }

    bool inWine()
    {
        static const bool found = [] {
            char              path[4096];
            const ssize_t     length = readlink("/proc/self/exe", path, sizeof(path));
            const std::string exe(path, length > 0 ? size_t(length) : 0);
            // wine, wine64, wine-preloader, wine64-preloader
            return exe.compare(exe.rfind('/') + 1, 4, "wine") == 0;
        }();
        return found;
    }

    void stayLoaded()
    {
        static const bool done = [] {
            Dl_info info = {};
            if (dladdr(reinterpret_cast<void*>(&stayLoaded), &info) && info.dli_fname)
                dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
            return true;
        }();
        (void) done;
    }

    void watchForEnd(bool reason)
    {
        // What was registered last is called first. The driver registers some of its own only when it needs something for the
        // first time (the compiler in it), so this is done again: with the 1st, 2nd, 4th, 8th, ... frame, and each of the
        // first times that vkPost had it do something
        static std::atomic<uint64_t> frames{0}, reasons{0};
        const uint64_t               count = (reason ? reasons : frames).fetch_add(1, std::memory_order_relaxed) + 1;
        if ((count & (count - 1)) && !(reason && count <= 100))
            return;
        stayLoaded();
        // Wine ends the game's other threads before it calls exit(), maybe with work that vkPost's last frames wait for, and
        // kills a program that takes longer than about half a second then. (At the end it can't be told anymore:
        // /proc/self/exe is gone with the main thread, which Wine ends, too)
        if (inWine())
            longestAtEnd = 200;
        watched = getpid();
        // the C library's, not the one above; without a library, so that nothing but exit() calls it
        using Register = int (*)(void (*)(void*), void*, void*);
        if (const auto registerAtExit = reinterpret_cast<Register>(dlsym(RTLD_DEFAULT, "__cxa_atexit")))
            registerAtExit(atExit, nullptr, nullptr);
    }

    void OwnedMutex::lock()
    {
        mutex.lock();
        owner.store(threadId(), std::memory_order_relaxed);
    }

    bool OwnedMutex::try_lock()
    {
        if (!mutex.try_lock())
            return false;
        owner.store(threadId(), std::memory_order_relaxed);
        return true;
    }

    void OwnedMutex::unlock()
    {
        owner.store(0, std::memory_order_relaxed);
        mutex.unlock();
    }

    void OwnedMutex::unlockIfMine()
    {
        if (owner.load(std::memory_order_relaxed) == threadId())
            unlock();
    }

    bool OwnedMutex::lockAtEnd(std::chrono::milliseconds longest)
    {
        const auto end = std::chrono::steady_clock::now() + longest;
        for (;;)
        {
            const pid_t before = owner.load(std::memory_order_relaxed);
            if (before == threadId())
                return false;
            if (try_lock())
                return true;
            if (before != 0 && owner.load(std::memory_order_relaxed) == before
                && access(("/proc/self/task/" + std::to_string(before)).c_str(), F_OK) != 0)
                return false;
            if (std::chrono::steady_clock::now() >= end)
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
} // namespace vkPost
