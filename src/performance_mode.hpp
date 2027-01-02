#ifndef PERFORMANCE_MODE_HPP_INCLUDED
#define PERFORMANCE_MODE_HPP_INCLUDED

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    // The performance mode (performanceTarget): when the game stays below the frame rate that was asked for, the most
    // expensive effects are left out, one after the other, and come back when there's time for them again. The same for
    // Vulkan and OpenGL: the runtime tells it the effects, their GPU times and every frame, and leaves out what paused()
    // says.
    //
    // It judges the average of half a second, and waits after each change until its result shows. An effect that doesn't
    // cost enough to matter stays. When leaving effects out doesn't make the game faster, they aren't what slows it down
    // (the processor does, usually): then they come back, and it doesn't try again for a while.
    class PerformanceMode
    {
    public:
        // targetFps: 0 turns it off. keep: effects that are never left out, by the names of the config
        void configure(double targetFps, const std::vector<std::string>& keep);
        bool on() const
        {
            return target > 0.0;
        }

        // The effects of the chain in their order, by the config's names and what they are (the built-in effect, "" for
        // shaders): another chain than before starts with all of them.
        void setChain(const std::vector<std::string>& names, const std::vector<std::string>& kinds);
        // the GPU time of each effect in a frame, in milliseconds
        void addTimes(const std::vector<double>& ms);
        // the next frame doesn't follow the last one: the game was held back in between
        void pause();
        // Every frame of the game. True when paused() changed.
        bool frame(uint64_t nowNs);

        // per effect of the chain: left out now
        const std::vector<bool>& paused() const
        {
            return left;
        }
        // "dls, smaa", "" for none
        std::string pausedNames(const char* separator = ", ") const;
        // what it did, for the log and the screen (""): the first time an effect is left out it is worth showing
        std::string takeMessage(bool& show);

        // built-in effects that aren't there for the looks: colors as they should be for a screen or for eyes, HDR
        static bool essential(const std::string& kind);

    private:
        double                   target = 0.0;
        std::vector<std::string> keep;
        std::vector<std::string> names;
        std::vector<std::string> kinds;
        std::vector<bool>        left;
        std::vector<double>      cost;  // the last measured GPU time of each effect while it ran, 0: not known
        std::vector<size_t>      order; // the effects left out, the last one at the end

        // the window that is averaged
        uint64_t lastFrameNs = 0;
        uint64_t windowNs    = 0; // the time of its frames
        uint32_t frames      = 0;
        // the half seconds to wait until a change shows, and the ones in a row that were too slow
        int settle = 0;
        int slow   = 0;

        // the last effect that was left out or came back
        uint64_t changedNs    = 0;
        uint64_t holdNs       = 0;     // before the next one comes back
        bool     cameBack     = false; // the last change was one that came back
        double   msBefore     = 0.0;   // a frame's time before the last effect was left out
        int      useless      = 0;     // effects in a row that didn't make a difference
        uint64_t givenUpUntil = 0;
        uint64_t giveUpNs     = 0;

        bool        shown = false;
        std::string message;
        bool        messageShows = false;

        void restart();
        bool leaveOut(double frameMs, uint64_t now);
        bool bringBack(double frameMs, uint64_t now);
        bool giveUp(uint64_t now);
        bool canLeaveOut(size_t i, double frameMs) const;
    };
} // namespace vkPost

#endif // PERFORMANCE_MODE_HPP_INCLUDED
