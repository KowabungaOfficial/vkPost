#ifndef PROTON_SCALE_HPP_INCLUDED
#define PROTON_SCALE_HPP_INCLUDED

#include <cstddef>
#include <cstdint>
#include <vector>

#include "vulkan_include.hpp"

namespace vkPost
{
    // Whether this SPIR-V is the shader with which Proton scales a Windows game's picture to its window on X11, and new
    // versions of GE-Proton on Wayland as well (the same one in Proton 9, 10 and 11 and in GE-Proton). With supersampling it
    // leaves out pixels, see shader/protonscale.comp.glsl.
    bool isProtonScaleShader(const uint32_t* code, size_t bytes);
    // Whether Proton scales the game's picture to its size on the screen itself ("fullscreen hack"), into this swapchain of a
    // Windows program: then it isn't scaled a second time. disabled: what its environment variable says ("1": it doesn't,
    // nullptr: nothing). screen: the size of the largest screen, 0x0 if that isn't known.
    bool scaledByProton(const VkSwapchainCreateInfoKHR& createInfo, const char* disabled, VkExtent2D screen);
    // vkPost's own for it, with supersamplingSharpness (0.0 to 1.0)
    std::vector<uint32_t> protonScaleShader(float sharpness);
} // namespace vkPost

#endif // PROTON_SCALE_HPP_INCLUDED
