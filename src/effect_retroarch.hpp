#pragma once

#include <chrono>
#include <string>
#include <unordered_set>
#include <vector>

#include "effect.hpp"
#include "logical_device.hpp"

// the Vulkan types of librashader.h
#define LIBRA_RUNTIME_VULKAN
#include "retroarch_common.hpp"

namespace vkPost
{
    class Config;

    // A RetroArch shader preset (.slangp) as an effect: librashader's Vulkan filter chain, recorded every frame (its
    // FrameCount, history and feedback images move on each frame).
    class RetroArchEffect : public Effect
    {
    public:
        RetroArchEffect(LogicalDevice*       pLogicalDevice,
                        VkFormat             format,
                        VkExtent2D           imageExtent,
                        std::vector<VkImage> inputImages,
                        std::vector<VkImage> outputImages,
                        Config*              pConfig,
                        const std::string&   effectName,
                        VkColorSpaceKHR      colorSpace,
                        uint32_t             imageCount);
        ~RetroArchEffect() override;

        // what a filter chain made of images and views and didn't destroy yet
        struct Objects
        {
            std::unordered_set<VkImage>     images;
            std::unordered_set<VkImageView> views;
        };

        void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        bool recordsEveryFrame() const override
        {
            return true;
        }
        const std::vector<Setting>* settings() const override
        {
            return &settingsList;
        }
        bool updateSettings(Config* config) override;

    private:
        void destroyLeftovers();

        Objects                               objects;
        LogicalDevice*                        pLogicalDevice = nullptr;
        const Librashader*                    lib   = nullptr;
        libra_vk_filter_chain_t               chain = nullptr;
        VkFormat                              format;
        VkExtent2D                            imageExtent;
        std::vector<VkImage>                  inputImages;
        std::vector<VkImage>                  outputImages;
        std::string                           effectName;
        LIBRA_COLOR_SPACE                     colorSpace = LIBRA_COLOR_SPACE_SDR;
        std::vector<Setting>                  settingsList;
        size_t                                frameCount = 0;
        std::chrono::steady_clock::time_point lastFrame;
    };
} // namespace vkPost
