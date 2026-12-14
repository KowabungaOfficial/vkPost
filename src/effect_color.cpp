#include "effect_color.hpp"

#include <algorithm>

#include "shader_sources.hpp"

namespace vkPost
{
    ColorEffect::ColorEffect(LogicalDevice*       pLogicalDevice,
                             VkFormat             format,
                             VkExtent2D           imageExtent,
                             std::vector<VkImage> inputImages,
                             std::vector<VkImage> outputImages,
                             Config*              pConfig)
    {
        struct
        {
            float brightness;
            float contrast;
            float gamma;
            float saturation;
            float vibrance;
            float temperature;
        } options;

        options.brightness  = std::clamp(pConfig->getOption<float>("colorBrightness", 0.0f), -1.0f, 1.0f);
        options.contrast    = std::clamp(pConfig->getOption<float>("colorContrast", 1.0f), 0.0f, 2.0f);
        options.gamma       = std::clamp(pConfig->getOption<float>("colorGamma", 1.0f), 0.1f, 10.0f);
        options.saturation  = std::clamp(pConfig->getOption<float>("colorSaturation", 1.0f), 0.0f, 2.0f);
        options.vibrance    = std::clamp(pConfig->getOption<float>("colorVibrance", 0.0f), -1.0f, 1.0f);
        options.temperature = std::clamp(pConfig->getOption<float>("colorTemperature", 0.0f), -1.0f, 1.0f);

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = color_frag;

        std::vector<VkSpecializationMapEntry> specMapEntries(6);
        for (uint32_t i = 0; i < specMapEntries.size(); i++)
        {
            specMapEntries[i].constantID = i;
            specMapEntries[i].offset     = sizeof(float) * i;
            specMapEntries[i].size       = sizeof(float);
        }

        VkSpecializationInfo fragmentSpecializationInfo;
        fragmentSpecializationInfo.mapEntryCount = specMapEntries.size();
        fragmentSpecializationInfo.pMapEntries   = specMapEntries.data();
        fragmentSpecializationInfo.dataSize      = sizeof(options);
        fragmentSpecializationInfo.pData         = &options;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }

    ColorEffect::~ColorEffect()
    {
    }
} // namespace vkPost
