#include "settings.hpp"

#include "pixels.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <locale>
#include <sstream>

#include "config.hpp"
#include "effect_params.hpp"
#include "translations.hpp"
#include "supersampling.hpp"
#include "number_text.hpp"

namespace vkPost
{
    namespace
    {
        struct BuiltinOption
        {
            const char*              effect;
            const char*              key;
            Setting::Type            type;
            double                   value; // the default
            double                   min, max, step;
            std::vector<std::string> choices;
        };

        // The options of the built-in effects that can be changed while the game runs, with their defaults (as in
        // effect_params.cpp) and the ranges the menu offers
        const std::vector<BuiltinOption>& builtinOptions()
        {
            using T = Setting::Type;
            static const std::vector<BuiltinOption> options = {
                {"cas", "casSharpness", T::Float, 0.4, 0.0, 3.0, 0.05, {}},
                {"cas", "casDenoise", T::Float, 0.0, 0.0, 1.0, 0.05, {}},
                {"cas", "casAntiHalo", T::Float, 0.0, 0.0, 1.0, 0.05, {}},
                {"cas", "casLumaOnly", T::Bool, 0, 0, 1, 1, {}},
                {"dls", "dlsSharpness", T::Float, 0.5, -1.0, 1.0, 0.05, {}},
                {"dls", "dlsDenoise", T::Float, 0.17, 0.0, 1.0, 0.01, {}},
                {"nis", "nisSharpness", T::Float, 0.5, 0.0, 1.0, 0.05, {}},
                {"fxaa", "fxaaQualitySubpix", T::Float, 0.75, 0.0, 1.0, 0.05, {}},
                {"fxaa", "fxaaQualityEdgeThreshold", T::Float, 0.125, 0.063, 0.333, 0.005, {}},
                {"fxaa", "fxaaQualityEdgeThresholdMin", T::Float, 0.0312, 0.0, 0.0833, 0.001, {}},
                {"smaa", "smaaEdgeDetection", T::Choice, 0, 0, 2, 1, {"luma", "color", "depth"}},
                {"smaa", "smaaThreshold", T::Float, 0.05, 0.0, 0.5, 0.005, {}},
                {"smaa", "smaaDepthThreshold", T::Float, 0.01, 0.0, 0.1, 0.001, {}},
                {"smaa", "smaaMaxSearchSteps", T::Int, 32, 0, 112, 1, {}},
                {"smaa", "smaaMaxSearchStepsDiag", T::Int, 16, 0, 20, 1, {}},
                {"smaa", "smaaCornerRounding", T::Int, 25, 0, 100, 1, {}},
                {"deband", "debandThreshold", T::Float, 2.0, 0.0, 16.0, 0.1, {}},
                {"deband", "debandWeber", T::Float, 0.05, 0.0, 0.5, 0.005, {}},
                {"deband", "debandRange", T::Float, 16.0, 1.0, 64.0, 1.0, {}},
                {"deband", "debandIterations", T::Int, 2, 1, 4, 1, {}},
                {"color", "colorBrightness", T::Float, 0.0, -1.0, 1.0, 0.01, {}},
                {"color", "colorContrast", T::Float, 1.0, 0.0, 2.0, 0.01, {}},
                {"color", "colorGamma", T::Float, 1.0, 0.1, 3.0, 0.01, {}},
                {"color", "colorSaturation", T::Float, 1.0, 0.0, 2.0, 0.01, {}},
                {"color", "colorVibrance", T::Float, 0.0, -1.0, 1.0, 0.01, {}},
                {"color", "colorTemperature", T::Float, 0.0, -1.0, 1.0, 0.01, {}},
                {"color", "colorTint", T::Float, 0.0, -1.0, 1.0, 0.01, {}},
                {"rcas", "rcasSharpness", T::Float, 0.8, 0.0, 1.0, 0.05, {}},
                {"rcas", "rcasDenoise", T::Bool, 0, 0, 1, 1, {}},
                {"grain", "grainIntensity", T::Float, 0.25, 0.0, 1.0, 0.01, {}},
                {"grain", "grainSize", T::Float, 1.5, 1.0, 4.0, 0.1, {}},
                {"grain", "grainColored", T::Bool, 0, 0, 1, 1, {}},
                {"vignette", "vignetteStrength", T::Float, 0.4, 0.0, 1.0, 0.01, {}},
                {"vignette", "vignetteRadius", T::Float, 0.6, 0.0, 1.0, 0.01, {}},
                {"vignette", "vignetteSoftness", T::Float, 0.6, 0.01, 2.0, 0.01, {}},
                {"colorblind", "colorblindType", T::Choice, 1, 0, 3, 1, {"protanopia", "deuteranopia", "tritanopia", "achromatopsia"}},
                {"colorblind", "colorblindMode", T::Choice, 0, 0, 1, 1, {"correct", "simulate"}},
                {"colorblind", "colorblindStrength", T::Float, 1.0, 0.0, 1.0, 0.05, {}},
                {"hdrtonemap", "hdrPeakBrightness", T::Float, 1000.0, 80.0, 10000.0, 50.0, {}},
                {"hdrtonemap", "hdrGamePeak", T::Float, 10000.0, 100.0, 10000.0, 100.0, {}},
                {"hdrtonemap", "hdrBlackLevel", T::Float, 0.0, 0.0, 5.0, 0.01, {}},
                {"hdrtonemap", "hdrSaturation", T::Float, 1.0, 0.0, 2.0, 0.05, {}},
                {"hdrtonemap", "hdrBrightness", T::Float, 1.0, 0.1, 4.0, 0.05, {}},
                {"cmaa2", "cmaa2Quality", T::Choice, 2, 0, 3, 1, {"low", "medium", "high", "ultra"}},
                {"cmaa2", "cmaa2ExtraSharpness", T::Bool, 0, 0, 1, 1, {}},
                {"autohdr", "autoHdrPeakBrightness", T::Float, 1000.0, 200.0, 4000.0, 50.0, {}},
                {"autohdr", "autoHdrPaperWhite", T::Float, 200.0, 80.0, 500.0, 10.0, {}},
                {"autohdr", "autoHdrHighlights", T::Float, 2.75, 1.0, 8.0, 0.25, {}},
                {"autohdr", "autoHdrGamma", T::Float, 2.2, 1.8, 2.6, 0.05, {}},
                {"autohdr", "autoHdrFormat", T::Choice, 0, 0, 1, 1, {"hdr10", "scrgb"}},
                {"taa", "taaBlend", T::Float, 0.85, 0.0, 0.95, 0.01, {}},
                {"taa", "taaMotionEstimation", T::Bool, 1, 0, 1, 1, {}},
                {"taa", "taaSharpen", T::Float, 0.25, 0.0, 1.0, 0.05, {}},
                {"hud", "hudDetect", T::Bool, 1, 0, 1, 1, {}},
                {"hud", "hudSensitivity", T::Float, 0.5, 0.0, 1.0, 0.05, {}},
                {"hud", "hudShow", T::Bool, 0, 0, 1, 1, {}},
                {"oled", "oledDimming", T::Float, 0.4, 0.0, 0.9, 0.05, {}},
                {"oled", "oledDelay", T::Float, 60.0, 5.0, 600.0, 5.0, {}},
                {"oled", "oledShow", T::Bool, 0, 0, 1, 1, {}},
                {"lut", "lutInterpolation", T::Choice, 0, 0, 1, 1, {"tetrahedral", "trilinear"}},
                {"lut", "lutDither", T::Bool, 1, 0, 1, 1, {}},
                {"lut", "lutStrength", T::Float, 1.0, 0.0, 1.0, 0.05, {}},
            };
            return options;
        }

