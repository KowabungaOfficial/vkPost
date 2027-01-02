#ifndef SAMPLER_SETTINGS_HPP_INCLUDED
#define SAMPLER_SETTINGS_HPP_INCLUDED

#include <algorithm>

#include "vulkan_include.hpp"

#include "texture_settings.hpp"

namespace vkPost
{
    // TextureSettings for a sampler of the game, false if it stays as it is: one that reads textures with mipmaps smoothly.
    // maxAnisotropy and maxLodBias: what the graphics card can do (maxAnisotropy 0: the device was made without it).
    inline bool applyTextureSettings(VkSamplerCreateInfo& info, const TextureSettings& settings, float maxAnisotropy, float maxLodBias)
    {
        // shadows, pictures that aren't read by coordinates from 0 to 1, pictures for something else than being looked at
        if (info.compareEnable || info.unnormalizedCoordinates || info.minFilter != VK_FILTER_LINEAR || info.magFilter != VK_FILTER_LINEAR)
            return false;
        // (the one flag that can be there with these settings: cube maps without seams at their edges, which DXVK sets)
        constexpr VkSamplerCreateFlags seamless = 0x4; // VK_SAMPLER_CREATE_NON_SEAMLESS_CUBE_MAP_BIT_EXT
        if (info.flags & ~seamless)
            return false;
        // without mipmaps, or held on one of them
        if (!(info.maxLod > std::max(info.minLod, 0.25f)))
            return false;
        for (auto next = static_cast<const VkBaseInStructure*>(info.pNext); next; next = next->pNext)
            if (next->sType == VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO
                || (next->sType == VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO
                    && reinterpret_cast<const VkSamplerReductionModeCreateInfo*>(next)->reductionMode != VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE))
                return false;

        bool changed = false;
        // The bias is for the surfaces of things. What is only read up to its edge can be a picture the game made itself, one
        // that it blurs with its mipmaps, for the light around bright things.
        const auto repeats = [](VkSamplerAddressMode mode) { return mode == VK_SAMPLER_ADDRESS_MODE_REPEAT || mode == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; };
        if (settings.lodBias != 0.0f && (info.anisotropyEnable || repeats(info.addressModeU) || repeats(info.addressModeV)))
        {
            const float bias = std::clamp(info.mipLodBias + settings.lodBias, -maxLodBias, maxLodBias);
            changed          = bias != info.mipLodBias;
            info.mipLodBias  = bias;
        }
        const float wanted = std::min(settings.anisotropy, maxAnisotropy);
        if (wanted > 1.0f && (!info.anisotropyEnable || info.maxAnisotropy < wanted))
        {
            info.anisotropyEnable = VK_TRUE;
            info.maxAnisotropy    = wanted;
            changed               = true;
        }
        return changed;
    }
} // namespace vkPost

#endif // SAMPLER_SETTINGS_HPP_INCLUDED
