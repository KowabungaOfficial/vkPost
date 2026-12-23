#ifndef EFFECT_HPP_INCLUDED
#define EFFECT_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>

#include "vulkan_include.hpp"

namespace vkPost
{
    class Effect
    {
    public:
        void virtual applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) = 0;
        // called once per frame before the command buffer of imageIndex is submitted, after its previous submission finished
        void virtual updateEffect(uint32_t /*imageIndex*/){};
        void virtual useDepthImage(VkImageView depthImageView){};
        virtual ~Effect(){};

    private:
    };
} // namespace vkPost

#endif // EFFECT_HPP_INCLUDED
