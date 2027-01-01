#include "reshade_common.hpp"
#include "builtin_fx.hpp"
#include "settings.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <map>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <list>
#include <locale>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>

#include "config.hpp"
#include "logger.hpp"
#include "reshade_preset.hpp"

#include "reshade/effect_preprocessor.hpp"

#include "stb_image.h"
#include "stb_image_dds.h"
#include "image_resize.h"
#include "number_text.hpp"

namespace vkPost
{
    namespace
    {
        // true, 1, on and yes in any case, like Config::getOption<bool>
        // a number for a shader: 0.5, also 0.5f, and switches as in the rest of the config (on, off, ...); nothing if it is
        // something else
        std::optional<double> uniformNumber(const std::string& text)
        {
            const std::string lower = lowerCase(text);
            if (lower == "on" || lower == "true" || lower == "yes")
                return 1.0;
            if (lower == "off" || lower == "false" || lower == "no")
                return 0.0;
            std::istringstream stream(text);
            stream.imbue(std::locale::classic());
            double      value = 0.0;
            std::string rest;
            stream >> value;
            if (stream.fail() || !std::isfinite(static_cast<float>(value)))
                return std::nullopt;
            stream >> rest;
            return rest.empty() || rest == "f" ? std::optional(value) : std::nullopt;
        }

        // the index-th comma separated value of a setting, without surrounding spaces
        std::optional<std::string> specConstantComponent(const std::string& value, uint32_t index)
        {
            if (value.empty())
            {
                return std::nullopt;
            }
            std::istringstream stream(value);
            std::string        item;
            for (uint32_t i = 0; std::getline(stream, item, ','); i++)
            {
                if (i == index)
                {
                    const size_t first = item.find_first_not_of(" \t");
                    const size_t last  = item.find_last_not_of(" \t");
                    if (first == std::string::npos)
                    {
                        return std::nullopt;
                    }
                    return item.substr(first, last - first + 1);
                }
            }
            return std::nullopt;
        }

        // "a:b/**" -> a, b and every folder below b (like ReShade's search paths ending in **)
        std::vector<std::filesystem::path> expandSearchPaths(const std::string& value)
        {
            std::vector<std::filesystem::path> paths;
            std::stringstream                  stream(value);
            std::string                        entry;
            while (std::getline(stream, entry, ':'))
            {
                if (entry.empty())
                    continue;
                bool recursive = entry.size() >= 2 && entry.compare(entry.size() - 2, 2, "**") == 0;
                if (recursive)
                {
                    entry.erase(entry.size() - 2);
                    while (entry.size() > 1 && entry.back() == '/')
                        entry.pop_back();
                }
                std::error_code error;
                if (!std::filesystem::is_directory(entry, error))
                {
                    Logger::warn("ReShade search path " + entry + " is not a folder");
                    continue;
                }
                paths.push_back(entry);
                if (recursive)
                {
                    // bounded, a search path like ~/** must not hang the game
                    size_t count = 0;
                    for (auto it =
                             std::filesystem::recursive_directory_iterator(entry, std::filesystem::directory_options::skip_permission_denied, error);
                         !error && it != std::filesystem::recursive_directory_iterator() && count < 2000;
                         it.increment(error), count++)
                    {
                        if (it->is_directory(error))
                            paths.push_back(it->path());
                    }
                }
            }
            return paths;
        }

        // the shader collections `vkpost shaders` downloads: <data folder>/vkPost/shaders/<collection>/{Shaders,Textures}
        std::vector<std::filesystem::path> downloadedShaderPaths(const char* kind)
        {
            std::vector<std::filesystem::path> paths;
            std::error_code                    error;
            std::vector<std::filesystem::path> collections;
            std::set<std::string>              names; // (the same folder may be there twice in a Flatpak app)
            for (const std::string& data : userDataDirectories())
            {
                if (!std::filesystem::is_directory(data + "/vkPost/shaders", error))
                    continue;
                for (const auto& entry : std::filesystem::directory_iterator(data + "/vkPost/shaders", error))
                {
                    // folders starting with "." are downloads in progress and old versions being replaced
                    const std::string name = entry.path().filename().string();
                    if (entry.is_directory(error) && name.front() != '.' && names.insert(name).second)
                        collections.push_back(entry.path());
                }
            }
            std::sort(collections.begin(), collections.end()); // the same order every time
            for (const auto& collection : collections)
            {
                if (std::filesystem::is_directory(collection / kind, error))
                {
                    auto found = expandSearchPaths((collection / kind).string() + "/**");
                    paths.insert(paths.end(), found.begin(), found.end());
                }
            }
            return paths;
        }

        // the folders a shader file named without a full path is searched in: reshadeIncludePath, next to the preset
        // it is from (also in the Shaders folders a ReShade installation in a game folder has), the downloaded shaders
        std::vector<std::filesystem::path> shaderSearchPaths(Config* config, const std::string& presetPath)
        {
            std::vector<std::filesystem::path> paths = expandSearchPaths(config->getOption<std::string>("reshadeIncludePath"));
            if (!presetPath.empty())
            {
                const std::filesystem::path dir = std::filesystem::path(presetPath).parent_path();
                paths.push_back(dir.empty() ? std::filesystem::path(".") : dir);
                for (const char* sub : {"reshade-shaders/Shaders", "Shaders"})
                {
                    std::error_code error;
                    if (std::filesystem::is_directory(dir / sub, error))
                    {
                        auto found = expandSearchPaths((dir / sub).string() + "/**");
                        paths.insert(paths.end(), found.begin(), found.end());
                    }
                }
            }
            auto downloaded = downloadedShaderPaths("Shaders");
            paths.insert(paths.end(), downloaded.begin(), downloaded.end());
            return paths;
        }

