#pragma once

#include <vector>

#include "vulkan_include.hpp"

#include "effect_simple.hpp"
#include "config.hpp"

namespace vkPost
{
    // RCAS, the sharpening of AMD FidelityFX Super Resolution 1 (rcasSharpness, rcasDenoise)
    class RcasEffect : public SimpleEffect
    {
    public:
        RcasEffect(LogicalDevice*       pLogicalDevice,
                   VkFormat             format,
                   VkExtent2D           imageExtent,
                   std::vector<VkImage> inputImages,
                   std::vector<VkImage> outputImages,
                   Config*              pConfig);
        ~RcasEffect();
    };
} // namespace vkPost
