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

    // hdr: the image is a float format, with values above 1.0 (scRGB)
    SpecConstants casConstants(Config* config, bool hdr);
    SpecConstants dlsConstants(Config* config, bool hdr);
    SpecConstants fxaaConstants(Config* config, uint32_t width, uint32_t height);
    SpecConstants debandConstants(Config* config, uint32_t width, uint32_t height);
    SpecConstants colorConstants(Config* config);

    struct SmaaSettings
    {
        SpecConstants constants;
        int           edgeDetection = 0; // 0 luma, 1 color, 2 depth
    };
    // depthAvailable: the depth buffer can be used (depthCapture = on)
    SmaaSettings smaaSettings(Config* config, uint32_t width, uint32_t height, bool depthAvailable);
    int          parseSmaaEdgeDetection(std::string mode);

    // a LUT from lutFile: size^3 RGBA texels, from a .cube file or a PNG strip (width = height^2)
    struct LutData
    {
        std::vector<uint8_t> rgba;
        int32_t              size = 0;
        bool                 png  = false;

        SpecConstants constants() const;
    };
    // throws std::runtime_error with a message for the user
    LutData loadLut(Config* config);
} // namespace vkPost
