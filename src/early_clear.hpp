#ifndef EARLY_CLEAR_HPP_INCLUDED
#define EARLY_CLEAR_HPP_INCLUDED

#include <cstdint>

namespace vkPost
{
    // Whether a game clears its depth buffer after it drew the world, for a weapon or a HUD with depth of its own
    // (depthBeforeClear), learned from the vertices drawn between the clears of the last frames. Then the depth has to be
    // copied before those clears.
    class EarlyClear
    {
    public:
        // The end of a frame that drew with this depth: the most vertices that were drawn before a clear in it, the least
        // a clear like that one is to be recognized by the next time, and the vertices drawn after the last clear.
        // More before a clear than after the last one: then the depth at the end of the frame isn't the world's. A game
        // that does it does it in every frame of the world; menus and loading screens in between don't.
        void frame(uint64_t clearedVertices, uint64_t clearedThreshold, uint64_t lastVertices)
        {
            const bool early = clearedVertices > lastVertices;
            if (early)
                threshold = clearedThreshold;
            if (early == on)
                streak = 0;
            else if (++streak >= (on ? 60u : 10u))
            {
                on     = early;
                streak = 0;
            }
        }
        // the effects don't read depth, or another depth buffer
        void reset()
        {
            on     = false;
            streak = 0;
        }
        // the game does it
        bool copying() const
        {
            return on;
        }
        // whether to copy the depth before a clear, by the vertices drawn since the last one
        bool copyBefore(uint64_t vertices) const
        {
            return on && vertices > 0 && vertices >= threshold;
        }

    private:
        bool     on        = false;
        uint64_t threshold = 0;
        uint32_t streak    = 0; // frames in a row that say the opposite
    };
} // namespace vkPost

#endif // EARLY_CLEAR_HPP_INCLUDED