        // vkPost's own options of the menu (generalSettingsGroup), not of an effect
        const std::vector<BuiltinOption>& generalOptions()
        {
            using T = Setting::Type;
            static const std::vector<BuiltinOption> options = {
                {generalSettingsGroup, "fpsLimit", T::Float, 0, 0, 1000, 1, {}},
                {generalSettingsGroup, "fpsLimitMethod", T::Choice, 0, 0, 1, 1, {"late", "early"}},
                {generalSettingsGroup, "fpsLimitBackground", T::Float, 0, 0, 240, 1, {}},
                {generalSettingsGroup, "maxFrameLatency", T::Int, 0, 0, 3, 1, {}},
                {generalSettingsGroup, "performanceTarget", T::Float, 0, 0, 1000, 5, {}},
                {generalSettingsGroup, "depthCapture", T::Bool, 0, 0, 1, 1, {}},
                {generalSettingsGroup, "upscale", T::Choice, 0, 0, 6, 1, {"off", "fsr", "nis", "temporal", "sharp", "integer", "bilinear"}},
                {generalSettingsGroup, "renderScale", T::Float, 0.75, 0.25, 1.0, 0.05, {}},
                {generalSettingsGroup, "upscaleSharpness", T::Float, 0.8, 0.0, 1.0, 0.05, {}},
                {generalSettingsGroup, "anisotropicFiltering", T::Choice, 0, 0, 4, 1, {"off", "2", "4", "8", "16"}},
                {generalSettingsGroup, "textureLodBias", T::Float, 0.0, -3.0, 3.0, 0.1, {}},
                {generalSettingsGroup, "supersampling", T::Choice, 0, 0, 7, 1, {"off", "1.25", "1.5", "1.75", "2", "2.5", "3", "4"}},
                {generalSettingsGroup, "supersamplingSharpness", T::Float, 0.7, 0.0, 1.0, 0.05, {}},
                {generalSettingsGroup, "frameGeneration", T::Choice, 0, 0, 4, 1, {"off", "on", "3", "4", "adaptive"}},
                {generalSettingsGroup, "bfi", T::Bool, 0, 0, 1, 1, {}},
                {generalSettingsGroup, "crtBeam", T::Bool, 0, 0, 1, 1, {}},
                {generalSettingsGroup, "hdrCalibration", T::Choice, 0, 0, 2, 1, {"off", "peak", "paperwhite"}},
                {generalSettingsGroup, "hdrScreenPeak", T::Float, 1000.0, 100.0, 10000.0, 10.0, {}},
                {generalSettingsGroup, "hdrScreenPaperWhite", T::Float, 200.0, 80.0, 500.0, 5.0, {}},
            };
            return options;
        }

