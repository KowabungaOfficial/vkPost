#ifndef EFFECT_SIMPLE_HPP_INCLUDED
#define EFFECT_SIMPLE_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <memory>

#include "vulkan_include.hpp"

#include "effect.hpp"
#include "config.hpp"

#include "logical_device.hpp"

namespace vkPost
{
    class SimpleEffect : public Effect
    {
    public:
        SimpleEffect();
        void virtual applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        // the input image of one swapchain image index into the output image of another (the CRT beam simulator's
        // subframes, presented in images vkPost acquires itself)
        void applyIndices(uint32_t inputIndex, uint32_t outputIndex, VkCommandBuffer commandBuffer);
        virtual ~SimpleEffect();

    protected:
        LogicalDevice*               pLogicalDevice = nullptr;
        std::vector<VkImage>         inputImages;
        std::vector<VkImage>         outputImages;
        std::vector<VkImageView>     inputImageViews;
        std::vector<VkImageView>     outputImageViews;
        std::vector<VkDescriptorSet> imageDescriptorSets;
        std::vector<VkFramebuffer>   framebuffers;
        VkDescriptorSetLayout        imageSamplerDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool             descriptorPool = VK_NULL_HANDLE;
        VkShaderModule               vertexModule = VK_NULL_HANDLE;
        VkShaderModule               fragmentModule = VK_NULL_HANDLE;
        VkRenderPass                 renderPass = VK_NULL_HANDLE;
        VkPipelineLayout             pipelineLayout = VK_NULL_HANDLE;
        VkPipeline                   graphicsPipeline = VK_NULL_HANDLE;
        VkExtent2D                   imageExtent;
        VkFormat                     format;
        VkSampler                    sampler = VK_NULL_HANDLE;
        Config*                      pConfig;
        std::vector<uint32_t>        vertexCode;
        std::vector<uint32_t>        fragmentCode;
        VkSpecializationInfo*        pVertexSpecInfo;
        VkSpecializationInfo*        pFragmentSpecInfo;

        // subclasses can put DescriptorSets in here, but the first one will be the input image descriptorSet
        std::vector<VkDescriptorSetLayout> descriptorSetLayouts;

        void init(LogicalDevice*       pLogicalDevice,
                  VkFormat             format,
                  VkExtent2D           imageExtent,
                  std::vector<VkImage> inputImages,
                  std::vector<VkImage> outputImages,
                  Config*              pConfig,
                  VkFormat             inputFormat = VK_FORMAT_UNDEFINED); // if it isn't the output's format
    };

    // A built-in effect of one fragment shader over the image, with its specialization constants
    class FragmentEffect : public SimpleEffect
    {
    public:
        FragmentEffect(LogicalDevice*               pLogicalDevice,
                       VkFormat                     format,
                       VkExtent2D                   imageExtent,
                       std::vector<VkImage>         inputImages,
                       std::vector<VkImage>         outputImages,
                       Config*                      pConfig,
                       const std::vector<uint32_t>& code,
                       const struct SpecConstants&  constants,
                       VkFormat                     inputFormat = VK_FORMAT_UNDEFINED);
    };
} // namespace vkPost

#endif // EFFECT_SIMPLE_HPP_INCLUDED
