#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>

namespace vkPost
{
    // Limits how often frames are shown (fpsLimit), for the Vulkan layer and the OpenGL library alike: the present calls
    // wait until the time of the next frame. Frames that come later than that aren't held back, and a game that falls
    // more than a frame behind starts over from its current frame (no catching up with a burst of frames). Each window
    // (swapchain, drawable) has its own times, so a program with two windows shows each at the limit.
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

        // While the game is in the background: another limit, if it is lower (0 or less for none). inBackground is asked at
        // most ten times a second, by the threads that wait, without a lock of the limiter.
        void setBackground(double fps, std::function<bool()> inBackground);
        // what it said last
        bool background() const;

        // waits until the next frame of the window may be shown; call once per frame (with the method's timing)
        void wait(uint64_t window = 0);

        // the window is gone (its times are forgotten)
        void forget(uint64_t window);

    private:
        // windows whose times are kept at most: programs that never say their windows are gone (OpenGL drawables) start
        // over with an empty list
        static constexpr size_t maxWindows = 64;

        mutable std::mutex                     mutex;
        uint64_t                               intervalNs = 0;
        std::unordered_map<uint64_t, uint64_t> nextNs; // per window: when its next frame may be shown
        bool                                   waitEarly = false;

        uint64_t              backgroundNs = 0; // the other limit's interval
        std::function<bool()> askBackground;
        uint64_t              askedNs      = 0;
        bool                  inBackground = false;

        bool checkBackground();
    };

    // sleeps until a time of CLOCK_MONOTONIC in nanoseconds, precisely (the last fraction of a millisecond is waited actively)
    void sleepUntilNs(uint64_t deadline);
} // namespace vkPost