        int decimalsFor(double step)
        {
            if (step <= 0.0 || step >= 1.0)
                return step == std::floor(step) && step >= 1.0 ? 0 : 2;
            return std::clamp(static_cast<int>(std::ceil(-std::log10(step) - 1e-9)), 0, 4);
        }

        std::string number(double value)
        {
            return numberText(value, 6);
        }

        // a finite number and nothing after it ("0.5x" isn't one, as in the config)
        bool parseNumber(const std::string& text, double& value)
        {
            std::istringstream stream(text);
            stream.imbue(std::locale::classic());
            stream >> value;
            if (stream.fail() || !std::isfinite(value))
                return false;
            std::string rest;
            stream >> rest;
            return rest.empty() || rest == "f"; // (0.5f, as the effects read it)
        }

        // the other words that an effect takes for one of the menu's choices
        std::string choiceMeant(const std::string& key, const std::string& word)
        {
            static const std::vector<std::array<const char*, 3>> others = {
                {"upscale", "fsr1", "fsr"},          {"upscale", "easu", "fsr"},           {"upscale", "on", "fsr"},
                {"upscale", "taau", "temporal"},     {"upscale", "sharp-bilinear", "sharp"}, {"upscale", "sharpbilinear", "sharp"},
                {"upscale", "int", "integer"},       {"upscale", "nearest", "integer"},    {"upscale", "linear", "bilinear"},
                {"upscale", "false", "off"},         {"upscale", "no", "off"},             {"frameGeneration", "3x", "3"},
                {"frameGeneration", "4x", "4"},      {"frameGeneration", "auto", "adaptive"}, {"smaaEdgeDetection", "colour", "color"},
                {"colorblindType", "protan", "protanopia"}, {"colorblindType", "protanomaly", "protanopia"},
                {"colorblindType", "deutan", "deuteranopia"}, {"colorblindType", "deuteranomaly", "deuteranopia"},
                {"anisotropicFiltering", "2x", "2"}, {"anisotropicFiltering", "4x", "4"}, {"anisotropicFiltering", "8x", "8"},
                {"anisotropicFiltering", "16x", "16"}, {"anisotropicFiltering", "on", "16"}, {"anisotropicFiltering", "no", "off"},
                {"anisotropicFiltering", "false", "off"}, {"anisotropicFiltering", "0", "off"}, {"anisotropicFiltering", "1", "off"},
                {"colorblindType", "tritan", "tritanopia"}, {"colorblindType", "tritanomaly", "tritanopia"},
                {"colorblindType", "monochromacy", "achromatopsia"}, {"colorblindType", "grayscale", "achromatopsia"},
            };
            for (const auto& [setting, other, choice] : others)
                if (key == setting && word == other)
                    return choice;
            return word;
        }

