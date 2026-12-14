#include "config.hpp"
#include "config_paths.hpp"

#include <sstream>
#include <locale>
#include <algorithm>

#include <pwd.h>
#include <unistd.h>

namespace vkPost
{
    namespace
    {
        std::string getEnv(const char* name)
        {
            const char* value = std::getenv(name);
            return value ? std::string(value) : std::string();
        }

        std::string getHomeDirectory()
        {
            std::string home = getEnv("HOME");
            if (!home.empty())
            {
                return home;
            }

            // HOME can be missing in some sandboxes and launchers, ask the password database instead of crashing
            struct passwd  pwd;
            struct passwd* result = nullptr;
            char           buffer[4096];
            if (getpwuid_r(getuid(), &pwd, buffer, sizeof(buffer), &result) == 0 && result && result->pw_dir)
            {
                return std::string(result->pw_dir);
            }
            return std::string();
        }

        std::string getXdgDirectory(const char* envName, const std::string& homeRelativeFallback)
        {
            std::string dir = getEnv(envName);
            if (!dir.empty())
            {
                return dir;
            }
            std::string home = getHomeDirectory();
            if (home.empty())
            {
                return std::string();
            }
            return home + "/" + homeRelativeFallback;
        }
    } // namespace

    bool Config::FileSignature::operator==(const FileSignature& other) const
    {
        return exists == other.exists && device == other.device && inode == other.inode && size == other.size
               && modified.tv_sec == other.modified.tv_sec && modified.tv_nsec == other.modified.tv_nsec;
    }

    Config::Config()
    {
        load();
    }

    Config::Config(const Config& other)
    {
        this->options             = other.options;
        this->configFilePath      = other.configFilePath;
        this->configFileSignature = other.configFileSignature;
    }

    std::vector<std::string> Config::getConfigSearchPaths() const
    {
        const std::string xdgConfig = getXdgDirectory("XDG_CONFIG_HOME", ".config");
        const std::string xdgData   = getXdgDirectory("XDG_DATA_HOME", ".local/share");

        // The user's own configs come before system-wide ones, and for each, vkPost configs before vkBasalt configs.
        // So a vkBasalt.conf of the user (e.g. written by GOverlay) still wins over the /etc/vkPost.conf of a package,
        // and vkPost is a drop-in replacement for vkBasalt.
        std::vector<std::string> paths = {
            getEnv("VKPOST_CONFIG_FILE"), // custom config (VKPOST_CONFIG_FILE=/path/to/vkPost.conf)
            "vkPost.conf",                // per game config in the working directory
        };
        if (!xdgConfig.empty())
            paths.push_back(xdgConfig + "/vkPost/vkPost.conf"); // user-global config
        if (!xdgData.empty())
            paths.push_back(xdgData + "/vkPost/vkPost.conf"); // legacy user config

        paths.push_back(getEnv("VKBASALT_CONFIG_FILE"));
        paths.push_back("vkBasalt.conf");
        if (!xdgConfig.empty())
            paths.push_back(xdgConfig + "/vkBasalt/vkBasalt.conf");
        if (!xdgData.empty())
            paths.push_back(xdgData + "/vkBasalt/vkBasalt.conf");

        paths.push_back(std::string(SYSCONFDIR) + "/vkPost.conf");        // system-wide config, installed by packages
        paths.push_back(std::string(SYSCONFDIR) + "/vkPost/vkPost.conf"); // system-wide config (alternative)
        paths.push_back(std::string(DATADIR) + "/vkPost/vkPost.conf");    // legacy system-wide config

        paths.push_back(std::string(SYSCONFDIR) + "/vkBasalt.conf");
        paths.push_back(std::string(SYSCONFDIR) + "/vkBasalt/vkBasalt.conf");
        paths.push_back(std::string(DATADIR) + "/vkBasalt/vkBasalt.conf");

        paths.erase(std::remove(paths.begin(), paths.end(), std::string()), paths.end());
        return paths;
    }

