#ifndef SUPERSAMPLING_HPP_INCLUDED
#define SUPERSAMPLING_HPP_INCLUDED

#include <cstddef>
#include <cstdint>
#include <string>

namespace vkPost
{
    class Config;

    // supersampling = off | 1 to 4 (times the window's width and height) | WIDTHxHEIGHT: the game renders at more pixels than
    // the window has, and the picture is scaled down to it
    struct Supersampling
    {
        double   factor = 1.0;
        uint32_t width = 0, height = 0; // instead of the factor
        bool     smaller = false;       // the other way round, for upscaling in OpenGL games (larger_screen.hpp): fewer pixels

        bool on() const
        {
            return factor > 1.0 || width || smaller;
        }
        // The size for a window (or a screen) of this size: at least its own, at most what graphics cards can do (16384).
        // With smaller: at most its own
        void scale(uint32_t& w, uint32_t& h) const;
        // as text, and back: for the programs that a game starts
        std::string          text() const;
        static Supersampling ofText(const std::string& text);
    };
    // off if the text isn't one of these (error: what was wrong)
    Supersampling parseSupersampling(const std::string& text, std::string* error = nullptr);
    // the entry of the settings menu's list for it (off, 1.25, ... 4), the nearest one
    std::string supersamplingChoice(const std::string& text);

    // Windows games choose the resolution they render at from the list of the screen's modes. In Proton (10 and later) any
    // mode of that list works: the mode isn't changed, Proton scales the game's picture to the real screen. But the list
    // ends at the screen's size. This changes one odd size of it (12:5, 3:2, ..., not the screen's) into the larger one. And
    // two more, if there are some: for windows as large as 2/3 and 5/6 of the screen, or what its list has there.
    // modes: count of Windows' DEVMODEW of size bytes. False, and nothing is changed, if it isn't such a list, or there's
    // nothing to change; width and height are the new size.
    bool addSupersampledMode(void* modes, size_t count, size_t size, const Supersampling& supersampling, uint32_t& width, uint32_t& height,
                             uint32_t* screenWidth = nullptr, uint32_t* screenHeight = nullptr);

    // How large a Windows game's picture is on the screen, in the screen's pixels: Wine shows everything smaller by as much as
    // the desktop is larger than the screen. mode: the size that the desktop has now (the game may have chosen another one),
    // 0x0 if that isn't known, then it's the larger one. False if it isn't shown smaller
    bool supersampledOnScreen(const Supersampling& supersampling, uint32_t screenWidth, uint32_t screenHeight, uint32_t modeWidth, uint32_t modeHeight,
                              uint32_t& width, uint32_t& height);

    // The same for the desktop itself: what Wine keeps of a screen's settings in its registry, the end of a DEVMODEW from
    // dmFields on.
    struct ScreenSettings
    {
        int32_t  x = 0, y = 0;
        uint32_t width = 0, height = 0;

        // Larger for supersampling, false if it doesn't change. first: the screen at 0, 0 as it was, and larger (both the same if
        // it isn't known yet): the screens beside it and below it move, so that they don't overlap
        bool enlarge(const Supersampling& supersampling, const ScreenSettings& first, const ScreenSettings& firstLarger);
        // false if these bytes aren't such settings
        bool read(const void* data, size_t bytes);
        void write(void* data) const;
    };

    // And for what the monitor says about itself (its EDID, which Wine keeps in its registry too): the resolution that it has,
    // which some games compare with the one that the player chooses. False, and nothing is changed, if it isn't an EDID, or the
    // larger one doesn't fit into it (more than 4095 pixels wide or high)
    bool enlargeMonitor(const Supersampling& supersampling, void* edid, size_t bytes);
} // namespace vkPost

#endif // SUPERSAMPLING_HPP_INCLUDED