        std::string lower(std::string text)
        {
            text = lowerCase(text);
            return text;
        }
    } // namespace

    std::string formatNumber(double value, double step)
    {
        return numberText(value, decimalsFor(step), std::ios_base::fixed);
    }

    std::string Setting::configValue() const
    {
        std::string text;
        for (int i = 0; i < components && i < static_cast<int>(values.size()); i++)
        {
            if (i > 0)
                text += ",";
            switch (type)
            {
                case Type::Bool: text += values[i] != 0.0 ? "on" : "off"; break;
                case Type::Int: text += std::to_string(static_cast<long long>(std::llround(values[i]))); break;
                case Type::Choice:
                {
                    const long index = std::lround(values[i]);
                    text += choiceByName && index >= 0 && index < static_cast<long>(choices.size()) ? choices[index] : std::to_string(index);
                    break;
                }
                case Type::Float: text += number(values[i]); break;
            }
        }
        return text;
    }

    std::string Setting::shownValue(int component) const
    {
        if (component < 0 || component >= static_cast<int>(values.size()))
            return "";
        const double value = values[component];
        switch (type)
        {
            case Type::Bool: return value != 0.0 ? "on" : "off";
            case Type::Int: return std::to_string(static_cast<long long>(std::llround(value)));
            case Type::Choice:
            {
                const long index = std::lround(value);
                return index >= 0 && index < static_cast<long>(choices.size()) ? choices[index] : std::to_string(index);
            }
            case Type::Float:
            {
                // with more digits if it isn't on the grid of the steps: 0.0312, 59.94
                const std::string shown = formatNumber(value, step);
                const double      grid  = std::pow(10.0, decimalsFor(step));
                return std::fabs(std::round(value * grid) / grid - value) > 1e-5 ? number(value) : shown;
            }
        }
        return "";
    }

    void Setting::nudge(int component, int direction, bool coarse)
    {
        if (component < 0 || component >= static_cast<int>(values.size()) || direction == 0)
            return;
        double& value = values[component];
        switch (type)
        {
            case Type::Bool: value = value != 0.0 ? 0.0 : 1.0; return;
            case Type::Choice:
            {
                // round and round
                const long count = std::max<long>(1, static_cast<long>(choices.size()));
                value            = static_cast<double>(((std::lround(value) + direction) % count + count) % count);
                return;
            }
            case Type::Int:
            case Type::Float:
            {
                const double amount = (step > 0.0 ? step : 0.01) * (coarse ? 10.0 : 1.0) * direction;
                double       next   = value + amount;
                // on the grid of the steps, so that 0.4 + 0.05 is 0.45 and not 0.45000001
                const double grid = step > 0.0 ? step : 0.01;
                next              = std::round(next / grid) * grid;
                if (type == Type::Int)
                    next = std::round(next);
                // (the config can have values that the menu doesn't offer, casSharpness = -0.5: one step down isn't a jump up to 0)
                const double lowest = std::min({min, max, value}), highest = std::max({min, max, value});
                value = std::clamp(next, lowest, highest);
                return;
            }
        }
    }

