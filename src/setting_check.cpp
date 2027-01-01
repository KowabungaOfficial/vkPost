#include "setting_check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

#include "config.hpp"
#include "gamepad_input.hpp"
#include "keyboard_input.hpp"
#include "number_text.hpp"
#include "settings.hpp"
#include "supersampling.hpp"
#include "translations.hpp"

namespace vkPost
{
    namespace
    {
        enum class Kind
        {
            Text, // anything: a file, a folder, a list of names
            Switch,
            Number,
            Words,
            Key,
            Buttons,
            Size, // WIDTHxHEIGHT
            Corner,
            Language,
        };

        struct Known
        {
            Kind                     kind = Kind::Text;
            std::vector<std::string> words; // what it can be
        };

        // the settings that the menu doesn't have (those are in settings.cpp, with their kinds and ranges)
        const std::map<std::string, Known>& knownSettings()
        {
            static const std::map<std::string, Known> known = [] {
                std::map<std::string, Known> all;
                for (const char* key : {"effects", "desktopEffects", "preset", "performanceKeep", "bypassApps", "lutFile", "hudAreas", "hudExceptAreas", "screenProfile",
                                        "screenshotDir", "screenshotAtFrame", "reshadeIncludePath", "reshadeTexturePath", "reshadeDefines", "retroarchLibrary",
                                        "retroarchShaderPath"})
                    all[key] = {Kind::Text, {}};
                for (const char* key : {"enableOnLaunch", "splitViewOnLaunch", "reloadOnConfigChange", "reloadOnShaderChange", "screenshotOriginal", "screenshotHdr",
                                        "screenshotClipboard", "remoteControl", "osd", "osdOnLaunch", "showTimings", "menuBlocksGame", "bypass", "depthCaptureLive",
                                        "depthBeforeClear", "depthInputIsUpsideDown", "depthInputIsReverse", "depthInputIsLogarithmic", "screenProfileCurves", "shaderCache",
                                        "crashGuard"})
                    all[key] = {Kind::Switch, {}};
                for (const char* key : {"osdDuration", "osdScale", "splitPosition", "refreshRate", "bfiFrames", "crtBeamFrames", "crtBeamGamma", "frameGenerationMax",
                                        "depthMultiplier", "depthLinearizationFarPlane"})
                    all[key] = {Kind::Number, {}};
                for (const char* key : {"toggleKey", "reloadKey", "presetKey", "screenshotKey", "splitKey", "timingsKey", "menuKey"})
                    all[key] = {Kind::Key, {}};
                for (const char* key : {"toggleButton", "reloadButton", "presetButton", "screenshotButton", "splitButton", "timingsButton", "menuButton"})
                    all[key] = {Kind::Buttons, {}};
                for (const char* key : {"renderResolution", "outputResolution"})
                    all[key] = {Kind::Size, {}};
                all["osdPosition"]         = {Kind::Corner, {"top-left", "top-right", "bottom-left", "bottom-right"}};
                all["toggleMode"]          = {Kind::Words, {"press", "hold"}};
                all["language"]            = {Kind::Language, {}};
                all["screenshotHdrFormat"] = {Kind::Words, {"avif", "png"}};
                return all;
            }();
            return known;
        }

        bool isNumber(const std::string& text)
        {
            std::istringstream stream(text);
            stream.imbue(std::locale::classic());
            double      value = 0.0;
            std::string rest;
            stream >> value;
            if (stream.fail() || !std::isfinite(value))
                return false;
            stream >> rest;
            return rest.empty() || rest == "f";
        }

        bool isSwitch(const std::string& text)
        {
            const std::string lower = lowerCase(text);
            for (const char* word : {"on", "off", "true", "false", "yes", "no", "1", "0"})
                if (lower == word)
                    return true;
            return false;
        }

        std::string oneOf(const std::vector<std::string>& words)
        {
            std::string text;
            for (size_t i = 0; i < words.size(); i++)
                text += (i == 0 ? "" : i + 1 == words.size() ? " or " : ", ") + words[i];
            return text;
        }

        // how many letters have to be changed, added, left out or swapped with the next one to get from one name to the other
        size_t distance(const std::string& a, const std::string& b)
        {
            std::vector<std::vector<size_t>> d(a.size() + 1, std::vector<size_t>(b.size() + 1));
            for (size_t i = 0; i <= a.size(); i++)
            {
                for (size_t j = 0; j <= b.size(); j++)
                {
                    if (i == 0 || j == 0)
                    {
                        d[i][j] = i + j;
                        continue;
                    }
                    d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
                    if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                        d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
                }
            }
            return d[a.size()][b.size()];
        }

