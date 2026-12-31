#include "larger_screen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vkPost
{
    LargerScreen::LargerScreen(const Supersampling& supersampling, int width, int height)
    {
        if (width <= 0 || height <= 0 || !supersampling.on())
            return;
        uint32_t w = uint32_t(width), h = uint32_t(height);
        supersampling.scale(w, h);
        monitorWidth  = int(w);
        monitorHeight = int(h);
        timesX        = double(w) / width;
        timesY        = double(h) / height;
        upright       = height > width;
    }

    double LargerScreen::largerX(double real) const
    {
        return real * timesX;
    }
    double LargerScreen::largerY(double real) const
    {
        return real * timesY;
    }
    double LargerScreen::realX(double larger) const
    {
        return larger / timesX;
    }
    double LargerScreen::realY(double larger) const
    {
        return larger / timesY;
    }
    int LargerScreen::largerX(int real) const
    {
        return int(std::lround(real * timesX));
    }
    int LargerScreen::largerY(int real) const
    {
        return int(std::lround(real * timesY));
    }
    int LargerScreen::realX(int larger) const
    {
        return int(std::lround(larger / timesX));
    }
    int LargerScreen::realY(int larger) const
    {
        return int(std::lround(larger / timesY));
    }

    int LargerScreen::largerWidth(int real, int asked) const
    {
        return asked > 0 && realWidth(asked) == real ? asked : real <= 0 ? real : std::max(1, largerX(real));
    }
    int LargerScreen::largerHeight(int real, int asked) const
    {
        return asked > 0 && realHeight(asked) == real ? asked : real <= 0 ? real : std::max(1, largerY(real));
    }
    int LargerScreen::realWidth(int larger) const
    {
        return larger <= 0 ? larger : std::max(1, realX(larger));
    }
    int LargerScreen::realHeight(int larger) const
    {
        return larger <= 0 ? larger : std::max(1, realY(larger));
    }

    void LargerScreen::largerMode(unsigned& width, unsigned& height) const
    {
        const bool turned = upright != (height > width) && timesX != timesY;
        width             = unsigned(std::lround(width * (turned ? timesY : timesX)));
        height            = unsigned(std::lround(height * (turned ? timesX : timesY)));
    }

    void LargerPointer::warp(const LargerScreen& screen, uint64_t window, int largerX, int largerY, int& realX, int& realY, double now)
    {
        const bool samePlace = window == warpedWindow && std::abs(largerX - warpedX) <= 2 && std::abs(largerY - warpedY) <= 2;
        if (!samePlace || far || (away && now - awaySince > soon))
            putBack = 0;
        else if (away)
            putBack = std::min(putBack + 1, steersAfter);
        away = far = false;

        // (down: the last pixel of the larger window is in the last one of the real window, not next to it)
        realX        = int(std::floor(screen.realX(double(largerX)) + 1e-6));
        realY        = int(std::floor(screen.realY(double(largerY)) + 1e-6));
        warpedWindow = window;
        warpedX      = largerX;
        warpedY      = largerY;
        warpedRealX  = realX;
        warpedRealY  = realY;
    }

    void LargerPointer::position(const LargerScreen& screen, uint64_t window, double realX, double realY, int realWidth, int realHeight, int largerWidth,
                                 int largerHeight, double& x, double& y, double now)
    {
        if (window == warpedWindow && (realX != warpedRealX || realY != warpedRealY))
        {
            const double byX = realX - warpedRealX, byY = realY - warpedRealY;
            if (!away)
                awaySince = now;
            away = true;
            // (games that only put it back when it comes near to the window's edge need to see it there)
            if (putBack < steersAfter && (std::abs(byX) > realWidth / 6.0 || std::abs(byY) > realHeight / 6.0))
                far = true;
            if (now - awaySince > soon)
                putBack = 0; // a cursor now
            if (putBack >= steersAfter)
            {
                x = warpedX + byX;
                y = warpedY + byY;
                return;
            }
        }
        x = screen.largerX(realX);
        y = screen.largerY(realY);
        // each direction by itself: a mouse that only moved sideways hasn't left the height it was put at
        if (window == warpedWindow && realX == warpedRealX)
            x = warpedX;
        else if (realWidth > 0 && std::floor(realX) == realWidth - 1)
            x = largerWidth - 1;
        if (window == warpedWindow && realY == warpedRealY)
            y = warpedY;
        else if (realHeight > 0 && std::floor(realY) == realHeight - 1)
            y = largerHeight - 1;
    }
} // namespace vkPost
