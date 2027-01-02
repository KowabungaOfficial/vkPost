#include "texture_settings.hpp"

#include <algorithm>
#include <cmath>

#include "number_text.hpp"

namespace vkPost
{
    float parseAnisotropy(const std::string& text, std::string* error)
    {
        std::string word = lowerCase(text);
        if (word.size() > 1 && word.back() == 'x')
            word.pop_back();
        for (const char* off : {"", "off", "no", "false", "0", "1"})
            if (word == off)
                return 0.0f;
        for (const char* on : {"on", "yes", "true"})
            if (word == on)
                return 16.0f;
        for (int times : {2, 4, 8, 16})
            if (word == std::to_string(times))
                return float(times);
        if (error)
            *error = "anisotropicFiltering: \"" + text + "\" isn't off, 2, 4, 8 or 16";
        return 0.0f;
    }

    double upscaledTextureScale(Config* config, UpscaleMode mode, uint32_t screenWidth)
    {
        if (mode != UpscaleMode::Fsr && mode != UpscaleMode::Nis && mode != UpscaleMode::Temporal)
            return 1.0;
        uint32_t width = 0, height = 0;
        if (configuredRenderResolution(config, width, height))
            return screenWidth ? std::clamp(double(width) / screenWidth, 0.25, 1.0) : 1.0;
        width = height = 10000;
        upscaleRenderSize(config, mode, width, height);
        return width / 10000.0;
    }

    TextureSettings textureSettings(Config* config, double scale)
    {
        TextureSettings settings;
        settings.anisotropy = parseAnisotropy(config->getOption<std::string>("anisotropicFiltering", "off"));
        const float own     = config->getOption<float>("textureLodBias", 0.0f);
        settings.lodBias    = std::clamp((std::isfinite(own) ? own : 0.0f) + float(std::log2(std::clamp(scale, 0.25, 1.0))), -4.0f, 4.0f);
        if (std::fabs(settings.lodBias) < 0.01f)
            settings.lodBias = 0.0f;
        return settings;
    }
} // namespace vkPost
