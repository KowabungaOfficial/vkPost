#include "retroarch_common.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <locale>
#include <mutex>
#include <sstream>
#include <stdexcept>

#include <dlfcn.h>

#include "config.hpp"
#include "logger.hpp"
#include "number_text.hpp"

namespace vkPost
{
    namespace
    {
        std::string home()
        {
            const char* value = std::getenv("HOME");
            return value ? value : "";
        }

        std::string expandHome(const std::string& path)
        {
            if (path == "~" || path.rfind("~/", 0) == 0)
                return home() + path.substr(1);
            return path;
        }

        std::string lower(std::string text)
        {
            text = lowerCase(text);
            return text;
        }

        // the folder of vkPost's own library, for a librashader.so next to it
        std::string ownFolder()
        {
            Dl_info info = {};
            if (dladdr(reinterpret_cast<void*>(&ownFolder), &info) == 0 || !info.dli_fname)
                return "";
            std::string  path  = info.dli_fname;
            const size_t slash = path.rfind('/');
            return slash == std::string::npos ? "" : path.substr(0, slash);
        }

        std::mutex     loadMutex;
        bool           tried = false;
        std::string    triedLibrary; // the retroarchLibrary that was looked for
        Librashader    loaded;
        std::string    loadError;

        void load(Config* config)
        {
            std::vector<std::string> candidates;
            const std::string        configured = expandHome(config->getOption<std::string>("retroarchLibrary", ""));
            if (!configured.empty())
                candidates.push_back(configured);
            candidates.push_back("librashader.so.2");
            candidates.push_back("librashader.so");
            const std::string own = ownFolder();
            if (!own.empty())
            {
                candidates.push_back(own + "/librashader.so.2");
                candidates.push_back(own + "/librashader.so");
            }
            // in Steam's container runtime the host's libraries are in /run/host
            for (const char* dir : {"/run/host/usr/lib",
                                    "/run/host/usr/lib64",
                                    "/run/host/usr/lib/x86_64-linux-gnu",
                                    "/run/host/usr/lib/aarch64-linux-gnu",
                                    "/run/host/usr/local/lib"})
            {
                candidates.push_back(std::string(dir) + "/librashader.so.2");
                candidates.push_back(std::string(dir) + "/librashader.so");
            }

            std::string tried;
            for (const auto& candidate : candidates)
            {
                void* handle = dlopen(candidate.c_str(), RTLD_NOW | RTLD_LOCAL);
                if (!handle)
                {
                    tried += (tried.empty() ? "" : ", ") + candidate;
                    continue;
                }
                auto symbol = [&](const char* name) { return dlsym(handle, name); };
                auto abi    = reinterpret_cast<PFN_libra_instance_abi_version>(symbol("libra_instance_abi_version"));
                auto api    = reinterpret_cast<PFN_libra_instance_api_version>(symbol("libra_instance_api_version"));
                if (!abi || !api || abi() != LIBRASHADER_CURRENT_ABI)
                {
                    Logger::warn(candidate + " isn't a librashader of ABI version " + std::to_string(LIBRASHADER_CURRENT_ABI) + ", skipped");
                    dlclose(handle);
                    continue;
                }
                Librashader lib;
                lib.path = candidate;
                lib.api  = api();
#define VKPOST_LIBRA(name) lib.name = reinterpret_cast<decltype(lib.name)>(symbol("libra_" #name))
                VKPOST_LIBRA(preset_create);
                VKPOST_LIBRA(preset_free);
                VKPOST_LIBRA(preset_set_param);
                VKPOST_LIBRA(preset_get_param);
                VKPOST_LIBRA(preset_get_runtime_params);
                VKPOST_LIBRA(preset_free_runtime_params);
                VKPOST_LIBRA(error_write);
                VKPOST_LIBRA(error_free_string);
                VKPOST_LIBRA(error_free);
                VKPOST_LIBRA(vk_filter_chain_create);
                VKPOST_LIBRA(vk_filter_chain_frame);
                VKPOST_LIBRA(vk_filter_chain_set_param);
                VKPOST_LIBRA(vk_filter_chain_free);
                VKPOST_LIBRA(gl_filter_chain_create);
                VKPOST_LIBRA(gl_filter_chain_frame);
                VKPOST_LIBRA(gl_filter_chain_set_param);
                VKPOST_LIBRA(gl_filter_chain_free);
#undef VKPOST_LIBRA
                if (!lib.preset_create || !lib.preset_free || !lib.preset_set_param || !lib.error_write || !lib.error_free_string || !lib.error_free)
                {
                    Logger::warn(candidate + " lacks functions of librashader, skipped");
                    dlclose(handle);
                    continue;
                }
                Logger::info("librashader: " + candidate + ", API version " + std::to_string(lib.api));
                loaded = lib; // the library stays loaded while the game runs
                return;
            }
            loadError = "RetroArch shaders need librashader, which isn't installed: it's in Arch's repository (librashader), packages for "
                        "other distributions are on the Open Build Service (see https://github.com/SnowflakePowered/librashader), or set "
                        "retroarchLibrary = /path/to/librashader.so; tried "
                        + tried;
        }

