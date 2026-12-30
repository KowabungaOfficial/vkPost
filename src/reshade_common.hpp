#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "reshade/effect_module.hpp"
#include "settings.hpp"

namespace reshadefx
{
    class preprocessor;
}

namespace vkPost
{
    // the name of frame generation's ReShade effect (shader/fx/FrameGen.fx), made by vkPost for frameGeneration = on
    inline const std::string frameGenerationEffect = "vkpost_framegen";
    // the frame generation's pass for the frame at k/n of the way from the last frame to this one: vkpost_framegen:k:n
    // hud: the picture's alpha says where the HUD is (the hud effect), which isn't moved: vkpost_framegen:k:n:hud
    std::string frameGenerationEffectName(uint32_t k, uint32_t n, bool hud = false);
    // temporal upscaling's pass (upscale = temporal) from the game's size, with sharpness 0 to 100:
    // vkpost_temporal:WIDTH:HEIGHT:SHARPNESS, and :hud as above
    inline const std::string temporalUpscaleEffect = "vkpost_temporal";
    std::string temporalUpscaleEffectName(uint32_t inputWidth, uint32_t inputHeight, int sharpness, bool hud = false);

    // The texture semantic with the game's own picture, before all effects (the hud effect reads it)
    inline const std::string originalSemantic = "VKPOST_ORIGINAL";

    // Rectangles of the picture from an option like hudAreas: "x,y,width,height:..." in percent of the picture, from its
    // top left corner; as left, top, right, bottom from 0 to 1. What isn't a rectangle is left out and named in *errors.
    struct PictureArea
    {
        float left, top, right, bottom;
    };
    std::vector<PictureArea> parsePictureAreas(const std::string& text, std::string* errors = nullptr);

    class Config;
    struct ReshadePreset;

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
        bool        hudAlpha    = false;     // the hud effect may use the alpha channel (nothing outside of vkPost reads it)
    };

    // Where a ReShade effect comes from. Either an effect name set to a shader file in the config (a full path, or a
    // file name searched for in reshadeIncludePath and the shaders that `vkpost shaders` downloads), optionally with a
    // technique: `name = Technique@File.fx`. Or one technique of a ReShade preset: the effect name is then
    // `<preset effect>/<Technique>@<File.fx>`, from an effect set to a .ini file (see expandReshadePresets).
    struct ReshadeEffectSource
    {
        std::string                          shaderFile; // the file that was found
        std::string                          technique;  // empty: the file's first technique
        std::shared_ptr<const ReshadePreset> preset;     // the preset it comes from, if any
        std::string                          presetFile; // the effect file's name as the preset has it ([section])
        const char*                          embedded = nullptr; // a built-in effect's own source (taa, cmaa2): no file
    };

    // the built-in effects that are ReShade FX shaders carried by vkPost (taa, cmaa2): their source, nullptr for others
    const char* builtinReshadeSource(const std::string& builtinName);

    // Resolves an effect name; throws std::runtime_error with a message for the user if it can't
    ReshadeEffectSource resolveReshadeEffect(Config* config, const std::string& effectName);

    // The effect list with every effect that is set to a ReShade preset (.ini) replaced by the preset's techniques that
    // are on, in the preset's order ("<name>/<Technique>@<File.fx>"). The presets are watched for changes like the config.
    std::vector<std::string> expandReshadePresets(Config* config, const std::vector<std::string>& effects);

    // The shader file of a ReShade effect; throws if there is none
    std::string reshadeShaderFile(Config* config, const std::string& effectName);

    // The technique of the module to run for the effect; throws if the module doesn't have the one asked for
    size_t reshadeTechniqueIndex(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName);

    // the passes an effect runs: those of its technique, and those of the techniques the file marks as hidden and on by
    // default (annotations hidden = true; enabled = true;), which ReShade runs without showing them, in the order of the file.
    // Such techniques with a timeout annotation run only once (they fill textures, e.g. a lookup texture or a shader's
    // saved state), unless they write the back buffer; their passes come first, setupCount of them
    struct ReshadePassList
    {
        std::vector<const reshadefx::effect::pass*> passes;
        size_t                                      setupCount = 0;
        std::vector<std::string>                    techniques; // the names of all techniques that run, for the log
    };
    ReshadePassList reshadePassList(const reshadefx::effect::effect_module& module, size_t technique);

    // textures have as many mip levels as they can at most (a shader's MipLevels can be more, for a small window)
    void limitMipLevels(reshadefx::effect::effect_module& module);

    // whether the entry point, or a function it calls, can discard the pixel (OpKill, OpTerminateInvocation or
    // OpDemoteToHelperInvocation)
    bool spirvEntryPointDiscards(const std::vector<uint32_t>& code, const std::string& entryPoint);
    bool            reshadeAnnotationTrue(const std::vector<reshadefx::effect::annotation>& annotations, const std::string& name);

    // Sets up the preprocessor like ReShade does (macros, include paths) and reads the shader; throws on errors
    void preprocessReshadeShader(reshadefx::preprocessor& preprocessor, Config* config, const std::string& effectName, const ReshadeTarget& target);

    // the ReShade shader files (.fx) that effects can name: in reshadeIncludePath and the downloaded collections, by file
    // name, sorted, each once
    std::vector<std::string> installedReshadeShaders(Config* config);

    // The image file of a texture's "source" annotation: reshadeTexturePath, the Textures folder of the usual
    // reshade-shaders layout, next to the shader. Empty if it isn't found.
    std::string findReshadeTextureFile(Config* config, const std::string& effectName, const std::string& name);

    // Throws if an image file of the effect is missing: like ReShade, the effect isn't run then
    void checkReshadeTextureFiles(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName);

    // The values of the effect's uniforms, as specialization constants: (ID, 32-bit pattern). From the effect's ReShade
    // preset if it has one and sets the uniform, else from the config. Every scalar component has its own ID, assigned
    // consecutively: "name = 1.0,0.5,0.0" sets the components in order. Components that aren't set keep the default.
    std::vector<std::pair<uint32_t, uint32_t>> reshadeSpecConstants(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName);

    // The value a uniform of a shader gets from the config, empty for the shader's own: "<effect>.<uniform>" (the
    // settings menu writes these), a runtime override of "<uniform>" (`vkpost set`), the ReShade preset's value, then
    // "<uniform>" (vkBasalt's way, the same for every shader with a uniform of that name)
    std::string reshadeUniformSetting(Config* config, const ReshadeEffectSource& source, const std::string& effectName, const std::string& uniform);

    // the settings of a shader's uniforms that have a value of their own (not the ones from a source, like timers), with
    // their ui_ annotations: for the settings menu
    std::vector<Setting> reshadeSettings(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName);

    // Loads an image file (PNG, JPEG, DDS, ...) as width x height texels of 1, 2 or 4 channels of 8 bits, resized if
    // needed. Black if it can't be loaded (logged).
    // Decoded images are kept for reloads (see TextureImageCache).
    std::vector<uint8_t> loadReshadeTextureImage(const std::string& path, const std::string& name, uint32_t width, uint32_t height, int channels);
    // the same without the cache
    std::vector<uint8_t> decodeReshadeTextureImage(const std::string& path, const std::string& name, uint32_t width, uint32_t height, int channels);
} // namespace vkPost
