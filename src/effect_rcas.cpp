#include "effect_rcas.hpp"

#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "format.hpp"

namespace vkPost
{
    RcasEffect::RcasEffect(LogicalDevice*       pLogicalDevice,
                           VkFormat             format,
                           VkExtent2D           imageExtent,
                           std::vector<VkImage> inputImages,
                           std::vector<VkImage> outputImages,
                           Config*              pConfig)
    {
        const SpecConstants                   constants = rcasConstants(pConfig, isFloatFormat(format));
        std::vector<VkSpecializationMapEntry> mapEntries;
        VkSpecializationInfo                  fragmentSpecializationInfo = specializationInfo(constants, mapEntries);

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = rcas_frag;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }

    RcasEffect::~RcasEffect()
    {
    }
} // namespace vkPost
