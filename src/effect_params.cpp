#include "effect_params.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <stdexcept>

#include "config.hpp"
#include "logger.hpp"
#include "lut_cube.hpp"

#include "stb_image.h"
#include "number_text.hpp"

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
        constants.addFloat(std::clamp(config->getOption<float>("fxaaQualitySubpix", 0.75f), 0.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("fxaaQualityEdgeThreshold", 0.125f), 0.0f, 1.0f));
        constants.addFloat(std::clamp(config->getOption<float>("fxaaQualityEdgeThresholdMin", 0.0312f), 0.0f, 1.0f));
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        constants.addInt(scrgb ? 1 : 0); // colorEncoding
        return constants;
    }

    SpecConstants debandConstants(Config* config, uint32_t width, uint32_t height, bool scrgb, int bits)
    {
        // the options of the old deband (vkBasalt's, Deband.fx 2.0) don't mean anything to the new one
        static bool warned = false;
        for (const char* old : {"debandAvgdiff", "debandMaxdiff", "debandMiddiff"})
        {
            if (config->hasOption(old) && !warned)
            {
                Logger::info(std::string("deband: ") + old + " is an option of the old deband and isn't used anymore, see debandThreshold");
                warned = true;
            }
        }
        SpecConstants constants;
        constants.addFloat(static_cast<float>(width));
        constants.addFloat(static_cast<float>(height));
        constants.addFloat(std::clamp(config->getOption<float>("debandThreshold", 2.0f), 0.0f, 64.0f));
        constants.addFloat(std::clamp(config->getOption<float>("debandWeber", 0.05f), 0.0f, 2.0f));
        constants.addFloat(std::clamp(config->getOption<float>("debandRange", 16.0f), 1.0f, 64.0f));
        constants.addInt(std::clamp(config->getOption<int32_t>("debandIterations", 2), 1, 4));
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
        constants.addFloat(std::clamp(config->getOption<float>("colorTint", 0.0f), -1.0f, 1.0f));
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

    SpecConstants nisConstants(Config* config, int encoding)
    {
        return nisConstantsFor(config->getOption<float>("nisSharpness", 0.5f), encoding);
    }

    SpecConstants nisConstantsFor(float sharpness, int encoding)
    {
        // NVScalerUpdateConfig of NIS_Config.h (NVIDIA Image Scaling SDK v1.0.3)
        sharpness       = std::clamp(sharpness, 0.0f, 1.0f);
        const bool  hdr = encoding != 0;
        const float slider    = sharpness - 0.5f;
        const float maxScale  = slider >= 0.0f ? 1.25f : 1.75f;
        const float minScale  = slider >= 0.0f ? 1.25f : 1.0f;
        const float limitScale = slider >= 0.0f ? 1.25f : 1.0f;

        float detectThres      = 64.0f / 1024.0f;
        float minContrastRatio = 2.0f, maxContrastRatio = 10.0f;
        float sharpStartY = 0.45f, sharpEndY = 0.9f;
        float strengthMin = std::max(0.0f, 0.4f + slider * minScale * 1.2f);
        float strengthMax = 1.6f + slider * maxScale * 1.8f;
        float limitMin    = std::max(0.1f, 0.14f + slider * limitScale * 0.32f);
        float limitMax    = 0.5f + slider * limitScale * 0.6f;
        if (hdr)
        {
            detectThres      = 32.0f / 1024.0f;
            minContrastRatio = 1.5f;
            maxContrastRatio = 5.0f;
            strengthMin      = std::max(0.0f, 0.4f + slider * minScale * 1.1f);
            strengthMax      = 2.2f + slider * maxScale * 1.8f;
            limitMin         = std::max(0.06f, 0.10f + slider * limitScale * 0.28f);
            limitMax         = 0.6f + slider * limitScale * 0.6f;
            sharpStartY      = 0.35f; // PQ
            sharpEndY        = 0.55f;
        }

        SpecConstants constants;
        constants.addFloat(2.0f * 1127.0f / 1024.0f); // kDetectRatio
        constants.addFloat(detectThres);
        constants.addFloat(minContrastRatio);
        constants.addFloat(1.0f / (maxContrastRatio - minContrastRatio)); // kRatioNorm
        constants.addFloat(sharpStartY);
        constants.addFloat(1.0f / (sharpEndY - sharpStartY)); // kSharpScaleY
        constants.addFloat(strengthMin);
        constants.addFloat(strengthMax - strengthMin);
        constants.addFloat(limitMin);
        constants.addFloat(limitMax - limitMin);
        constants.addBool(hdr);       // pqMode
        constants.addInt(encoding == 1 ? 1 : 0); // colorEncoding: scRGB is converted, HDR10 is the signal already
        return constants;
    }

    float screenPeakBrightness(Config* config)
    {
        return std::clamp(config->getOption<float>("hdrScreenPeak", 1000.0f), 100.0f, 10000.0f);
    }

    float screenPaperWhite(Config* config)
    {
        return std::clamp(config->getOption<float>("hdrScreenPaperWhite", 200.0f), 80.0f, 500.0f);
    }

    float autoHdrPaperWhite(Config* config)
    {
        return std::clamp(config->getOption<float>("autoHdrPaperWhite", screenPaperWhite(config)), 80.0f, 500.0f);
    }

    float autoHdrPeak(Config* config)
    {
        return std::clamp(config->getOption<float>("autoHdrPeakBrightness", screenPeakBrightness(config)), autoHdrPaperWhite(config), 10000.0f);
    }

    SpecConstants autoHdrConstants(Config* config, int outputEncoding, bool expand)
    {
        const float paperWhite = autoHdrPaperWhite(config);
        SpecConstants constants;
        constants.addInt(outputEncoding);
        constants.addBool(expand);
        constants.addFloat(autoHdrPeak(config));
        constants.addFloat(paperWhite);
        constants.addFloat(std::clamp(config->getOption<float>("autoHdrHighlights", 2.75f), 1.0f, 8.0f));
        constants.addFloat(std::clamp(config->getOption<float>("autoHdrGamma", 2.2f), 1.8f, 2.6f));
        return constants;
    }

    int parseColorblindType(std::string type)
    {
        type = lowerCase(type);
        // the milder forms (protanomaly, ...) are the same with a lower colorblindStrength
        static const char* const names[][4] = {{"protanopia", "protan", "protanomaly", "0"},
                                               {"deuteranopia", "deutan", "deuteranomaly", "1"},
                                               {"tritanopia", "tritan", "tritanomaly", "2"},
                                               {"achromatopsia", "monochromacy", "grayscale", "3"}};
        for (int i = 0; i < 4; i++)
        {
            for (const char* name : names[i])
            {
                if (type == name)
                    return i;
            }
        }
        return -1;
    }

    SpecConstants hdrToneMapConstants(Config* config, int encoding)
    {
        if (encoding == 0)
        {
            static bool told = false;
            if (!told)
                Logger::info("hdrtonemap: the game isn't HDR, nothing to do (it is for HDR10 and scRGB games)");
            told = true;
        }
        SpecConstants constants;
        const float   gamePeak = std::clamp(config->getOption<float>("hdrGamePeak", 10000.0f), 100.0f, 10000.0f);
        constants.addFloat(std::clamp(config->getOption<float>("hdrPeakBrightness", screenPeakBrightness(config)), 80.0f, 10000.0f));
        constants.addFloat(gamePeak);
        constants.addFloat(std::clamp(config->getOption<float>("hdrBlackLevel", 0.0f), 0.0f, 5.0f));
        constants.addFloat(std::clamp(config->getOption<float>("hdrSaturation", 1.0f), 0.0f, 2.0f));
        constants.addFloat(std::clamp(config->getOption<float>("hdrBrightness", 1.0f), 0.1f, 4.0f));
        constants.addInt(encoding);
        return constants;
    }

    SpecConstants colorblindConstants(Config* config, int encoding)
    {
        SpecConstants constants;
        const std::string typeName = config->getOption<std::string>("colorblindType", "deuteranopia");
        int               type     = parseColorblindType(typeName);
        if (type < 0)
        {
            Logger::warn("unknown colorblindType \"" + typeName + "\", using deuteranopia");
            type = 1;
        }
        std::string mode = config->getOption<std::string>("colorblindMode", "correct");
        mode = lowerCase(mode);
        if (mode != "correct" && mode != "simulate")
            Logger::warn("unknown colorblindMode \"" + mode + "\", using correct");
        if (type == 3 && mode != "simulate")
            Logger::warn("colorblind: achromatopsia can only be simulated (colorblindMode = simulate), there are no colors to move the "
                         "differences to");
        constants.addInt(type);
        constants.addBool(mode == "simulate");
        constants.addFloat(std::clamp(config->getOption<float>("colorblindStrength", 1.0f), 0.0f, 1.0f));
        constants.addInt(encoding); // colorEncoding
        return constants;
    }

    int parseSmaaEdgeDetection(std::string mode)
    {
        mode = lowerCase(mode);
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
        constants.addFloat(std::clamp(config->getOption<float>("smaaThreshold", 0.05f), 0.0f, 0.5f));
        constants.addFloat(std::clamp(config->getOption<float>("smaaDepthThreshold", 0.01f), 0.0f, 1.0f));
        constants.addInt(std::clamp(config->getOption<int32_t>("smaaMaxSearchSteps", 32), 0, 112));
        constants.addInt(std::clamp(config->getOption<int32_t>("smaaMaxSearchStepsDiag", 16), 0, 20));
        constants.addInt(std::clamp(config->getOption<int32_t>("smaaCornerRounding", 25), 0, 100));
        // depth settings
        constants.addInt(config->getOption<bool>("depthInputIsUpsideDown", false) ? 1 : 0);
        constants.addInt(config->getOption<bool>("depthInputIsReverse", false) ? 1 : 0);
        constants.addInt(config->getOption<bool>("depthInputIsLogarithmic", false) ? 1 : 0);
        constants.addFloat(config->getOption<float>("depthMultiplier", 1.0f));
        constants.addFloat(std::max(config->getOption<float>("depthLinearizationFarPlane", 1000.f), 1.0f)); // (the near one is at 1)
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
        constants.addFloat(strength);
        return constants;
    }

    uint16_t halfFloat(float value)
    {
        return toHalf(value);
    }

    LutData loadLutFile(const std::string& lutFile)
    {
        // (reading a named pipe would wait for ever, and some devices never end)
        std::error_code ignored;
        if (std::filesystem::exists(lutFile, ignored) && !std::filesystem::is_regular_file(lutFile, ignored))
            throw std::runtime_error(lutFile + " isn't a file");
        const std::string lowerCaseFile = lowerCase(lutFile);

        LutData lut;
        lut.png = lowerCaseFile.size() < 5 || lowerCaseFile.substr(lowerCaseFile.size() - 5) != ".cube";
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

    LutData loadLut(Config* config)
    {
        std::string lutFile = config->getOption<std::string>("lutFile");
        if (lutFile.empty())
        {
            throw std::runtime_error("the lut effect needs lutFile = /path/to/lut.cube (or a .png) in the config");
        }
        std::string interpolation = config->getOption<std::string>("lutInterpolation", "tetrahedral");
        interpolation = lowerCase(interpolation);
        if (interpolation != "tetrahedral" && interpolation != "trilinear")
        {
            throw std::runtime_error("lutInterpolation is tetrahedral or trilinear, not " + interpolation);
        }
        LutData lut     = loadLutFile(lutFile);
        lut.dither      = config->getOption<bool>("lutDither", true);
        lut.strength    = std::clamp(config->getOption<float>("lutStrength", 1.0f), 0.0f, 1.0f);
        lut.tetrahedral = interpolation == "tetrahedral";
        return lut;
    }
} // namespace vkPost
