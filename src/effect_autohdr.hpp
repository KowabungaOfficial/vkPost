#pragma once

#include <vector>

#include "vulkan_include.hpp"

#include "effect.hpp"
#include "effect_params.hpp"
#include "logical_device.hpp"

namespace vkPost
{
    // Auto HDR's last pass (see shader/autohdr.frag.glsl): the SDR image of the effects into the HDR swapchain image, with
    // the highlights expanded (expand) or as it is (the image while the effects are off). Reads two images per swapchain
    // image, the processed one and the game's own for the left part of the split view, which may be the same.
    class AutoHdrEffect : public Effect
    {
    public:
        AutoHdrEffect(LogicalDevice*       pLogicalDevice,
                      VkFormat             inputFormat,  // the SDR images' (a UNORM format: the shader gets gamma encoded values)
                      VkFormat             outputFormat, // the HDR swapchain's
                      VkExtent2D           imageExtent,
                      std::vector<VkImage> processedImages,
                      std::vector<VkImage> originalImages,
                      std::vector<VkImage> outputImages,
                      const SpecConstants& constants);
        ~AutoHdrEffect();

        void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        void updateEffect(uint32_t imageIndex) override;

        // where the split view is for the next frames, 0 to 1 of the width; below 0 for none
        void setSplit(float at)
        {
            splitAt = at;
        }

    private:
        LogicalDevice*               pLogicalDevice = nullptr;
        VkExtent2D                   imageExtent;
        std::vector<VkImage>         processedImages, originalImages, outputImages;
        std::vector<VkImageView>     processedViews, originalViews, outputViews;
        VkSampler                    sampler             = VK_NULL_HANDLE;
        VkDescriptorSetLayout        imageSetLayout      = VK_NULL_HANDLE;
        VkDescriptorSetLayout        frameSetLayout      = VK_NULL_HANDLE;
        VkDescriptorPool             descriptorPool      = VK_NULL_HANDLE;
        VkDescriptorPool             frameDescriptorPool = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> imageSets, frameSets;
        std::vector<VkBuffer>        frameBuffers;
        std::vector<VkDeviceMemory>  frameMemory;
        std::vector<void*>           frameData;
        VkShaderModule               vertexModule   = VK_NULL_HANDLE;
        VkShaderModule               fragmentModule = VK_NULL_HANDLE;
        VkRenderPass                 renderPass     = VK_NULL_HANDLE;
        VkPipelineLayout             pipelineLayout = VK_NULL_HANDLE;
        VkPipeline                   pipeline       = VK_NULL_HANDLE;
        std::vector<VkFramebuffer>   framebuffers;
        float                        splitAt = -1.0f;
    };
} // namespace vkPost
