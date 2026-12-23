#include "effect_dls.hpp"

#include <algorithm>
#include <cstring>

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

namespace vkPost
{
    DlsEffect::DlsEffect(LogicalDevice*       pLogicalDevice,
                         VkFormat             format,
                         VkExtent2D           imageExtent,
                         std::vector<VkImage> inputImages,
                         std::vector<VkImage> outputImages,
                         Config*              pConfig)
    {
        // NVIDIA's shader expects both in 0..1. Sharpness above about 1.15 divides by zero in the kernel, below 0 it blurs.
        float    sharpness = std::clamp(pConfig->getOption<float>("dlsSharpness", 0.5f), -1.0f, 1.0f);
        float    denoise   = std::clamp(pConfig->getOption<float>("dlsDenoise", 0.17f), 0.0f, 1.0f);
        VkBool32 hdr       = isFloatFormat(format) ? VK_TRUE : VK_FALSE;

        uint32_t specData[3];
        std::memcpy(&specData[0], &sharpness, 4);
        std::memcpy(&specData[1], &denoise, 4);
        specData[2] = hdr;

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = dls_frag;

        VkSpecializationMapEntry mapEntries[3];
        for (uint32_t i = 0; i < 3; i++)
        {
            mapEntries[i].constantID = i;
            mapEntries[i].offset     = i * 4;
            mapEntries[i].size       = 4;
        }

        // all three: this used to say 1, so dlsDenoise was never used (always 0.17)
        VkSpecializationInfo fragmentSpecializationInfo;
        fragmentSpecializationInfo.mapEntryCount = 3;
        fragmentSpecializationInfo.pMapEntries   = mapEntries;
        fragmentSpecializationInfo.dataSize      = sizeof(specData);
        fragmentSpecializationInfo.pData         = specData;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }
    DlsEffect::~DlsEffect()
    {
    }
} // namespace vkPost
