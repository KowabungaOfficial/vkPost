#include "frame_limiter.hpp"

#include <cerrno>
#include <cmath>
#include <ctime>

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
        const uint64_t              interval = std::isfinite(fps) && fps > 0.0 ? uint64_t(1e9 / std::min(fps, 10000.0)) : 0;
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

    void FrameLimiter::wait(uint64_t window)
    {
        uint64_t deadline;
        {
            std::lock_guard<std::mutex> lock(mutex);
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
        sleepUntilNs(deadline);
    }

    void FrameLimiter::forget(uint64_t window)
    {
        std::lock_guard<std::mutex> lock(mutex);
        nextNs.erase(window);
    }
} // namespace vkPost