        const std::vector<std::string> defaultShaderFolders()
        {
            const std::string        h = home();
            std::vector<std::string> folders;
            if (!h.empty())
            {
                folders.push_back(h + "/.config/retroarch/shaders/shaders_slang");
                folders.push_back(h + "/.config/retroarch/shaders");
                folders.push_back(h + "/.var/app/org.libretro.RetroArch/config/retroarch/shaders/shaders_slang");
                folders.push_back(h + "/.local/share/vkPost/slang-shaders");
            }
            folders.push_back("/usr/share/libretro/shaders/shaders_slang");
            folders.push_back("/usr/share/libretro/shaders/slang");
            folders.push_back("/usr/share/libretro/shaders");
            return folders;
        }

        // "<effect>.<parameter>", else "<parameter>", empty if the config sets neither
        std::string parameterSetting(Config* config, const std::string& effectName, const std::string& parameter)
        {
            if (config->hasOption(effectName + "." + parameter))
                return config->getOption<std::string>(effectName + "." + parameter);
            if (config->hasOption(parameter))
                return config->getOption<std::string>(parameter);
            return "";
        }

        bool parseFloat(const std::string& text, float& value)
        {
            std::istringstream stream(text);
            stream.imbue(std::locale::classic());
            stream >> value;
            return !stream.fail();
        }
    } // namespace

    uint32_t Librashader::optionsVersion() const
    {
        return static_cast<uint32_t>(std::min<uint64_t>(api, LIBRASHADER_CURRENT_VERSION));
    }

    const Librashader& loadLibrashader(Config* config)
    {
        // once, and again when it wasn't found and the config names another one; the library stays loaded while the game runs
        std::lock_guard<std::mutex> lock(loadMutex);
        const std::string           wanted = config->getOption<std::string>("retroarchLibrary", "");
        if (!tried || (loaded.path.empty() && wanted != triedLibrary))
        {
            tried        = true;
            triedLibrary = wanted;
            load(config);
        }
        if (loaded.path.empty())
            throw std::runtime_error(loadError);
        return loaded;
    }

    bool isRetroArchEffect(Config* config, const std::string& effectName)
    {
        const std::string value = lower(config->getOption<std::string>(effectName));
        return value.size() > 7 && value.compare(value.size() - 7, 7, ".slangp") == 0;
    }

    std::string retroarchPresetFile(Config* config, const std::string& effectName)
    {
        const std::string value = expandHome(config->getOption<std::string>(effectName));
        std::error_code   ignored;
        if (!value.empty() && value[0] == '/')
        {
            if (std::filesystem::is_regular_file(value, ignored))
                return value;
            throw std::runtime_error("RetroArch shader preset " + value + " not found");
        }
        if (std::filesystem::is_regular_file(value, ignored))
            return std::filesystem::absolute(value, ignored).string();
        std::vector<std::string> folders;
        std::stringstream        configured(config->getOption<std::string>("retroarchShaderPath", ""));
        std::string              folder;
        while (std::getline(configured, folder, ':'))
        {
            if (!folder.empty())
                folders.push_back(expandHome(folder));
        }
        for (const auto& dir : defaultShaderFolders())
            folders.push_back(dir);
        for (const auto& dir : folders)
        {
            const std::filesystem::path path = std::filesystem::path(dir) / value;
            if (std::filesystem::is_regular_file(path, ignored))
                return path.string();
        }
        throw std::runtime_error("RetroArch shader preset " + value
                                 + " not found; give its full path or set retroarchShaderPath to the folder of "
                                   "the slang shaders (e.g. RetroArch's shaders/shaders_slang)");
    }

