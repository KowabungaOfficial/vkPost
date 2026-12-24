#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vkPost
{
    class Config;

    // vkPost's caches on disk (compiled shaders), in $XDG_CACHE_HOME/vkPost/<kind>, else ~/.cache/vkPost/<kind>.
    // They make games with many ReShade shaders start and reload faster, also with drivers that don't cache compiled
    // shaders themselves or have their cache turned off. `shaderCache = off` in the config turns them off.

    // whether the caches are used (the config option shaderCache, default on)
    bool shaderCacheEnabled(Config* config);

    // the folder of a cache, created if needed; empty if there is none (no home folder, can't be created)
    std::string cacheDirectory(const std::string& kind);

    // the content of a cache file, if it exists and isn't bigger than maxSize
    std::optional<std::vector<uint8_t>> readCacheFile(const std::string& path, size_t maxSize = 256u << 20);

    // writes a cache file atomically (a temporary file renamed), so that a game that crashes or runs twice never leaves
    // half a file; then removes the oldest files of the folder while it holds more than maxFolderSize bytes
    bool writeCacheFile(const std::string& path, const void* data, size_t size, uint64_t maxFolderSize = 256u << 20);

    // a 128-bit hash of data as 32 hex digits, for cache file names (not for security)
    std::string hashHex(const std::string& data);
} // namespace vkPost
