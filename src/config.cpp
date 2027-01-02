#include "config.hpp"
#include "config_paths.hpp"
#include "app_info.hpp"
#include "number_text.hpp"

#include <sstream>
#include <filesystem>
#include <locale>
#include <algorithm>
#include <cctype>
#include <iterator>
#include <optional>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>
#include <fcntl.h>
#include <sys/stat.h>

#include <pwd.h>
#include <unistd.h>

namespace vkPost
{
    namespace
    {
        // One line of a config file, as Config::readConfigLine reads it: key and value without spaces and quotes, and
        // where a comment starts (npos for none)
        struct ConfigLine
        {
            std::string key;
            std::string value;
            bool        hasEquals = false;
            size_t      comment   = std::string::npos;
        };

        ConfigLine parseConfigLine(const std::string& line)
        {
            ConfigLine result;
            bool       inQuotes = false;
            for (size_t i = 0; i < line.size(); i++)
            {
                const char c = line[i];
                if (inQuotes)
                {
                    if (c == '"')
                        inQuotes = false;
                    else
                        (result.hasEquals ? result.value : result.key) += c;
                    continue;
                }
                if (c == '#')
                {
                    result.comment = i;
                    break;
                }
                if (c == '"')
                    inQuotes = true;
                else if (c == '=' && !result.hasEquals)
                    result.hasEquals = true;
                else if (c != ' ' && c != '\t' && c != '\r')
                    (result.hasEquals ? result.value : result.key) += c;
            }
            if (!result.hasEquals)
                result.key.clear();
            return result;
        }

