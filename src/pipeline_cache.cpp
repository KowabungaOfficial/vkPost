#include "pipeline_cache.hpp"

#include <cstdio>
#include <cstring>

#include "disk_cache.hpp"
#include "logger.hpp"

namespace vkPost
{
    namespace
    {
        // the start of every pipeline cache's data (VkPipelineCacheHeaderVersionOne)
        struct CacheHeader
        {
            uint32_t headerSize;
            uint32_t headerVersion;
            uint32_t vendorID;
            uint32_t deviceID;
            uint8_t  pipelineCacheUUID[VK_UUID_SIZE];
        };
    } // namespace

    void createPipelineCache(LogicalDevice* pLogicalDevice, Config* config)
    {
        pLogicalDevice->pipelineCache = VK_NULL_HANDLE;
        if (!shaderCacheEnabled(config))
            return;

        VkPhysicalDeviceProperties properties;
        pLogicalDevice->vki.GetPhysicalDeviceProperties(pLogicalDevice->physicalDevice, &properties);
        const std::string dir = cacheDirectory("vulkan");
        if (!dir.empty())
        {
            // one file per GPU and driver version: the driver only uses data of its own
            char name[96];
            int  length =
                std::snprintf(name, sizeof(name), "pipelines-%04x-%04x-%08x-", properties.vendorID, properties.deviceID, properties.driverVersion);
            for (uint8_t byte : properties.pipelineCacheUUID)
                length += std::snprintf(name + length, sizeof(name) - length, "%02x", byte);
            pLogicalDevice->pipelineCachePath = dir + "/" + name + ".bin";
        }

        std::optional<std::vector<uint8_t>> data;
        if (!pLogicalDevice->pipelineCachePath.empty())
            data = readCacheFile(pLogicalDevice->pipelineCachePath, 64u << 20);
        if (data)
        {
            // only data the driver made for this GPU: some drivers don't cope well with anything else
            CacheHeader header;
            if (data->size() < sizeof(header))
            {
                data.reset();
            }
            else
            {
                std::memcpy(&header, data->data(), sizeof(header));
                if (header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || header.vendorID != properties.vendorID
                    || header.deviceID != properties.deviceID
                    || std::memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE) != 0)
                {
                    data.reset();
                }
            }
        }

        VkPipelineCacheCreateInfo createInfo = {};
        createInfo.sType                     = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        createInfo.initialDataSize           = data ? data->size() : 0;
        createInfo.pInitialData              = data ? data->data() : nullptr;
        VkResult result = pLogicalDevice->vkd.CreatePipelineCache(pLogicalDevice->device, &createInfo, nullptr, &pLogicalDevice->pipelineCache);
        if (result != VK_SUCCESS && data)
        {
            createInfo.initialDataSize = 0;
            createInfo.pInitialData    = nullptr;
            result = pLogicalDevice->vkd.CreatePipelineCache(pLogicalDevice->device, &createInfo, nullptr, &pLogicalDevice->pipelineCache);
            data.reset();
        }
        if (result != VK_SUCCESS)
        {
            pLogicalDevice->pipelineCache = VK_NULL_HANDLE;
            return;
        }
        pLogicalDevice->pipelineCacheSavedSize = data ? data->size() : 0;
        Logger::debug("pipeline cache " + pLogicalDevice->pipelineCachePath + (data ? ": " + std::to_string(data->size()) + " bytes" : ": new"));
    }

    void savePipelineCache(LogicalDevice* pLogicalDevice)
    {
        if (!pLogicalDevice->pipelineCache || pLogicalDevice->pipelineCachePath.empty())
            return;
        size_t size = 0;
        if (pLogicalDevice->vkd.GetPipelineCacheData(pLogicalDevice->device, pLogicalDevice->pipelineCache, &size, nullptr) != VK_SUCCESS
            || size <= sizeof(CacheHeader) || size == pLogicalDevice->pipelineCacheSavedSize)
        {
            // nothing new (a cache only grows while vkPost creates pipelines), or only the header: a program that
            // never showed vkPost's effects (vulkaninfo, a launcher's Vulkan check) leaves no file
            return;
        }
        std::vector<uint8_t> data(size);
        if (pLogicalDevice->vkd.GetPipelineCacheData(pLogicalDevice->device, pLogicalDevice->pipelineCache, &size, data.data()) != VK_SUCCESS)
            return;
        if (writeCacheFile(pLogicalDevice->pipelineCachePath, data.data(), size, 512u << 20))
        {
            pLogicalDevice->pipelineCacheSavedSize = size;
            Logger::debug("saved the pipeline cache, " + std::to_string(size) + " bytes");
        }
    }

    void destroyPipelineCache(LogicalDevice* pLogicalDevice)
    {
        if (!pLogicalDevice->pipelineCache)
            return;
        savePipelineCache(pLogicalDevice);
        pLogicalDevice->vkd.DestroyPipelineCache(pLogicalDevice->device, pLogicalDevice->pipelineCache, nullptr);
        pLogicalDevice->pipelineCache = VK_NULL_HANDLE;
    }
} // namespace vkPost