        // a shader file given by the user: an existing path as it is, else searched for by its name
        std::string findShaderFile(Config* config, const std::string& file, const std::string& presetPath, const std::string& effectName)
        {
            std::error_code error;
            if (std::filesystem::is_regular_file(file, error))
            {
                return file;
            }
            if (std::filesystem::path(file).is_absolute())
            {
                throw std::runtime_error("shader file " + file + " of effect " + effectName + " doesn't exist");
            }
            for (const auto& dir : shaderSearchPaths(config, presetPath))
            {
                if (std::filesystem::is_regular_file(dir / file, error))
                {
                    return (dir / file).string();
                }
            }
            throw std::runtime_error("shader file " + file + " of effect " + effectName
                                     + " not found; set reshadeIncludePath to its folder, give its full path, or get shaders with `vkpost shaders install`");
        }

        // a ReShade 3 preset names techniques without their file: the file of the preset's sections (or <name>.fx) that
        // has "technique <name>"
        std::string findTechniqueFile(Config* config, const ReshadePreset& preset, const std::string& technique)
        {
            std::vector<std::string> candidates;
            for (const auto& [section, values] : preset.settings)
                candidates.push_back(section);
            for (const auto& [section, values] : preset.fileDefinitions)
                candidates.push_back(section);
            candidates.push_back(technique + ".fx");
            for (const auto& candidate : candidates)
            {
                std::string path;
                try
                {
                    path = findShaderFile(config, candidate, preset.path, technique);
                }
                catch (const std::exception&)
                {
                    continue;
                }
                std::ifstream     stream(path);
                std::stringstream text;
                text << stream.rdbuf();
                const std::string content = text.str();
                for (size_t at = content.find("technique"); at != std::string::npos; at = content.find("technique", at + 1))
                {
                    size_t name = content.find_first_not_of(" \t\r\n", at + 9);
                    if (name != std::string::npos && name > at + 9 && content.compare(name, technique.size(), technique) == 0)
                    {
                        const size_t end = name + technique.size();
                        if (end == content.size() || !(std::isalnum(static_cast<unsigned char>(content[end])) || content[end] == '_'))
                            return candidate;
                    }
                }
            }
            return {};
        }

        // "Technique@File.fx" -> (Technique, File.fx); a plain path -> ("", path). A path with a / before the @ is a path.
        std::pair<std::string, std::string> splitTechnique(const std::string& value)
        {
            const size_t at = value.find('@');
            if (at == std::string::npos || value.find('/') < at)
                return {std::string(), value};
            return {value.substr(0, at), value.substr(at + 1)};
        }

        // the shader's folder and the folders above it, so that e.g. Shaders/SweetFX/SMAA.fx finds Shaders/ReShade.fxh
        std::vector<std::filesystem::path> shaderAncestors(const std::filesystem::path& shaderFile, int levels)
        {
            std::vector<std::filesystem::path> paths;
            std::filesystem::path              dir = shaderFile.parent_path();
            for (int i = 0; i < levels && !dir.empty(); i++)
            {
                paths.push_back(dir);
                if (dir == dir.parent_path())
                    break;
                dir = dir.parent_path();
            }
            return paths;
        }
    } // namespace

    const char* builtinReshadeSource(const std::string& builtinName)
    {
        for (const auto& file : builtinfx::files)
        {
            if (builtinName == file.effect)
                return file.source;
        }
        return nullptr;
    }

    void limitMipLevels(reshadefx::effect::effect_module& module)
    {
        for (auto& texture : module.textures)
        {
            uint32_t levels = 1;
            for (uint32_t size = std::max({texture.width, uint32_t(texture.height), uint32_t(texture.depth)}); size > 1; size /= 2)
                levels++;
            texture.levels = std::min<decltype(texture.levels)>(texture.levels, levels);
        }
    }

    std::string frameGenerationEffectName(uint32_t k, uint32_t n, bool hud)
    {
        return frameGenerationEffect + ":" + std::to_string(k) + ":" + std::to_string(n) + (hud ? ":hud" : "");
    }

    std::string temporalUpscaleEffectName(uint32_t inputWidth, uint32_t inputHeight, int sharpness, bool hud)
    {
        return temporalUpscaleEffect + ":" + std::to_string(inputWidth) + ":" + std::to_string(inputHeight) + ":" + std::to_string(sharpness)
               + (hud ? ":hud" : "");
    }

    std::vector<PictureArea> parsePictureAreas(const std::string& text, std::string* errors)
    {
        std::vector<PictureArea> areas;
        std::stringstream        list(text);
        for (std::string item; std::getline(list, item, ':');)
        {
            item.erase(std::remove_if(item.begin(), item.end(), [](char c) { return isBlank(c); }), item.end());
            if (item.empty())
                continue;
            std::vector<double> numbers;
            bool                valid = true;
            std::stringstream   parts(item + ",");
            for (std::string part; std::getline(parts, part, ',');)
            {
                std::istringstream number(part);
                number.imbue(std::locale::classic());
                double value = 0.0;
                number >> value;
                valid = valid && !number.fail() && number.eof() && std::isfinite(value);
                numbers.push_back(value);
            }
            // at most as many as the shader looks through without costing much
            if (!valid || numbers.size() != 4 || numbers[2] <= 0.0 || numbers[3] <= 0.0 || areas.size() >= 16)
            {
                if (errors)
                    *errors += (errors->empty() ? "" : ", ") + item;
                continue;
            }
            auto part = [](double percent) { return static_cast<float>(std::clamp(percent / 100.0, 0.0, 1.0)); };
            areas.push_back({part(numbers[0]), part(numbers[1]), part(numbers[0] + numbers[2]), part(numbers[1] + numbers[3])});
        }
        return areas;
    }

