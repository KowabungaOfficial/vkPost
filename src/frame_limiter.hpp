#pragma once

#include <cstdint>
#include <mutex>

namespace vkPost
{
    // Limits how often frames are shown (fpsLimit), for the Vulkan layer and the OpenGL library alike: the present calls
    // wait until the time of the next frame. Frames that come later than that aren't held back, and a game that falls
    // more than a frame behind starts over from its current frame (no catching up with a burst of frames).
    class FrameLimiter
    {
    public:
        // frames per second, 0 (or less) for no limit
        void   setLimit(double fps);
        double limit() const;

        // late: wait before the frame is shown (the smoothest frame times); early: after it (the frame shown was rendered
        // later, less latency)
        void setEarly(bool early);
        bool early() const;

        // waits until the next frame may be shown; call once per frame (with the method's timing)
        void wait();

    private:
        mutable std::mutex mutex;
        uint64_t           intervalNs = 0;
        uint64_t           nextNs     = 0;
        bool               waitEarly  = false;
    };

    // sleeps until a time of CLOCK_MONOTONIC in nanoseconds, precisely (the last fraction of a millisecond is waited actively)
    void sleepUntilNs(uint64_t deadline);
} // namespace vkPost
