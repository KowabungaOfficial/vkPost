#include "effect_color.hpp"

#include <algorithm>

#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "format.hpp"

namespace vkPost
{
    ColorEffect::ColorEffect(LogicalDevice*       pLogicalDevice,
                             VkFormat             format,
                             VkExtent2D           imageExtent,
                             std::vector<VkImage> inputImages,
                             std::vector<VkImage> outputImages,
                             Config*              pConfig)
    {
        const SpecConstants                   constants = colorConstants(pConfig, isFloatFormat(format));
        std::vector<VkSpecializationMapEntry> mapEntries;
        VkSpecializationInfo                  fragmentSpecializationInfo = specializationInfo(constants, mapEntries);

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = color_frag;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }

    ColorEffect::~ColorEffect()
    {
    }
} // namespace vkPost
