#ifndef CONFIG_HPP_INCLUDED
#define CONFIG_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <cstdlib>
#include <ctime>

#include <sys/types.h>
#include <sys/stat.h>

#include "vulkan_include.hpp"

namespace vkPost
{
    // $XDG_DATA_HOME, else ~/.local/share (empty if there is no home folder)
    std::string userDataDirectory();
    // $XDG_CACHE_HOME, else ~/.cache (empty if there is no home folder)
    std::string userCacheDirectory();

    class Config
    {
    public:
        Config();
        Config(const Config& other);

        template<typename T>
        T getOption(const std::string& option, const T& defaultValue = {})
        {
            T result = defaultValue;
            parseOption(option, result);
            return result;
        }

        bool hasOption(const std::string& option) const;

        // Presets are the [sections] of the config files. Every option set in a section overrides the option outside of
        // all sections while the preset is active. The order is the order in which they first appear.
        const std::vector<std::string>& getPresetNames() const
        {
            return presetNames;
        }
        // "" is no preset. Returns false for an unknown name and keeps the current preset then.
        bool               setActivePreset(const std::string& name);
        const std::string& getActivePreset() const
        {
            return activePreset;
        }

        // The application name used for per-application configs, e.g. "vkcube" or "Cyberpunk2077" for Cyberpunk2077.exe
        const std::string& getAppName() const
        {
            return appName;
        }
        // the per-application config in use, empty if there is none
        const std::string& getAppConfigFilePath() const
        {
            return appConfigFilePath;
        }
        // the per-application config files in the order they are tried
        std::vector<std::string> getAppConfigSearchPaths() const;

        // Re-reads the config file and VKPOST_CONFIG. Searches the config locations again,
        // so a config file created after the game started is picked up as well.
        void reload();

        // Cheap check (one stat call) whether the config file that is currently in use was
        // modified, replaced or removed since it was read, or whether one was created when
        // none existed at launch. Only the file is watched, VKPOST_CONFIG can't change at runtime.
        bool fileChanged();

        // Watches another file the settings come from, e.g. a ReShade preset: fileChanged() is true when it changes
        // too. Forgotten on reload(), whoever reads the file watches it again.
        void watchFile(const std::string& path);

        const std::string& getConfigFilePath() const
        {
            return configFilePath;
        }

        // the config files in the order they are tried, the first one that exists is used
        std::vector<std::string> getConfigSearchPaths() const;

    private:
        struct FileSignature
        {
            bool            exists = false;
            dev_t           device = 0;
            ino_t           inode  = 0;
            off_t           size   = 0;
            struct timespec modified = {};

            bool operator==(const FileSignature& other) const;
        };

        using OptionMap = std::unordered_map<std::string, std::string>;

        OptionMap                                  options;       // outside of all sections
        std::unordered_map<std::string, OptionMap> presetOptions; // per [section]
        std::vector<std::string>                   presetNames;
        std::string                                activePreset;
        std::string                                currentSection; // while reading a file

        std::string   configFilePath;
        FileSignature configFileSignature;

        std::string   appName;
        std::string   appConfigFilePath;
        FileSignature appConfigFileSignature;

        std::unordered_map<std::string, FileSignature> watchedFiles;

        void load();

        // the value of an option in the active preset, or outside of the sections; nullptr if it isn't set
        const std::string* findOption(const std::string& option) const;

        static FileSignature getFileSignature(const std::string& path);

        void readConfigLine(std::string line);
        void readConfigFile(std::ifstream& stream);
        bool readFirstExisting(const std::vector<std::string>& paths, std::string& path, FileSignature& signature, const char* kind);
        void readConfigFromEnv(std::string configLine);

        void parseOption(const std::string& option, int32_t& result);
        void parseOption(const std::string& option, float& result);
        void parseOption(const std::string& option, bool& result);
        void parseOption(const std::string& option, std::string& result);
        void parseOption(const std::string& option, std::vector<std::string>& result);
    };

    // The built-in effect that an entry of "effects" names, in lower case, or "" for a ReShade shader. Built-in names
    // are matched in any letter case, but a name that is set in the config ("Vignette = .../SweetFX/Vignette.fx") is
    // the ReShade shader it's set to: names that became built-in effects later (rcas, grain and vignette in 0.9.0) keep
    // meaning the shader in older configs. No built-in effect has an option of its own name.
    std::string builtinEffectName(Config* config, const std::string& effectName);
} // namespace vkPost

#endif // CONFIG_HPP_INCLUDED
