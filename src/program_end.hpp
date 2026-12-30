#pragma once

#include <atomic>
#include <chrono>
#include <mutex>

#include <sys/types.h>

namespace vkPost
{
    // What vkPost has to do before the program ends or its library is unloaded: the Vulkan layer and the OpenGL library
    // have one each. The first call counts; other threads may still draw, and get no effects from then on. longest: how
    // long it may take, for what another thread does in vkPost right now and for the frames that are being drawn
    void finishAtEnd(std::chrono::milliseconds longest);

    // exit() calls finishAtEnd() before the graphics driver takes itself apart: the driver would crash in vkPost's calls then
    // (a frame of the effects, shaders that are being compiled). Called with every frame, and with a reason for it: the
    // driver has just been loaded, or did something that it may have done for the first time
    void watchForEnd(bool reason = false);

    // exit() begins, nothing has been taken apart yet: called by the OpenGL library, which is there before the C library.
    // What the driver registers in the middle of a call is newer than what watchForEnd() did, and comes before it
    void programEnds();

    // whether this is a Windows program in Wine or Proton (not to be asked for the first time while the program ends)
    bool inWine();

    // vkPost's library isn't unloaded before the program ends
    void stayLoaded();

    // A mutex that knows its thread: after a crash in the middle of vkPost's work the lock is still there, and the game's
    // next call needs it. And when the program ends, the thread that has it may have been ended before (Wine does that).
    class OwnedMutex
    {
    public:
        void lock();
        bool try_lock();
        void unlock();
        void unlockIfMine();
        // False if it takes longer than that, or if nobody will give it back: this thread has it, or one that is gone
        bool lockAtEnd(std::chrono::milliseconds longest);

    private:
        std::mutex         mutex;
        std::atomic<pid_t> owner{0};
    };
} // namespace vkPost
