#include "effect_params.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>

#include "config.hpp"
#include "logger.hpp"
#include "lut_cube.hpp"

#include "stb_image.h"

namespace vkPost
{
    void SpecConstants::addFloat(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        values.push_back(bits);
    }

    void SpecConstants::addInt(int32_t value)
    {
        values.push_back(static_cast<uint32_t>(value));
    }

    void SpecConstants::addBool(bool value)
    {
        values.push_back(value ? 1 : 0);
    }

    SpecConstants casConstants(Config* config, bool hdr)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("casSharpness", 0.4f), -10.0f, 10.0f)); // sharpness
        constants.addFloat(std::clamp(config->getOption<float>("casDenoise", 0.0f), 0.0f, 1.0f));      // denoise
        constants.addBool(config->getOption<bool>("casLumaOnly", false));                              // lumaOnly
        constants.addFloat(std::clamp(config->getOption<float>("casAntiHalo", 0.0f), 0.0f, 1.0f));     // antiHalo
        constants.addBool(hdr);                                                                        // hdr
        if (hdr)
        {
            Logger::debug("cas: float swapchain, values above 1.0 are kept");
        }
        return constants;
    }

    SpecConstants dlsConstants(Config* config, bool hdr)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("dlsSharpness", 0.5f), -1.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("dlsDenoise", 0.17f), 0.0f, 1.0f));
        constants.addBool(hdr);
        return constants;
    }

    SpecConstants fxaaConstants(Config* config, uint32_t width, uint32_t height, bool scrgb)
    {
        SpecConstants constants;
        constants.addFloat(config->getOption<float>("fxaaQualitySubpix", 0.75f));
        constants.addFloat(config->getOption<float>("fxaaQualityEdgeThreshold", 0.125f));
        constants.addFloat(config->getOption<float>("fxaaQualityEdgeThresholdMin", 0.0312f));
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding
        return constants;
    }

    SpecConstants debandConstants(Config* config, uint32_t width, uint32_t height, bool scrgb, int bits)
    {
        SpecConstants constants;
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        constants.addFloat(1.0f / width);
        constants.addFloat(1.0f / height);
        constants.addFloat(config->getOption<float>("debandAvgdiff", 3.4f));
        constants.addFloat(config->getOption<float>("debandMaxdiff", 6.8f));
        constants.addFloat(config->getOption<float>("debandMiddiff", 3.3f));
        constants.addFloat(config->getOption<float>("debandRange", 16.0f));
        constants.addInt(config->getOption<int32_t>("debandIterations", 4));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding
        constants.addInt(bits);          // ditherBits
        return constants;
    }

    SpecConstants colorConstants(Config* config, bool scrgb)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("colorBrightness", 0.0f), -1.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorContrast", 1.0f), 0.0f, 2.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorGamma", 1.0f), 0.1f, 10.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorSaturation", 1.0f), 0.0f, 2.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorVibrance", 0.0f), -1.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorTemperature", 0.0f), -1.0f, 1.0f));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding
        return constants;
    }

    SpecConstants rcasConstants(Config* config, bool scrgb)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("rcasSharpness", 0.8f), 0.0f, 1.0f));
        constants.addBool(config->getOption<bool>("rcasDenoise", false));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding
        return constants;
    }

    SpecConstants grainConstants(Config* config, bool scrgb)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("grainIntensity", 0.25f), 0.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("grainSize", 1.5f), 1.0f, 4.0f));
        constants.addBool(config->getOption<bool>("grainColored", false));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding
        return constants;
    }

    SpecConstants vignetteConstants(Config* config, uint32_t width, uint32_t height, int encoding)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("vignetteStrength", 0.4f), 0.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("vignetteRadius", 0.6f), 0.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("vignetteSoftness", 0.6f), 0.01f, 2.0f));
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        constants.addInt(encoding); // colorEncoding
        return constants;
    }

    int parseSmaaEdgeDetection(std::string mode)
    {
        std::transform(mode.begin(), mode.end(), mode.begin(), [](unsigned char c) { return std::tolower(c); });
        // vkBasalt used names, the first vkPost versions numbers. Accept both.
        if (mode == "luma" || mode == "0")
            return 0;
        if (mode == "color" || mode == "colour" || mode == "1")
            return 1;
        if (mode == "depth" || mode == "2")
            return 2;
        Logger::warn("unknown smaaEdgeDetection \"" + mode + "\", using luma");
        return 0;
    }

    SmaaSettings smaaSettings(Config* config, uint32_t width, uint32_t height, bool depthAvailable, bool scrgb)
    {
        SmaaSettings settings;
        settings.edgeDetection = parseSmaaEdgeDetection(config->getOption<std::string>("smaaEdgeDetection", "luma"));
        if (settings.edgeDetection == 2 && !depthAvailable)
        {
            Logger::warn("smaaEdgeDetection = depth needs depthCapture = on, falling back to luma edge detection");
            settings.edgeDetection = 0;
        }

        SpecConstants& constants = settings.constants;
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        constants.addFloat(1.0f / width);
        constants.addFloat(1.0f / height);
        constants.addFloat(config->getOption<float>("smaaThreshold", 0.05f));
        constants.addFloat(config->getOption<float>("smaaDepthThreshold", 0.01f));
        constants.addInt(config->getOption<int32_t>("smaaMaxSearchSteps", 32));
        constants.addInt(config->getOption<int32_t>("smaaMaxSearchStepsDiag", 16));
        constants.addInt(config->getOption<int32_t>("smaaCornerRounding", 25));
        // depth settings
        constants.addInt(config->getOption<int32_t>("depthInputIsUpsideDown", 0));
        constants.addInt(config->getOption<int32_t>("depthInputIsReverse", 0));
        constants.addInt(config->getOption<int32_t>("depthInputIsLogarithmic", 0));
        constants.addFloat(config->getOption<float>("depthMultiplier", 1.0f));
        constants.addFloat(config->getOption<float>("depthLinearizationFarPlane", 1000.f));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding (14), of the edge detection
        return settings;
    }

    namespace
    {
        // values from 0 to 1 as IEEE half floats, rounded to the nearest
        uint16_t toHalf(float value)
        {
            value = std::clamp(value, 0.0f, 1.0f);
            if (value < 6.103515625e-05f) // below the smallest normal half: 0
                return 0;
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            const uint32_t exponent = ((bits >> 23) & 0xFF) - 127 + 15;
            const uint32_t mantissa = (bits & 0x7FFFFF) + 0x1000; // + half of the dropped part
            if (mantissa & 0x800000)
                return static_cast<uint16_t>((exponent + 1) << 10);
            return static_cast<uint16_t>((exponent << 10) | (mantissa >> 13));
        }
    } // namespace

    SpecConstants LutData::constants(bool scrgb, int bits) const
    {
        SpecConstants constants;
        constants.addInt(size);
        constants.addInt(png ? 1 : 0);
        constants.addInt(scrgb ? 1 : 0);                   // colorEncoding
        constants.addInt(dither && !scrgb ? bits : 0);     // ditherBits: float images have no steps to dither to
        constants.addInt(tetrahedral ? 1 : 0);
        return constants;
    }

    LutData loadLut(Config* config)
    {
        std::string lutFile = config->getOption<std::string>("lutFile");
        if (lutFile.empty())
        {
            throw std::runtime_error("the lut effect needs lutFile = /path/to/lut.cube (or a .png) in the config");
        }
        std::string lowerCaseFile = lutFile;
        std::transform(lowerCaseFile.begin(), lowerCaseFile.end(), lowerCaseFile.begin(), [](unsigned char c) { return std::tolower(c); });

        LutData lut;
        lut.png    = lowerCaseFile.size() < 5 || lowerCaseFile.substr(lowerCaseFile.size() - 5) != ".cube";
        lut.dither = config->getOption<bool>("lutDither", true);
        std::string interpolation = config->getOption<std::string>("lutInterpolation", "tetrahedral");
        std::transform(interpolation.begin(), interpolation.end(), interpolation.begin(), [](unsigned char c) { return std::tolower(c); });
        if (interpolation != "tetrahedral" && interpolation != "trilinear")
        {
            throw std::runtime_error("lutInterpolation is tetrahedral or trilinear, not " + interpolation);
        }
        lut.tetrahedral = interpolation == "tetrahedral";
        if (!lut.png)
        {
            LutCube lutCube(lutFile); // throws on invalid files
            lut.size = lutCube.size;
            lut.rgba.reserve(lutCube.colorCubeFloat.size());
            for (float value : lutCube.colorCubeFloat)
                lut.rgba.push_back(toHalf(value));
            return lut;
        }

        int      channels, width, height;
        stbi_uc* pixels = stbi_load(lutFile.c_str(), &width, &height, &channels, STBI_rgb_alpha);
        if (!pixels)
        {
            throw std::runtime_error("could not load lut image " + lutFile + ": " + stbi_failure_reason());
        }
        if (width != height * height)
        {
            stbi_image_free(pixels);
            throw std::runtime_error("bad lut image " + lutFile + ": the width must be height * height, e.g. 256x16 or 4096x64, but it is "
                                     + std::to_string(width) + "x" + std::to_string(height));
        }
        lut.size = height;
        lut.rgba.reserve(static_cast<size_t>(width) * height * 4);
        for (size_t i = 0; i < static_cast<size_t>(width) * height * 4; i++)
            lut.rgba.push_back(toHalf(pixels[i] / 255.0f));
        stbi_image_free(pixels);
        return lut;
    }
} // namespace vkPost
