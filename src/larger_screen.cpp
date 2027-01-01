#include "larger_screen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "app_info.hpp"
#include "run_record.hpp"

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

    bool LargerScreen::fits(int width, int height) const
    {
        return width > 0 && height > 0 && width <= realWidth(monitorWidth) && height <= realHeight(monitorHeight);
    }

    bool WindowSizes::add(int width, int height, int realWidth, int realHeight)
    {
        if (width <= 0 || height <= 0 || realWidth <= 0 || realHeight <= 0)
            return false;
        const Entry entry = {width, height, realWidth, realHeight};
        const auto  same  = [&](const Entry& other) { return other.width == width && other.height == height; };
        if (!entries.empty() && same(entries[0]) && entries[0].realWidth == realWidth && entries[0].realHeight == realHeight)
            return false;
        entries.erase(std::remove_if(entries.begin(), entries.end(), same), entries.end());
        entries.insert(entries.begin(), entry);
        if (entries.size() > most)
            entries.resize(most);
        return true;
    }
    bool WindowSizes::remove(int width, int height)
    {
        const size_t before = entries.size();
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.width == width && entry.height == height; }), entries.end());
        return entries.size() != before;
    }
    bool WindowSizes::find(int width, int height, int& realWidth, int& realHeight) const
    {
        for (const Entry& entry : entries)
        {
            if (entry.width != width || entry.height != height)
                continue;
            realWidth  = entry.realWidth;
            realHeight = entry.realHeight;
            return true;
        }
        return false;
    }
    std::string WindowSizes::text() const
    {
        std::string text;
        for (const Entry& entry : entries)
            text += std::to_string(entry.width) + "x" + std::to_string(entry.height) + " " + std::to_string(entry.realWidth) + "x" + std::to_string(entry.realHeight) + "\n";
        return text;
    }
    void WindowSizes::parse(const std::string& text)
    {
        entries.clear();
        std::istringstream lines(text);
        std::string        line;
        std::vector<Entry> read;
        while (std::getline(lines, line) && read.size() < most)
        {
            Entry entry = {};
            if (std::sscanf(line.c_str(), "%5dx%5d %5dx%5d", &entry.width, &entry.height, &entry.realWidth, &entry.realHeight) == 4)
                read.push_back(entry);
        }
        for (size_t i = read.size(); i-- > 0;)
            add(read[i].width, read[i].height, read[i].realWidth, read[i].realHeight);
    }

    namespace
    {
        std::string windowSizesFile()
        {
            const std::string folder = RunRecord::folder();
            return folder.empty() ? "" : folder.substr(0, folder.rfind('/')) + "/windows-" + RunRecord::fileName(currentAppName());
        }
    } // namespace

    WindowSizes WindowSizes::load()
    {
        WindowSizes   sizes;
        std::ifstream file(windowSizesFile());
        if (file)
        {
            std::stringstream text;
            text << file.rdbuf();
            sizes.parse(text.str());
        }
        return sizes;
    }
    void WindowSizes::save() const
    {
        const std::string file = windowSizesFile();
        if (file.empty())
            return;
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(file).parent_path(), error);
        std::ofstream(file, std::ios::trunc) << text();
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
