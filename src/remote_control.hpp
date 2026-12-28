#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    // Control from outside of the game: the `vkpost` command (`vkpost toggle`, `vkpost preset next`, ...) and the Steam
    // Deck plugin. Each process that shows effects has a folder of its own,
    //
    //   <cache folder>/vkPost/control/<pid>-<api>-<random>/
    //       state      what it shows (app, api, effects on/off, preset, presets, effects), "key=value" lines, rewritten
    //                  when that changes
    //       lock       locked (flock) while the process runs: a folder whose lock can be taken belongs to a process
    //                  that is gone, and is removed
    //       commands/  a file per command, written under a name that starts with "." and renamed, read and deleted
    //                  here in the order of their names
    //
    // The cache folder is $XDG_CACHE_HOME or ~/.cache, which Steam's container runtime shares with the host; Flatpak
    // games have theirs in ~/.var/app/<app>/cache, where the vkpost command looks too.
    class RemoteControl
    {
    public:
        // api: "vulkan" or "opengl"
        explicit RemoteControl(std::string api);
        ~RemoteControl();

        RemoteControl(const RemoteControl&)            = delete;
        RemoteControl& operator=(const RemoteControl&) = delete;

        // The commands that arrived since the last call, one per entry ("toggle", "preset next", ...). Creates the
        // folder on the first call; looks at most every 100 ms (a stat() of the commands folder).
        std::vector<std::string> poll(uint64_t nowNs);

        // writes the state file when it differs from the last one
        void publish(const std::string& state);
        // writes another file of the folder (the settings of the effects in use), false if it couldn't
        bool publishFile(const std::string& name, const std::string& content);

        // the folder of this process, empty until the first poll or if it couldn't be created
        const std::string& folder() const { return m_folder; }

        // the control folder of this user: <cache folder>/vkPost/control
        static std::string controlRoot();

        // removes the folders of processes that are gone (their lock can be taken)
        static void removeStale(const std::string& root);

    private:
        bool create();

        std::string m_api;
        std::string m_folder;
        std::string m_lastState;
        int         m_lockFd       = -1;
        int         m_pid          = 0; // of the process that made the folder
        bool        m_failed       = false;
        uint64_t    m_lastCheckNs  = 0;
        uint64_t    m_lastScanNs   = 0;
        int64_t     m_lastModified = -1; // of the commands folder, in nanoseconds
    };
} // namespace vkPost
