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

        // Re-reads the config file and VKPOST_CONFIG. Searches the config locations again,
        // so a config file created after the game started is picked up as well.
        void reload();

        // Cheap check (one stat call) whether the config file that is currently in use was
        // modified, replaced or removed since it was read, or whether one was created when
        // none existed at launch. Only the file is watched, VKPOST_CONFIG can't change at runtime.
        bool fileChanged();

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

        std::unordered_map<std::string, std::string> options;

        std::string   configFilePath;
        FileSignature configFileSignature;

        void load();

        static FileSignature getFileSignature(const std::string& path);

        void readConfigLine(std::string line);
        void readConfigFile(std::ifstream& stream);
        void readConfigFromEnv(std::string configLine);

        void parseOption(const std::string& option, int32_t& result);
        void parseOption(const std::string& option, float& result);
        void parseOption(const std::string& option, bool& result);
        void parseOption(const std::string& option, std::string& result);
        void parseOption(const std::string& option, std::vector<std::string>& result);
    };
} // namespace vkPost

#endif // CONFIG_HPP_INCLUDED
