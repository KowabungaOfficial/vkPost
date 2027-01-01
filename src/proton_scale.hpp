#ifndef PROTON_SCALE_HPP_INCLUDED
#define PROTON_SCALE_HPP_INCLUDED

#include <cstddef>
#include <cstdint>
#include <vector>

namespace vkPost
{
    // Whether this SPIR-V is the shader with which Proton scales a Windows game's picture to its window on X11, and new
    // versions of GE-Proton on Wayland as well (the same one in Proton 9, 10 and 11 and in GE-Proton). With supersampling it
    // leaves out pixels, see shader/protonscale.comp.glsl.
    bool isProtonScaleShader(const uint32_t* code, size_t bytes);
    // vkPost's own for it, with supersamplingSharpness (0.0 to 1.0)
    std::vector<uint32_t> protonScaleShader(float sharpness);
} // namespace vkPost

#endif // PROTON_SCALE_HPP_INCLUDED
