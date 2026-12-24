#pragma once

#include "logical_device.hpp"

namespace vkPost
{
    class Config;

    // vkPost's own Vulkan pipeline cache, kept on disk per GPU and driver (see disk_cache.hpp): every pipeline of the
    // effects is created with it, so a game starts with its compiled shaders already there, also with drivers that
    // don't cache them themselves. Nothing happens if shaderCache = off or the cache can't be created.
    void createPipelineCache(LogicalDevice* pLogicalDevice, Config* config);

    // writes the cache to disk if it has grown since it was read or last written (after effects were built)
    void savePipelineCache(LogicalDevice* pLogicalDevice);

    // saves and destroys the cache, before the device is destroyed
    void destroyPipelineCache(LogicalDevice* pLogicalDevice);
} // namespace vkPost
