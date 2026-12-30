#ifndef EFFECT_UPSCALE_HPP_INCLUDED
#define EFFECT_UPSCALE_HPP_INCLUDED

#include <memory>
#include <string>
#include <vector>

#include "vulkan_include.hpp"

#include "config.hpp"
#include "effect.hpp"
#include "logical_device.hpp"

namespace vkPost
{
    // upscale = fsr | nis | temporal | sharp | integer | bilinear: Off when off or unknown (error: what was wrong)
    enum class UpscaleMode
    {
        Off,
        Fsr,
        Nis,
        Temporal,
        Sharp,
        Integer,
        Bilinear,
        Supersample, // not one of upscale's: supersampling (supersampling.hpp), the game renders larger than the window
    };
    UpscaleMode parseUpscaleMode(const std::string& value, std::string* error = nullptr);

    // The size the game renders at with upscaling for a window of this size: renderResolution (WIDTHxHEIGHT), or the
    // window's size times renderScale (0.25 to 1.0, default 0.5 for integer and 0.75 for the others); at least 1x1, at most
    // the window's size. With Supersample that of supersampling, at least the window's
    VkExtent2D upscaleRenderSize(Config* config, UpscaleMode mode, VkExtent2D window);

    // The last pass with upscaling: the picture the game rendered (and the effects processed) at its smaller size into the
    // swapchain image of the window's size. FSR is EASU into an image of the window's size and then RCAS (upscaleSharpness,
    // 0 for none) into the swapchain image; NIS is NVIDIA Image Scaling's upscaler with its sharpening (upscaleSharpness);
    // temporal is shader/fx/TemporalUpscale.fx, which keeps the detail of earlier frames along the motion it estimates.
    // before: a pass that runs first (Auto HDR's into the small images it reads). encoding: 0 SDR, 1 scRGB, 2 HDR10.
    class UpscaleEffect : public Effect
    {
    public:
        UpscaleEffect(LogicalDevice*                  pLogicalDevice,
                      UpscaleMode                     mode,
                      VkFormat                        format,
                      VkExtent2D                      inputExtent,
                      VkExtent2D                      outputExtent,
                      std::vector<VkImage>            inputImages,
                      std::vector<VkImage>            outputImages,
                      const VkSwapchainCreateInfoKHR& swapchainCreateInfo,
                      Config*                         pConfig,
                      int                             encoding,
                      std::shared_ptr<Effect>         before  = nullptr,
                      bool                            hudMask = false); // the input's alpha says where the HUD is
        ~UpscaleEffect();

        void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        void updateEffect(uint32_t imageIndex) override;
        bool needsSetup() override;
        void recordSetup(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;

    private:
        LogicalDevice*                       pLogicalDevice = nullptr;
        std::shared_ptr<Effect>              before;
        std::vector<std::shared_ptr<Effect>> passes;
        std::vector<VkImage>                 fullImages; // FSR: EASU's result before RCAS
        VkDeviceMemory                       fullMemory = VK_NULL_HANDLE;
    };

    // The first pass with supersampling: the picture the game rendered (gameExtent) scaled down to the window's size, before
    // the effects, which work on the window's pixels. encoding: 0 SDR, 1 scRGB, 2 HDR10
    class SupersampleEffect : public Effect
    {
    public:
        SupersampleEffect(LogicalDevice*                  pLogicalDevice,
                          VkFormat                        format, // UNORM or float: the shader decodes it
                          VkExtent2D                      gameExtent,
                          VkExtent2D                      windowExtent,
                          std::vector<VkImage>            gameImages,
                          std::vector<VkImage>            outputImages,
                          const VkSwapchainCreateInfoKHR& swapchainCreateInfo,
                          Config*                         pConfig,
                          int                             encoding);
        ~SupersampleEffect();

        void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;

    private:
        void destroy();

        LogicalDevice*                       pLogicalDevice = nullptr;
        std::vector<std::shared_ptr<Effect>> passes;
        std::vector<VkImage>                 acrossImages; // the window's width and the game's height, linear light
        VkDeviceMemory                       acrossMemory = VK_NULL_HANDLE;
    };
} // namespace vkPost

#endif // EFFECT_UPSCALE_HPP_INCLUDED