    bool Setting::parse(const std::string& text)
    {
        std::vector<std::string> parts;
        std::stringstream        stream(text);
        std::string              part;
        while (std::getline(stream, part, ','))
        {
            part.erase(0, part.find_first_not_of(" \t"));
            part.erase(part.find_last_not_of(" \t") + 1);
            parts.push_back(part);
        }
        if (parts.size() != static_cast<size_t>(components))
            return false;
        std::vector<double> parsed;
        for (const auto& p : parts)
        {
            double value = 0.0;
            switch (type)
            {
                case Type::Bool:
                {
                    const std::string l = lower(p);
                    if (l == "on" || l == "true" || l == "yes" || l == "1")
                        value = 1.0;
                    else if (l == "off" || l == "false" || l == "no" || l == "0")
                        value = 0.0;
                    else
                        return false;
                    break;
                }
                case Type::Choice:
                {
                    const std::string word  = choiceByName ? choiceMeant(key, lower(p)) : lower(p);
                    auto              found = std::find_if(choices.begin(), choices.end(), [&](const std::string& c) { return lower(c) == word; });
                    // a choice of off and on (frameGeneration = off, on, 3, ...) also takes true, false and the like
                    const std::string l = lower(p);
                    const bool        onOff =
                        std::find(choices.begin(), choices.end(), "on") != choices.end() && std::find(choices.begin(), choices.end(), "off") != choices.end();
                    if (found == choices.end() && onOff && (l == "true" || l == "yes" || l == "2" || l == "2x"))
                        found = std::find(choices.begin(), choices.end(), "on");
                    else if (found == choices.end() && onOff && (l == "false" || l == "no" || l == "0"))
                        found = std::find(choices.begin(), choices.end(), "off");
                    if (found != choices.end())
                        value = static_cast<double>(found - choices.begin());
                    else if (!parseNumber(p, value) || value < 0 || value >= static_cast<double>(std::max<size_t>(1, choices.size())))
                        return false;
                    break;
                }
                case Type::Int:
                case Type::Float:
                    if (!parseNumber(p, value))
                        return false;
                    if (type == Type::Int)
                        value = std::round(value);
                    break;
            }
            parsed.push_back(value);
        }
        values = parsed;
        return true;
    }

    bool Setting::isDefault() const
    {
        if (defaults.size() != values.size())
            return false;
        for (size_t i = 0; i < values.size(); i++)
        {
            if (std::fabs(values[i] - defaults[i]) > 1e-6 * std::max(1.0, std::fabs(defaults[i])))
                return false;
        }
        return true;
    }

    bool findBuiltinSetting(Config* config, const std::string& key, Setting& setting)
    {
        for (const Setting& s : generalSettings(config))
        {
            if (s.key == key)
            {
                setting = s;
                return true;
            }
        }
        for (const auto& option : builtinOptions())
        {
            if (option.key != key)
                continue;
            for (const Setting& s : builtinSettings(config, option.effect, option.effect))
            {
                if (s.key == key)
                {
                    setting = s;
                    return true;
                }
            }
        }
        return false;
    }

    std::vector<std::string> menuSettingNames()
    {
        std::vector<std::string> names;
        for (const auto* list : {&generalOptions(), &builtinOptions()})
            for (const auto& option : *list)
                names.push_back(option.key);
        return names;
    }

