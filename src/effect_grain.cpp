#include "effect_grain.hpp"

#include <cstring>

#include "buffer.hpp"
#include "descriptor_set.hpp"
#include "format.hpp"
#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "util.hpp"

namespace vkPost
{
    GrainEffect::GrainEffect(LogicalDevice*       pLogicalDevice,
                             VkFormat             format,
                             VkExtent2D           imageExtent,
                             std::vector<VkImage> inputImages,
                             std::vector<VkImage> outputImages,
                             Config*              pConfig)
    {
        const SpecConstants                   constants = grainConstants(pConfig, isFloatFormat(format));
        std::vector<VkSpecializationMapEntry> mapEntries;
        VkSpecializationInfo                  fragmentSpecializationInfo = specializationInfo(constants, mapEntries);

        vertexCode   = full_screen_triangle_vert;
        fragmentCode = grain_frag;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        // set 1: the frame, one buffer per swapchain image (the CPU writes one while the GPU reads the others)
        frameDescriptorSetLayout = createUniformBufferDescriptorSetLayout(pLogicalDevice);
        descriptorSetLayouts.push_back(frameDescriptorSetLayout);
        VkDescriptorPoolSize poolSize = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, static_cast<uint32_t>(inputImages.size())};
        frameDescriptorPool           = createDescriptorPool(pLogicalDevice, {poolSize});
        for (size_t i = 0; i < inputImages.size(); i++)
        {
            frameBuffers.push_back(VK_NULL_HANDLE);
            frameMemory.push_back(VK_NULL_HANDLE);
            createBuffer(pLogicalDevice,
                         16,
                         VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                         frameBuffers.back(),
                         frameMemory.back());
            void*    data   = nullptr;
            VkResult result = pLogicalDevice->vkd.MapMemory(pLogicalDevice->device, frameMemory.back(), 0, 16, 0, &data);
            ASSERT_VULKAN(result);
            std::memset(data, 0, 16);
            frameData.push_back(data);
            frameDescriptorSets.push_back(
                writeBufferDescriptorSet(pLogicalDevice, frameDescriptorPool, frameDescriptorSetLayout, frameBuffers.back()));
        }

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);
    }

    void GrainEffect::updateEffect(uint32_t imageIndex)
    {
        frameCount++;
        std::memcpy(frameData[imageIndex], &frameCount, sizeof(frameCount));
    }

    void GrainEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        pLogicalDevice->vkd.CmdBindDescriptorSets(
            commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &frameDescriptorSets[imageIndex], 0, nullptr);
        SimpleEffect::applyEffect(imageIndex, commandBuffer);
    }

    GrainEffect::~GrainEffect()
    {
        for (size_t i = 0; i < frameBuffers.size(); i++)
        {
            pLogicalDevice->vkd.DestroyBuffer(pLogicalDevice->device, frameBuffers[i], nullptr);
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, frameMemory[i], nullptr);
        }
        pLogicalDevice->vkd.DestroyDescriptorPool(pLogicalDevice->device, frameDescriptorPool, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, frameDescriptorSetLayout, nullptr);
    }
} // namespace vkPost
