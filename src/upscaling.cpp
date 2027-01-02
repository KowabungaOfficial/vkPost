#include "upscaling.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "nis_coefficients.hpp"
#include "number_text.hpp"
#include "supersampling.hpp"

namespace vkPost
{
    UpscaleMode parseUpscaleMode(const std::string& value, std::string* error)
    {
        const std::string lower = lowerCase(value);
        if (lower.empty() || lower == "off" || lower == "0" || lower == "false" || lower == "no")
            return UpscaleMode::Off;
        if (lower == "fsr" || lower == "fsr1" || lower == "easu" || lower == "on")
            return UpscaleMode::Fsr;
        if (lower == "nis")
            return UpscaleMode::Nis;
        if (lower == "temporal" || lower == "taau")
            return UpscaleMode::Temporal;
        if (lower == "sharp" || lower == "sharp-bilinear" || lower == "sharpbilinear")
            return UpscaleMode::Sharp;
        if (lower == "integer" || lower == "int" || lower == "nearest")
            return UpscaleMode::Integer;
        if (lower == "bilinear" || lower == "linear")
            return UpscaleMode::Bilinear;
        if (error)
            *error = "upscale: unknown upscaler \"" + value + "\" (fsr, nis, temporal, sharp, integer, bilinear or off)";
        return UpscaleMode::Off;
    }

    bool configuredRenderResolution(Config* config, uint32_t& width, uint32_t& height)
    {
        const std::string resolution = lowerCase(config->getOption<std::string>("renderResolution", ""));
        unsigned          w = 0, h = 0;
        char              rest = 0;
        if (resolution.empty() || std::sscanf(resolution.c_str(), "%ux%u%c", &w, &h, &rest) != 2 || w == 0 || h == 0)
            return false;
        width  = w;
        height = h;
        return true;
    }

    void upscaleRenderSize(Config* config, UpscaleMode mode, uint32_t& width, uint32_t& height)
    {
        if (mode == UpscaleMode::Supersample)
        {
            parseSupersampling(config->getOption<std::string>("supersampling", "off")).scale(width, height);
            return;
        }
        uint32_t w = 0, h = 0;
        if (!configuredRenderResolution(config, w, h))
        {
            const float scale = std::clamp(config->getOption<float>("renderScale", mode == UpscaleMode::Integer ? 0.5f : 0.75f), 0.25f, 1.0f);
            w                 = uint32_t(std::lround(width * scale));
            h                 = uint32_t(std::lround(height * scale));
        }
        width  = std::clamp<uint32_t>(w, 1, std::max(1u, width));
        height = std::clamp<uint32_t>(h, 1, std::max(1u, height));
    }

    Supersampling upscaledScreen(Config* config)
    {
        Supersampling     screen;
        const UpscaleMode mode = parseUpscaleMode(config->getOption<std::string>("upscale", "off"));
        if (mode == UpscaleMode::Off)
            return screen;
        if (!configuredRenderResolution(config, screen.width, screen.height))
        {
            uint32_t width = 10000, height = 10000;
            upscaleRenderSize(config, mode, width, height);
            screen.factor = width / 10000.0;
        }
        screen.smaller = screen.width || screen.factor < 1.0;
        return screen;
    }

    // ffxFsrPopulateEasuConstants for the whole image
    SpecConstants easuConstants(const ScaledSize& size)
    {
        const float   inW = float(size.width), inH = float(size.height), outW = float(size.shownWidth), outH = float(size.shownHeight);
        SpecConstants constants;
        constants.addFloat(inW / outW);
        constants.addFloat(inH / outH);
        constants.addFloat(0.5f * inW / outW - 0.5f);
        constants.addFloat(0.5f * inH / outH - 0.5f);
        constants.addFloat(1.0f / inW);
        constants.addFloat(1.0f / inH);
        constants.addFloat(1.0f / inW);
        constants.addFloat(-1.0f / inH);
        constants.addFloat(-1.0f / inW);
        constants.addFloat(2.0f / inH);
        constants.addFloat(1.0f / inW);
        constants.addFloat(2.0f / inH);
        constants.addFloat(0.0f / inW);
        constants.addFloat(4.0f / inH);
        return constants;
    }

    SpecConstants easuSharpenConstants(float sharpness, int encoding)
    {
        SpecConstants constants;
        constants.addFloat(sharpness);
        constants.addBool(false);
        constants.addInt(encoding == 1 ? 1 : 0);
        constants.addBool(encoding != 0); // HDR: no highlights brighter than the picture's
        return constants;
    }

    SpecConstants nisScaleConstants(float sharpness, int encoding, const ScaledSize& size)
    {
        SpecConstants constants = nisConstantsFor(sharpness, encoding);
        constants.addFloat(float(size.width));
        constants.addFloat(float(size.height));
        constants.addFloat(float(size.shownWidth));
        constants.addFloat(float(size.shownHeight));
        return constants;
    }

    SpecConstants plainUpscaleConstants(UpscaleMode mode, const ScaledSize& size)
    {
        SpecConstants constants;
        constants.addInt(mode == UpscaleMode::Sharp ? 1 : mode == UpscaleMode::Integer ? 2 : 0);
        constants.addFloat(float(size.width));
        constants.addFloat(float(size.height));
        constants.addFloat(float(size.shownWidth));
        constants.addFloat(float(size.shownHeight));
        return constants;
    }

    std::vector<float> nisFilters()
    {
        std::vector<float> texels;
        for (const auto& row : nisCoefScale)
            texels.insert(texels.end(), row, row + nisFilterWidth);
        for (const auto& row : nisCoefUsm)
            texels.insert(texels.end(), row, row + nisFilterWidth);
        return texels;
    }

    float upscaleSharpness(Config* config, UpscaleMode mode)
    {
        return std::clamp(config->getOption<float>("upscaleSharpness", mode == UpscaleMode::Fsr ? 0.8f : 0.5f), 0.0f, 1.0f);
    }
} // namespace vkPost
