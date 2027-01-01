#ifndef LOGICAL_SWAPCHAIN_HPP_INCLUDED
#define LOGICAL_SWAPCHAIN_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <memory>
#include <chrono>
#include <deque>
#include <string>

#include "effect.hpp"
#include "presentation.hpp"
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
        VkExtent2D               gameExtent;   // the game's images: other than imageExtent with supersampling
        VkExtent2D               imageExtent;  // the effects' (and the game's images')
        VkExtent2D               outputExtent; // the swapchain's (the window's): larger than imageExtent with upscaling
        // upscaling: the game renders at imageExtent, the last pass upscales into the swapchain (see effect_upscale.hpp)
        bool        upscaled = false;
        // the game asked for the scaled size, but scaling couldn't be set up: it's asked for a swapchain of the window's size
        bool        wrongSize = false;
        std::string upscaleError; // why upscaling or supersampling wasn't possible for this swapchain
        bool        scaledBefore = false; // an OpenGL game on Zink: vkPost's OpenGL library does the supersampling
        bool        protonScaled = false; // a Windows game: Proton has scaled the picture to its size on the screen
        // Supersampling: the game renders at gameExtent into gameImages, larger than the window, and the first pass scales
        // them down into fakeImages, from where everything is as without it. swapchainCreateInfo has the window's size
        bool                    supersampled = false;
        std::vector<VkImage>    gameImages;
        VkDeviceMemory          gameImageMemory = VK_NULL_HANDLE;
        std::shared_ptr<Effect> downscale;        // with the effects (built again with them, for its settings)
        std::shared_ptr<Effect> defaultDownscale; // without them
        // vkPost's filter in Proton (proton_scale.hpp), which scales the game's picture down to this swapchain: the sharpness it was
        // made with, below 0 if there is none
        float protonSharpness = -1.0f;
        // Frames vkPost presents between the game's (presentation.hpp): black frame insertion, the CRT beam simulator
        // and frame generation, fixed for a swapchain (they change its image count and present mode)
        PresentationMode presentation;
        VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR; // the swapchain's
        // the picture after the effects, for the CRT beam simulator's subframes and frame generation (the window's size
        // and format); empty: the effects write the swapchain images
        std::vector<VkImage> presentSource;
        VkDeviceMemory       presentSourceMemory = VK_NULL_HANDLE;
        // frame generation: the frames in between, per image index of the game's frame
        std::vector<VkImage> generatedImages;
        VkDeviceMemory       generatedMemory = VK_NULL_HANDLE;
        // the CRT beam simulator's pass of each subframe (the first one is the last effect of the chain)
        std::vector<std::shared_ptr<class SimpleEffect>> subframePasses;
        // the command buffers of the extra frames, with their fence and the semaphore of the image acquired for them
        struct ExtraSlot
        {
            VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
            VkFence         fence         = VK_NULL_HANDLE;
            VkSemaphore     acquired      = VK_NULL_HANDLE;
            bool            submitted     = false; // the fence gets signaled
        };
        std::vector<ExtraSlot> extraSlots;
        size_t                 nextExtraSlot = 0;
        uint64_t               lastPresentNs = 0;   // frame generation's pacing without vsync
        double                 frameNs       = 0.0; // the time between the game's frames, averaged
        // frame generation: the frames generated per game frame by the passes built now (generatedImages holds a set of
        // imageCount images for each of presentation.extraFrames); adaptive: the frames per game frame it chose (0: none yet)
        uint32_t generatedFrames = 0;
        uint32_t adaptiveFrames  = 0;
        uint64_t ownPresentNs    = 0;   // the time the last present took in vkPost (its frames, the waits between them)
        double   lastIntervalNs  = 0.0; // the time between the game's last two presents
        double   gameFrameNs     = 0.0; // the game's time for a frame, without vkPost's presents, averaged
        uint64_t adaptiveCheckNs = 0;
        double   refreshHz       = 0.0; // the screen's, for adaptive frame generation
        uint64_t refreshCheckNs  = 0;
        std::string            recreateMessage;     // shown when the game is asked for a new swapchain
        // with Auto HDR and upscaling: Auto HDR's pass writes these (the window's HDR format, the game's size)
        std::vector<VkImage> upscaleInputs;
        VkDeviceMemory       upscaleInputMemory = VK_NULL_HANDLE;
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
        bool calibrationTold   = false; // the HDR calibration was asked for, but the swapchain is SDR (said once)
        uint32_t x11Window     = 0;     // the X11 window of its surface (0: not an X11 one), for the mouse and the monitor
        std::string monitor;            // the monitor the window was on when the effects were built (its screen profile)
        uint64_t    monitorCheckNs = 0; // when it was last looked at
        bool plainImagesFit = false; // the game could render to the swapchain's own images (when vkPost fails)
        bool                     mutableFormat = false; // the swapchain images themselves can be rendered to by the last effect
        uint32_t                 imageCount    = 0;
        std::vector<VkImage>     images;     // the real swapchain images
        // the images the application renders to, one per swapchain image (with supersampling the ones they are scaled into)
        std::vector<VkImage>     fakeImages;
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
        // performance mode: per effect a copy that is recorded instead of it while it is left out, none for the others
        std::vector<std::shared_ptr<Effect>> pausedCopies;
        std::shared_ptr<Effect>              defaultTransfer;
        bool                                 hudMask          = false;   // the effects' picture says in its alpha where the HUD is
        class AutoHdrEffect*                 autoHdrPass      = nullptr; // the last effect with Auto HDR, for the split view
        uint32_t                             recreateAsked    = 0;       // how often the game was asked since recreateRequested was set
        uint32_t                             recreatePresents = 0;       // presents since it was asked the last time
        std::chrono::steady_clock::time_point recreateAskedAt;            // when that was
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
        void waitForSubmissions(uint64_t longestNs = UINT64_MAX);
        void destroyEffectChain();
        void destroy();
    };
} // namespace vkPost

#endif // LOGICAL_SWAPCHAIN_HPP_INCLUDED
