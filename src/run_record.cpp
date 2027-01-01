#include "run_record.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "config.hpp"
#include "config_paths.hpp"
#include "logger.hpp"

namespace vkPost
{
    namespace
    {
        // a line of the file: no line breaks, not endless
        std::string oneLine(std::string value)
        {
            std::replace_if(value.begin(), value.end(), [](unsigned char c) { return c < 0x20; }, ' ');
            if (value.size() > 600)
                value = value.substr(0, 600) + "...";
            return value;
        }
    } // namespace

    RunRecord& runRecord()
    {
        // never destroyed: games present until the very end of the process
        static RunRecord* record = new RunRecord();
        return *record;
    }

    std::string RunRecord::folder()
    {
        const std::string cache = userCacheDirectory();
        return cache.empty() ? std::string() : cache + "/vkPost/games";
    }

    std::string RunRecord::fileName(const std::string& app)
    {
        std::string name;
        for (unsigned char c : app)
            name += c < 0x20 || c == '/' || c == '\\' ? '_' : char(c);
        while (!name.empty() && name.front() == '.')
            name.erase(0, 1); // no hidden files, and no "." or ".."
        if (name.size() > 120)
            name.resize(120);
        return name.empty() ? "unknown" : name;
    }

    std::string RunRecord::lastApi(const std::string& app)
    {
        const std::string where = folder();
        if (where.empty())
            return "";
        std::ifstream file(where + "/" + fileName(app));
        std::string   line, api;
        while (std::getline(file, line))
        {
            if (line.compare(0, 4, "api=") == 0)
                api = line.substr(4);
            else if (line.compare(0, 12, "through=Zink") == 0)
                return "opengl";
        }
        return api;
    }

    void RunRecord::removeOld(const std::string& folder, size_t keep)
    {
        std::error_code                                                                error;
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        for (const auto& entry : std::filesystem::directory_iterator(folder, error))
        {
            std::error_code ignored;
            if (entry.is_regular_file(ignored))
                files.emplace_back(entry.last_write_time(ignored), entry.path());
        }
        if (files.size() <= keep)
            return;
        std::sort(files.begin(), files.end());
        for (size_t i = 0; i + keep < files.size(); i++)
        {
            std::error_code ignored;
            std::filesystem::remove(files[i].second, ignored);
        }
    }

    void RunRecord::start(Config* config, const std::string& api)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!path.empty())
                return;
            const std::string where = folder();
            if (where.empty() || config->getAppName() == "vulkaninfo")
                return;
            path = where + "/" + fileName(config->getAppName());
        }
        set("app", config->getAppName());
        set("api", api);
        set("version", VKPOST_VERSION);
        set("bits", std::to_string(sizeof(void*) * 8));
        set("time", std::to_string(static_cast<long long>(std::time(nullptr))));
        // Steam gives its games their number, which is how its name and settings are found
        for (const char* variable : {"SteamAppId", "SteamGameId", "STEAM_COMPAT_APP_ID"})
        {
            const char* id = std::getenv(variable);
            if (id && *id && std::string(id) != "0")
            {
                set("steam", id);
                break;
            }
        }
        std::error_code error;
        const auto      exe = std::filesystem::read_symlink("/proc/self/exe", error);
        if (!error)
            set("exe", exe.string());
    }

    bool RunRecord::started() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return !path.empty();
    }

    void RunRecord::set(const std::string& key, const std::string& value)
    {
        setAll(key, value.empty() ? std::vector<std::string>() : std::vector<std::string>{value});
    }

    void RunRecord::setAll(const std::string& key, const std::vector<std::string>& newValues)
    {
        std::vector<std::string> clean;
        for (const auto& value : newValues)
            clean.push_back(oneLine(value));
        std::lock_guard<std::mutex> lock(mutex);
        auto                        it = values.find(key);
        if (it == values.end() ? clean.empty() : it->second == clean)
            return;
        if (clean.empty())
            values.erase(it);
        else
            values[key] = std::move(clean);
        changed = true;
    }

    void RunRecord::setChain(Config* config, const std::vector<std::string>& effects, const std::vector<std::string>& errors,
                             const std::vector<std::string>& problems)
    {
        std::string chain;
        for (const auto& effect : effects)
            chain += (chain.empty() ? "" : ",") + effect;
        set("effects", chain.empty() ? "none" : chain);
        set("preset", config->getActivePreset());
        std::vector<std::string> files;
        if (!config->getAppConfigFilePath().empty())
            files.push_back(config->getAppConfigFilePath());
        if (!config->getConfigFilePath().empty())
            files.push_back(config->getConfigFilePath());
        setAll("config", files);
        setAll("error", errors);
        setAll("problem", problems);
        write();
    }

    std::string RunRecord::text() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::string                 result;
        for (const auto& [key, all] : values)
            for (const auto& value : all)
                result += key + "=" + value + "\n";
        return result;
    }

    void RunRecord::write()
    {
        const std::string content = text();
        std::string       target;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (path.empty() || !changed)
                return;
            changed = false;
            target  = path;
        }
        std::error_code             error;
        const std::filesystem::path file(target);
        if (!std::filesystem::is_directory(file.parent_path(), error))
        {
            std::filesystem::create_directories(file.parent_path(), error);
            if (error)
            {
                Logger::debug("no record of this run: can't create " + file.parent_path().string() + ": " + error.message());
                return;
            }
        }
        else if (!std::filesystem::exists(file, error))
        {
            removeOld(file.parent_path().string(), 99);
        }
        // written next to it and renamed: whoever reads it never sees half of it
        const std::string temporary = file.parent_path().string() + "/.new-" + std::to_string(getpid());
        {
            std::ofstream out(temporary, std::ios::trunc);
            out << content;
            out.close(); // (a full disk is only found out now)
            if (!out)
            {
                Logger::debug("no record of this run: can't write " + temporary);
                std::filesystem::remove(temporary, error);
                return;
            }
        }
        std::filesystem::rename(temporary, file, error);
        if (error)
            std::filesystem::remove(temporary, error);
    }
} // namespace vkPost
