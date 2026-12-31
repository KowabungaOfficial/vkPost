#pragma once

#include <cstdint>

#include "supersampling.hpp"

namespace vkPost
{
    // Supersampling for OpenGL games made for Linux: the game is told that its screen has more pixels than it has, and sees
    // everything on it that much larger. These are the numbers, both ways: "real" is what the window system knows, "larger"
    // what the game is told. The same factor everywhere, so that sizes, positions and the mouse always fit together.
    class LargerScreen
    {
    public:
        LargerScreen() = default;
        // for a monitor of this size
        LargerScreen(const Supersampling& supersampling, int monitorWidth, int monitorHeight);

        bool on() const
        {
            return timesX > 1.0 || timesY > 1.0;
        }
        // the monitor's size
        int width() const
        {
            return monitorWidth;
        }
        int height() const
        {
            return monitorHeight;
        }

        // positions and distances
        int    largerX(int real) const;
        int    largerY(int real) const;
        double largerX(double real) const;
        double largerY(double real) const;
        int    realX(int larger) const;
        int    realY(int larger) const;
        double realX(double larger) const;
        double realY(double larger) const;

        // Sizes, never 0. A window has the size that the game asked for, if the real one is what became of it: two numbers can
        // have the same real one, and the game would see that its window isn't what it wanted
        int largerWidth(int real, int asked = 0) const;
        int largerHeight(int real, int asked = 0) const;
        int realWidth(int larger) const;
        int realHeight(int larger) const;
        // a screen's mode: turned monitors have the mode's width along their height
        void largerMode(unsigned& width, unsigned& height) const;

    private:
        double timesX = 1.0, timesY = 1.0;
        int    monitorWidth = 0, monitorHeight = 0;
        bool   upright = false;
    };

    // The mouse in a window. A game's cursor must reach the last pixel (strategy games scroll there), and a game that puts the
    // mouse somewhere must find it exactly there: many do that with every movement and take the distance to it as the movement.
    // That one is how far the player turns, and counts as it is: with twice as many pixels nobody wants to turn twice as fast.
    // (now: seconds, from any start)
    class LargerPointer
    {
    public:
        // The game puts the mouse at a larger position in the window: the real one. (0: positions on the screen)
        void warp(const LargerScreen& screen, uint64_t window, int largerX, int largerY, int& realX, int& realY, double now = 0.0);
        // Where the mouse is, for the game: the window's real and larger sizes (0: not known)
        void position(const LargerScreen& screen, uint64_t window, double realX, double realY, int realWidth, int realHeight, int largerWidth,
                      int largerHeight, double& x, double& y, double now = 0.0);

    private:
        uint64_t warpedWindow = ~uint64_t(0);
        int      warpedX = 0, warpedY = 0, warpedRealX = 0, warpedRealY = 0;
        // a game that steers with the mouse: it puts it back to the same place soon after every movement, before it's far away
        static constexpr int    steersAfter = 3;
        static constexpr double soon        = 0.5;
        int                     putBack     = 0;     // how often in a row
        bool                    away        = false; // the mouse isn't there anymore
        bool                    far         = false; // and a good part of the window from it
        double                  awaySince   = 0.0;
    };
} // namespace vkPost
