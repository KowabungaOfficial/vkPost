#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    class Config;

    // The specialization constants of a built-in effect's shaders, read from the config the same way for Vulkan and
    // OpenGL: the 32-bit pattern of constant ID i is values[i] (floats as floats, ints and bools as integers).
    struct SpecConstants
    {
        std::vector<uint32_t> values;

        void addFloat(float value);
        void addInt(int32_t value);
        void addBool(bool value);
    };

    // hdr, scrgb: the image is a float format, with values above 1.0 (scRGB). The effects that take scrgb convert it to the
    // HDR10 signal they work on and back (see shader/hdr.h); HDR10 images are that signal already.
    // bits: per color channel of the swapchain (8, or 10 for 10-bit and HDR swapchains), for dithering
    SpecConstants casConstants(Config* config, bool hdr);
    SpecConstants dlsConstants(Config* config, bool hdr);
    SpecConstants fxaaConstants(Config* config, uint32_t width, uint32_t height, bool scrgb);
    SpecConstants debandConstants(Config* config, uint32_t width, uint32_t height, bool scrgb, int bits);
    SpecConstants colorConstants(Config* config, bool scrgb);
    SpecConstants rcasConstants(Config* config, bool scrgb);
    SpecConstants grainConstants(Config* config, bool scrgb);
    // encoding: 0 SDR, 1 scRGB, 2 HDR10
    SpecConstants vignetteConstants(Config* config, uint32_t width, uint32_t height, int encoding);

    struct SmaaSettings
    {
        SpecConstants constants;
        int           edgeDetection = 0; // 0 luma, 1 color, 2 depth
    };
    // depthAvailable: the depth buffer can be used (depthCapture = on)
    SmaaSettings smaaSettings(Config* config, uint32_t width, uint32_t height, bool depthAvailable, bool scrgb);
    int          parseSmaaEdgeDetection(std::string mode);

    // a LUT from lutFile: size^3 RGBA texels as half floats, from a .cube file or a PNG strip (width = height^2). Half floats
    // keep the steps of the LUT finer than those of 10-bit and HDR swapchains, and every GPU can filter them.
    struct LutData
    {
        std::vector<uint16_t> rgba;
        int32_t              size = 0;
        bool                 png  = false;
        bool                 dither      = true; // lutDither
        bool                 tetrahedral = true; // lutInterpolation = tetrahedral, else trilinear

        // bits: per color channel of the swapchain, what the result is dithered to (not for float images)
        SpecConstants constants(bool scrgb, int bits) const;
    };
    // throws std::runtime_error with a message for the user
    LutData loadLut(Config* config);
} // namespace vkPost
