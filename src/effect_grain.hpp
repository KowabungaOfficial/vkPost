#pragma once

#include <vector>

#include "vulkan_include.hpp"

#include "effect_simple.hpp"
#include "config.hpp"

namespace vkPost
{
    // film grain that changes every frame (grainIntensity, grainSize, grainColored): a uniform buffer per swapchain image
    // with the frame count, written before the image's command buffer is submitted
    class GrainEffect : public SimpleEffect
    {
    public:
        GrainEffect(LogicalDevice*       pLogicalDevice,
                    VkFormat             format,
                    VkExtent2D           imageExtent,
                    std::vector<VkImage> inputImages,
                    std::vector<VkImage> outputImages,
                    Config*              pConfig);
        void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        void updateEffect(uint32_t imageIndex) override;
        ~GrainEffect();

    private:
        VkDescriptorSetLayout        frameDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool             frameDescriptorPool      = VK_NULL_HANDLE;
        std::vector<VkBuffer>        frameBuffers;
        std::vector<VkDeviceMemory>  frameMemory;
        std::vector<void*>           frameData; // persistently mapped
        std::vector<VkDescriptorSet> frameDescriptorSets;
        uint32_t                     frameCount = 0;
    };
} // namespace vkPost
