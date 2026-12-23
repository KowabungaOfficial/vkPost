#pragma once

#include <vector>

#include "vulkan_include.hpp"

#include "effect_params.hpp"

namespace vkPost
{
    // VkSpecializationInfo for the constants of a built-in effect (constant ID i at offset 4 * i); valid as long as
    // constants and entries are
    inline VkSpecializationInfo specializationInfo(const SpecConstants& constants, std::vector<VkSpecializationMapEntry>& entries)
    {
        entries.resize(constants.values.size());
        for (uint32_t i = 0; i < entries.size(); i++)
        {
            entries[i].constantID = i;
            entries[i].offset     = i * sizeof(uint32_t);
            entries[i].size       = sizeof(uint32_t);
        }
        VkSpecializationInfo info;
        info.mapEntryCount = static_cast<uint32_t>(entries.size());
        info.pMapEntries   = entries.data();
        info.dataSize      = constants.values.size() * sizeof(uint32_t);
        info.pData         = constants.values.data();
        return info;
    }
} // namespace vkPost
