#ifndef CONFIG_HPP_INCLUDED
#define CONFIG_HPP_INCLUDED
#include <map>
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <cstdlib>
#include <ctime>

#include <sys/types.h>
#include <sys/stat.h>

#include "vulkan_include.hpp"

namespace vkPost
{
    // $XDG_DATA_HOME, else ~/.local/share (empty if there is no home folder)
    std::string userDataDirectory();
    // that folder, and in a Flatpak app, where it's the app's own, also the user's outside of it
    std::vector<std::string> userDataDirectories();
    // $XDG_CACHE_HOME, else ~/.cache (empty if there is no home folder)
    std::string userCacheDirectory();

    class Config
    {
    public:
        // quiet: nothing in the log about the files (it's read once more, for one option). app: the program whose own config is
        // read, this one if empty
        explicit Config(bool quiet = false, const std::string& app = "");
        Config(const Config& other);

        template<typename T>
        T getOption(const std::string& option, const T& defaultValue = {})
        {
            T result = defaultValue;
            parseOption(option, result);
            return result;
        }

        bool hasOption(const std::string& option) const;

        // every option that is set now (outside of the presets, in the active one, changed while the game runs), by name, with
        // the value that counts
        std::map<std::string, std::string> activeOptions() const;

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

        // Watches another file the settings come from, e.g. a ReShade preset, or a shader file an effect was built
        // from: fileChanged() is true when it changes too. Forgotten on reload(), whoever reads the file watches it
        // again. Thread safe.
        void watchFile(const std::string& path);

        const std::string& getConfigFilePath() const
        {
            return configFilePath;
        }

        // the config files in the order they are tried, the first one that exists is used
        std::vector<std::string> getConfigSearchPaths() const;

        // Settings changed while the game runs (`vkpost set`, the settings menu): they win over the config files,
        // VKPOST_CONFIG and the presets, and stay through reloads and preset switches until removed or saved.
        void setOverride(const std::string& key, const std::string& value);
        bool removeOverride(const std::string& key);
        void clearOverrides();
        const std::unordered_map<std::string, std::string>& getOverrides() const
        {
            return overrides;
        }
        // the override of an option, nullptr if there is none
        const std::string* findOverride(const std::string& key) const;
        // the value of an option without the overrides (the files, VKPOST_CONFIG, the active preset), nullptr if not set
        const std::string* findConfiguredOption(const std::string& key) const;

        struct SaveResult
        {
            bool                     saved = false;
            std::string              path;     // the file written
            std::string              section;  // the preset's section, "" outside of them
            std::string              error;    // why not
            std::vector<std::string> shadowed; // keys VKPOST_CONFIG sets: it wins over the file
        };
        // Writes options into the config file in use (the per-application config if there is one), into the active
        // preset's section if a preset is active, and keeps the rest of the file: comments, order, other options. An
        // option that is there gets its new value, one that is only there commented out ("#lutDither = on") is
        // uncommented, others are added at the end of the section. A config file that can't be written (the system-wide
        // one of a package) is copied to ~/.config/vkPost/vkPost.conf with the changes, which is read before it.
        SaveResult saveOptions(const std::vector<std::pair<std::string, std::string>>& values);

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

        OptionMap                                  overrides;     // setOverride, kept through reloads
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

        // a mutex that a copy of the config doesn't share (a copy has a lock of its own)
        struct OwnMutex
        {
            std::mutex mutex;
            OwnMutex() = default;
            OwnMutex(const OwnMutex&) {}
            OwnMutex& operator=(const OwnMutex&)
            {
                return *this;
            }
        };
        std::unordered_map<std::string, FileSignature> watchedFiles;
        OwnMutex                                       watchedFilesMutex;

    public:
        // the watched file (shader, preset) that fileChanged() last found changed, empty for the config itself
        std::string lastChangedFile;

    private:
        std::vector<std::string>                       envKeys; // the options VKPOST_CONFIG sets
        bool                                           quiet = false;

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
    // the names of the built-in effects
    std::vector<std::string> builtinEffectNames();

    // The text of a config file with options set in a section ("" for the options outside of the sections), see
    // Config::saveOptions
    std::string setConfigOptionsInText(const std::string& text, const std::string& section, const std::vector<std::pair<std::string, std::string>>& values);
} // namespace vkPost

#endif // CONFIG_HPP_INCLUDED
