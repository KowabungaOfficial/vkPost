#include "disk_cache.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "config.hpp"
#include "logger.hpp"

namespace vkPost
{
    bool shaderCacheEnabled(Config* config)
    {
        return !config || config->getOption<bool>("shaderCache", true);
    }

    std::string cacheDirectory(const std::string& kind)
    {
        const std::string base = userCacheDirectory();
        if (base.empty())
            return {};
        const std::string dir = base + "/vkPost/" + kind;
        std::error_code   error;
        std::filesystem::create_directories(dir, error);
        if (error && !std::filesystem::is_directory(dir))
        {
            Logger::debug("can't create the cache folder " + dir + ": " + error.message());
            return {};
        }
        return dir;
    }

    std::optional<std::vector<uint8_t>> readCacheFile(const std::string& path, size_t maxSize)
    {
        std::error_code error;
        const auto      size = std::filesystem::file_size(path, error);
        if (error || size == 0 || size > maxSize)
            return std::nullopt;
        std::ifstream        file(path, std::ios::binary);
        std::vector<uint8_t> data(size);
        if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size)))
            return std::nullopt;
        return data;
    }

    namespace
    {
        void pruneFolder(const std::filesystem::path& dir, uint64_t maxSize)
        {
            struct File
            {
                std::filesystem::path           path;
                std::filesystem::file_time_type time;
                uintmax_t                       size;
            };
            std::vector<File> files;
            uint64_t          total = 0;
            std::error_code   error;
            for (const auto& entry : std::filesystem::directory_iterator(dir, error))
            {
                if (!entry.is_regular_file(error))
                    continue;
                File file{entry.path(), entry.last_write_time(error), entry.file_size(error)};
                total += file.size;
                files.push_back(file);
            }
            if (total <= maxSize)
                return;
            std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.time < b.time; });
            for (const auto& file : files)
            {
                if (total <= maxSize * 3 / 4) // some room, so that this doesn't run at every write
                    break;
                if (std::filesystem::remove(file.path, error))
                    total -= file.size;
            }
        }
    } // namespace

    bool writeCacheFile(const std::string& path, const void* data, size_t size, uint64_t maxFolderSize)
    {
        const std::string temporary = path + ".tmp" + std::to_string(getpid());
        {
            std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
            file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
            file.close(); // (a full disk is only found out now)
            if (!file)
            {
                std::remove(temporary.c_str());
                return false;
            }
        }
        if (std::rename(temporary.c_str(), path.c_str()) != 0)
        {
            std::remove(temporary.c_str());
            return false;
        }
        pruneFolder(std::filesystem::path(path).parent_path(), maxFolderSize);
        return true;
    }

    std::string hashHex(const std::string& data)
    {
        // two 64-bit FNV-1a hashes with different starting values, the second over the data and its length
        uint64_t a = 0xcbf29ce484222325ull;
        uint64_t b = 0x84222325cbf29ce4ull ^ data.size();
        for (unsigned char c : data)
        {
            a = (a ^ c) * 0x100000001b3ull;
            b = (b ^ c) * 0x100000001b3ull;
            b ^= b >> 29;
        }
        char text[33];
        std::snprintf(text, sizeof(text), "%016llx%016llx", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
        return text;
    }
} // namespace vkPost
