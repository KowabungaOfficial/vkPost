#include "own_size.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vkPost::gl
{
    Drawn whereDrawn(const std::vector<uint8_t>& lines, const std::vector<int>& heights, int width, int height, int ownWidth, int ownHeight)
    {
        if (width <= ownWidth || height <= ownHeight || ownWidth <= 0 || ownHeight <= 0 || heights.empty() || lines.size() < heights.size() * size_t(width) * 4)
            return Drawn::Unknown;
        // the upper right corner isn't drawn in either case, nor is the lower right one: the color of what isn't drawn
        const uint8_t* empty = &lines[(size_t(width) - 1) * 4];

        struct Corner
        {
            bool outside = false;      // there is something outside of it
            int  right = 0, far = 0;   // how far it reaches from the corner
        } corners[2];                  // lower left, upper left
        for (size_t line = 0; line < heights.size(); line++)
        {
            const uint8_t* pixels = &lines[line * size_t(width) * 4];
            int            last   = -1; // the last pixel that isn't empty
            for (int x = width - 1; x >= 0 && last < 0; x--)
                for (int channel = 0; channel < 3; channel++)
                    if (std::abs(int(pixels[x * 4 + channel]) - int(empty[channel])) > 3)
                        last = x;
            if (last < 0)
                continue;
            const int from[2] = {heights[line], height - 1 - heights[line]};
            for (int i = 0; i < 2; i++)
            {
                corners[i].outside |= last >= ownWidth || from[i] >= ownHeight;
                corners[i].right = std::max(corners[i].right, last + 1);
                corners[i].far   = std::max(corners[i].far, from[i] + 1);
            }
        }
        // (a few words in a corner are no picture: games show them while they load)
        const auto full = [&](const Corner& corner) { return !corner.outside && corner.right * 10 >= ownWidth * 8 && corner.far * 10 >= ownHeight * 7; };
        if (full(corners[0]))
            return Drawn::LowerLeft;
        if (full(corners[1]))
            return Drawn::UpperLeft;
        return corners[0].outside && corners[1].outside ? Drawn::Everywhere : Drawn::Unknown;
    }

    void OwnSizeWatch::begin(int newWidth, int newHeight)
    {
        if (newWidth == width && newHeight == height)
            return;
        *this  = OwnSizeWatch();
        width  = newWidth;
        height = newHeight;
    }

    bool OwnSizeWatch::due()
    {
        if (known != Answer::Unknown)
            return false;
        // (the first frames may still be of the size from before)
        const int frame = frames++;
        return frame >= 2 && frame % (corners ? 5 : frame < 600 ? 10 : 60) == 2;
    }

    OwnSizeWatch::Answer OwnSizeWatch::seeSmaller(Drawn drawn)
    {
        if (known != Answer::Unknown)
            return known;
        if (drawn == Drawn::Everywhere)
        {
            everywhere = 0;
            if (++corners >= 3)
                known = Answer::OwnSize;
        }
        else if (drawn != Drawn::Unknown)
        {
            corners = 0;
            if (++everywhere >= 2)
                known = Answer::Follows;
        }
        return known;
    }

    OwnSizeWatch::Answer OwnSizeWatch::see(Drawn drawn, bool ownViewport, double now)
    {
        if (known != Answer::Unknown)
            return known;
        if (drawn == Drawn::Everywhere)
        {
            corners = 0;
            if (++everywhere >= 2)
                known = Answer::Follows;
        }
        else if (drawn != Drawn::Unknown)
        {
            everywhere = 0;
            if (!corners++)
                since = now;
            // the viewport says it, too: sure enough soon
            const double wait = ownViewport && drawn == Drawn::LowerLeft ? 0.25 : 1.5;
            if (corners >= 4 && now - since >= wait)
                known = Answer::OwnSize;
        }
        return known;
    }
} // namespace vkPost::gl
