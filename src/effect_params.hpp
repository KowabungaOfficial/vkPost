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
    // NVIDIA Image Scaling's sharpening: nisSharpness 0 .. 1; encoding: 0 SDR, 1 scRGB, 2 HDR10 (HDR uses the SDK's PQ
    // settings on the HDR10 signal)
    SpecConstants nisConstants(Config* config, int encoding);
    // the same for a sharpness (NIS's upscaling: upscaleSharpness)
    SpecConstants nisConstantsFor(float sharpness, int encoding);
    // the screen's brightness in HDR, found with the HDR calibration (hdrScreenPeak, hdrScreenPaperWhite): the defaults of
    // hdrPeakBrightness and autoHdrPeakBrightness, and of autoHdrPaperWhite
    float screenPeakBrightness(Config* config);
    float screenPaperWhite(Config* config);
    // Auto HDR's peak and paper white (nits) as the effect uses them
    float autoHdrPeak(Config* config);
    float autoHdrPaperWhite(Config* config);
    // Auto HDR's last pass: autoHdrPeakBrightness, autoHdrPaperWhite, autoHdrHighlights, autoHdrGamma; outputEncoding 1
    // scRGB, 2 HDR10; expand false for the image without effects
    SpecConstants autoHdrConstants(Config* config, int outputEncoding, bool expand);
    // colorblindType (protanopia, deuteranopia, tritanopia, achromatopsia), colorblindMode (correct, simulate),
    // colorblindStrength; encoding: 0 SDR, 1 scRGB, 2 HDR10
    SpecConstants colorblindConstants(Config* config, int encoding);
    // hdrPeakBrightness, hdrGamePeak, hdrBlackLevel, hdrSaturation, hdrBrightness; encoding: 0 SDR (passed on as it
    // is), 1 scRGB, 2 HDR10
    SpecConstants hdrToneMapConstants(Config* config, int encoding);
    // the index of a colorblindType name (also protan, deutan, tritan, protanomaly, ..., or 0 to 3), -1 if unknown
    int parseColorblindType(std::string type);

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
        float                strength    = 1.0f; // lutStrength: 0 .. 1 of the LUT's change

        // bits: per color channel of the swapchain, what the result is dithered to (not for float images)
        SpecConstants constants(bool scrgb, int bits) const;
    };
    // throws std::runtime_error with a message for the user
    LutData loadLut(Config* config);
    // the LUT of a .cube or PNG file (without lutFile's options); throws std::runtime_error with a message for the user
    LutData loadLutFile(const std::string& path);
    // a half float of the LUT's texture
    uint16_t halfFloat(float value);
} // namespace vkPost
