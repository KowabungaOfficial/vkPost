#pragma once

#include <vector>

#include "vulkan_include.hpp"

#include "effect_simple.hpp"
#include "config.hpp"

namespace vkPost
{
    // darker corners (vignetteStrength, vignetteRadius, vignetteSoftness)
    class VignetteEffect : public SimpleEffect
    {
    public:
        VignetteEffect(LogicalDevice*       pLogicalDevice,
                       VkFormat             format,
                       VkExtent2D           imageExtent,
                       std::vector<VkImage> inputImages,
                       std::vector<VkImage> outputImages,
                       Config*              pConfig,
                       bool                 hdr10 = false);
        ~VignetteEffect();
    };
} // namespace vkPost
