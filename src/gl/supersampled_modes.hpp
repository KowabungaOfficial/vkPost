#ifndef SUPERSAMPLED_MODES_HPP_INCLUDED
#define SUPERSAMPLED_MODES_HPP_INCLUDED

#include <cstddef>

namespace vkPost::gl
{
    constexpr size_t screenModeSize = 220; // Windows' DEVMODEW

    // Wine is about to sort the resolutions of a screen for a Windows program: with supersampling on, one of them becomes the
    // larger one (see supersampling.hpp). caller: where qsort was called from
    void addSupersampledMode(void* modes, size_t count, size_t size, const void* caller) noexcept;
} // namespace vkPost::gl

#endif // SUPERSAMPLED_MODES_HPP_INCLUDED
