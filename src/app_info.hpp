#pragma once

#include <string>
#include <vector>

namespace vkPost
{
    // The name used for per-application configs and the bypass list. For a native game it's the file name of the
    // executable ("vkcube"). For Wine and Proton games, whose executable is wine64-preloader or similar, it's the name of
    // the Windows executable without .exe ("Cyberpunk2077" for "Z:\...\bin\x64\Cyberpunk2077.exe").
    // exePath: target of /proc/self/exe, args: /proc/self/cmdline split at the NUL bytes
    std::string detectAppName(const std::string& exePath, const std::vector<std::string>& args);

    // detectAppName for the running process; VKPOST_APP_NAME overrides it
    std::string currentAppName();
} // namespace vkPost
