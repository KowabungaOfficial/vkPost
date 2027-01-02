#ifndef UPSCALING_HPP_INCLUDED
#define UPSCALING_HPP_INCLUDED

#include <cstdint>
#include <string>
#include <vector>

#include "config.hpp"
#include "effect_params.hpp"
#include "supersampling.hpp"

// What the upscalers of the Vulkan layer (effect_upscale.hpp) and of the OpenGL library (gl/gl_effects.hpp) have in common

namespace vkPost
{
    // upscale = fsr | nis | temporal | sharp | integer | bilinear: Off when off or unknown (error: what was wrong)
    enum class UpscaleMode
    {
        Off,
        Fsr,
        Nis,
        Temporal,
        Sharp,
        Integer,
        Bilinear,
        Supersample, // not one of upscale's: supersampling (supersampling.hpp), the game renders larger than the window
    };
    UpscaleMode parseUpscaleMode(const std::string& value, std::string* error = nullptr);

    // The size the game renders at with upscaling for a window of this size: renderResolution (WIDTHxHEIGHT), or the
    // window's size times renderScale (0.25 to 1.0, default 0.5 for integer and 0.75 for the others); at least 1x1, at most
    // the window's size. With Supersample that of supersampling, at least the window's
    void upscaleRenderSize(Config* config, UpscaleMode mode, uint32_t& width, uint32_t& height);
    // renderResolution, false if it isn't set
    bool configuredRenderResolution(Config* config, uint32_t& width, uint32_t& height);

    // upscale for OpenGL games made for Linux: they see a screen with fewer pixels than it has. Not on without upscaling
    Supersampling upscaledScreen(Config* config);

    // the constants of the shaders for a picture of one size that is shown at another one. encoding: 0 SDR, 1 scRGB, 2 HDR10
    struct ScaledSize
    {
        uint32_t width = 0, height = 0, shownWidth = 0, shownHeight = 0;
    };
    SpecConstants easuConstants(const ScaledSize& size);                                    // easu.frag.glsl
    SpecConstants easuSharpenConstants(float sharpness, int encoding);                      // rcas.frag.glsl after it
    SpecConstants nisScaleConstants(float sharpness, int encoding, const ScaledSize& size); // nisscale.frag.glsl
    SpecConstants plainUpscaleConstants(UpscaleMode mode, const ScaledSize& size);          // upscale.frag.glsl

    // NIS's filter banks, for a texture of 6x128 with one float each: 6 taps, the 64 phases of the scaler and then the 64 of
    // the sharpening
    constexpr uint32_t nisFilterWidth = 6, nisFilterHeight = 128;
    std::vector<float> nisFilters();

    // upscaleSharpness with the mode's own default
    float upscaleSharpness(Config* config, UpscaleMode mode);
} // namespace vkPost

#endif // UPSCALING_HPP_INCLUDED