    std::string librashaderError(const Librashader& lib, libra_error_t error)
    {
        if (!error)
            return "";
        char*       text    = nullptr;
        std::string message = "librashader error";
        if (lib.error_write(error, &text) == 0 && text)
        {
            message = text;
            lib.error_free_string(&text);
        }
        lib.error_free(&error);
        return message;
    }

    // hot reload: the preset file, the shaders it lists and the presets it references (#reference) are watched
    void watchRetroarchPreset(Config* config, const std::string& file, int depth)
    {
        if (depth > 8 || !config->getOption<bool>("reloadOnShaderChange", true))
            return;
        config->watchFile(file);
        std::ifstream               stream(file);
        const std::filesystem::path folder = std::filesystem::path(file).parent_path();
        std::string                 line;
        auto                        pathOf = [&](std::string value) {
            value.erase(0, value.find_first_not_of(" \t\"="));
            value.erase(value.find_last_not_of(" \t\r\"") + 1);
            const std::filesystem::path path(value);
            return (path.is_absolute() ? path : folder / path).lexically_normal().string();
        };
        while (std::getline(stream, line))
        {
            const size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos)
                continue;
            line.erase(0, start);
            if (line.rfind("#reference", 0) == 0)
            {
                watchRetroarchPreset(config, pathOf(line.substr(10)), depth + 1);
                continue;
            }
            // shader0 = "shaders/pass.slang"
            if (line.rfind("shader", 0) != 0 || line.size() < 8 || !std::isdigit(static_cast<unsigned char>(line[6])))
                continue;
            const size_t equals = line.find('=');
            if (equals != std::string::npos)
                config->watchFile(pathOf(line.substr(equals + 1)));
        }
    }

    RetroArchPreset::RetroArchPreset(Config* config, const std::string& effectName)
    {
        lib                    = &loadLibrashader(config);
        const std::string file = retroarchPresetFile(config, effectName);
        watchRetroarchPreset(config, file);
        if (libra_error_t error = lib->preset_create(file.c_str(), &preset))
        {
            preset = nullptr;
            throw std::runtime_error("RetroArch shader preset " + file + " couldn't be loaded: " + librashaderError(*lib, error));
        }

        // the parameters with their ranges, and the config's values for them
        libra_preset_param_list_t list = {};
        if (lib->preset_get_runtime_params && lib->preset_free_runtime_params && !lib->preset_get_runtime_params(&preset, &list))
        {
            for (uint64_t i = 0; i < list.length; i++)
            {
                const libra_preset_param_t& parameter = list.parameters[i];
                if (!parameter.name)
                    continue;
                Setting setting;
                setting.effect = effectName;
                setting.key    = effectName + "." + parameter.name;
                setting.label  = parameter.description && *parameter.description ? parameter.description : parameter.name;
                setting.type   = Setting::Type::Float;
                setting.min    = parameter.minimum;
                setting.max    = parameter.maximum;
                setting.step   = parameter.step > 0.0f ? parameter.step : 0.01;
                setting.live   = true;
                // the default is the preset's value for it (what the preset's author chose), else the shader's
                float value = parameter.initial;
                if (lib->preset_get_param)
                    lib->preset_get_param(&preset, parameter.name, &value);
                setting.defaults = {value};
                setting.values   = {value};
                settings.push_back(std::move(setting));
            }
            lib->preset_free_runtime_params(list);
        }
        // the config's values are given to the filter chain once it's created (the preset ignores the parameters its file
        // doesn't set); they're shown already
        retroarchParameterValues(config, effectName, settings, false);
    }

    RetroArchPreset::~RetroArchPreset()
    {
        if (preset && lib)
            lib->preset_free(&preset);
    }

    std::vector<std::pair<std::string, float>>
    retroarchParameterValues(Config* config, const std::string& effectName, std::vector<Setting>& settings, bool all)
    {
        std::vector<std::pair<std::string, float>> values;
        for (auto& setting : settings)
        {
            const std::string name  = setting.key.substr(effectName.size() + 1);
            const std::string text  = parameterSetting(config, effectName, name);
            float             value = 0.0f;
            if (!text.empty() && parseFloat(text, value))
            {
                setting.values = {value};
                values.emplace_back(name, value);
            }
            else if (all && !setting.defaults.empty())
            {
                setting.values = setting.defaults;
                values.emplace_back(name, static_cast<float>(setting.defaults[0]));
            }
        }
        return values;
    }
} // namespace vkPost
