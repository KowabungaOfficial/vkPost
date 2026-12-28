#include "effect_autohdr.hpp"

#include <cstring>

#include "buffer.hpp"
#include "descriptor_set.hpp"
#include "framebuffer.hpp"
#include "graphics_pipeline.hpp"
#include "image_view.hpp"
#include "renderpass.hpp"
#include "sampler.hpp"
#include "shader.hpp"
#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "util.hpp"

namespace vkPost
{
    AutoHdrEffect::AutoHdrEffect(LogicalDevice*       pLogicalDevice,
                                 VkFormat             inputFormat,
                                 VkFormat             outputFormat,
                                 VkExtent2D           imageExtent,
                                 std::vector<VkImage> processedImages,
                                 std::vector<VkImage> originalImages,
                                 std::vector<VkImage> outputImages,
                                 const SpecConstants& constants) :
        pLogicalDevice(pLogicalDevice), imageExtent(imageExtent), processedImages(processedImages), originalImages(originalImages),
        outputImages(outputImages)
    {
        processedViews = createImageViews(pLogicalDevice, inputFormat, processedImages);
        originalViews  = createImageViews(pLogicalDevice, inputFormat, originalImages);
        outputViews    = createImageViews(pLogicalDevice, outputFormat, outputImages);
        sampler        = createSampler(pLogicalDevice);

        // set 0: the two images; set 1: the split view's position, one buffer per swapchain image
        imageSetLayout       = createImageSamplerDescriptorSetLayout(pLogicalDevice, 2);
        frameSetLayout       = createUniformBufferDescriptorSetLayout(pLogicalDevice);
        const uint32_t count = static_cast<uint32_t>(outputImages.size());
        descriptorPool       = createDescriptorPool(pLogicalDevice, {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * count}});
        frameDescriptorPool  = createDescriptorPool(pLogicalDevice, {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count}});
        imageSets            = allocateAndWriteImageSamplerDescriptorSets(
            pLogicalDevice, descriptorPool, imageSetLayout, {sampler, sampler}, {processedViews, originalViews});
        for (uint32_t i = 0; i < count; i++)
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
            const float none = -1.0f;
            std::memcpy(data, &none, sizeof(none));
            frameData.push_back(data);
            frameSets.push_back(writeBufferDescriptorSet(pLogicalDevice, frameDescriptorPool, frameSetLayout, frameBuffers.back()));
        }

        createShaderModule(pLogicalDevice, full_screen_triangle_vert, &vertexModule);
        createShaderModule(pLogicalDevice, autohdr_frag, &fragmentModule);
        renderPass     = createRenderPass(pLogicalDevice, outputFormat);
        pipelineLayout = createGraphicsPipelineLayout(pLogicalDevice, {imageSetLayout, frameSetLayout});

        std::vector<VkSpecializationMapEntry> mapEntries;
        VkSpecializationInfo                  specialization = specializationInfo(constants, mapEntries);
        pipeline                                             = createGraphicsPipeline(
            pLogicalDevice, vertexModule, nullptr, "main", fragmentModule, &specialization, "main", imageExtent, renderPass, pipelineLayout);
        framebuffers = createFramebuffers(pLogicalDevice, renderPass, imageExtent, {outputViews});
    }

    void AutoHdrEffect::updateEffect(uint32_t imageIndex)
    {
        if (imageIndex < frameData.size())
            std::memcpy(frameData[imageIndex], &splitAt, sizeof(splitAt));
    }

    void AutoHdrEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        // the inputs are kept in the present layout between the effects, like every image of the chain
        std::vector<VkImage> inputs = {processedImages[imageIndex]};
        if (originalImages[imageIndex] != processedImages[imageIndex])
            inputs.push_back(originalImages[imageIndex]);
        std::vector<VkImageMemoryBarrier> toRead, toPresent;
        for (VkImage image : inputs)
        {
            VkImageMemoryBarrier barrier = {};
            barrier.sType                = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask        = VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask        = VK_ACCESS_SHADER_READ_BIT;
            barrier.oldLayout            = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            barrier.newLayout            = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                = image;
            barrier.subresourceRange     = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            toRead.push_back(barrier);
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = 0;
            barrier.oldLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            toPresent.push_back(barrier);
        }
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               static_cast<uint32_t>(toRead.size()),
                                               toRead.data());

        VkRenderPassBeginInfo begin = {};
        begin.sType                 = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass            = renderPass;
        begin.framebuffer           = framebuffers[imageIndex];
        begin.renderArea.extent     = imageExtent;
        VkClearValue clearValue     = {{{0.0f, 0.0f, 0.0f, 1.0f}}};
        begin.clearValueCount       = 1;
        begin.pClearValues          = &clearValue;
        pLogicalDevice->vkd.CmdBeginRenderPass(commandBuffer, &begin, VK_SUBPASS_CONTENTS_INLINE);
        const VkDescriptorSet sets[2] = {imageSets[imageIndex], frameSets[imageIndex]};
        pLogicalDevice->vkd.CmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 2, sets, 0, nullptr);
        pLogicalDevice->vkd.CmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        pLogicalDevice->vkd.CmdDraw(commandBuffer, 3, 1, 0, 0);
        pLogicalDevice->vkd.CmdEndRenderPass(commandBuffer);

        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               static_cast<uint32_t>(toPresent.size()),
                                               toPresent.data());
    }

    AutoHdrEffect::~AutoHdrEffect()
    {
        auto& vkd    = pLogicalDevice->vkd;
        auto  device = pLogicalDevice->device;
        vkd.DestroyPipeline(device, pipeline, nullptr);
        vkd.DestroyPipelineLayout(device, pipelineLayout, nullptr);
        vkd.DestroyRenderPass(device, renderPass, nullptr);
        vkd.DestroyShaderModule(device, vertexModule, nullptr);
        vkd.DestroyShaderModule(device, fragmentModule, nullptr);
        for (auto framebuffer : framebuffers)
            vkd.DestroyFramebuffer(device, framebuffer, nullptr);
        for (auto* views : {&processedViews, &originalViews, &outputViews})
            for (auto view : *views)
                vkd.DestroyImageView(device, view, nullptr);
        for (size_t i = 0; i < frameBuffers.size(); i++)
        {
            vkd.DestroyBuffer(device, frameBuffers[i], nullptr);
            vkd.FreeMemory(device, frameMemory[i], nullptr);
        }
        vkd.DestroyDescriptorPool(device, descriptorPool, nullptr);
        vkd.DestroyDescriptorPool(device, frameDescriptorPool, nullptr);
        vkd.DestroyDescriptorSetLayout(device, imageSetLayout, nullptr);
        vkd.DestroyDescriptorSetLayout(device, frameSetLayout, nullptr);
        vkd.DestroySampler(device, sampler, nullptr);
    }
} // namespace vkPost
