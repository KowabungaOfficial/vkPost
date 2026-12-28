#pragma once

// RetroArch shaders (.slangp presets) through librashader, the same for Vulkan and OpenGL: loading the library at run
// time, finding and loading a preset with the config's parameter values, and the parameters as settings. The runtimes
// (effect_retroarch.cpp, gl/gl_retroarch.cpp) cast the filter chain functions to their types.

#include <string>
#include <vector>

#include "librashader/librashader.h"
#include "settings.hpp"

namespace vkPost
{
    class Config;

    struct Librashader
    {
        std::string path; // the file that was loaded
        uint64_t    api = 0;

        PFN_libra_preset_create              preset_create              = nullptr;
        PFN_libra_preset_free                preset_free                = nullptr;
        PFN_libra_preset_set_param           preset_set_param           = nullptr;
        PFN_libra_preset_get_param           preset_get_param           = nullptr;
        PFN_libra_preset_get_runtime_params  preset_get_runtime_params  = nullptr;
        PFN_libra_preset_free_runtime_params preset_free_runtime_params = nullptr;
        PFN_libra_error_write                error_write                = nullptr;
        PFN_libra_error_free_string          error_free_string          = nullptr;
        PFN_libra_error_free                 error_free                 = nullptr;

        // the filter chains of the runtimes, cast to their PFN_libra_vk_... and PFN_libra_gl_... types there
        void* vk_filter_chain_create    = nullptr;
        void* vk_filter_chain_frame     = nullptr;
        void* vk_filter_chain_set_param = nullptr;
        void* vk_filter_chain_free      = nullptr;
        void* gl_filter_chain_create    = nullptr;
        void* gl_filter_chain_frame     = nullptr;
        void* gl_filter_chain_set_param = nullptr;
        void* gl_filter_chain_free      = nullptr;

        // the API version for the options structs: ours, or the library's if it is older (the structs only grow)
        uint32_t optionsVersion() const;
    };

    // The library, loaded the first time (retroarchLibrary, else librashader.so.2 or librashader.so from the library
    // path, next to vkPost's library, or the host's in Steam's container runtime). Throws std::runtime_error with what to
    // install if it can't be loaded.
    const Librashader& loadLibrashader(Config* config);

    // whether an effect of the config is a RetroArch shader preset: its value is a .slangp file
    bool isRetroArchEffect(Config* config, const std::string& effectName);

    // the preset file of an effect: absolute, relative to the working directory, or found in retroarchShaderPath and the
    // folders RetroArch and distribution packages keep slang shaders in. Throws if there is none.
    std::string retroarchPresetFile(Config* config, const std::string& effectName);

    // watches the preset file, its shaders and the presets it references, for hot reload (reloadOnShaderChange)
    void watchRetroarchPreset(Config* config, const std::string& file, int depth = 0);

    // the message of an error, which is freed
    std::string librashaderError(const Librashader& lib, libra_error_t error);

    // A preset loaded with the parameter values of the config ("<effect>.<parameter>", else "<parameter>"), and its
    // parameters as settings (live: the filter chain takes new values without being built again). The chain takes the
    // preset over when it's created; it's freed otherwise.
    struct RetroArchPreset
    {
        const Librashader*    lib    = nullptr;
        libra_shader_preset_t preset = nullptr;
        std::vector<Setting>  settings;

        RetroArchPreset(Config* config, const std::string& effectName);
        ~RetroArchPreset();
        RetroArchPreset(const RetroArchPreset&)            = delete;
        RetroArchPreset& operator=(const RetroArchPreset&) = delete;
    };

    // the parameter values the config gives an effect now (settings: its parameters, updated); all: also the defaults
    // of the ones the config doesn't set, for a filter chain that runs
    std::vector<std::pair<std::string, float>>
    retroarchParameterValues(Config* config, const std::string& effectName, std::vector<Setting>& settings, bool all);
} // namespace vkPost
