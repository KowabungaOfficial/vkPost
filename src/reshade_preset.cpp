#include "reshade_preset.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>

#include "logger.hpp"

namespace vkPost
{
    namespace
    {
        std::string trim(const std::string& text)
        {
            const size_t first = text.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
                return {};
            const size_t last = text.find_last_not_of(" \t\r\n");
            return text.substr(first, last - first + 1);
        }

        std::string lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
            return text;
        }

        std::vector<std::string> splitList(const std::string& text)
        {
            std::vector<std::string> items;
            std::stringstream        stream(text);
            std::string              item;
            while (std::getline(stream, item, ','))
            {
                item = trim(item);
                if (!item.empty())
                    items.push_back(item);
            }
            return items;
        }

        ReshadePreset::Technique parseTechnique(const std::string& entry)
        {
            const size_t at = entry.find('@');
            if (at == std::string::npos)
                return {entry, {}};
            return {trim(entry.substr(0, at)), trim(entry.substr(at + 1))};
        }
    } // namespace

    std::vector<std::pair<std::string, std::string>> parseReshadeDefinitions(const std::string& text)
    {
        std::vector<std::pair<std::string, std::string>> definitions;
        for (const std::string& item : splitList(text))
        {
            const size_t equals = item.find('=');
            std::string  name   = trim(item.substr(0, equals));
            if (name.empty())
                continue;
            definitions.emplace_back(name, equals == std::string::npos ? std::string("1") : trim(item.substr(equals + 1)));
        }
        return definitions;
    }

    const std::string* ReshadePreset::setting(const std::string& file, const std::string& name) const
    {
        for (const auto& [section, values] : settings)
        {
            if (lower(section) != lower(file))
                continue;
            auto value = values.find(name);
            if (value != values.end())
                return &value->second;
        }
        return nullptr;
    }

    std::vector<std::pair<std::string, std::string>> ReshadePreset::definitionsFor(const std::string& file) const
    {
        std::vector<std::pair<std::string, std::string>> result = definitions;
        for (const auto& [section, list] : fileDefinitions)
        {
            if (lower(section) == lower(file))
                result.insert(result.end(), list.begin(), list.end());
        }
        return result;
    }

    ReshadePreset parseReshadePreset(const std::string& text, const std::string& path)
    {
        ReshadePreset preset;
        preset.path = path;

        std::vector<ReshadePreset::Technique> enabled;
        std::vector<ReshadePreset::Technique> sorting;
        std::string                           section;
        std::istringstream                    stream(text);
        std::string                           line;
        bool                                  first = true;
        while (std::getline(stream, line))
        {
            if (first && line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0)
                line.erase(0, 3); // UTF-8 byte order mark
            first = false;
            line  = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;
            if (line.front() == '[' && line.back() == ']')
            {
                section = trim(line.substr(1, line.size() - 2));
                continue;
            }
            const size_t equals = line.find('=');
            if (equals == std::string::npos)
                continue;
            const std::string key   = trim(line.substr(0, equals));
            const std::string value = trim(line.substr(equals + 1));
            if (key.empty())
                continue;

            if (section.empty())
            {
                if (key == "Techniques")
                {
                    enabled.clear();
                    for (const auto& entry : splitList(value))
                        enabled.push_back(parseTechnique(entry));
                }
                else if (key == "TechniqueSorting")
                {
                    sorting.clear();
                    for (const auto& entry : splitList(value))
                        sorting.push_back(parseTechnique(entry));
                }
                else if (key == "PreprocessorDefinitions")
                {
                    preset.definitions = parseReshadeDefinitions(value);
                }
                // other global keys (key bindings, ...) are for ReShade's UI
            }
            else if (key == "PreprocessorDefinitions")
            {
                preset.fileDefinitions[section] = parseReshadeDefinitions(value);
            }
            else
            {
                preset.settings[section][key] = value;
            }
        }

        // the order of TechniqueSorting, for the techniques that are on; ones it doesn't list keep their own order after
        auto same = [](const ReshadePreset::Technique& a, const ReshadePreset::Technique& b) {
            return a.name == b.name && lower(a.file) == lower(b.file);
        };
        for (const auto& technique : sorting)
        {
            if (std::any_of(enabled.begin(), enabled.end(), [&](const auto& t) { return same(t, technique); })
                && std::none_of(preset.techniques.begin(), preset.techniques.end(), [&](const auto& t) { return same(t, technique); }))
            {
                preset.techniques.push_back(technique);
            }
        }
        for (const auto& technique : enabled)
        {
            if (std::none_of(preset.techniques.begin(), preset.techniques.end(), [&](const auto& t) { return same(t, technique); }))
                preset.techniques.push_back(technique);
        }
        return preset;
    }

    std::shared_ptr<const ReshadePreset> loadReshadePreset(const std::string& path)
    {
        struct Entry
        {
            std::filesystem::file_time_type      time;
            uintmax_t                            size = 0;
            std::shared_ptr<const ReshadePreset> preset;
        };
        static std::mutex                   mutex;
        static std::map<std::string, Entry> cache;

        std::error_code error;
        const auto      time = std::filesystem::last_write_time(path, error);
        const auto      size = error ? 0 : std::filesystem::file_size(path, error);
        if (error || !std::filesystem::is_regular_file(path, error))
        {
            throw std::runtime_error("can't read the ReShade preset " + path);
        }

        std::lock_guard lock(mutex);
        auto            cached = cache.find(path);
        if (cached != cache.end() && cached->second.time == time && cached->second.size == size)
        {
            return cached->second.preset;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("can't read the ReShade preset " + path);
        }
        std::stringstream text;
        text << file.rdbuf();
        auto preset = std::make_shared<const ReshadePreset>(parseReshadePreset(text.str(), path));
        Logger::info("ReShade preset " + path + ": " + std::to_string(preset->techniques.size()) + " techniques on");
        cache[path] = {time, size, preset};
        return preset;
    }

    bool isReshadePresetFile(const std::string& path)
    {
        return path.size() > 4 && lower(path.substr(path.size() - 4)) == ".ini";
    }
} // namespace vkPost
