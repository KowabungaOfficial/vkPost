#include "remote_control.hpp"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.hpp"
#include "logger.hpp"

namespace vkPost
{
    namespace
    {
        // a command file is small (the longest sets every setting there is at once); anything bigger isn't one of ours
        constexpr std::uintmax_t maxCommandSize = 16384;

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
            // renamed first to a name nobody sends commands to: a command written while the folder is being removed
            // would make it fail (a folder that isn't empty); what's left is removed by the next one to look for stale
            // folders, the lock being free then
            try
            {
                const std::filesystem::path folder(m_folder);
                const std::filesystem::path gone = folder.parent_path() / (".gone-" + folder.filename().string());
                std::error_code             error;
                std::filesystem::rename(folder, gone, error);
                const std::filesystem::path removing = error ? folder : gone;
                for (int attempt = 0; attempt < 3; attempt++)
                {
                    error.clear();
                    std::filesystem::remove_all(removing, error);
                    if (!error)
                        break;
                }
            }
            catch (const std::exception&)
            {
                // no memory: it stays there, and is a stale one
            }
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
            const std::string name = entry.path().filename().string();
            if (!entry.is_directory(error) || name.empty())
                continue;
            bool stale = false;
            if (name.rfind(".new-", 0) == 0)
            {
                // a folder being made takes a moment, and its lock file is there before it's locked: stale only after a
                // minute, when its lock is free or missing (the process ended while making it)
                std::error_code ageError;
                const auto      age = std::filesystem::file_time_type::clock::now() - std::filesystem::last_write_time(entry.path(), ageError);
                stale = !ageError && age > std::chrono::minutes(1) &&
                        (!std::filesystem::exists(entry.path() / "lock", error) || lockFree(entry.path() / "lock"));
            }
            else if (name.front() != '.' || name.rfind(".gone-", 0) == 0)
            {
                // a game's folder, or one a game that ended couldn't remove
                stale = lockFree(entry.path() / "lock");
            }
            if (stale)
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

        // getrandom rather than std::random_device, which, in the release files' static libstdc++, would need glibc 2.36
        // (arc4random) and can throw
        unsigned random = 0;
        if (getrandom(&random, sizeof(random), GRND_NONBLOCK) != static_cast<ssize_t>(sizeof(random)))
            random = static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count());
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "%06x", random & 0xffffff);
        const std::string name   = std::to_string(getpid()) + "-" + m_api + "-" + suffix;
        const std::string folder = root + "/" + name;
        // made under a name starting with "." and renamed when its lock is taken, so that nobody (another game removing
        // stale folders, the vkpost command, the Decky plugin) sees it without one
        const std::string staging = root + "/.new-" + name;
        std::filesystem::create_directories(staging + "/commands", error);
        if (error)
        {
            Logger::debug("remote control: can't create " + staging + ": " + error.message());
            return false;
        }
        m_lockFd = open((staging + "/lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (m_lockFd < 0 || flock(m_lockFd, LOCK_EX | LOCK_NB) != 0 || std::rename(staging.c_str(), folder.c_str()) != 0)
        {
            Logger::debug("remote control: can't set up " + folder);
            if (m_lockFd >= 0)
                close(m_lockFd);
            m_lockFd = -1;
            std::filesystem::remove_all(staging, error);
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

        // only files written there count: a symbolic link isn't followed (to whatever it points to), and links, pipes
        // and the like are removed; files starting with "." are still being written
        std::vector<std::filesystem::path> files;
        std::error_code                    error;
        for (const auto& entry : std::filesystem::directory_iterator(commandFolder, error))
        {
            const std::string name = entry.path().filename().string();
            if (name.empty() || name.front() == '.')
                continue;
            const auto type = entry.symlink_status(error).type();
            if (type == std::filesystem::file_type::regular)
                files.push_back(entry.path());
            else if (type != std::filesystem::file_type::directory && !error)
                std::filesystem::remove(entry.path(), error);
        }
        std::sort(files.begin(), files.end());
        for (const auto& file : files)
        {
            const std::uintmax_t size = std::filesystem::file_size(file, error);
            if (!error && size > maxCommandSize)
                Logger::warn("a command of " + std::to_string(size) + " bytes is too long");
            if (!error && size <= maxCommandSize)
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
            file.close(); // (a full disk is only found out now)
            if (!file)
                return;
        }
        if (std::rename(temporary.c_str(), (m_folder + "/state").c_str()) == 0)
            m_lastState = state;
    }

    bool RemoteControl::publishFile(const std::string& name, const std::string& content)
    {
        if (m_folder.empty())
            return false;
        const std::string temporary = m_folder + "/." + name;
        {
            std::ofstream file(temporary, std::ios::trunc);
            file << content;
            file.close();
            if (!file)
                return false;
        }
        return std::rename(temporary.c_str(), (m_folder + "/" + name).c_str()) == 0;
    }
} // namespace vkPost
