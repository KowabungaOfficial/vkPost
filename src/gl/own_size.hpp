#pragma once

#include <cstdint>
#include <vector>

namespace vkPost::gl
{
    // Supersampling in windows: the game made its window this large, its own size, and was told that it has become a larger one.
    // Most games draw a larger picture then. One that doesn't draws in a corner of it, and this finds out: then the window has
    // to be for the game what it is.

    // where there is something in the game's picture, apart from one color everywhere
    enum class Drawn
    {
        Unknown,    // nothing yet, or not enough to tell
        Everywhere, // also outside of a corner of the window's own size
        LowerLeft,  // where a game draws that sets OpenGL's viewport to the size it wanted
        UpperLeft,  // where a game draws that knows the size, but places everything for the one it wanted
    };
    // lines of the picture from left to right (RGBA, 8 bits each), which are so many pixels above its lower edge
    Drawn whereDrawn(const std::vector<uint8_t>& lines, const std::vector<int>& heights, int width, int height, int ownWidth, int ownHeight);

    class OwnSizeWatch
    {
    public:
        enum class Answer
        {
            Unknown,
            Follows, // the game draws the larger picture
            OwnSize, // it draws the one it wanted
        };

        // another size: from the start
        void begin(int width, int height);
        // whether this frame is to be looked at. Cheap: the answer is there after a few
        bool   due();
        Answer see(Drawn drawn, bool ownViewport, double now);
        // The same with upscaling, where the game is told that its window is smaller than it made it. drawn: where there is
        // something in a picture of the window's own size, the corner being what the game was told
        Answer seeSmaller(Drawn drawn);

        Answer answer() const
        {
            return known;
        }
        // whether it's likely, from what was seen: then the corner is all there is to show
        bool likely() const
        {
            return corners > 0;
        }

    private:
        Answer known = Answer::Unknown;
        int    width = 0, height = 0;
        int    frames = 0, everywhere = 0, corners = 0;
        double since = 0.0; // the first time in a row that it was a corner
    };
} // namespace vkPost::gl
