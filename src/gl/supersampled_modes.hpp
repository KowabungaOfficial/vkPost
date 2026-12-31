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
    // resolutions larger than the desktop's. Resolutions that a game chooses later stay as they are.
    // True if value (bytes of it, at most 256) was filled with what has to be written instead of data
    bool largerDesktop(const void* key, const char16_t* name, size_t nameBytes, const void* data, size_t bytes, void* value, const void* caller) noexcept;
} // namespace vkPost::gl

#endif // SUPERSAMPLED_MODES_HPP_INCLUDED
