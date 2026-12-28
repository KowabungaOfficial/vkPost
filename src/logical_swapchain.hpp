#ifndef LOGICAL_SWAPCHAIN_HPP_INCLUDED
#define LOGICAL_SWAPCHAIN_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <memory>
#include <deque>

#include "effect.hpp"
#include "overlay.hpp"

#include "vulkan_include.hpp"

#include "logical_device.hpp"

namespace vkPost
{
    // for each swapchain, we have the Images and the other stuff we need to execute the compute shader
    struct LogicalSwapchain
    {
        LogicalDevice*           pLogicalDevice;
        VkSwapchainCreateInfoKHR swapchainCreateInfo; // pNext is cleared, pQueueFamilyIndices points into queueFamilyIndices
        std::vector<uint32_t>    queueFamilyIndices;
        VkExtent2D               imageExtent;
        VkFormat                 format; // the game's, of the images it renders to and the effects use
        // Auto HDR: the swapchain itself is HDR (1 HDR10, 2 scRGB) though the game asked for SDR; outputFormat and
        // outputColorSpace are the swapchain's (the same as the game's without Auto HDR)
        int             autoHdr          = 0;
        bool            hdrAvailable     = false; // the window could show HDR: a new swapchain could be HDR
        VkFormat        outputFormat     = VK_FORMAT_UNDEFINED;
        VkColorSpaceKHR outputColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        // the game is asked to create its swapchain again (vkQueuePresentKHR returns VK_SUBOPTIMAL_KHR once), because
        // autohdr was turned on or off
        bool recreateRequested = false;
        bool                     mutableFormat = false; // the swapchain images themselves can be rendered to by the last effect
        uint32_t                 imageCount    = 0;
        std::vector<VkImage>     images;     // the real swapchain images
        std::vector<VkImage>     fakeImages; // the images the application renders to, one per swapchain image
        VkDeviceMemory           fakeImageMemory = VK_NULL_HANDLE;

        // images between effects, recreated whenever the effect chain changes
        std::vector<VkImage> intermediateImages;
        VkDeviceMemory       intermediateImageMemory = VK_NULL_HANDLE;

        std::vector<std::string>             effectNames;
        std::vector<std::string>             effectErrors; // effects that failed to load, "name: reason"
        // the config changed while another device or queue family presented: its effects are built again in its own
        // next present, where its queue is safe to upload on
        bool rebuildPending = false;
        std::vector<std::shared_ptr<Effect>> effects;
        std::shared_ptr<Effect>              defaultTransfer;
        class AutoHdrEffect*                 autoHdrPass      = nullptr; // the last effect with Auto HDR, for the split view
        uint32_t                             recreatePresents = 0;       // presents since recreateRequested was set
        std::deque<uint32_t>                 latencyImages;              // the images of the last presents (maxFrameLatency)
        std::vector<VkImage>                 autoHdrInputs;              // the SDR images that pass reads, for screenshots
        std::vector<VkCommandBuffer>         commandBuffersEffect;
        std::vector<VkCommandBuffer>         commandBuffersNoEffect;
        VkCommandBuffer                      setupCommandBuffer = VK_NULL_HANDLE; // the last one-time work of new effects
        // depthCapture: an effect of the chain reads the depth buffer; per image the command buffers that make it readable
        // before the effects ([2 * index]) and give it back to the game after them ([2 * index + 1]), recorded again when
        // the depth buffer or its layout changes
        bool                                           usesDepth = false;
        std::vector<VkCommandBuffer>                   depthCommandBuffers;
        std::vector<std::pair<VkImage, VkImageLayout>> depthRecorded;

        // the GPU time of each effect: effects.size() + 1 timestamps per image, see writeCommandBuffers
        VkQueryPool       timestampPool = VK_NULL_HANDLE;
        double            timestampPeriodNs = 1.0;
        uint64_t          timestampMask     = ~0ull;
        std::vector<bool> timestampsPending; // per image: its effect command buffer ran since the times were read
        std::vector<VkSemaphore>             semaphores;
        std::vector<VkFence>                 fences; // signaled when the last submission for that image index finished
        std::vector<bool>                    fenceSubmitted;

        // on-screen messages, before/after view and screenshots
        std::unique_ptr<SwapchainOverlay> overlay;
        bool                              canReadBack = false; // the swapchain images can be copied from (screenshots)

        // waits until the GPU doesn't use any of our command buffers of this swapchain anymore
        void waitForSubmissions();
        void destroyEffectChain();
        void destroy();
    };
} // namespace vkPost

#endif // LOGICAL_SWAPCHAIN_HPP_INCLUDED