    namespace
    {
        // vkpost_framegen:1:3 -> {"1", "3"}; nothing if the name isn't of that internal effect
        std::vector<std::string> internalEffectArguments(const std::string& effectName, const std::string& internal)
        {
            std::vector<std::string> arguments;
            if (effectName.rfind(internal + ":", 0) != 0)
                return arguments;
            std::stringstream stream(effectName.substr(internal.size() + 1));
            for (std::string part; std::getline(stream, part, ':');)
                arguments.push_back(part);
            return arguments;
        }
    } // namespace

    namespace
    {
        // What the config says an effect is: Vibrance = /path/Vibrance.fx. Nothing if Vibrance is a number there: the shader's
        // setting of that name, and effects = Vibrance is the Vibrance.fx of the shader folders
        std::string effectDefinition(Config* config, const std::string& effectName)
        {
            std::string value = config->getOption<std::string>(effectName);
            const auto  first = specConstantComponent(value, 0);
            return first && uniformNumber(*first) ? std::string() : value;
        }
    } // namespace

    ReshadeEffectSource resolveReshadeEffect(Config* config, const std::string& effectName)
    {
        ReshadeEffectSource source;
        // frame generation's and temporal upscaling's passes (not effects of the chain)
        const bool framegen = effectName == frameGenerationEffect || !internalEffectArguments(effectName, frameGenerationEffect).empty();
        const bool temporal = !internalEffectArguments(effectName, temporalUpscaleEffect).empty();
        if (framegen || temporal)
        {
            for (const auto& file : builtinfx::files)
            {
                if (std::string(file.effect) == (framegen ? "framegen" : "temporalupscale"))
                {
                    source.shaderFile = std::string("vkPost/") + file.name;
                    source.embedded   = file.source;
                    return source;
                }
            }
        }
        // a built-in effect written in ReShade FX, unless the name is set to a shader of the config
        const std::string builtin = builtinEffectName(config, effectName);
        for (const auto& file : builtinfx::files)
        {
            if (!builtin.empty() && builtin == file.effect)
            {
                source.shaderFile = std::string("vkPost/") + file.name;
                source.embedded   = file.source;
                return source;
            }
        }
        // one technique of a preset: <preset effect>/<Technique>@<File.fx>
        const size_t slash = effectName.find('/');
        if (slash != std::string::npos)
        {
            const std::string presetName = effectName.substr(0, slash);
            const std::string presetPath = config->getOption<std::string>(presetName);
            if (!isReshadePresetFile(presetPath))
            {
                throw std::runtime_error("unknown effect \"" + effectName + "\": " + presetName + " isn't set to a ReShade preset (.ini)");
            }
            source.preset           = loadReshadePreset(presetPath);
            auto [technique, file]  = splitTechnique(effectName.substr(slash + 1));
            if (file.empty() || technique.empty())
            {
                // ReShade 3: the technique alone
                technique = effectName.substr(slash + 1);
                file      = findTechniqueFile(config, *source.preset, technique);
                if (file.empty())
                {
                    throw std::runtime_error("no shader file of the preset " + presetPath + " has the technique " + technique);
                }
            }
            source.technique  = technique;
            source.presetFile = file;
            source.shaderFile = findShaderFile(config, file, presetPath, effectName);
            return source;
        }

        const std::string value = effectDefinition(config, effectName);
        if (value.empty())
        {
            // the name of a shader that is there
            if (effectName.find('/') == std::string::npos)
            {
                const bool isFile = effectName.size() > 3 && lowerCase(effectName.substr(effectName.size() - 3)) == ".fx";
                for (const auto& installed : installedReshadeShaders(config))
                {
                    if (lowerCase(installed) != lowerCase(effectName) + (isFile ? "" : ".fx"))
                        continue;
                    source.shaderFile = findShaderFile(config, installed, {}, effectName);
                    return source;
                }
            }
            throw std::runtime_error("unknown effect \"" + effectName + "\": it is not a built-in effect and no shader file is set for it (add "
                                     + effectName + " = /path/to/Shader.fx to the config)");
        }
        if (isReshadePresetFile(value))
        {
            // the preset itself: expandReshadePresets replaces it with its techniques, unless it couldn't be read
            (void) loadReshadePreset(value);
            throw std::runtime_error("the ReShade preset " + value + " has no techniques that are on");
        }
        auto [technique, file] = splitTechnique(value);
        source.technique       = technique;
        source.shaderFile      = findShaderFile(config, file, {}, effectName);
        return source;
    }

