#include "performance_mode.hpp"
#include "number_text.hpp"

#include <algorithm>
#include <cmath>

namespace vkPost
{
    namespace
    {
        constexpr uint64_t second = 1000000000ull;
        constexpr uint64_t window = second / 2;

        std::string fpsText(double ms)
        {
            return std::to_string(std::lround(1000.0 / std::max(ms, 0.001)));
        }
    } // namespace

    bool PerformanceMode::essential(const std::string& kind)
    {
        for (const char* name : {"autohdr", "hdrtonemap", "screenprofile", "colorblind", "color", "lut", "hud", "oled"})
            if (kind == name)
                return true;
        return false;
    }

    void PerformanceMode::configure(double targetFps, const std::vector<std::string>& newKeep)
    {
        if (!(targetFps > 0.0))
            targetFps = 0.0;
        if (targetFps == target && newKeep == keep)
            return;
        target = targetFps;
        keep   = newKeep;
        restart();
    }

    void PerformanceMode::setChain(const std::vector<std::string>& newNames, const std::vector<std::string>& newKinds)
    {
        if (newNames == names && newKinds == kinds)
            return;
        names = newNames;
        kinds = newKinds;
        kinds.resize(names.size());
        cost.assign(names.size(), 0.0);
        restart();
    }

    void PerformanceMode::pause()
    {
        lastFrameNs = 0;
        windowNs    = 0;
        frames      = 0;
        settle      = std::max(settle, 1);
    }

    void PerformanceMode::restart()
    {
        left.assign(names.size(), false);
        order.clear();
        lastFrameNs  = 0;
        windowNs     = 0;
        frames       = 0;
        settle       = 2; // new effects, a new target: what the last second was says nothing
        slow         = 0;
        changedNs    = 0;
        holdNs       = 10 * second;
        cameBack     = false;
        useless      = 0;
        givenUpUntil = 0;
        giveUpNs     = 60 * second;
    }

    void PerformanceMode::addTimes(const std::vector<double>& ms)
    {
        for (size_t i = 0; i < ms.size() && i < cost.size(); i++)
        {
            // an effect that is left out costs a copy now, not what it costs when it runs
            if (!left[i] && ms[i] > 0.0)
                cost[i] = cost[i] > 0.0 ? cost[i] * 0.9 + ms[i] * 0.1 : ms[i];
        }
    }

    std::string PerformanceMode::pausedNames(const char* separator) const
    {
        std::string text;
        for (size_t i = 0; i < left.size(); i++)
            if (left[i])
                text += (text.empty() ? "" : separator) + names[i];
        return text;
    }

    std::string PerformanceMode::takeMessage(bool& show)
    {
        show = messageShows;
        std::string text;
        text.swap(message);
        messageShows = false;
        return text;
    }

    bool PerformanceMode::canLeaveOut(size_t i, double frameMs) const
    {
        if (left[i] || essential(kinds[i]) || std::any_of(keep.begin(), keep.end(), [&](const std::string& name) { return lowerCase(name) == lowerCase(names[i]); }))
            return false;
        // not known (the GPU can't measure it): it may be worth it
        return cost[i] <= 0.0 || cost[i] >= std::max(0.05, frameMs * 0.01);
    }

    bool PerformanceMode::leaveOut(double frameMs, uint64_t now)
    {
        size_t best = names.size();
        for (size_t i = 0; i < names.size(); i++)
            if (canLeaveOut(i, frameMs) && (best == names.size() || cost[i] > cost[best]))
                best = i;
        if (best == names.size())
            return false;
        left[best] = true;
        order.push_back(best);
        // one that came back just now was too much: the next try takes longer
        if (cameBack && now - changedNs < 10 * second)
            holdNs = std::min(holdNs * 2, 120 * second);
        cameBack     = false;
        changedNs    = now;
        msBefore     = frameMs;
        settle       = 2;
        slow         = 0;
        message      = names[best] + " off (" + fpsText(frameMs) + " of " + fpsText(1000.0 / target) + " fps)";
        messageShows = !shown;
        shown        = true;
        return true;
    }

    bool PerformanceMode::bringBack(double frameMs, uint64_t now)
    {
        if (order.empty() || now - changedNs < holdNs)
            return false;
        const size_t i        = order.back();
        const double targetMs = 1000.0 / target;
        // With time to spare that can be seen it has to be enough. At the target it can't be seen: vsync or a frame rate
        // limit hides it, then only trying tells.
        if (frameMs < targetMs * 0.95 && frameMs + cost[i] * 1.1 > targetMs)
            return false;
        order.pop_back();
        left[i]   = false;
        cameBack  = true;
        changedNs = now;
        settle    = 2;
        slow      = 0;
        useless   = 0;
        message   = names[i] + " on again (" + fpsText(frameMs) + " fps)";
        return true;
    }

    bool PerformanceMode::giveUp(uint64_t now)
    {
        const std::string all = pausedNames();
        left.assign(names.size(), false);
        order.clear();
        useless      = 0;
        cameBack     = false;
        changedNs    = now;
        settle       = 2;
        slow         = 0;
        givenUpUntil = now + giveUpNs;
        message      = all + " on again: the effects aren't what slows the game down, the next try is in " + std::to_string(giveUpNs / second) + " s";
        giveUpNs     = std::min(giveUpNs * 2, 480 * second);
        return true;
    }

    bool PerformanceMode::frame(uint64_t now)
    {
        const uint64_t last = lastFrameNs;
        lastFrameNs         = now;
        if (!on() || names.empty() || last == 0)
            return false;
        // a frame that took very long is a loading screen or a window that isn't shown, not the frame rate
        const uint64_t took = now - last;
        if (took > second)
        {
            windowNs = 0;
            frames   = 0;
            return false;
        }
        windowNs += took;
        frames++;
        if (windowNs < window)
            return false;
        const double frameMs = double(windowNs) / frames / 1e6;
        windowNs             = 0;
        frames               = 0;
        if (settle > 0)
        {
            settle--;
            return false;
        }

        // Did leaving out the last effect help? A quarter of its GPU time at least, if that is known
        if (msBefore > 0.0)
        {
            const double gained = msBefore - frameMs;
            msBefore            = 0.0;
            if (!order.empty() && cost[order.back()] > 0.0)
                useless = gained < cost[order.back()] * 0.25 ? useless + 1 : 0;
        }

        const double targetMs = 1000.0 / target;
        if (frameMs > targetMs * 1.04)
        {
            // twice in a row: not a moment of a lot going on
            if (++slow < 2 || now < givenUpUntil)
                return false;
            bool more = false;
            for (size_t i = 0; i < names.size(); i++)
                more = more || canLeaveOut(i, frameMs);
            if (useless > 0 && (useless >= 2 || !more))
                return giveUp(now);
            return leaveOut(frameMs, now);
        }
        slow    = 0;
        useless = 0;
        if (cameBack && now - changedNs > 30 * second)
            holdNs = 10 * second; // it stays, the next one doesn't have to wait long
        return bringBack(frameMs, now);
    }
} // namespace vkPost