        // the setting that was meant with a name that is none, "" if it isn't like one
        std::string meant(const std::string& name)
        {
            auto plain = [](const std::string& text) {
                std::string letters;
                for (char c : lowerCase(text))
                    if (c != '_' && c != '-')
                        letters += c;
                return letters;
            };
            const std::string letters = plain(name);
            if (letters.size() < 5 || letters.size() > 40)
                return {};
            std::string best;
            size_t      least = letters.size() >= 9 ? 3 : 2; // at most two letters, one of a short name
            for (const auto& known : settingNames())
            {
                const std::string other = plain(known);
                if (other.size() + 2 < letters.size() || letters.size() + 2 < other.size())
                    continue;
                if (const size_t d = distance(letters, other); d < least)
                {
                    least = d;
                    best  = known;
                }
            }
            return best;
        }

        // a shader, a preset or the like: the name is an effect's
        bool isFile(const std::string& value)
        {
            if (value.find('/') != std::string::npos || value.find('@') != std::string::npos)
                return true;
            const std::string lower = lowerCase(value);
            for (const char* ending : {".fx", ".ini", ".slangp", ".glslp", ".cgp", ".cube", ".png"})
            {
                const std::string end = ending;
                if (lower.size() > end.size() && lower.compare(lower.size() - end.size(), end.size(), end) == 0)
                    return true;
            }
            return false;
        }
    } // namespace

    std::vector<std::string> settingNames()
    {
        static const std::vector<std::string> names = [] {
            std::vector<std::string> all = menuSettingNames();
            for (const auto& [key, known] : knownSettings())
                all.push_back(key);
            return all;
        }();
        return names;
    }

    std::string settingProblem(Config* config, const std::string& key, const std::string& value)
    {
        const std::string is = key + " = " + value + ": ";
        // 0,5: a number as it's written in some languages
        const size_t      comma = value.find(',');
        std::string       point = value;
        if (comma != std::string::npos)
            point[comma] = '.';
        const std::string noNumber = is + "not a number" + (comma != std::string::npos && isNumber(point) ? " (" + point + " is)" : std::string());

        const auto known = knownSettings().find(key);
        if (known != knownSettings().end())
        {
            const std::string lower = lowerCase(value);
            switch (known->second.kind)
            {
                case Kind::Text: return {};
                case Kind::Switch: return isSwitch(value) ? std::string() : is + "it is on or off";
                case Kind::Number: return isNumber(value) ? std::string() : noNumber;
                case Kind::Words:
                    return std::find(known->second.words.begin(), known->second.words.end(), lower) != known->second.words.end() ? std::string()
                                                                                                                                 : is + "it is " + oneOf(known->second.words);
                case Kind::Corner:
                    return (lower.find("top") != std::string::npos || lower.find("bottom") != std::string::npos)
                                   && (lower.find("left") != std::string::npos || lower.find("right") != std::string::npos)
                               ? std::string()
                               : is + "it is " + oneOf(known->second.words);
                case Kind::Key:
                {
                    const bool none = lower == "none" || lower == "off";
                    return none || isKeyBinding(value) ? std::string() : is + "no such key (https://github.com/KowabungaOfficial/vkPost#key-names)";
                }
                case Kind::Buttons:
                {
                    const bool none = lower == "none" || lower == "off";
                    return none || isGamepadBinding(value) ? std::string()
                                                           : is + "no such button (A, B, X, Y, LB, RB, LT, RT, Back, Start, Guide, LS, RS, DpadUp, DpadDown, DpadLeft, DpadRight)";
                }
                case Kind::Size:
                {
                    unsigned width = 0, height = 0;
                    char     rest = 0;
                    return std::sscanf(lower.c_str(), "%5ux%5u%c", &width, &height, &rest) == 2 && width > 0 && height > 0 ? std::string() : is + "it is WIDTHxHEIGHT";
                }
                case Kind::Language:
                {
                    const std::string code = lower.substr(0, lower.find_first_of("_-."));
                    const bool        one  = code == "auto" || std::find(languages().begin(), languages().end(), code) != languages().end();
                    return one ? std::string() : is + "it is " + oneOf(languages()) + ", or auto";
                }
            }
            return {};
        }

        Setting setting;
        if (findBuiltinSetting(config, key, setting))
        {
            if (setting.parse(value))
                return {};
            if (key == "supersampling") // (the menu has some of the sizes)
            {
                std::string error;
                parseSupersampling(value, &error);
                return error;
            }
            switch (setting.type)
            {
                case Setting::Type::Bool: return is + "it is on or off";
                case Setting::Type::Choice: return is + "it is " + oneOf(setting.choices);
                default: return noNumber;
            }
        }

        // not one of vkPost's: an effect (with its file), a shader's setting (anything), or a mistake
        if (key.find('.') != std::string::npos || isFile(value))
            return {};
        for (const auto& effect : config->getOption<std::vector<std::string>>("effects", {}))
            if (effect == key)
                return {};
        const std::string other = meant(key);
        return other.empty() ? std::string() : key + " isn't a setting, " + other + " is";
    }
} // namespace vkPost