    Config::FileSignature Config::getFileSignature(const std::string& path)
    {
        FileSignature signature;
        struct stat   info;
        if (!path.empty() && stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode))
        {
            signature.exists   = true;
            signature.device   = info.st_dev;
            signature.inode    = info.st_ino;
            signature.size     = info.st_size;
            signature.modified = info.st_mtim;
        }
        return signature;
    }

    void Config::load()
    {
        options.clear();
        configFilePath.clear();
        configFileSignature = FileSignature();

        for (const auto& cFile : getConfigSearchPaths())
        {
            // take the signature before reading so that a write during reading triggers another reload
            FileSignature signature = getFileSignature(cFile);
            if (!signature.exists)
                continue;

            std::ifstream configFile(cFile);
            if (!configFile.good())
                continue;

            if (cFile.find("vkBasalt") != std::string::npos)
                Logger::info("config file: " + cFile + " (vkBasalt config)");
            else
                Logger::info("config file: " + cFile);

            configFilePath      = cFile;
            configFileSignature = signature;
            readConfigFile(configFile);
            break;
        }

        if (configFilePath.empty())
        {
            Logger::warn("no config file found, using defaults; see https://github.com/KowabungaOfficial/vkPost#configure");
        }

        // VKBASALT_CONFIG (from pchome's vkBasalt patches) is used if VKPOST_CONFIG isn't set
        std::string customConfigString = getEnv("VKPOST_CONFIG");
        if (customConfigString.empty())
        {
            customConfigString = getEnv("VKBASALT_CONFIG");
        }
        if (!customConfigString.empty())
        {
            Logger::info("config string: " + customConfigString);
            readConfigFromEnv(customConfigString);
        }
    }

    void Config::reload()
    {
        Logger::info("reloading config");
        load();
    }

    bool Config::fileChanged()
    {
        if (!configFilePath.empty())
        {
            FileSignature current = getFileSignature(configFilePath);
            if (!current.exists)
            {
                // Editors often replace the file by deleting and renaming it.
                // A missing file is likely just that, so keep the current settings until it shows up again.
                return false;
            }
            return !(current == configFileSignature);
        }

        // no config file existed so far, check whether one was created
        for (const auto& cFile : getConfigSearchPaths())
        {
            if (getFileSignature(cFile).exists)
                return true;
        }
        return false;
    }

    bool Config::hasOption(const std::string& option) const
    {
        return options.find(option) != options.end();
    }

    void Config::readConfigFile(std::ifstream& stream)
    {
        std::string line;
        bool        firstLine = true;

        while (std::getline(stream, line))
        {
            // skip a UTF-8 byte order mark, some Windows editors add one
            if (firstLine && line.rfind("\xEF\xBB\xBF", 0) == 0)
            {
                line = line.substr(3);
            }
            firstLine = false;
            readConfigLine(line);
        }
    }

    void Config::readConfigFromEnv(std::string configLine)
    {
        std::string       line;
        std::stringstream stream(configLine);

        while (std::getline(stream, line, ';'))
        {
            readConfigLine(line);
        }
    }

    void Config::readConfigLine(std::string line)
    {
        std::string key;
        std::string value;

        bool inQuotes    = false;
        bool foundEquals = false;

        auto appendChar = [&key, &value, &foundEquals](const char& newChar) {
            if (foundEquals)
                value += newChar;
            else
                key += newChar;
        };

        for (const char& nextChar : line)
        {
            if (inQuotes)
            {
                if (nextChar == '"')
                    inQuotes = false;
                else
                    appendChar(nextChar);
                continue;
            }
            switch (nextChar)
            {
                case '#': goto BREAK;
                case '"': inQuotes = true; break;
                case '\t':
                case '\r': // files with Windows line endings
                case ' ': break;
                case '=':
                    if (foundEquals)
                        appendChar(nextChar);
                    foundEquals = true;
                    break;
                default: appendChar(nextChar); break;
            }
        }

    BREAK:

        if (!key.empty() && !value.empty())
        {
            Logger::debug(key + " = " + value);
            options[key] = value;
        }
    }

    void Config::parseOption(const std::string& option, int32_t& result)
    {
        auto found = options.find(option);
        if (found != options.end())
        {
            try
            {
                size_t parsed = 0;
                int32_t value = std::stoi(found->second, &parsed);
                if (parsed != found->second.size())
                {
                    throw std::invalid_argument(found->second);
                }
                result = value;
            }
            catch (...)
            {
                Logger::warn("invalid integer value for " + option + ": " + found->second);
            }
        }
    }

    void Config::parseOption(const std::string& option, float& result)
    {
        auto found = options.find(option);
        if (found != options.end())
        {
            // std::stof depends on the locale (e.g. 0,5 vs 0.5), always parse like C does
            std::stringstream ss(found->second);
            ss.imbue(std::locale("C"));
            float value;
            ss >> value;

            bool failed = ss.fail();

            std::string rest;
            ss >> rest;
            if (failed || (!rest.empty() && rest != "f"))
            {
                Logger::warn("invalid float value for " + option + ": " + found->second);
            }
            else
            {
                result = value;
            }
        }
    }

    void Config::parseOption(const std::string& option, bool& result)
    {
        auto found = options.find(option);
        if (found != options.end())
        {
            std::string value = found->second;
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
            if (value == "true" || value == "1" || value == "on" || value == "yes")
            {
                result = true;
            }
            else if (value == "false" || value == "0" || value == "off" || value == "no")
            {
                result = false;
            }
            else
            {
                Logger::warn("invalid bool value for " + option + ": " + found->second);
            }
        }
    }

    void Config::parseOption(const std::string& option, std::string& result)
    {
        auto found = options.find(option);
        if (found != options.end())
        {
            result = found->second;
        }
    }

    void Config::parseOption(const std::string& option, std::vector<std::string>& result)
    {
        auto found = options.find(option);
        if (found != options.end())
        {
            result = {};
            std::stringstream stringStream(found->second);
            std::string       newString;
            while (getline(stringStream, newString, ':'))
            {
                if (!newString.empty())
                    result.push_back(newString);
            }
        }
    }
} // namespace vkPost