    namespace
    {
        Setting settingOf(Config* config, const std::string& entry, const BuiltinOption& option)
        {
            Setting setting;
            setting.effect       = entry;
            setting.key          = option.key;
            setting.label        = option.key;
            setting.type         = option.type;
            setting.min          = option.min;
            setting.max          = option.max;
            setting.step         = option.step;
            setting.choices      = option.choices;
            setting.choiceByName = true;
            setting.defaults     = {option.value};
            // the HDR effects' brightness is the screen's, from the HDR calibration, unless they have their own
            const std::string key = option.key;
            if (key == "hdrPeakBrightness" || key == "autoHdrPeakBrightness")
                setting.defaults = {double(screenPeakBrightness(config))};
            else if (key == "autoHdrPaperWhite")
                setting.defaults = {double(screenPaperWhite(config))};
            // these depend on the upscaler (effect_upscale.cpp)
            else if (key == "upscaleSharpness" || key == "renderScale")
            {
                const std::string upscaler = choiceMeant("upscale", lower(config->getOption<std::string>("upscale")));
                if (key == "upscaleSharpness" ? upscaler == "nis" || upscaler == "temporal" : upscaler == "integer")
                    setting.defaults = {0.5};
            }
            setting.values       = setting.defaults;
            std::string text = config->getOption<std::string>(option.key);
            if (key == "supersampling") // also takes other numbers and a resolution
                text = supersamplingChoice(text);
            if (config->hasOption(option.key) && !setting.parse(text))
            {
                setting.values = setting.defaults; // an invalid value: the effect uses its default too
            }
            return setting;
        }
    } // namespace

    std::vector<Setting> generalSettings(Config* config)
    {
        std::vector<Setting> settings;
        for (const auto& option : generalOptions())
        {
            Setting setting = settingOf(config, generalSettingsGroup, option);
            // nothing is rebuilt, but for these: the effects are built again (depthCapture: with or without the depth
            // buffer), the others need a new swapchain, which the game is asked for
            static const std::vector<std::string> rebuilt = {"depthCapture", "upscale", "renderScale", "upscaleSharpness", "supersampling",
                                                             "supersamplingSharpness", "frameGeneration", "bfi", "crtBeam"};
            setting.live = std::find(rebuilt.begin(), rebuilt.end(), option.key) == rebuilt.end();
            settings.push_back(std::move(setting));
        }
        return settings;
    }

    std::vector<Setting> builtinSettings(Config* config, const std::string& entry, const std::string& builtin)
    {
        std::vector<Setting> settings;
        for (const auto& option : builtinOptions())
        {
            if (builtin != option.effect)
                continue;
            settings.push_back(settingOf(config, entry, option));
        }
        return settings;
    }

    std::string settingsText(const std::vector<Setting>& settings)
    {
        auto clean = [](std::string text) {
            std::replace_if(text.begin(), text.end(), [](char c) { return c == '\t' || c == '\n' || c == '\r'; }, ' ');
            return text;
        };
        std::string text;
        for (const auto& s : settings)
        {
            const char* type = s.type == Setting::Type::Bool ? "bool" : s.type == Setting::Type::Int ? "int" : s.type == Setting::Type::Choice ? "choice" : "float";
            std::string choices;
            for (const auto& c : s.choices)
                choices += (choices.empty() ? "" : "|") + clean(c);
            text += clean(s.effect) + "\t" + clean(s.key) + "\t" + type + "\t" + std::to_string(s.components) + "\t" + clean(s.configValue()) + "\t"
                    + number(s.min) + "\t" + number(s.max) + "\t" + number(s.step) + "\t" + clean(s.label) + "\t" + choices + "\t"
                    + (s.live ? "live" : "") + "\n";
        }
        return text;
    }