        // the [section] a line starts, or nothing
        std::optional<std::string> sectionOfLine(const std::string& line)
        {
            const size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] != '[')
                return std::nullopt;
            const size_t close = line.find(']', first);
            const size_t hash  = line.find('#', first);
            if (close == std::string::npos || (hash != std::string::npos && hash < close))
                return std::nullopt;
            std::string name = line.substr(first + 1, close - first - 1);
            name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return isBlank(c); }), name.end());
            // as the config's reader: [] is no section, its lines stay in the one before
            if (name.empty())
                return std::nullopt;
            return name;
        }

        // a value as it is written into a file: in quotes if it has spaces, # or =
        std::string quotedValue(std::string value)
        {
            value.erase(std::remove(value.begin(), value.end(), '"'), value.end());
            value.erase(std::remove(value.begin(), value.end(), '\n'), value.end());
            if (value.empty() || value.find_first_of(" \t#=;") != std::string::npos)
                return "\"" + value + "\"";
            return value;
        }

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

    Config::Config(bool quiet, const std::string& app) : quiet(quiet)
    {
        appName = app.empty() ? currentAppName() : app;
        load();
    }

    Config::Config(const Config& other) = default;

    std::string userDataDirectory()
    {
        return getXdgDirectory("XDG_DATA_HOME", ".local/share");
    }

    std::string userCacheDirectory()
    {
        return getXdgDirectory("XDG_CACHE_HOME", ".cache");
    }

    // In a Flatpak app XDG_CONFIG_HOME is the app's own folder (~/.var/app/<app>/config). The user's config folder outside of
    // it, which many game launchers can read; "" in other programs.
    static std::string directoryOutside(const char* outsideName, const char* name, const std::string& homeRelativeFallback)
    {
        if (access("/.flatpak-info", F_OK) != 0)
            return "";
        // (set when the user has another one than the usual)
        const std::string outside = getXdgDirectory(outsideName, homeRelativeFallback);
        return outside == getXdgDirectory(name, homeRelativeFallback) ? "" : outside;
    }

    static std::string configDirectoryOutside()
    {
        return directoryOutside("HOST_XDG_CONFIG_HOME", "XDG_CONFIG_HOME", ".config");
    }

    std::vector<std::string> userDataDirectories()
    {
        std::vector<std::string> directories = {userDataDirectory(), directoryOutside("HOST_XDG_DATA_HOME", "XDG_DATA_HOME", ".local/share")};
        directories.erase(std::remove(directories.begin(), directories.end(), std::string()), directories.end());
        return directories;
    }

    std::vector<std::string> Config::getConfigSearchPaths() const
    {
        const std::string xdgConfig = getXdgDirectory("XDG_CONFIG_HOME", ".config");
        const std::string xdgData   = getXdgDirectory("XDG_DATA_HOME", ".local/share");
        const std::string outside   = configDirectoryOutside();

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
        if (!outside.empty())
            paths.push_back(outside + "/vkPost/vkPost.conf"); // the user's for all programs, from a Flatpak app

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

    std::vector<std::string> Config::getAppConfigSearchPaths() const
    {
        std::vector<std::string> paths;
        if (appName.empty() || appName.find('/') != std::string::npos || appName == "." || appName == "..")
        {
            return paths;
        }

        std::vector<std::string> names = {appName};
        std::string              lower = appName;
        lower = lowerCase(lower);
        if (lower != appName)
        {
            names.push_back(lower);
        }

        const std::string xdgConfig = getXdgDirectory("XDG_CONFIG_HOME", ".config");
        for (const auto& name : names)
        {
            if (!xdgConfig.empty())
                paths.push_back(xdgConfig + "/vkPost/apps/" + name + ".conf");
        }
        if (const std::string outside = configDirectoryOutside(); !outside.empty())
        {
            for (const auto& name : names)
                paths.push_back(outside + "/vkPost/apps/" + name + ".conf");
        }
        for (const auto& name : names)
        {
            paths.push_back(std::string(SYSCONFDIR) + "/vkPost/apps/" + name + ".conf");
        }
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

    bool Config::readFirstExisting(const std::vector<std::string>& paths, std::string& path, FileSignature& signature, const char* kind)
    {
        for (const auto& cFile : paths)
        {
            // take the signature before reading so that a write during reading triggers another reload
            FileSignature fileSignature = getFileSignature(cFile);
            if (!fileSignature.exists)
                continue;

            std::ifstream configFile(cFile);
            if (!configFile.good())
                continue;

            if (quiet)
                Logger::debug(std::string(kind) + ": " + cFile);
            else if (cFile.find("vkBasalt") != std::string::npos)
                Logger::info(std::string(kind) + ": " + cFile + " (vkBasalt config)");
            else
                Logger::info(std::string(kind) + ": " + cFile);

            path      = cFile;
            signature = fileSignature;
            currentSection.clear(); // every file starts outside of the sections
            readConfigFile(configFile);
            currentSection.clear();
            return true;
        }
        return false;
    }

    void Config::load()
    {
        options.clear();
        presetOptions.clear();
        presetNames.clear();
        configFilePath.clear();
        configFileSignature = FileSignature();
        appConfigFilePath.clear();
        appConfigFileSignature = FileSignature();
        {
            std::lock_guard<std::mutex> lock(watchedFilesMutex.mutex);
            watchedFiles.clear();
        }
        envKeys.clear();

        if (!readFirstExisting(getConfigSearchPaths(), configFilePath, configFileSignature, "config file") && !quiet)
        {
            Logger::warn("no config file found, using defaults; see https://github.com/KowabungaOfficial/vkPost#configure");
        }

        // the per-application config overrides the options of the main config
        auto appPaths = getAppConfigSearchPaths();
        if (!readFirstExisting(appPaths, appConfigFilePath, appConfigFileSignature, "app config file") && !appPaths.empty())
        {
            Logger::debug("no app config file for " + appName + ", it would be " + appPaths[0]);
        }

        // VKBASALT_CONFIG (from pchome's vkBasalt patches) is used if VKPOST_CONFIG isn't set
        std::string customConfigString = getEnv("VKPOST_CONFIG");
        if (customConfigString.empty())
        {
            customConfigString = getEnv("VKBASALT_CONFIG");
        }
        if (!customConfigString.empty())
        {
            if (!quiet)
                Logger::info("config string: " + customConfigString);
            currentSection.clear();
            readConfigFromEnv(customConfigString);
            currentSection.clear();
            std::stringstream stream(customConfigString);
            std::string       part;
            while (std::getline(stream, part, ';'))
            {
                ConfigLine line = parseConfigLine(part);
                if (!line.key.empty())
                    envKeys.push_back(line.key);
            }
        }

        // keep the active preset across reloads as long as it still exists
        if (!activePreset.empty() && presetOptions.find(activePreset) == presetOptions.end())
        {
            Logger::warn("preset " + activePreset + " doesn't exist anymore");
            activePreset.clear();
        }
    }

    bool Config::setActivePreset(const std::string& name)
    {
        if (!name.empty() && presetOptions.find(name) == presetOptions.end())
        {
            return false;
        }
        activePreset = name;
        return true;
    }

    const std::string* Config::findOption(const std::string& option) const
    {
        if (const std::string* value = findOverride(option))
        {
            return value;
        }
        return findConfiguredOption(option);
    }

    const std::string* Config::findOverride(const std::string& key) const
    {
        auto found = overrides.find(key);
        return found == overrides.end() ? nullptr : &found->second;
    }

    void Config::setOverride(const std::string& key, const std::string& value)
    {
        overrides[key] = value;
    }

    bool Config::removeOverride(const std::string& key)
    {
        return overrides.erase(key) > 0;
    }

    void Config::clearOverrides()
    {
        overrides.clear();
    }

    const std::string* Config::findConfiguredOption(const std::string& option) const
    {
        if (!activePreset.empty())
        {
            auto preset = presetOptions.find(activePreset);
            if (preset != presetOptions.end())
            {
                auto found = preset->second.find(option);
                if (found != preset->second.end())
                {
                    return &found->second;
                }
            }
        }
        auto found = options.find(option);
        return found == options.end() ? nullptr : &found->second;
    }

    std::map<std::string, std::string> Config::activeOptions() const
    {
        std::map<std::string, std::string> active(options.begin(), options.end());
        if (const auto preset = presetOptions.find(activePreset); !activePreset.empty() && preset != presetOptions.end())
            for (const auto& [key, value] : preset->second)
                active[key] = value;
        for (const auto& [key, value] : overrides)
            active[key] = value;
        return active;
    }

    void Config::reload()
    {
        Logger::info("reloading config");
        load();
    }

    bool Config::fileChanged()
    {
        // Editors often replace a file by deleting and renaming it. A missing file is likely just that,
        // so keep the current settings until it shows up again.
        auto changed = [](const std::string& path, const FileSignature& signature) {
            FileSignature current = getFileSignature(path);
            return current.exists && !(current == signature);
        };
        auto anyExists = [](const std::vector<std::string>& paths) {
            for (const auto& path : paths)
            {
                if (getFileSignature(path).exists)
                    return true;
            }
            return false;
        };

        if (configFilePath.empty() ? anyExists(getConfigSearchPaths()) : changed(configFilePath, configFileSignature))
        {
            return true;
        }
        {
            std::lock_guard<std::mutex> lock(watchedFilesMutex.mutex);
            for (const auto& [path, signature] : watchedFiles)
            {
                if (changed(path, signature))
                {
                    lastChangedFile = path;
                    return true;
                }
            }
        }
        // a per-application config may be created while the game runs, e.g. to try settings for it
        return appConfigFilePath.empty() ? anyExists(getAppConfigSearchPaths()) : changed(appConfigFilePath, appConfigFileSignature);
    }

    void Config::watchFile(const std::string& path)
    {
        if (path.empty())
            return;
        // read before taking the lock: a stat() call
        const FileSignature         signature = getFileSignature(path);
        std::lock_guard<std::mutex> lock(watchedFilesMutex.mutex);
        watchedFiles.emplace(path, signature);
    }

    bool Config::hasOption(const std::string& option) const
    {
        return findOption(option) != nullptr;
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
        // [name] starts a preset, everything after it belongs to that preset until the next one
        size_t first = line.find_first_not_of(" \t\r");
        if (first != std::string::npos && line[first] == '[')
        {
            size_t close = line.find(']', first);
            size_t hash  = line.find('#', first);
            if (close != std::string::npos && (hash == std::string::npos || close < hash))
            {
                std::string name = line.substr(first + 1, close - first - 1);
                name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return isBlank(c); }), name.end());
                if (name.empty())
                {
                    Logger::warn("ignoring an empty preset name: " + line);
                    return;
                }
                currentSection = name;
                if (presetOptions.find(name) == presetOptions.end())
                {
                    presetOptions[name] = {};
                    presetNames.push_back(name);
                }
                return;
            }
            Logger::warn("ignoring a line with an unclosed [: " + line);
            return;
        }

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
            if (currentSection.empty())
            {
                Logger::debug(key + " = " + value);
                options[key] = value;
            }
            else
            {
                Logger::debug("[" + currentSection + "] " + key + " = " + value);
                presetOptions[currentSection][key] = value;
            }
        }
    }

    void Config::parseOption(const std::string& option, int32_t& result)
    {
        const std::string* found = findOption(option);
        if (found)
        {
            // also 32.0, and the nearest whole number of others, as the settings menu has them
            std::istringstream stream(*found);
            stream.imbue(std::locale::classic());
            double      value = 0.0;
            std::string rest;
            stream >> value;
            const bool failed = stream.fail() || !std::isfinite(value);
            stream >> rest;
            if (failed || !rest.empty())
                Logger::warn("invalid integer value for " + option + ": " + *found);
            else
                result = static_cast<int32_t>(std::clamp(std::round(value), -2147483648.0, 2147483647.0));
        }
    }

    void Config::parseOption(const std::string& option, float& result)
    {
        const std::string* found = findOption(option);
        if (found)
        {
            // std::stof depends on the locale (e.g. 0,5 vs 0.5), always parse like C does
            std::stringstream ss(*found);
            ss.imbue(std::locale("C"));
            float value;
            ss >> value;

            bool failed = ss.fail();

            std::string rest;
            ss >> rest;
            if (failed || (!rest.empty() && rest != "f"))
            {
                Logger::warn("invalid float value for " + option + ": " + *found);
            }
            else
            {
                result = value;
            }
        }
    }

    void Config::parseOption(const std::string& option, bool& result)
    {
        const std::string* found = findOption(option);
        if (found)
        {
            std::string value = *found;
            value = lowerCase(value);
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
                Logger::warn("invalid bool value for " + option + ": " + *found);
            }
        }
    }

    // ~/ is the home folder, at the start, in a list of folders (a:~/b) and behind a technique (Name@~/Shader.fx)
    static std::string withHome(std::string text)
    {
        if (text.find("~/") == std::string::npos)
            return text;
        const char* home = std::getenv("HOME");
        if (!home || !*home)
            return text;
        for (size_t at = text.find("~/"); at != std::string::npos; at = text.find("~/", at + 1))
        {
            if (at > 0 && text[at - 1] != ':' && text[at - 1] != '@')
                continue;
            text.replace(at, 1, home);
            at += std::strlen(home);
        }
        return text;
    }

    void Config::parseOption(const std::string& option, std::string& result)
    {
        const std::string* found = findOption(option);
        if (found)
        {
            result = withHome(*found);
        }
    }

    void Config::parseOption(const std::string& option, std::vector<std::string>& result)
    {
        const std::string* found = findOption(option);
        if (found)
        {
            result = {};
            std::stringstream stringStream(*found);
            std::string       newString;
            while (getline(stringStream, newString, ':'))
            {
                if (!newString.empty())
                    result.push_back(newString);
            }
        }
    }

    namespace
    {
        const char* const builtins[] = {"cas", "rcas", "dls", "fxaa", "smaa", "deband", "color", "lut", "grain", "vignette", "colorblind", "nis", "taa", "cmaa2", "autohdr", "hdrtonemap", "screenprofile", "hud", "oled"};
    }

    std::vector<std::string> builtinEffectNames()
    {
        return std::vector<std::string>(std::begin(builtins), std::end(builtins));
    }

    std::string builtinEffectName(Config* config, const std::string& effectName)
    {
        std::string name = effectName;
        name = lowerCase(name);
        const bool builtin = std::any_of(std::begin(builtins), std::end(builtins), [&](const char* b) { return name == b; });
        if (!builtin || (config && config->hasOption(effectName)))
            return "";
        return name;
    }

    std::string setConfigOptionsInText(const std::string& text, const std::string& section, const std::vector<std::pair<std::string, std::string>>& values)
    {
        std::vector<std::string> lines;
        {
            std::stringstream stream(text);
            std::string       line;
            while (std::getline(stream, line))
                lines.push_back(line);
        }
        const bool crlf = !lines.empty() && !lines[0].empty() && lines[0].back() == '\r';

        // where the section is: its lines from begin to end (the header is before begin). A section can be there more
        // than once ([warm] ... [cold] ... [warm]): the reader takes the options of each, the later ones win
        struct Range
        {
            size_t begin = 0, end = 0;
        };
        std::vector<Range> ranges;
        {
            std::string current; // the options before the first section
            size_t      begin = 0;
            for (size_t i = 0; i <= lines.size(); i++)
            {
                const std::optional<std::string> header = i < lines.size() ? sectionOfLine(lines[i]) : std::optional<std::string>(std::string("\x01"));
                if (!header)
                    continue;
                if (current == section)
                    ranges.push_back({begin, i});
                current = *header;
                begin   = i + 1;
            }
        }

        std::vector<bool> done(values.size(), false);
        auto              lineFor = [&](size_t v, const std::string& comment) {
            std::string line = values[v].first + " = " + quotedValue(values[v].second);
            if (!comment.empty())
                line += "  " + comment;
            return crlf ? line + "\r" : line;
        };
        // options that are there, in each part of the section
        for (const Range& range : ranges)
        {
            for (size_t i = range.begin; i < range.end; i++)
            {
                const ConfigLine parsed = parseConfigLine(lines[i]);
                for (size_t v = 0; v < values.size(); v++)
                {
                    if (!parsed.key.empty() && parsed.key == values[v].first)
                    {
                        std::string comment = parsed.comment == std::string::npos ? std::string() : lines[i].substr(parsed.comment);
                        if (!comment.empty() && comment.back() == '\r')
                            comment.pop_back();
                        lines[i] = lineFor(v, comment);
                        done[v]  = true;
                    }
                }
            }
        }
        // options that are only there commented out: the first such line
        for (const Range& range : ranges)
        {
            for (size_t i = range.begin; i < range.end; i++)
            {
                const size_t first = lines[i].find_first_not_of(" \t");
                if (first == std::string::npos || lines[i][first] != '#')
                    continue;
                const ConfigLine parsed = parseConfigLine(lines[i].substr(first + 1));
                for (size_t v = 0; v < values.size(); v++)
                {
                    if (!done[v] && !parsed.key.empty() && parsed.key == values[v].first && parsed.key.find(' ') == std::string::npos)
                    {
                        lines[i] = lineFor(v, "");
                        done[v]  = true;
                        break;
                    }
                }
            }
        }

        // the rest at the end of the section's last part, after its last line that isn't empty
        std::vector<std::string> added;
        for (size_t v = 0; v < values.size(); v++)
            if (!done[v])
                added.push_back(lineFor(v, ""));
        if (!added.empty())
        {
            if (ranges.empty())
            {
                if (!lines.empty() && !lines.back().empty() && lines.back() != "\r")
                    lines.push_back(crlf ? "\r" : "");
                lines.push_back("[" + section + "]" + (crlf ? "\r" : ""));
                lines.insert(lines.end(), added.begin(), added.end());
            }
            else
            {
                const Range& last = ranges.back();
                size_t       at   = last.end;
                while (at > last.begin && (lines[at - 1].empty() || lines[at - 1] == "\r"))
                    at--;
                lines.insert(lines.begin() + at, added.begin(), added.end());
            }
        }

        std::string result;
        for (const auto& line : lines)
            result += line + "\n";
        return result;
    }

    Config::SaveResult Config::saveOptions(const std::vector<std::pair<std::string, std::string>>& values)
    {
        SaveResult result;
        result.section = activePreset;
        for (const auto& [key, value] : values)
        {
            // (the active preset wins over it)
            if (activePreset.empty() && std::find(envKeys.begin(), envKeys.end(), key) != envKeys.end())
                result.shadowed.push_back(key);
        }

        const std::string inUse = !appConfigFilePath.empty() ? appConfigFilePath : configFilePath;
        std::string       text, before;
        if (!inUse.empty())
        {
            std::ifstream     file(inUse, std::ios::binary);
            std::stringstream content;
            content << file.rdbuf();
            // (there, but not to be read: without this it would be replaced by one that only has the new values)
            struct stat there = {};
            if ((!file.is_open() || file.bad()) && stat(inUse.c_str(), &there) == 0)
            {
                result.error = "can't read " + inUse;
                return result;
            }
            text = before = content.str();
            if (text.rfind("\xEF\xBB\xBF", 0) == 0)
                text = text.substr(3);
        }
        const std::string newText = setConfigOptionsInText(text, activePreset, values);

        // the file a link points to (a config kept with the user's other dotfiles): it's written, the link stays
        std::string target = inUse;
        if (!inUse.empty())
        {
            std::error_code       error;
            std::filesystem::path real = std::filesystem::canonical(inUse, error);
            if (!error)
                target = real.string();
        }
        auto folderOf = [](const std::string& path) {
            const size_t slash = path.rfind('/');
            return slash == std::string::npos ? std::string(".") : slash == 0 ? std::string("/") : path.substr(0, slash);
        };

        // written to a copy that replaces it (a crash can't leave half a file); a file that can be written in a folder
        // that can't, in place
        enum class Way
        {
            Replace,
            InPlace,
            None
        };
        auto wayFor = [&](const std::string& path) {
            const bool exists = access(path.c_str(), F_OK) == 0;
            if (path.empty() || (exists && access(path.c_str(), W_OK) != 0))
                return Way::None;
            if (access(folderOf(path).c_str(), W_OK) == 0)
                return Way::Replace;
            return exists ? Way::InPlace : Way::None;
        };
        Way  way    = wayFor(target);
        bool copied = false;
        if (way == Way::None)
        {
            // a config the user can't write (the system's /etc/vkPost.conf): a copy in ~/.config/vkPost, which is used
            // instead of it from then on. Not for a config that's chosen with VKPOST_CONFIG_FILE or is a game's own:
            // a copy wouldn't be used
            const bool chosen = !getEnv("VKPOST_CONFIG_FILE").empty() || (!getEnv("VKBASALT_CONFIG_FILE").empty() && inUse == getEnv("VKBASALT_CONFIG_FILE"));
            const std::string xdgConfig = getXdgDirectory("XDG_CONFIG_HOME", ".config");
            if (inUse.empty() && xdgConfig.empty())
            {
                result.error = "there is no config file and no home folder";
                return result;
            }
            if (xdgConfig.empty() || chosen || !appConfigFilePath.empty())
            {
                result.error = "can't write " + inUse;
                return result;
            }
            target = xdgConfig + "/vkPost/vkPost.conf";
            if (std::filesystem::exists(target) && target != inUse)
            {
                // a config of the user that isn't used (one before it in the search order is): leave it alone
                result.error = "can't write " + inUse + ", and " + target + " exists but isn't the config in use";
                return result;
            }
            std::error_code ignored;
            std::filesystem::create_directories(xdgConfig + "/vkPost", ignored);
            way    = Way::Replace;
            copied = true;
        }

        if (way == Way::InPlace)
        {
            // over what's there, which only ends after the new text when that was written: with a full disk the old one comes back,
            // its place is still there
            const auto write = [](int file, const std::string& content) {
                size_t done = 0;
                while (done < content.size())
                {
                    const ssize_t now = pwrite(file, content.data() + done, content.size() - done, off_t(done));
                    if (now < 0 && errno == EINTR)
                        continue;
                    if (now <= 0)
                        return false;
                    done += size_t(now);
                }
                return ftruncate(file, off_t(content.size())) == 0;
            };
            const int file = open(target.c_str(), O_WRONLY | O_CLOEXEC);
            bool      good = file >= 0 && write(file, newText);
            if (file >= 0 && !good)
                write(file, before);
            if (file >= 0 && close(file) != 0)
                good = false;
            if (!good)
            {
                result.error = "can't write " + target;
                return result;
            }
        }
        else
        {
            const std::string temporary = target + ".vkpost-new";
            {
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                file << newText;
                file.close();
                if (!file)
                {
                    std::remove(temporary.c_str());
                    result.error = "can't write " + target;
                    return result;
                }
            }
            struct stat old = {};
            if (stat(target.c_str(), &old) == 0)
                chmod(temporary.c_str(), old.st_mode & 07777);
            if (std::rename(temporary.c_str(), target.c_str()) != 0)
            {
                std::remove(temporary.c_str());
                result.error = "can't replace " + target;
                return result;
            }
        }
        result.saved = true;
        result.path  = copied || inUse.empty() ? target : inUse; // the name the user knows, also of a link
        return result;
    }
} // namespace vkPost
