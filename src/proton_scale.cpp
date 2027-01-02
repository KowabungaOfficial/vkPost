#include "proton_scale.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace vkPost
{
    namespace
    {
        const uint32_t scaleShader[] = {
#include "protonscale.comp.h"
        };

        constexpr size_t   protonWords = 584;
        constexpr uint64_t protonHash  = 0x2ae8d8e31adfbabeull;

        // sets the default of the specialization constant with this id, for a pipeline that is made without one
        void setConstant(std::vector<uint32_t>& code, uint32_t constantId, float value)
        {
            constexpr uint32_t headerWords = 5, opDecorate = 71, opSpecConstant = 50, decorationSpecId = 1;
            uint32_t           result = 0;
            for (size_t at = headerWords; at < code.size();)
            {
                const uint32_t words = code[at] >> 16, op = code[at] & 0xFFFF;
                if (words == 0 || at + words > code.size())
                    return;
                if (op == opDecorate && words == 4 && code[at + 2] == decorationSpecId && code[at + 3] == constantId)
                    result = code[at + 1];
                else if (op == opSpecConstant && words == 4 && result && code[at + 2] == result)
                    std::memcpy(&code[at + 3], &value, sizeof(value));
                at += words;
            }
        }
    } // namespace

    bool isProtonScaleShader(const uint32_t* code, size_t bytes)
    {
        if (!code || bytes != protonWords * sizeof(uint32_t))
            return false;
        uint64_t hash = 0xcbf29ce484222325ull; // FNV-1a, a word at a time
        for (size_t i = 0; i < protonWords; i++)
            hash = (hash ^ code[i]) * 0x100000001b3ull;
        return hash == protonHash;
    }

    bool scaledByProton(const VkSwapchainCreateInfoKHR& createInfo, const char* disabled, VkExtent2D screen)
    {
        // Its compute shader writes into the pictures, which are always of these formats. Games and DXVK draw into them or copy
        // to them
        if (!(createInfo.imageUsage & VK_IMAGE_USAGE_STORAGE_BIT) || createInfo.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
            || (createInfo.imageFormat != VK_FORMAT_B8G8R8A8_UNORM && createInfo.imageFormat != VK_FORMAT_B8G8R8A8_SRGB))
            return false;
        if (disabled && std::atoi(disabled) != 0)
            return false;
        // Writing is the only thing that it asks for. But what shows something in the game (MangoHud, OBS, the overlay of a
        // launcher) can be between it and vkPost, and asks for more: to draw into the pictures, or to copy them
        if (disabled || createInfo.imageUsage == VK_IMAGE_USAGE_STORAGE_BIT)
            return true;
        // a game can ask for the same. In fullscreen it has the size of the desktop then, which is larger than the screen
        return createInfo.imageExtent.width <= screen.width && createInfo.imageExtent.height <= screen.height;
    }

    std::vector<uint32_t> protonScaleShader(float sharpness)
    {
        std::vector<uint32_t> code(std::begin(scaleShader), std::end(scaleShader));
        setConstant(code, 0, std::clamp(sharpness, 0.0f, 1.0f));
        return code;
    }
} // namespace vkPost
