#ifndef SUPERSAMPLED_MODES_HPP_INCLUDED
#define SUPERSAMPLED_MODES_HPP_INCLUDED

#include <cstddef>
#include <cstdint>

namespace vkPost::gl
{
    constexpr size_t screenModeSize = 220; // Windows' DEVMODEW

    // Wine is about to sort the resolutions of a screen for a Windows program: with supersampling on, one of them becomes the
    // larger one (see supersampling.hpp). caller: where qsort was called from
    void addSupersampledMode(void* modes, size_t count, size_t size, const void* caller) noexcept;

    // Wine is about to write a value into its registry (NtSetValueKey). When a Windows desktop starts, it writes there how
    // large each screen is and which resolution it has. With supersampling on, that becomes the larger one: Windows games then
    // find a desktop of that size, as if the screen had these pixels. Many need that, Unreal Engine 4 for example refuses
    // resolutions larger than the desktop's. Resolutions that a game chooses later stay as they are. The same for what the
    // monitor says about itself (its EDID).
    // True if value (bytes of it, at most largestValue) was filled with what has to be written instead of data
    constexpr size_t largestValue = 1024;
    bool largerDesktop(const void* key, const char16_t* name, size_t nameBytes, const void* data, size_t bytes, void* value, const void* caller) noexcept;
    // How large the screen and the Windows desktop are, for the program that looks at the list of resolutions. False before it
    // did, and if the desktop isn't larger
    bool windowsScreen(uint32_t& width, uint32_t& height, uint32_t& desktopWidth, uint32_t& desktopHeight) noexcept;
    // Whether vkPost upscales a Windows game in Wine's Wayland driver (upscale, renderResolution), for a caller in Wine: GE-Proton
    // would scale the picture itself there, and vkPost only get the large one
    bool scalesForProton(const void* caller) noexcept;
    // the resolution that this program gave the Windows desktop the last time, 0x0 if it didn't
    void windowsMode(uint32_t& width, uint32_t& height) noexcept;
} // namespace vkPost::gl

#endif // SUPERSAMPLED_MODES_HPP_INCLUDED
