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

    SpecConstants fxaaConstants(Config* config, uint32_t width, uint32_t height)
    {
        SpecConstants constants;
        constants.addFloat(config->getOption<float>("fxaaQualitySubpix", 0.75f));
        constants.addFloat(config->getOption<float>("fxaaQualityEdgeThreshold", 0.125f));
        constants.addFloat(config->getOption<float>("fxaaQualityEdgeThresholdMin", 0.0312f));
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        return constants;
    }

    SpecConstants debandConstants(Config* config, uint32_t width, uint32_t height)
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
        return constants;
    }

    SpecConstants colorConstants(Config* config)
    {
        SpecConstants constants;
        constants.addFloat(std::clamp(config->getOption<float>("colorBrightness", 0.0f), -1.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorContrast", 1.0f), 0.0f, 2.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorGamma", 1.0f), 0.1f, 10.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorSaturation", 1.0f), 0.0f, 2.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorVibrance", 0.0f), -1.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("colorTemperature", 0.0f), -1.0f, 1.0f));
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

    SmaaSettings smaaSettings(Config* config, uint32_t width, uint32_t height, bool depthAvailable)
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
        return settings;
    }

    SpecConstants LutData::constants() const
    {
        SpecConstants constants;
        constants.addInt(size);
        constants.addInt(png ? 1 : 0);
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
        lut.png = lowerCaseFile.size() < 5 || lowerCaseFile.substr(lowerCaseFile.size() - 5) != ".cube";
        if (!lut.png)
        {
            LutCube lutCube(lutFile); // throws on invalid files
            lut.size = lutCube.size;
            lut.rgba = std::move(lutCube.colorCube);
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
        lut.rgba.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
        stbi_image_free(pixels);
        return lut;
    }
} // namespace vkPost
