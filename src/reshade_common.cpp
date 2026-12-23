#include "reshade_common.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>

#include "config.hpp"
#include "logger.hpp"

#include "reshade/effect_preprocessor.hpp"

#include "stb_image.h"
#include "stb_image_dds.h"
#include "image_resize.h"

namespace vkPost
{
    namespace
    {
        // true, 1, on and yes in any case, like Config::getOption<bool>
        bool configBool(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
            return value == "true" || value == "1" || value == "on" || value == "yes";
        }

        // the index-th comma separated value of a config option, without surrounding spaces
        std::optional<std::string> specConstantComponent(Config* pConfig, const std::string& name, uint32_t index)
        {
            const std::string value = pConfig ? pConfig->getOption<std::string>(name) : std::string();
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

    std::string reshadeShaderFile(Config* config, const std::string& effectName)
    {
        const std::string shaderFile = config->getOption<std::string>(effectName);
        if (shaderFile.empty())
        {
            throw std::runtime_error("unknown effect \"" + effectName + "\": it is not a built-in effect and no shader file is set for it (add "
                                     + effectName + " = /path/to/Shader.fx to the config)");
        }
        return shaderFile;
    }

    void preprocessReshadeShader(reshadefx::preprocessor& preprocessor, Config* config, const std::string& effectName, const ReshadeTarget& target)
    {
        const std::string shaderFile = reshadeShaderFile(config, effectName);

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
        // includes are searched in reshadeIncludePath (several paths separated by :, ** for subfolders),
        // then next to the shader and in the folders above it, where ReShade.fxh usually is
        for (const auto& dir : expandSearchPaths(config->getOption<std::string>("reshadeIncludePath")))
        {
            preprocessor.add_include_path(dir);
        }
        for (const auto& dir : shaderAncestors(shaderFile, 3))
        {
            preprocessor.add_include_path(dir);
        }
        if (!preprocessor.append_file(shaderFile))
        {
            std::string errors = preprocessor.errors();
            throw std::runtime_error("failed to load shader file " + shaderFile + " for effect " + effectName
                                     + " (paths with spaces must be put in \"quotes\")" + (errors.empty() ? "" : ":\n" + errors));
        }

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
        const std::filesystem::path        shaderFile  = config->getOption<std::string>(effectName);
        for (const auto& dir : shaderAncestors(shaderFile, 3))
        {
            auto textures = expandSearchPaths((dir.parent_path() / "Textures").string() + "/**");
            searchPaths.insert(searchPaths.end(), textures.begin(), textures.end());
        }
        searchPaths.push_back(shaderFile.parent_path());

        for (const auto& dir : searchPaths)
        {
            std::error_code error;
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

    std::vector<std::pair<uint32_t, uint32_t>> reshadeSpecConstants(const reshadefx::effect::effect_module& module, Config* config)
    {
        std::vector<std::pair<uint32_t, uint32_t>> constants;
        uint32_t                                   specId = 0;
        for (auto& opt : module.spec_constants)
        {
            const uint32_t components = opt.type.components();
            for (uint32_t component = 0; component < components; component++, specId++)
            {
                const std::optional<std::string> value = opt.name.empty() ? std::nullopt : specConstantComponent(config, opt.name, component);
                if (!value)
                {
                    continue;
                }
                std::istringstream stream(*value);
                stream.imbue(std::locale::classic());
                uint32_t bits = 0;
                switch (opt.type.base)
                {
                    case reshadefx::type::t_bool: bits = configBool(*value) ? 1 : 0; break;
                    case reshadefx::type::t_int:
                    case reshadefx::type::t_uint:
                    {
                        int64_t i = 0;
                        stream >> i;
                        bits = static_cast<uint32_t>(i);
                        break;
                    }
                    case reshadefx::type::t_float:
                    {
                        float f = 0.0f;
                        stream >> f;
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

    std::vector<uint8_t> loadReshadeTextureImage(const std::string& path, const std::string& name, uint32_t width, uint32_t height, int channels)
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
