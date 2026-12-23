#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "reshade/effect_module.hpp"

namespace reshadefx
{
    class preprocessor;
}

namespace vkPost
{
    class Config;

    // What a ReShade shader sees of the image it works on, for its macros
    struct ReshadeTarget
    {
        uint32_t    width       = 0;
        uint32_t    height      = 0;
        std::string bitDepth    = "8";       // BUFFER_COLOR_BIT_DEPTH
        std::string colorSpace  = "1";       // BUFFER_COLOR_SPACE: 1 sRGB, 2 scRGB, 3 HDR10 PQ, 4 HDR10 HLG
        std::string colorFormat = "0";       // BUFFER_COLOR_FORMAT, a reshade::api::format (DXGI_FORMAT) value
        std::string renderer    = "0x20000"; // __RENDERER__: 0x20000 Vulkan, 0x10000 + version OpenGL (0x14300 for 4.3)
        uint32_t    vendor      = 0;
        uint32_t    device      = 0;
    };

    // The shader file of a ReShade effect, from the config; throws if there is none
    std::string reshadeShaderFile(Config* config, const std::string& effectName);

    // Sets up the preprocessor like ReShade does (macros, include paths) and reads the shader; throws on errors
    void preprocessReshadeShader(reshadefx::preprocessor& preprocessor, Config* config, const std::string& effectName, const ReshadeTarget& target);

    // The image file of a texture's "source" annotation: reshadeTexturePath, the Textures folder of the usual
    // reshade-shaders layout, next to the shader. Empty if it isn't found.
    std::string findReshadeTextureFile(Config* config, const std::string& effectName, const std::string& name);

    // Throws if an image file of the effect is missing: like ReShade, the effect isn't run then
    void checkReshadeTextureFiles(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName);

    // The values of the effect's uniforms set in the config, as specialization constants: (ID, 32-bit pattern).
    // Every scalar component has its own ID, assigned consecutively: "name = 1.0,0.5,0.0" sets the components in order.
    // Components that aren't set keep the shader's default.
    std::vector<std::pair<uint32_t, uint32_t>> reshadeSpecConstants(const reshadefx::effect::effect_module& module, Config* config);

    // Loads an image file (PNG, JPEG, DDS, ...) as width x height texels of 1, 2 or 4 channels of 8 bits, resized if
    // needed. Black if it can't be loaded (logged).
    std::vector<uint8_t> loadReshadeTextureImage(const std::string& path, const std::string& name, uint32_t width, uint32_t height, int channels);
} // namespace vkPost
