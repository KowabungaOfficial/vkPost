#ifndef LOGICAL_DEVICE_HPP_INCLUDED
#define LOGICAL_DEVICE_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>

#include "vulkan_include.hpp"
#include "vkdispatch.hpp"
#include "depth_tracker.hpp"
#include "texture_settings.hpp"

namespace vkPost
{
    struct LogicalDevice
    {
        DeviceDispatch           vkd;
        InstanceDispatch         vki;
        VkDevice                 device;
        VkPhysicalDevice         physicalDevice;
        bool                     storageImageExtendedFormats = false; // shaderStorageImageExtendedFormats is enabled
        VkInstance               instance;
        VkQueue                  queue;            // a graphics queue of the device, used if nothing better is known
        uint32_t                 queueFamilyIndex; // family of queue and commandPool
        VkQueue                  uploadQueue;      // queue for one-off uploads, the present queue while inside vkQueuePresentKHR
        std::unordered_map<VkQueue, uint32_t> queueFamilies; // every queue the application created, to its family
        VkCommandPool            commandPool;
        bool                     supportsMutableFormat;
        bool                     hdrMetadata = false; // VK_EXT_hdr_metadata is enabled (Auto HDR tells the display its brightness)
        // depthCapture: the game's depth buffers, and the one the effects read (chosen when the game presents; the view is
        // ours, depthLayout is the layout the game left it in)
        DepthTracker             depthTracker;
        VkImage                  depthImage     = VK_NULL_HANDLE;
        VkImageView              depthImageView = VK_NULL_HANDLE;
        VkFormat                 depthFormat    = VK_FORMAT_UNDEFINED;
        VkImageLayout            depthLayout    = VK_IMAGE_LAYOUT_UNDEFINED;
        // depthBeforeClear: what the game's depth images had before the game cleared them, by the image
        struct DepthCopy
        {
            VkImage        image  = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
        };
        std::unordered_map<VkImage, DepthCopy> depthCopies;
        VkPipelineCache          pipelineCache = VK_NULL_HANDLE; // see pipeline_cache.hpp
        std::string              pipelineCachePath;
        size_t                   pipelineCacheSavedSize = 0;
        TextureSettings          textures;             // anisotropicFiltering, textureLodBias: for the game's samplers
        float                    maxAnisotropy = 0.0f; // 0: the device is made without it
        float                    maxLodBias    = 0.0f;
        std::string              gpuName; // for the record of this run (run_record.hpp)
        std::string              driverName;
    };
} // namespace vkPost

#endif // LOGICAL_DEVICE_HPP_INCLUDED
