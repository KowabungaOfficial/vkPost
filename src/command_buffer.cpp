#include "command_buffer.hpp"

#include "format.hpp"
#include "util.hpp"

namespace vkPost
{
    std::vector<VkCommandBuffer> allocateCommandBuffer(LogicalDevice* pLogicalDevice, uint32_t count)
    {
        std::vector<VkCommandBuffer> commandBuffers(count);

        VkCommandBufferAllocateInfo allocInfo;
        allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.pNext              = nullptr;
        allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandPool        = pLogicalDevice->commandPool;
        allocInfo.commandBufferCount = count;

        VkResult result = pLogicalDevice->vkd.AllocateCommandBuffers(pLogicalDevice->device, &allocInfo, commandBuffers.data());
        ASSERT_VULKAN(result);
        for (uint32_t i = 0; i < count; i++)
        {
            // initialize dispatch tables for commandBuffers since the are dispatchable objects
            initializeDispatchTable(commandBuffers[i], pLogicalDevice->device);
        }

        return commandBuffers;
    }
    void writeCommandBuffers(LogicalDevice*                                 pLogicalDevice,
                             std::vector<std::shared_ptr<vkPost::Effect>> effects,
                             VkImageView                                    depthImageView,
                             std::vector<VkCommandBuffer>                   commandBuffers,
                             VkQueryPool                                    timestamps,
                             uint32_t                                       firstImage,
                             bool                                           giveDepth,
                             const std::shared_ptr<vkPost::Effect>&         first)
    {
        VkCommandBufferBeginInfo beginInfo = {};

        beginInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.pNext            = nullptr;
        beginInfo.flags            = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
        beginInfo.pInheritanceInfo = nullptr;

        for (auto& effect : effects)
        {
            if (giveDepth)
                effect->useDepthImage(depthImageView);
        }

        // the depth buffer is made readable before and given back after these, see recordDepthBarrier
        for (uint32_t i = 0; i < commandBuffers.size(); i++)
        {

            VkResult result = pLogicalDevice->vkd.BeginCommandBuffer(commandBuffers[i], &beginInfo);
            ASSERT_VULKAN(result);

            if (first)
                first->applyEffect(firstImage + i, commandBuffers[i]);

            const uint32_t firstTimestamp = (firstImage + i) * static_cast<uint32_t>(effects.size() + 1);
            if (timestamps != VK_NULL_HANDLE)
            {
                pLogicalDevice->vkd.CmdResetQueryPool(commandBuffers[i], timestamps, firstTimestamp, static_cast<uint32_t>(effects.size() + 1));
                pLogicalDevice->vkd.CmdWriteTimestamp(commandBuffers[i], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, firstTimestamp);
            }
            for (uint32_t j = 0; j < effects.size(); j++)
            {
                Logger::debug("before applying effect " + convertToString(effects[j]));
                effects[j]->applyEffect(firstImage + i, commandBuffers[i]);
                if (timestamps != VK_NULL_HANDLE)
                {
                    // when everything before is done: the end of the effect (the effects wait for each other)
                    pLogicalDevice->vkd.CmdWriteTimestamp(commandBuffers[i], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, firstTimestamp + j + 1);
                }
            }

            result = pLogicalDevice->vkd.EndCommandBuffer(commandBuffers[i]);
            ASSERT_VULKAN(result);
        }
    }

    void recordDepthBarrier(LogicalDevice* pLogicalDevice, VkCommandBuffer commandBuffer, VkImage depthImage, VkFormat depthFormat, VkImageLayout gameLayout, bool forEffects)
    {
        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags                    = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
        VkResult result                    = pLogicalDevice->vkd.BeginCommandBuffer(commandBuffer, &beginInfo);
        ASSERT_VULKAN(result);

        // A game that uses separate depth and stencil layouts (VK_KHR_separate_depth_stencil_layouts) may have the stencil
        // in another layout: then only the depth changes layout, which the feature allows.
        const bool depthOnlyLayout = gameLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL || gameLayout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;

        VkImageMemoryBarrier barrier = {};
        barrier.sType                = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image                = depthImage;
        barrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange.aspectMask =
            isStencilFormat(depthFormat) && !depthOnlyLayout ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
        barrier.subresourceRange.baseMipLevel   = 0;
        barrier.subresourceRange.levelCount     = 1;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount     = 1;
        if (forEffects)
        {
            // after whatever the game did with it last (a render pass, a copy, a shader that read it)
            barrier.oldLayout     = gameLayout;
            barrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        }
        else
        {
            // back to the layout the game expects, before anything it does next; the effects only read it
            barrier.oldLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.newLayout     = gameLayout;
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        }
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

        result = pLogicalDevice->vkd.EndCommandBuffer(commandBuffer);
        ASSERT_VULKAN(result);
    }

    std::vector<VkSemaphore> createSemaphores(LogicalDevice* pLogicalDevice, uint32_t count)
    {
        std::vector<VkSemaphore> semaphores(count);
        VkSemaphoreCreateInfo    info;
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        info.pNext = nullptr;
        info.flags = 0;

        for (uint32_t i = 0; i < count; i++)
        {
            VkResult result = pLogicalDevice->vkd.CreateSemaphore(pLogicalDevice->device, &info, nullptr, &semaphores[i]);
            ASSERT_VULKAN(result);
        }
        return semaphores;
    }

    std::vector<VkFence> createFences(LogicalDevice* pLogicalDevice, uint32_t count, bool signaled)
    {
        std::vector<VkFence> fences(count);
        VkFenceCreateInfo    info;
        info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        info.pNext = nullptr;
        info.flags = signaled ? VK_FENCE_CREATE_SIGNALED_BIT : 0;

        for (uint32_t i = 0; i < count; i++)
        {
            VkResult result = pLogicalDevice->vkd.CreateFence(pLogicalDevice->device, &info, nullptr, &fences[i]);
            ASSERT_VULKAN(result);
        }
        return fences;
    }

    void submitAndWait(LogicalDevice* pLogicalDevice, const VkSubmitInfo& submitInfo)
    {
        VkFence fence = createFences(pLogicalDevice, 1, false)[0];

        VkQueue  queue  = pLogicalDevice->uploadQueue ? pLogicalDevice->uploadQueue : pLogicalDevice->queue;
        VkResult result = pLogicalDevice->vkd.QueueSubmit(queue, 1, &submitInfo, fence);
        ASSERT_VULKAN(result);
        if (result == VK_SUCCESS)
        {
            result = pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &fence, VK_TRUE, UINT64_MAX);
            ASSERT_VULKAN(result);
        }

        pLogicalDevice->vkd.DestroyFence(pLogicalDevice->device, fence, nullptr);
    }

} // namespace vkPost