    std::vector<std::string> installedReshadeShaders(Config* config)
    {
        std::set<std::string> names;
        std::error_code       error;
        for (const auto& dir : shaderSearchPaths(config, ""))
        {
            for (const auto& entry : std::filesystem::directory_iterator(dir, error))
            {
                const std::string name = entry.path().filename().string();
                if (name.size() > 3 && name.compare(name.size() - 3, 3, ".fx") == 0 && entry.is_regular_file(error))
                    names.insert(name);
            }
        }
        std::vector<std::string> sorted(names.begin(), names.end());
        // case-insensitive order, as people look for them
        std::sort(sorted.begin(), sorted.end(), [](const std::string& a, const std::string& b) {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
                return lowerCase(x) < lowerCase(y);
            });
        });
        return sorted;
    }

    std::vector<std::string> expandReshadePresets(Config* config, const std::vector<std::string>& effects)
    {
        std::vector<std::string> result;
        for (const auto& name : effects)
        {
            const std::string value = name.find('/') == std::string::npos ? config->getOption<std::string>(name) : std::string();
            if (!isReshadePresetFile(value))
            {
                result.push_back(name);
                continue;
            }
            config->watchFile(value);
            std::shared_ptr<const ReshadePreset> preset;
            try
            {
                preset = loadReshadePreset(value);
            }
            catch (const std::exception&)
            {
                result.push_back(name); // loading the effect reports the error
                continue;
            }
            if (preset->techniques.empty())
            {
                result.push_back(name);
                continue;
            }
            for (const auto& technique : preset->techniques)
            {
                result.push_back(name + "/" + technique.name + (technique.file.empty() ? "" : "@" + technique.file));
            }
        }
        return result;
    }

    std::string reshadeShaderFile(Config* config, const std::string& effectName)
    {
        return resolveReshadeEffect(config, effectName).shaderFile;
    }

    size_t reshadeTechniqueIndex(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName)
    {
        const ReshadeEffectSource source = resolveReshadeEffect(config, effectName);
        std::string               names;
        for (const auto& technique : module.techniques)
            names += (names.empty() ? "" : ", ") + technique.name;
        if (source.technique.empty())
        {
            // the first technique the user could turn on in ReShade: hidden ones only prepare data for the others
            size_t first   = 0;
            size_t visible = 0;
            for (size_t i = module.techniques.size(); i-- > 0;)
            {
                if (!reshadeAnnotationTrue(module.techniques[i].annotations, "hidden"))
                {
                    first = i;
                    visible++;
                }
            }
            if (visible > 1)
            {
                Logger::info(source.shaderFile + " has the techniques " + names + "; running " + module.techniques[first].name
                             + ", choose another with " + effectName + " = <Technique>@" + std::filesystem::path(source.shaderFile).filename().string());
            }
            return first;
        }
        for (size_t i = 0; i < module.techniques.size(); i++)
        {
            if (module.techniques[i].name == source.technique)
                return i;
        }
        throw std::runtime_error("technique " + source.technique + " not found in " + source.shaderFile + " (it has " + names + ")");
    }

    bool reshadeAnnotationTrue(const std::vector<reshadefx::effect::annotation>& annotations, const std::string& name)
    {
        for (const auto& annotation : annotations)
        {
            if (annotation.name != name)
                continue;
            if (annotation.type.is_floating_point())
                return annotation.value.as_float[0] != 0.0f;
            return annotation.value.as_uint[0] != 0;
        }
        return false;
    }

    bool spirvEntryPointDiscards(const std::vector<uint32_t>& code, const std::string& entryPoint)
    {
        std::map<uint32_t, std::vector<uint32_t>> calls;     // function -> functions it calls
        std::map<uint32_t, bool>                  discards;  // function -> contains a discard
        uint32_t                                  entry   = 0;
        uint32_t                                  current = 0;
        for (size_t i = 5; i < code.size();)
        {
            const uint32_t opcode    = code[i] & 0xFFFF;
            const uint32_t wordCount = code[i] >> 16;
            if (wordCount == 0 || i + wordCount > code.size())
                break;
            switch (opcode)
            {
                case 15: // OpEntryPoint: execution model, function, name
                    if (wordCount > 3)
                    {
                        const char*  name   = reinterpret_cast<const char*>(&code[i + 3]);
                        const size_t length = strnlen(name, (wordCount - 3) * sizeof(uint32_t));
                        if (std::string(name, length) == entryPoint)
                            entry = code[i + 2];
                    }
                    break;
                case 54: // OpFunction: result type, result
                    current = wordCount > 2 ? code[i + 2] : 0;
                    break;
                case 56: // OpFunctionEnd
                    current = 0;
                    break;
                case 57: // OpFunctionCall: result type, result, function
                    if (current && wordCount > 3)
                        calls[current].push_back(code[i + 3]);
                    break;
                case 252:  // OpKill
                case 4416: // OpTerminateInvocation
                case 5380: // OpDemoteToHelperInvocation
                    if (current)
                        discards[current] = true;
                    break;
                default: break;
            }
            i += wordCount;
        }
        std::vector<uint32_t> todo = {entry};
        std::set<uint32_t>    seen;
        while (entry && !todo.empty())
        {
            const uint32_t function = todo.back();
            todo.pop_back();
            if (!seen.insert(function).second)
                continue;
            if (discards[function])
                return true;
            for (uint32_t callee : calls[function])
                todo.push_back(callee);
        }
        return false;
    }

    ReshadePassList reshadePassList(const reshadefx::effect::effect_module& module, size_t technique)
    {
        ReshadePassList                             list;
        std::vector<const reshadefx::effect::pass*> setup;
        for (size_t t = 0; t < module.techniques.size(); t++)
        {
            const auto& current = module.techniques[t];
            const bool  chosen  = t == technique;
            if (!chosen && !(reshadeAnnotationTrue(current.annotations, "hidden") && reshadeAnnotationTrue(current.annotations, "enabled")))
                continue;
            bool writesBackBuffer = false;
            for (const auto& pass : current.passes)
                writesBackBuffer |= pass.cs_entry_point.empty() && pass.render_target_names[0].empty();
            const bool once = !chosen && !writesBackBuffer
                              && std::any_of(current.annotations.begin(), current.annotations.end(), [](const auto& a) { return a.name == "timeout"; });
            for (const auto& pass : current.passes)
                (once ? setup : list.passes).push_back(&pass);
            list.techniques.push_back(current.name + (once ? " (once)" : ""));
        }
        list.setupCount = setup.size();
        list.passes.insert(list.passes.begin(), setup.begin(), setup.end());
        return list;
    }

    void preprocessReshadeShader(reshadefx::preprocessor& preprocessor, Config* config, const std::string& effectName, const ReshadeTarget& target)
    {
        const ReshadeEffectSource source     = resolveReshadeEffect(config, effectName);
        const std::string&        shaderFile = source.shaderFile;

        preprocessor.add_macro_definition("__RESHADE__", std::to_string(INT_MAX));
        preprocessor.add_macro_definition("__RESHADE_PERFORMANCE_MODE__", "1");
        preprocessor.add_macro_definition("__RENDERER__", target.renderer);
        preprocessor.add_macro_definition("__VKPOST__", "1");

        preprocessor.add_macro_definition("BUFFER_WIDTH", std::to_string(target.width));
        preprocessor.add_macro_definition("BUFFER_HEIGHT", std::to_string(target.height));
        preprocessor.add_macro_definition("BUFFER_RCP_WIDTH", "(1.0 / BUFFER_WIDTH)");
        preprocessor.add_macro_definition("BUFFER_RCP_HEIGHT", "(1.0 / BUFFER_HEIGHT)");
        // macros of ReShade 5 and newer, many shaders (e.g. Deband.fx) need them
        preprocessor.add_macro_definition("BUFFER_COLOR_DEPTH", target.bitDepth);
        preprocessor.add_macro_definition("BUFFER_COLOR_BIT_DEPTH", target.bitDepth);
        preprocessor.add_macro_definition("BUFFER_COLOR_SPACE", target.colorSpace);
        preprocessor.add_macro_definition("BUFFER_COLOR_FORMAT", target.colorFormat);

        preprocessor.add_macro_definition("__VENDOR__", std::to_string(target.vendor));
        preprocessor.add_macro_definition("__DEVICE__", std::to_string(target.device));
        preprocessor.add_macro_definition("__APPLICATION__", "0");

        // the same compatibility macros for shaders written for older ReShade versions as ReShade itself adds
        preprocessor.append_string("#define tex2Doffset(s, coords, offset) tex2D(s, coords, offset)\n"
                                   "#define tex2Dlodoffset(s, coords, offset) tex2Dlod(s, coords, offset)\n"
                                   "#define tex2Dgather(s, t, c) tex2Dgather##c(s, t)\n"
                                   "#define tex2Dgatheroffset(s, t, o, c) tex2Dgather##c(s, t, o)\n"
                                   "#define tex2Dgather0 tex2DgatherR\n"
                                   "#define tex2Dgather1 tex2DgatherG\n"
                                   "#define tex2Dgather2 tex2DgatherB\n"
                                   "#define tex2Dgather3 tex2DgatherA\n");
        // preprocessor definitions like ReShade's: of the config (reshadeDefines = NAME=VALUE,...), of the preset and of
        // the preset's section of this effect file; shaders define their defaults with #ifndef
        auto definitions = parseReshadeDefinitions(config->getOption<std::string>("reshadeDefines"));
        // the internal effects' arguments, from their names
        const auto framegenArguments = internalEffectArguments(effectName, frameGenerationEffect);
        if (framegenArguments.size() >= 2)
            definitions.push_back({"VKPOST_FG_PHASE", "(" + framegenArguments[0] + ".0 / " + framegenArguments[1] + ".0)"});
        const auto temporalArguments = internalEffectArguments(effectName, temporalUpscaleEffect);
        if (framegenArguments.size() == 3 || temporalArguments.size() == 4)
            definitions.push_back({"VKPOST_HUD_MASK", "1"});
        if (temporalArguments.size() >= 3)
        {
            definitions.push_back({"VKPOST_INPUT_WIDTH", temporalArguments[0]});
            definitions.push_back({"VKPOST_INPUT_HEIGHT", temporalArguments[1]});
            definitions.push_back({"VKPOST_SHARPNESS", temporalArguments[2]});
        }
        if (source.embedded && builtinEffectName(config, effectName) == "hud")
        {
            definitions.push_back({"VKPOST_HUD_ALPHA", target.hudAlpha ? "1" : "0"});
            for (const auto& [option, macro] : {std::pair("hudAreas", "VKPOST_HUD_AREA"), std::pair("hudExceptAreas", "VKPOST_HUD_EXCEPT")})
            {
                std::string errors;
                const auto  areas = parsePictureAreas(config->getOption<std::string>(option), &errors);
                if (!errors.empty())
                    Logger::warn(std::string(option) + ": not an area (x,y,width,height in percent, at most 16 of them): " + errors);
                if (areas.empty())
                    continue;
                std::ostringstream list;
                list.imbue(std::locale::classic());
                list << std::fixed << std::setprecision(5);
                for (const auto& area : areas)
                    list << (list.tellp() > 0 ? ", " : "") << "float4(" << area.left << ", " << area.top << ", " << area.right << ", " << area.bottom << ")";
                definitions.push_back({std::string(macro) + "S", list.str()});
                definitions.push_back({std::string(macro) + "_COUNT", std::to_string(areas.size())});
            }
        }
        if (source.preset)
        {
            auto presetDefinitions = source.preset->definitionsFor(source.presetFile);
            definitions.insert(definitions.end(), presetDefinitions.begin(), presetDefinitions.end());
        }
        for (const auto& [name, value] : definitions)
        {
            preprocessor.add_macro_definition(name, value);
        }

        // includes are searched in reshadeIncludePath (several paths separated by :, ** for subfolders),
        // then next to the shader and in the folders above it, where ReShade.fxh usually is, then in the downloaded shaders
        for (const auto& dir : expandSearchPaths(config->getOption<std::string>("reshadeIncludePath")))
        {
            preprocessor.add_include_path(dir);
        }
        if (source.embedded)
        {
            // a built-in effect: everything is in its source
            if (!preprocessor.append_string(source.embedded, shaderFile))
                throw std::runtime_error("failed to preprocess the built-in effect " + effectName + ":\n" + preprocessor.errors());
            return;
        }
        for (const auto& dir : shaderAncestors(shaderFile, 3))
        {
            preprocessor.add_include_path(dir);
        }
        for (const auto& dir : downloadedShaderPaths("Shaders"))
        {
            preprocessor.add_include_path(dir);
        }
        // hot reload: the shader file and every file it includes are watched, saving one of them rebuilds the effects
        // (also after an error, so that fixing it works the same way)
        auto watchShaderFiles = [&] {
            if (!config->getOption<bool>("reloadOnShaderChange", true))
                return;
            std::error_code ignored;
            if (std::filesystem::is_regular_file(shaderFile, ignored))
                config->watchFile(shaderFile);
            for (const auto& included : preprocessor.included_files())
                config->watchFile(included.string());
        };
        if (!preprocessor.append_file(shaderFile))
        {
            watchShaderFiles();
            std::string errors = preprocessor.errors();
            throw std::runtime_error("failed to load shader file " + shaderFile + " for effect " + effectName
                                     + " (paths with spaces must be put in \"quotes\")" + (errors.empty() ? "" : ":\n" + errors));
        }
        watchShaderFiles();

        std::string errors = preprocessor.errors();
        if (errors != "")
        {
            Logger::warn(errors);
        }
    }

    std::string findReshadeTextureFile(Config* config, const std::string& effectName, const std::string& name)
    {
        // reshadeTexturePath (several paths separated by :, ending with ** searches the subfolders too),
        // else the usual reshade-shaders layout (a Textures folder next to the Shaders folder), else next to the shader
        std::vector<std::filesystem::path> searchPaths = expandSearchPaths(config->getOption<std::string>("reshadeTexturePath"));
        const ReshadeEffectSource          source      = resolveReshadeEffect(config, effectName);
        const std::filesystem::path        shaderFile  = source.shaderFile;
        std::error_code                    error;
        for (const auto& dir : shaderAncestors(shaderFile, 3))
        {
            if (std::filesystem::is_directory(dir.parent_path() / "Textures", error))
            {
                auto textures = expandSearchPaths((dir.parent_path() / "Textures").string() + "/**");
                searchPaths.insert(searchPaths.end(), textures.begin(), textures.end());
            }
        }
        searchPaths.push_back(shaderFile.parent_path());
        auto downloaded = downloadedShaderPaths("Textures");
        searchPaths.insert(searchPaths.end(), downloaded.begin(), downloaded.end());

        for (const auto& dir : searchPaths)
        {
            if (std::filesystem::is_regular_file(dir / name, error))
            {
                return (dir / name).string();
            }
        }
        return std::string();
    }

    void checkReshadeTextureFiles(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName)
    {
        for (auto& texture : module.textures)
        {
            auto source = std::find_if(texture.annotations.begin(), texture.annotations.end(), [](const auto& a) { return a.name == "source"; });
            if (source != texture.annotations.end() && findReshadeTextureFile(config, effectName, source->value.string_data).empty())
            {
                throw std::runtime_error("texture " + source->value.string_data + " not found, set reshadeTexturePath to the Textures folder");
            }
        }
    }

    std::string reshadeUniformSetting(Config* config, const ReshadeEffectSource& source, const std::string& effectName, const std::string& uniform)
    {
        if (source.embedded)
        {
            // a built-in effect's option (taaBlend, cmaa2Quality): as the menu and the config write it, a choice by its
            // name and a switch as on or off, which the shader gets as numbers
            Setting builtin;
            if (findBuiltinSetting(config, uniform, builtin))
            {
                if (!config->hasOption(uniform))
                    return "";
                if (builtin.type == Setting::Type::Choice || builtin.type == Setting::Type::Bool)
                    return std::to_string(std::lround(builtin.values[0]));
                // within what the effect can do, and the default for what isn't a number
                return numberText(std::clamp(builtin.values[0], builtin.min, builtin.max), 9);
            }
        }
        if (config->hasOption(effectName + "." + uniform))
            return config->getOption<std::string>(effectName + "." + uniform);
        if (const std::string* value = config->findOverride(uniform))
            return *value;
        if (const std::string* value = source.preset ? source.preset->setting(source.presetFile, uniform) : nullptr)
            return *value;
        // (the name can also be an effect's: Vibrance = /path/Vibrance.fx, whose setting is called Vibrance, too)
        const std::string value = config->getOption<std::string>(uniform);
        const bool        file  = value.find('/') != std::string::npos || lowerCase(value).find(".fx") != std::string::npos
                          || lowerCase(value).find(".ini") != std::string::npos || lowerCase(value).find(".slangp") != std::string::npos;
        return file ? std::string() : value;
    }

    std::vector<Setting> reshadeSettings(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName)
    {
        const ReshadeEffectSource source = resolveReshadeEffect(config, effectName);
        using Annotation = std::decay_t<decltype(module.spec_constants[0].annotations[0])>;
        auto annotation  = [](const auto& opt, const char* name) -> const Annotation* {
            auto found = std::find_if(opt.annotations.begin(), opt.annotations.end(), [&](const auto& a) { return a.name == name; });
            return found == opt.annotations.end() ? nullptr : &*found;
        };
        // an annotation's number, whatever its type
        auto numberOf = [](const Annotation& a, int component = 0) -> double {
            switch (a.type.base)
            {
                case reshadefx::type::t_int: return a.value.as_int[component];
                case reshadefx::type::t_uint: return a.value.as_uint[component];
                case reshadefx::type::t_bool: return a.value.as_uint[component] != 0 ? 1.0 : 0.0;
                case reshadefx::type::t_float: return a.value.as_float[component];
                default: return 0.0;
            }
        };

        std::vector<Setting> settings;
        for (const auto& opt : module.spec_constants)
        {
            const auto* hidden = annotation(opt, "hidden");
            if (opt.name.empty() || (hidden && numberOf(*hidden) != 0.0))
                continue;
            const uint32_t components = opt.type.components();
            if (components < 1 || components > 4 || opt.type.rows > 4)
                continue;

            Setting setting;
            setting.effect     = effectName;
            setting.key        = effectName + "." + opt.name;
            setting.components = static_cast<int>(components);
            const auto* label   = annotation(opt, "ui_label");
            const auto* tooltip = annotation(opt, "ui_tooltip");
            const auto* uiType  = annotation(opt, "ui_type");
            const auto* items   = annotation(opt, "ui_items");
            setting.label   = label && !label->value.string_data.empty() ? label->value.string_data : opt.name;
            setting.tooltip = tooltip ? tooltip->value.string_data : "";
            switch (opt.type.base)
            {
                case reshadefx::type::t_bool: setting.type = Setting::Type::Bool; break;
                case reshadefx::type::t_int:
                case reshadefx::type::t_uint: setting.type = Setting::Type::Int; break;
                case reshadefx::type::t_float: setting.type = Setting::Type::Float; break;
                default: continue;
            }
            const std::string kind = uiType ? uiType->value.string_data : "";
            if (setting.type == Setting::Type::Int && items && (kind == "combo" || kind == "radio" || kind == "list" || kind.empty()))
            {
                // ui_items = "first\0second\0"
                std::string item;
                for (char c : items->value.string_data)
                {
                    if (c == '\0')
                    {
                        setting.choices.push_back(item);
                        item.clear();
                    }
                    else
                    {
                        item += c;
                    }
                }
                if (!item.empty())
                    setting.choices.push_back(item);
                if (!setting.choices.empty() && components == 1)
                    setting.type = Setting::Type::Choice;
            }

            for (uint32_t c = 0; c < components; c++)
            {
                double value = 0.0;
                if (opt.has_initializer_value)
                {
                    switch (opt.type.base)
                    {
                        case reshadefx::type::t_bool: value = opt.initializer_value.as_uint[c] != 0 ? 1.0 : 0.0; break;
                        case reshadefx::type::t_int: value = opt.initializer_value.as_int[c]; break;
                        case reshadefx::type::t_uint: value = opt.initializer_value.as_uint[c]; break;
                        default: value = opt.initializer_value.as_float[c]; break;
                    }
                }
                setting.defaults.push_back(value);
            }
            setting.values = setting.defaults;

            const auto* uiMin  = annotation(opt, "ui_min");
            const auto* uiMax  = annotation(opt, "ui_max");
            const auto* uiStep = annotation(opt, "ui_step");
            const double first = setting.defaults.empty() ? 0.0 : *std::min_element(setting.defaults.begin(), setting.defaults.end());
            const double last  = setting.defaults.empty() ? 0.0 : *std::max_element(setting.defaults.begin(), setting.defaults.end());
            if (setting.type == Setting::Type::Choice)
            {
                setting.min = 0;
                setting.max = static_cast<double>(setting.choices.size()) - 1;
                setting.step = 1;
            }
            else if (setting.type == Setting::Type::Bool)
            {
                setting.min = 0, setting.max = 1, setting.step = 1;
            }
            else
            {
                // without limits: around the default, as wide as ReShade's drag would go in a few moves
                setting.min  = uiMin ? numberOf(*uiMin) : std::min(0.0, first < 0 ? first * 2.0 : 0.0);
                setting.max  = uiMax ? numberOf(*uiMax) : std::max({1.0, last * 2.0, last + 1.0});
                if (setting.max < setting.min)
                    std::swap(setting.min, setting.max);
                setting.step = uiStep && numberOf(*uiStep) > 0.0 ? numberOf(*uiStep)
                                                                  : setting.type == Setting::Type::Int ? 1.0 : std::max(0.001, (setting.max - setting.min) / 100.0);
                if (setting.type == Setting::Type::Int)
                    setting.step = std::max(1.0, std::round(setting.step));
            }

            const std::string value = reshadeUniformSetting(config, source, effectName, opt.name);
            if (!value.empty())
            {
                Setting parsed = setting;
                // the config writes bools as on/off and vectors comma separated, like the shader's own values
                if (parsed.parse(value))
                    setting.values = parsed.values;
            }
            settings.push_back(std::move(setting));
        }
        return settings;
    }

    std::vector<std::pair<uint32_t, uint32_t>> reshadeSpecConstants(const reshadefx::effect::effect_module& module, Config* config, const std::string& effectName)
    {
        const ReshadeEffectSource                  source = resolveReshadeEffect(config, effectName);
        std::vector<std::pair<uint32_t, uint32_t>> constants;
        uint32_t                                   specId = 0;
        for (auto& opt : module.spec_constants)
        {
            // the preset's value for this effect file, else the config's
            const std::string setting = opt.name.empty() ? std::string() : reshadeUniformSetting(config, source, effectName, opt.name);
            const uint32_t components = opt.type.components();
            // a choice can be written by its name, as the menu shows it
            std::optional<double> choice;
            if (!setting.empty() && components == 1 && (opt.type.base == reshadefx::type::t_int || opt.type.base == reshadefx::type::t_uint) && !uniformNumber(setting))
            {
                for (const Setting& known : reshadeSettings(module, config, effectName))
                {
                    Setting parsed = known;
                    if (known.key == effectName + "." + opt.name && parsed.type == Setting::Type::Choice && parsed.parse(setting))
                        choice = parsed.values[0];
                }
            }
            for (uint32_t component = 0; component < components; component++, specId++)
            {
                const std::optional<std::string> value = setting.empty() ? std::nullopt : specConstantComponent(setting, component);
                if (!value)
                {
                    continue;
                }
                const std::optional<double> number = choice ? choice : uniformNumber(*value);
                if (!number)
                {
                    Logger::warn(effectName + "." + opt.name + ": " + *value + " isn't a value for it, the shader's default is used");
                    continue;
                }
                uint32_t bits = 0;
                switch (opt.type.base)
                {
                    case reshadefx::type::t_bool: bits = *number != 0.0 ? 1 : 0; break;
                    case reshadefx::type::t_int:
                    case reshadefx::type::t_uint: bits = static_cast<uint32_t>(static_cast<int64_t>(std::clamp(*number, -2147483648.0, 4294967295.0))); break;
                    case reshadefx::type::t_float:
                    {
                        const float f = static_cast<float>(*number);
                        std::memcpy(&bits, &f, sizeof(bits));
                        break;
                    }
                    default: continue;
                }
                constants.emplace_back(specId, bits);
            }
        }
        return constants;
    }

    namespace
    {
        // Decoded texture images, kept while the game runs: big ones (like the LUT atlases of some shader collections)
        // take a few hundred milliseconds to decode, and reloads, preset switches and resizes load them again.
        // Least recently used first out, at most 192 MiB.
        class TextureImageCache
        {
        public:
            std::optional<std::vector<uint8_t>> find(const std::string& key)
            {
                std::lock_guard lock(mutex);
                auto            entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.first == key; });
                if (entry == entries.end())
                    return std::nullopt;
                entries.splice(entries.begin(), entries, entry);
                return entries.front().second;
            }

            void add(const std::string& key, const std::vector<uint8_t>& data)
            {
                constexpr size_t maxSize = 192u << 20;
                if (data.size() > maxSize / 2)
                    return;
                std::lock_guard lock(mutex);
                entries.emplace_front(key, data);
                size += data.size();
                while (size > maxSize && !entries.empty())
                {
                    size -= entries.back().second.size();
                    entries.pop_back();
                }
            }

        private:
            std::mutex                                                mutex;
            std::list<std::pair<std::string, std::vector<uint8_t>>> entries;
            size_t                                                    size = 0;
        };

        TextureImageCache textureImageCache;

        // the file and the size asked for: a changed file is loaded again
        std::string textureCacheKey(const std::string& path, uint32_t width, uint32_t height, int channels)
        {
            std::error_code error;
            const auto      time = std::filesystem::last_write_time(path, error);
            if (error)
                return {};
            const auto size = std::filesystem::file_size(path, error);
            if (error)
                return {};
            return path + "|" + std::to_string(time.time_since_epoch().count()) + "|" + std::to_string(size) + "|" + std::to_string(width) + "x"
                   + std::to_string(height) + "x" + std::to_string(channels);
        }
    } // namespace

    std::vector<uint8_t> loadReshadeTextureImage(const std::string& path, const std::string& name, uint32_t width, uint32_t height, int channels)
    {
        const std::string key = path.empty() ? std::string() : textureCacheKey(path, width, height, channels);
        if (!key.empty())
        {
            if (auto cached = textureImageCache.find(key))
            {
                Logger::debug("texture " + name + " from the cache");
                return std::move(*cached);
            }
        }
        std::vector<uint8_t> image = decodeReshadeTextureImage(path, name, width, height, channels);
        if (!key.empty() && !image.empty())
        {
            textureImageCache.add(key, image);
        }
        return image;
    }

    std::vector<uint8_t> decodeReshadeTextureImage(const std::string& path, const std::string& name, uint32_t width, uint32_t height, int channels)
    {
        // RG textures are loaded as RGBA and packed afterwards
        const int loadChannels = channels == 2 ? 4 : channels;
        int       fileWidth    = 0;
        int       fileHeight   = 0;
        stbi_uc*  pixels       = nullptr;

        FILE* const file = path.empty() ? nullptr : fopen(path.c_str(), "rb");
        if (file)
        {
            int fileChannels;
            if (stbi_dds_test_file(file))
                pixels = stbi_dds_load_from_file(file, &fileWidth, &fileHeight, &fileChannels, loadChannels);
            else
                pixels = stbi_load_from_file(file, &fileWidth, &fileHeight, &fileChannels, loadChannels);
            fclose(file);
        }

        const size_t         texelCount = (size_t) width * height;
        std::vector<uint8_t> data(texelCount * loadChannels, 0);
        if (!pixels)
        {
            Logger::err("couldn't load texture " + name + (path.empty() ? "" : " from " + path) + ", using a black texture");
        }
        else if (static_cast<uint32_t>(fileWidth) != width || static_cast<uint32_t>(fileHeight) != height)
        {
            vkpost_resize_uint8(pixels, fileWidth, fileHeight, data.data(), width, height, loadChannels);
        }
        else
        {
            std::memcpy(data.data(), pixels, data.size());
        }
        if (pixels)
        {
            stbi_image_free(pixels);
        }

        if (channels == 2)
        {
            for (size_t j = 0; j < texelCount; j++)
            {
                data[j * 2]     = data[j * 4];
                data[j * 2 + 1] = data[j * 4 + 1];
            }
            data.resize(texelCount * 2);
        }
        return data;
    }
} // namespace vkPost
