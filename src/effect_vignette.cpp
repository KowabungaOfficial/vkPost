#include "effect_vignette.hpp"

#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "format.hpp"

namespace vkPost
{
    VignetteEffect::VignetteEffect(LogicalDevice*       pLogicalDevice,
                                   VkFormat             format,
                                   VkExtent2D           imageExtent,
                                   std::vector<VkImage> inputImages,
                                   std::vector<VkImage> outputImages,
                                   Config*              pConfig,
                                   bool                 hdr10)
    {
        const SpecConstants constants =
            vignetteConstants(pConfig, imageExtent.width, imageExtent.height, isFloatFormat(format) ? 1 : (hdr10 ? 2 : 0));
        std::vector<VkSpecializationMapEntry> mapEntries;
        VkSpecializationInfo                  fragmentSpecializationInfo = specializationInfo(constants, mapEntries);

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = vignette_frag;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }

    VignetteEffect::~VignetteEffect()
    {
    }
} // namespace vkPost
