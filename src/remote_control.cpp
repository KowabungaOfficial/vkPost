#include "remote_control.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.hpp"
#include "logger.hpp"

namespace vkPost
{
    namespace
    {
        // a command file is small; anything bigger isn't one of ours
        constexpr std::uintmax_t maxCommandSize = 4096;

        bool lockFree(const std::filesystem::path& lockFile)
        {
            const int fd = open(lockFile.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0)
                return errno == ENOENT;
            const bool free = flock(fd, LOCK_EX | LOCK_NB) == 0;
            close(fd);
            return free;
        }

        std::string trim(std::string text)
        {
            const size_t first = text.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
                return "";
            const size_t last = text.find_last_not_of(" \t\r\n");
            return text.substr(first, last - first + 1);
        }
    } // namespace

    RemoteControl::RemoteControl(std::string api) : m_api(std::move(api))
    {
    }

    RemoteControl::~RemoteControl()
    {
        // a child the game forked has a copy of this, and its exit must not take the game's folder away
        if (!m_folder.empty() && getpid() == m_pid)
        {
            std::error_code error;
            std::filesystem::remove_all(m_folder, error);
        }
        if (m_lockFd >= 0)
            close(m_lockFd);
    }

    std::string RemoteControl::controlRoot()
    {
        const std::string cache = userCacheDirectory();
        return cache.empty() ? std::string() : cache + "/vkPost/control";
    }

    void RemoteControl::removeStale(const std::string& root)
    {
        std::error_code error;
        if (root.empty() || !std::filesystem::is_directory(root, error))
            return;
        for (const auto& entry : std::filesystem::directory_iterator(root, error))
        {
            if (!entry.is_directory(error) || entry.path().filename().string().front() == '.')
                continue;
            if (lockFree(entry.path() / "lock"))
            {
                std::error_code ignored;
                std::filesystem::remove_all(entry.path(), ignored);
            }
        }
    }

    bool RemoteControl::create()
    {
        const std::string root = controlRoot();
        if (root.empty())
            return false;
        std::error_code error;
        std::filesystem::create_directories(root, error);
        if (error)
        {
            Logger::debug("remote control: can't create " + root + ": " + error.message());
            return false;
        }
        removeStale(root);

        std::random_device random;
        char               suffix[16];
        std::snprintf(suffix, sizeof(suffix), "%06x", static_cast<unsigned>(random()) & 0xffffff);
        const std::string folder = root + "/" + std::to_string(getpid()) + "-" + m_api + "-" + suffix;
        std::filesystem::create_directories(folder + "/commands", error);
        if (error)
        {
            Logger::debug("remote control: can't create " + folder + ": " + error.message());
            return false;
        }
        m_lockFd = open((folder + "/lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (m_lockFd < 0 || flock(m_lockFd, LOCK_EX | LOCK_NB) != 0)
        {
            Logger::debug("remote control: can't lock " + folder + "/lock");
            std::filesystem::remove_all(folder, error);
            return false;
        }
        m_folder = folder;
        m_pid    = getpid();
        Logger::debug("remote control: " + folder);
        return true;
    }

    std::vector<std::string> RemoteControl::poll(uint64_t nowNs)
    {
        std::vector<std::string> commands;
        if (m_failed || (!m_folder.empty() && getpid() != m_pid)) // not in a forked child
            return commands;
        if (m_folder.empty() && !create())
        {
            m_failed = true;
            return commands;
        }
        if (m_lastCheckNs != 0 && nowNs - m_lastCheckNs < 100000000)
            return commands;
        m_lastCheckNs = nowNs;

        // the folder changes when a command is renamed into it
        const std::string commandFolder = m_folder + "/commands";
        struct stat       info{};
        if (stat(commandFolder.c_str(), &info) != 0)
            return commands;
        // (and once a second anyway: on file systems with coarse times a command can come in the same tick as the last look)
        const int64_t modified = int64_t(info.st_mtim.tv_sec) * 1000000000 + info.st_mtim.tv_nsec;
        if (modified == m_lastModified && nowNs - m_lastScanNs < 1000000000)
            return commands;
        m_lastModified = modified;
        m_lastScanNs   = nowNs;

        std::vector<std::filesystem::path> files;
        std::error_code                    error;
        for (const auto& entry : std::filesystem::directory_iterator(commandFolder, error))
        {
            const std::string name = entry.path().filename().string();
            if (!name.empty() && name.front() != '.' && entry.is_regular_file(error))
                files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
        for (const auto& file : files)
        {
            if (std::filesystem::file_size(file, error) <= maxCommandSize && !error)
            {
                std::ifstream     stream(file);
                std::stringstream text;
                text << stream.rdbuf();
                std::istringstream lines(text.str());
                for (std::string line; std::getline(lines, line);)
                {
                    line = trim(line);
                    if (!line.empty())
                        commands.push_back(line);
                }
            }
            std::filesystem::remove(file, error);
        }
        return commands;
    }

    void RemoteControl::publish(const std::string& state)
    {
        if (m_folder.empty() || state == m_lastState)
            return;
        const std::string temporary = m_folder + "/.state";
        {
            std::ofstream file(temporary, std::ios::trunc);
            file << state;
            if (!file)
                return;
        }
        if (std::rename(temporary.c_str(), (m_folder + "/state").c_str()) == 0)
            m_lastState = state;
    }
} // namespace vkPost
