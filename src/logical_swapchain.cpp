#include "logical_swapchain.hpp"

#include "crash_guard.hpp"

namespace vkPost
{
    void LogicalSwapchain::waitForSubmissions(uint64_t longestNs)
    {
        std::vector<VkFence> pending;
        for (uint32_t i = 0; i < fences.size(); i++)
        {
            if (fenceSubmitted[i])
            {
                pending.push_back(fences[i]);
            }
        }
        // the extra frames' command buffers (created signaled: done unless submitted)
        for (const auto& slot : extraSlots)
        {
            if (slot.fence != VK_NULL_HANDLE && slot.submitted)
                pending.push_back(slot.fence);
        }
        if (!pending.empty())
        {
            // a crash may have been in the submission: its fence is never signaled then
            const uint64_t timeout = crashHappened() ? 1000000000ull : longestNs;
            VkResult       result  = pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, pending.size(), pending.data(), VK_TRUE, timeout);
            // also on the way to destroying everything: a lost device has nothing to wait for
            if (result != VK_SUCCESS && !(result == VK_TIMEOUT && longestNs != UINT64_MAX))
                Logger::err("waiting for the last frames failed with VkResult " + std::to_string(result));
        }
    }

    void LogicalSwapchain::destroyEffectChain()
    {
        subframePasses.clear();
        effects.clear();
        downscale.reset();
        pausedCopies.clear();
        effectNames.clear();

        if (setupCommandBuffer != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &setupCommandBuffer);
            setupCommandBuffer = VK_NULL_HANDLE;
        }
        if (timestampPool != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.DestroyQueryPool(pLogicalDevice->device, timestampPool, nullptr);
            timestampPool = VK_NULL_HANDLE;
        }
        timestampsPending.clear();

        if (commandBuffersEffect.size())
        {
            pLogicalDevice->vkd.FreeCommandBuffers(
                pLogicalDevice->device, pLogicalDevice->commandPool, commandBuffersEffect.size(), commandBuffersEffect.data());
            commandBuffersEffect.clear();
        }

        for (auto image : intermediateImages)
        {
            pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
        }
        intermediateImages.clear();

        if (intermediateImageMemory != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, intermediateImageMemory, nullptr);
            intermediateImageMemory = VK_NULL_HANDLE;
        }
    }

    void LogicalSwapchain::destroy()
    {
        if (imageCount > 0)
        {
            waitForSubmissions();

            overlay.reset();
            destroyEffectChain();
            defaultTransfer.reset();
            defaultDownscale.reset();

            if (depthCommandBuffers.size())
            {
                pLogicalDevice->vkd.FreeCommandBuffers(
                    pLogicalDevice->device, pLogicalDevice->commandPool, depthCommandBuffers.size(), depthCommandBuffers.data());
                depthCommandBuffers.clear();
                depthRecorded.clear();
            }
            if (commandBuffersNoEffect.size())
            {
                pLogicalDevice->vkd.FreeCommandBuffers(
                    pLogicalDevice->device, pLogicalDevice->commandPool, commandBuffersNoEffect.size(), commandBuffersNoEffect.data());
                commandBuffersNoEffect.clear();
            }
            Logger::debug("after free commandbuffer");

            for (uint32_t i = 0; i < fakeImages.size(); i++)
            {
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, fakeImages[i], nullptr);
            }
            fakeImages.clear();
            for (VkImage image : gameImages)
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            gameImages.clear();
            if (gameImageMemory != VK_NULL_HANDLE)
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, gameImageMemory, nullptr);
            gameImageMemory = VK_NULL_HANDLE;
            for (auto& slot : extraSlots)
            {
                if (slot.fence != VK_NULL_HANDLE)
                {
                    if (slot.submitted)
                        pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &slot.fence, VK_TRUE, 1000000000);
                    pLogicalDevice->vkd.DestroyFence(pLogicalDevice->device, slot.fence, nullptr);
                }
                if (slot.acquired != VK_NULL_HANDLE)
                    pLogicalDevice->vkd.DestroySemaphore(pLogicalDevice->device, slot.acquired, nullptr);
                if (slot.commandBuffer != VK_NULL_HANDLE)
                    pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &slot.commandBuffer);
            }
            extraSlots.clear();
            for (VkImage image : presentSource)
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            presentSource.clear();
            if (presentSourceMemory != VK_NULL_HANDLE)
            {
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, presentSourceMemory, nullptr);
                presentSourceMemory = VK_NULL_HANDLE;
            }
            for (VkImage image : generatedImages)
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            generatedImages.clear();
            if (generatedMemory != VK_NULL_HANDLE)
            {
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, generatedMemory, nullptr);
                generatedMemory = VK_NULL_HANDLE;
            }
            for (VkImage image : upscaleInputs)
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            upscaleInputs.clear();
            if (upscaleInputMemory != VK_NULL_HANDLE)
            {
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, upscaleInputMemory, nullptr);
                upscaleInputMemory = VK_NULL_HANDLE;
            }

            if (fakeImageMemory != VK_NULL_HANDLE)
            {
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, fakeImageMemory, nullptr);
                fakeImageMemory = VK_NULL_HANDLE;
            }

            for (auto semaphore : semaphores)
            {
                pLogicalDevice->vkd.DestroySemaphore(pLogicalDevice->device, semaphore, nullptr);
            }
            semaphores.clear();

            for (auto fence : fences)
            {
                pLogicalDevice->vkd.DestroyFence(pLogicalDevice->device, fence, nullptr);
            }
            fences.clear();
            fenceSubmitted.clear();
            Logger::debug("after DestroySemaphore");
        }
    }
} // namespace vkPost
