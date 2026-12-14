#ifndef EFFECT_COLOR_HPP_INCLUDED
#define EFFECT_COLOR_HPP_INCLUDED
#include <vector>
#include <string>

#include "vulkan_include.hpp"

#include "effect_simple.hpp"
#include "config.hpp"

namespace vkPost
{
    // Basic color correction without needing ReShade shaders:
    // brightness, contrast, gamma, saturation, vibrance and temperature
    class ColorEffect : public SimpleEffect
    {
    public:
        ColorEffect(LogicalDevice*       pLogicalDevice,
                    VkFormat             format,
                    VkExtent2D           imageExtent,
                    std::vector<VkImage> inputImages,
                    std::vector<VkImage> outputImages,
                    Config*              pConfig);
        ~ColorEffect();
    };
} // namespace vkPost

#endif // EFFECT_COLOR_HPP_INCLUDED
