#include "effect_cas.hpp"

#include <algorithm>
#include <cstddef>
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
#include "format.hpp"
#include "logger.hpp"

namespace vkPost
{
    CasEffect::CasEffect(LogicalDevice*       pLogicalDevice,
                         VkFormat             format,
                         VkExtent2D           imageExtent,
                         std::vector<VkImage> inputImages,
                         std::vector<VkImage> outputImages,
                         Config*              pConfig)
    {

        // at the defaults of the options added by vkPost the result is AMD's CAS
        struct
        {
            float    sharpness;
            float    denoise;
            VkBool32 lumaOnly;
            float    antiHalo;
            VkBool32 hdr;
        } specData;
        specData.sharpness = std::clamp(pConfig->getOption<float>("casSharpness", 0.4f), -10.0f, 10.0f);
        specData.denoise   = std::clamp(pConfig->getOption<float>("casDenoise", 0.0f), 0.0f, 1.0f);
        specData.lumaOnly  = pConfig->getOption<bool>("casLumaOnly", false) ? VK_TRUE : VK_FALSE;
        specData.antiHalo  = std::clamp(pConfig->getOption<float>("casAntiHalo", 0.0f), 0.0f, 1.0f);
        specData.hdr       = isFloatFormat(format) ? VK_TRUE : VK_FALSE;
        if (specData.hdr)
        {
            Logger::debug("cas: float swapchain, values above 1.0 are kept");
        }

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = cas_frag;

        const uint32_t           offsets[] = {offsetof(decltype(specData), sharpness),
                                              offsetof(decltype(specData), denoise),
                                              offsetof(decltype(specData), lumaOnly),
                                              offsetof(decltype(specData), antiHalo),
                                              offsetof(decltype(specData), hdr)};
        VkSpecializationMapEntry mapEntries[5];
        for (uint32_t i = 0; i < 5; i++)
        {
            mapEntries[i].constantID = i;
            mapEntries[i].offset     = offsets[i];
            mapEntries[i].size       = 4; // float and VkBool32
        }

        VkSpecializationInfo fragmentSpecializationInfo;
        fragmentSpecializationInfo.mapEntryCount = 5;
        fragmentSpecializationInfo.pMapEntries   = mapEntries;
        fragmentSpecializationInfo.dataSize      = sizeof(specData);
        fragmentSpecializationInfo.pData         = &specData;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }
    CasEffect::~CasEffect()
    {
    }
} // namespace vkPost