    std::string settingsMenuText(const std::vector<Setting>& settings, size_t selected, const std::string& title,
                                 const std::vector<std::string>& changed, const std::string& status, std::vector<int>* lineRows)
    {
        struct Line
        {
            std::string text;
            bool        selectable;
            int         row = -1;
        };
        std::vector<int> rowsOfLines;
        auto             addLines = [&](const std::string& added, int row) {
            for (char c : added)
                if (c == '\n')
                    rowsOfLines.push_back(row);
        };
        std::vector<Line> lines;
        size_t            labelWidth = 8;
        for (const auto& s : settings)
            labelWidth = std::max(labelWidth, textLength(s.label) + (s.components > 1 ? 4 : 0));
        labelWidth = std::min<size_t>(labelWidth, 34);

        std::string effect;
        size_t      row = 0, selectedLine = 0;
        std::string selectedTooltip;
        for (const auto& s : settings)
        {
            if (selected >= row && selected < row + static_cast<size_t>(s.components))
                selectedTooltip = withoutMarkup(s.tooltip);
            if (s.effect != effect || lines.empty())
            {
                effect = s.effect;
                lines.push_back({std::string(1, TextRed) + withoutMarkup(effect), false}); // the effect's name in red
            }
            const bool isChanged = std::find(changed.begin(), changed.end(), s.key) != changed.end();
            for (int c = 0; c < s.components; c++, row++)
            {
                std::string label = withoutMarkup(s.label);
                if (s.components > 1)
                    label += c < 4 && s.components <= 4 ? std::string(" ") + "xyzw"[c] : " " + std::to_string(c + 1);
                label = fitText(label, labelWidth);
                if (row == selected)
                    selectedLine = lines.size();
                // the selected line on a red strip, with the README's arrow; a changed setting's * in red
                const std::string value = withoutMarkup(s.shownValue(c)) + (isChanged ? std::string(" ") + TextRed + "*" : "");
                lines.push_back({row == selected ? std::string(1, TextSelected) + TextArrow + " " + label + "  " + value : "  " + label + "  " + value,
                                 true,
                                 int(row)});
            }
        }

        std::string text = std::string(1, TextTitle) + withoutMarkup(title);
        rowsOfLines.push_back(-1);
        if (settings.empty())
        {
            text += "\n" + tr("The effects in use have no settings");
            rowsOfLines.push_back(-1);
        }
        else
        {
            // a window of the lines around the selected one
            const size_t window = 18;
            size_t       first  = 0;
            if (lines.size() > window)
                first = std::min(selectedLine > window / 2 ? selectedLine - window / 2 : 0, lines.size() - window);
            const size_t last = std::min(lines.size(), first + window);
            if (first > 0)
            {
                text += std::string("\n") + TextMuted + "  ...";
                rowsOfLines.push_back(-1);
            }
            for (size_t i = first; i < last; i++)
            {
                text += "\n" + lines[i].text;
                rowsOfLines.push_back(lines[i].row);
            }
            if (last < lines.size())
            {
                text += std::string("\n") + TextMuted + "  ...";
                rowsOfLines.push_back(-1);
            }
        }
        if (!selectedTooltip.empty())
        {
            // the selected setting's tooltip, its first two lines of at most 60 characters
            std::string tip, line;
            int         count = 0;
            std::string word;
            std::stringstream words(selectedTooltip);
            while (words >> word && count < 2)
            {
                if (!line.empty() && textLength(line) + 1 + textLength(word) > 60)
                {
                    tip += std::string("\n") + TextMuted + "  " + line;
                    line.clear();
                    count++;
                }
                if (count < 2)
                    line += (line.empty() ? "" : " ") + word;
            }
            if (count < 2 && !line.empty())
                tip += std::string("\n") + TextMuted + "  " + line;
            text += "\n" + tip;
            addLines("\n" + tip, -1);
        }
        // the keys in gray: what's there to read is the settings
        text += std::string("\n\n") + TextMuted + tr("Up/Down: select   Left/Right: change (Shift: x10)") + "\n" + TextMuted
                + tr("PgUp/PgDn: effect   Backspace: default") + "\n" + TextMuted + tr("Mouse: click selects, again +, right click -") + "\n"
                + TextMuted + tr("Enter (or click here): save   menu key: close");
        rowsOfLines.insert(rowsOfLines.end(), {-1, -1, -1, -1, menuSaveLine});
        if (!status.empty())
        {
            // a line each
            std::stringstream statusLines(status);
            std::string       line;
            while (std::getline(statusLines, line))
            {
                text += "\n" + withoutMarkup(line);
                rowsOfLines.push_back(-1);
            }
        }
        if (lineRows)
            *lineRows = std::move(rowsOfLines);
        return text;
    }
} // namespace vkPost
