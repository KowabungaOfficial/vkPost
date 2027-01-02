#include "frame_limiter.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <ctime>
#include <utility>

#include <sched.h>

namespace vkPost
{
    namespace
    {
        uint64_t monotonicNs()
        {
            timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            return uint64_t(now.tv_sec) * 1000000000ull + uint64_t(now.tv_nsec);
        }

        // how early the sleep ends: the kernel's timer slack and the wake-up of the thread, waited for actively
        constexpr uint64_t spinNs = 300000;

        // how often it's looked whether the game is in the background, also while a frame waits there
        constexpr uint64_t askEveryNs = 100000000;

        uint64_t intervalOf(double fps)
        {
            return std::isfinite(fps) && fps > 0.0 ? uint64_t(1e9 / std::min(fps, 10000.0)) : 0;
        }
    } // namespace

    void sleepUntilNs(uint64_t deadline)
    {
        if (deadline > spinNs)
        {
            const uint64_t sleepUntil = deadline - spinNs;
            timespec       until;
            until.tv_sec  = time_t(sleepUntil / 1000000000ull);
            until.tv_nsec = long(sleepUntil % 1000000000ull);
            while (monotonicNs() < sleepUntil && clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, nullptr) == EINTR)
            {
            }
        }
        while (monotonicNs() < deadline)
            sched_yield();
    }

    void FrameLimiter::setLimit(double fps)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const uint64_t              interval = intervalOf(fps);
        if (interval != intervalNs)
            nextNs.clear(); // a new limit starts with the next frame
        intervalNs = interval;
    }

    double FrameLimiter::limit() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return intervalNs ? 1e9 / double(intervalNs) : 0.0;
    }

    void FrameLimiter::setEarly(bool early)
    {
        std::lock_guard<std::mutex> lock(mutex);
        waitEarly = early;
    }

    bool FrameLimiter::early() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return waitEarly;
    }

    void FrameLimiter::setBackground(double fps, std::function<bool()> ask)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const uint64_t              interval = intervalOf(fps);
        if (interval != backgroundNs)
            nextNs.clear();
        backgroundNs  = interval;
        askBackground = std::move(ask);
        if (!backgroundNs || !askBackground)
            inBackground = false;
    }

    bool FrameLimiter::background() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return inBackground;
    }

    bool FrameLimiter::checkBackground()
    {
        std::function<bool()> ask;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const uint64_t              now = monotonicNs();
            if (!backgroundNs || !askBackground || now - askedNs < askEveryNs)
                return inBackground;
            askedNs = now;
            ask     = askBackground;
        }
        const bool                  answer = ask();
        std::lock_guard<std::mutex> lock(mutex);
        if (answer != inBackground && backgroundNs)
        {
            inBackground = answer;
            nextNs.clear();
        }
        return inBackground;
    }

    void FrameLimiter::wait(uint64_t window)
    {
        uint64_t deadline;
        bool     slowed = checkBackground();
        {
            std::lock_guard<std::mutex> lock(mutex);
            const uint64_t              intervalNs = slowed ? std::max(this->intervalNs, backgroundNs) : this->intervalNs;
            if (intervalNs == 0)
                return;
            if (nextNs.size() >= maxWindows && nextNs.find(window) == nextNs.end())
                nextNs.clear();
            uint64_t&      next = nextNs[window];
            const uint64_t now  = monotonicNs();
            // the first frame, or more than a frame late: this frame is the new start
            if (next == 0 || now > next + intervalNs)
                next = now;
            deadline = next;
            next += intervalNs;
        }
        // (a frame of the background can wait for a second: somebody who comes back to the game doesn't)
        for (uint64_t now = monotonicNs(); slowed && deadline > now + askEveryNs; now = monotonicNs())
        {
            sleepUntilNs(now + askEveryNs);
            slowed = checkBackground();
            if (!slowed)
                return;
        }
        sleepUntilNs(deadline);
    }

    void FrameLimiter::forget(uint64_t window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        nextNs.erase(window);
    }
} // namespace vkPost
