#include "effect_fxaa.hpp"

#include <cstring>

#include "image_view.hpp"
#include "descriptor_set.hpp"
#include "buffer.hpp"
#include "renderpass.hpp"
#include "graphics_pipeline.hpp"
#include "framebuffer.hpp"
#include "shader.hpp"
#include "sampler.hpp"

#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "format.hpp"

namespace vkPost
{
    FxaaEffect::FxaaEffect(LogicalDevice*       pLogicalDevice,
                           VkFormat             format,
                           VkExtent2D           imageExtent,
                           std::vector<VkImage> inputImages,
                           std::vector<VkImage> outputImages,
                           Config*              pConfig)
    {
        const SpecConstants                   constants = fxaaConstants(pConfig, imageExtent.width, imageExtent.height, isFloatFormat(format));
        std::vector<VkSpecializationMapEntry> mapEntries;
        VkSpecializationInfo                  fragmentSpecializationInfo = specializationInfo(constants, mapEntries);

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = fxaa_frag;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }
    FxaaEffect::~FxaaEffect()
    {
    }
} // namespace vkPost
