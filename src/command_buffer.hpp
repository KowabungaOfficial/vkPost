#ifndef COMMAND_BUFFER_HPP_INCLUDED
#define COMMAND_BUFFER_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <memory>

#include "vulkan_include.hpp"

#include "logical_device.hpp"

#include "effect.hpp"
namespace vkPost
{

    std::vector<VkCommandBuffer> allocateCommandBuffer(LogicalDevice* pLogicalDevice, uint32_t count);

    // timestamps: a query pool with effects.size() + 1 timestamps per command buffer, written before the effects and after
    // each of them (the GPU time of each effect), or VK_NULL_HANDLE. commandBuffers are those of the images from firstImage
    // on; with giveDepth the effects get the depth image first (not while other images' commands may run, it updates
    // descriptor sets)
    void writeCommandBuffers(LogicalDevice*                                 pLogicalDevice,
                             std::vector<std::shared_ptr<vkPost::Effect>> effects,
                             VkImageView                                    depthImageView,
                             std::vector<VkCommandBuffer>                   commandBuffers,
                             VkQueryPool                                    timestamps = VK_NULL_HANDLE,
                             uint32_t                                       firstImage = 0,
                             bool                                           giveDepth  = true,
                             const std::shared_ptr<vkPost::Effect>&         first      = nullptr); // before the timed ones

    // depthCapture: makes the game's depth buffer readable for the effects (forEffects), from the layout the game left it
    // in, or gives it back in that layout after them
    void recordDepthBarrier(LogicalDevice* pLogicalDevice, VkCommandBuffer commandBuffer, VkImage depthImage, VkFormat depthFormat, VkImageLayout gameLayout, bool forEffects);

    std::vector<VkSemaphore> createSemaphores(LogicalDevice* pLogicalDevice, uint32_t count);

    std::vector<VkFence> createFences(LogicalDevice* pLogicalDevice, uint32_t count, bool signaled);

    // Submits on pLogicalDevice->uploadQueue and waits with a fence for just this submission.
    // Unlike vkQueueWaitIdle this doesn't wait for the game's own work on that queue.
    void submitAndWait(LogicalDevice* pLogicalDevice, const VkSubmitInfo& submitInfo);
} // namespace vkPost

#endif // COMMAND_BUFFER_HPP_INCLUDED
