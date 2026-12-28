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
        std::vector<VkImage>     depthImages;
        std::vector<VkFormat>    depthFormats;
        std::vector<VkImageView> depthImageViews;
        VkPipelineCache          pipelineCache = VK_NULL_HANDLE; // see pipeline_cache.hpp
        std::string              pipelineCachePath;
        size_t                   pipelineCacheSavedSize = 0;
    };
} // namespace vkPost

#endif // LOGICAL_DEVICE_HPP_INCLUDED
