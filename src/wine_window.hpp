#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "larger_screen.hpp"

namespace vkPost
{
    // Supersampling in the windows of Windows games. With a desktop that is twice as large as the screen, a window is half as
    // large on the screen as it was, and the game draws no more pixels than before. So a window that can be resized is made
    // larger, as if the player had done it with the mouse: then it's as large on the screen as the game made it, and the game
    // draws more pixels. One that can't be resized is for the game to change: a game's own resolutions for windows go on with
    // larger ones (see supersampled_modes.hpp).
    //
    // This decides what to do with a window, wineWindowFrame() does it.
    class WindowKeeper
    {
    public:
        struct Size
        {
            uint32_t width = 0, height = 0;

            bool operator==(const Size& other) const
            {
                return width == other.width && height == other.height;
            }
        };
        enum class Kind
        {
            Unknown, // there is none with a title: it's in fullscreen or borderless, or maximized
            Fixed,
            Resizable,
        };
        enum class Do
        {
            Nothing,
            Enlarge,    // to target()
            Restore,    // the game goes on drawing what it drew: as it was
            TellPlayer, // that target() has to be chosen in the game
        };
        // picture: what the game draws; times: how much larger the desktop is than the screen. kind is asked for only if it
        // matters. now: seconds, from any start
        Do see(const Size& picture, const Size& screen, double times, const std::function<Kind()>& kind, WindowSizes& sizes, double now);

        const Size& target() const
        {
            return to;
        }
        // the window's size before
        const Size& before() const
        {
            return from;
        }

    private:
        Size              from, to;
        bool              waiting  = false; // for the game to draw larger
        double            since    = 0.0;
        bool              enlarged = false; // once
        std::vector<Size> done;             // sizes that stay as they are
    };

    // A frame of a Windows game is shown, with supersampling on. Its size, or how large it is on the screen (Wine has scaled it
    // already then). Cheap. What to tell the player, "" most of the time
    std::string wineWindowFrame(uint32_t width, uint32_t height, bool onScreen);
} // namespace vkPost
