#include "effect_retroarch.hpp"

#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "config.hpp"
#include "format.hpp"
#include "logger.hpp"

namespace vkPost
{
    namespace
    {
        VkImageMemoryBarrier imageBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess)
        {
            VkImageMemoryBarrier barrier            = {};
            barrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask                   = srcAccess;
            barrier.dstAccessMask                   = dstAccess;
            barrier.oldLayout                       = from;
            barrier.newLayout                       = to;
            barrier.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                           = image;
            barrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel   = 0;
            barrier.subresourceRange.levelCount     = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount     = 1;
            return barrier;
        }
        // librashader runs inside the layer, with the next layer's functions: vkGetDeviceProcAddr from
        // vkGetInstanceProcAddr is the next layer's (the loader's would lead back into vkPost, which holds its lock while
        // it builds effects), and the command buffers and queues it gets are set up for the loader's dispatch, as a layer
        // has to (the layers below find their data through it; the driver doesn't need it, a validation layer does).
        // nextGetInstanceProcAddr and nextGetDeviceProcAddr are set while a filter chain is created, under vkPost's lock;
        // librashader loads its functions then.
        PFN_vkGetInstanceProcAddr nextGetInstanceProcAddr = nullptr;
        PFN_vkGetDeviceProcAddr   nextGetDeviceProcAddr   = nullptr;

        struct NextDeviceFunctions
        {
            PFN_vkAllocateCommandBuffers allocateCommandBuffers = nullptr;
            PFN_vkGetDeviceQueue         getDeviceQueue         = nullptr;
            PFN_vkGetDeviceQueue2        getDeviceQueue2        = nullptr;
            PFN_vkCreateImage            createImage            = nullptr;
            PFN_vkDestroyImage           destroyImage           = nullptr;
            PFN_vkCreateImageView        createImageView        = nullptr;
            PFN_vkDestroyImageView       destroyImageView       = nullptr;
        };

        // The images and views a filter chain made and didn't destroy yet: librashader 0.12 doesn't destroy those of a
        // preset's LUT textures, they're destroyed with the chain. Set while one of the chain's functions runs.
        thread_local RetroArchEffect::Objects*            tracking = nullptr;
        std::mutex                                        nextFunctionsLock;
        std::unordered_map<VkDevice, NextDeviceFunctions> nextFunctions;

        NextDeviceFunctions functionsOf(VkDevice device)
        {
            std::lock_guard lock(nextFunctionsLock);
            return nextFunctions[device];
        }

        VKAPI_ATTR VkResult VKAPI_CALL librashaderAllocateCommandBuffers(VkDevice                           device,
                                                                         const VkCommandBufferAllocateInfo* info,
                                                                         VkCommandBuffer*                   out)
        {
            const VkResult result = functionsOf(device).allocateCommandBuffers(device, info, out);
            if (result == VK_SUCCESS)
            {
                for (uint32_t i = 0; i < info->commandBufferCount; i++)
                    initializeDispatchTable(out[i], device);
            }
            return result;
        }

        VKAPI_ATTR void VKAPI_CALL librashaderGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* queue)
        {
            functionsOf(device).getDeviceQueue(device, family, index, queue);
            if (*queue)
                initializeDispatchTable(*queue, device);
        }

        VKAPI_ATTR void VKAPI_CALL librashaderGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* info, VkQueue* queue)
        {
            functionsOf(device).getDeviceQueue2(device, info, queue);
            if (*queue)
                initializeDispatchTable(*queue, device);
        }

        VKAPI_ATTR VkResult VKAPI_CALL librashaderCreateImage(VkDevice                     device,
                                                              const VkImageCreateInfo*     info,
                                                              const VkAllocationCallbacks* allocator,
                                                              VkImage*                     image)
        {
            const VkResult result = functionsOf(device).createImage(device, info, allocator, image);
            if (result == VK_SUCCESS && tracking)
                tracking->images.insert(*image);
            return result;
        }

        VKAPI_ATTR void VKAPI_CALL librashaderDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* allocator)
        {
            if (tracking)
                tracking->images.erase(image);
            functionsOf(device).destroyImage(device, image, allocator);
        }

        VKAPI_ATTR VkResult VKAPI_CALL librashaderCreateImageView(VkDevice                     device,
                                                                  const VkImageViewCreateInfo* info,
                                                                  const VkAllocationCallbacks* allocator,
                                                                  VkImageView*                 view)
        {
            const VkResult result = functionsOf(device).createImageView(device, info, allocator, view);
            if (result == VK_SUCCESS && tracking)
                tracking->views.insert(*view);
            return result;
        }

        VKAPI_ATTR void VKAPI_CALL librashaderDestroyImageView(VkDevice device, VkImageView view, const VkAllocationCallbacks* allocator)
        {
            if (tracking)
                tracking->views.erase(view);
            functionsOf(device).destroyImageView(device, view, allocator);
        }

        VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL librashaderGetDeviceProcAddr(VkDevice device, const char* name)
        {
            const PFN_vkVoidFunction next = nextGetDeviceProcAddr(device, name);
            if (!next)
                return nullptr;
            std::lock_guard lock(nextFunctionsLock);
            if (std::strcmp(name, "vkAllocateCommandBuffers") == 0)
            {
                nextFunctions[device].allocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderAllocateCommandBuffers);
            }
            if (std::strcmp(name, "vkGetDeviceQueue") == 0)
            {
                nextFunctions[device].getDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderGetDeviceQueue);
            }
            if (std::strcmp(name, "vkGetDeviceQueue2") == 0)
            {
                nextFunctions[device].getDeviceQueue2 = reinterpret_cast<PFN_vkGetDeviceQueue2>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderGetDeviceQueue2);
            }
            if (std::strcmp(name, "vkCreateImage") == 0)
            {
                nextFunctions[device].createImage = reinterpret_cast<PFN_vkCreateImage>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderCreateImage);
            }
            if (std::strcmp(name, "vkDestroyImage") == 0)
            {
                nextFunctions[device].destroyImage = reinterpret_cast<PFN_vkDestroyImage>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderDestroyImage);
            }
            if (std::strcmp(name, "vkCreateImageView") == 0)
            {
                nextFunctions[device].createImageView = reinterpret_cast<PFN_vkCreateImageView>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderCreateImageView);
            }
            if (std::strcmp(name, "vkDestroyImageView") == 0)
            {
                nextFunctions[device].destroyImageView = reinterpret_cast<PFN_vkDestroyImageView>(next);
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderDestroyImageView);
            }
            return next;
        }

        VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL librashaderGetInstanceProcAddr(VkInstance instance, const char* name)
        {
            if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
                return reinterpret_cast<PFN_vkVoidFunction>(librashaderGetDeviceProcAddr);
            return nextGetInstanceProcAddr(instance, name);
        }
    } // namespace

    RetroArchEffect::RetroArchEffect(LogicalDevice*       pLogicalDevice,
                                     VkFormat             format,
                                     VkExtent2D           imageExtent,
                                     std::vector<VkImage> inputImages,
                                     std::vector<VkImage> outputImages,
                                     Config*              pConfig,
                                     const std::string&   effectName,
                                     VkColorSpaceKHR      swapchainColorSpace,
                                     uint32_t             imageCount) :
        pLogicalDevice(pLogicalDevice), format(format), imageExtent(imageExtent), inputImages(std::move(inputImages)),
        outputImages(std::move(outputImages)), effectName(effectName), lastFrame(std::chrono::steady_clock::now())
    {
        RetroArchPreset preset(pConfig, effectName); // throws with a message for the user
        lib          = preset.lib;
        settingsList = preset.settings;
        if (!lib->vk_filter_chain_create || !lib->vk_filter_chain_frame || !lib->vk_filter_chain_free)
            throw std::runtime_error(lib->path + " has no Vulkan runtime");

        // the shaders work on the gamma encoded image, as in RetroArch (UNORM views); HDR images as what they are
        const bool floatImage = isFloatFormat(format);
        this->format          = floatImage ? format : convertToUNORM(format);
        colorSpace            = floatImage                                               ? LIBRA_COLOR_SPACE_SC_RGB
                                : swapchainColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? LIBRA_COLOR_SPACE_HDR10
                                                                                         : LIBRA_COLOR_SPACE_SDR;

        libra_device_vk_t device = {};
        device.physical_device   = pLogicalDevice->physicalDevice;
        device.instance          = pLogicalDevice->instance;
        device.device            = pLogicalDevice->device;
        device.queue             = pLogicalDevice->uploadQueue; // the textures of the preset are uploaded on it, and waited for
        // the next layer's functions: librashader's calls don't go through vkPost again
        nextGetInstanceProcAddr = pLogicalDevice->vki.GetInstanceProcAddr;
        nextGetDeviceProcAddr   = pLogicalDevice->vkd.GetDeviceProcAddr;
        device.entry            = librashaderGetInstanceProcAddr;

        filter_chain_vk_opt_t options = {};
        options.version               = lib->optionsVersion();
        // its per-frame objects are reused after this many frames: one more than the images that can be in flight
        options.frames_in_flight      = imageCount + 1;
        options.force_no_mipmaps      = false;
        options.use_dynamic_rendering = false;
        options.disable_cache         = false;

        auto create         = reinterpret_cast<PFN_libra_vk_filter_chain_create>(lib->vk_filter_chain_create);
        tracking            = &objects;
        libra_error_t error = create(&preset.preset, device, &options, &chain);
        tracking            = nullptr;
        if (error)
        {
            chain = nullptr;
            destroyLeftovers();
            throw std::runtime_error("RetroArch shader preset couldn't be built: " + librashaderError(*lib, error));
        }
        preset.preset = nullptr; // the chain has it now
        // the config's parameter values: the preset only takes values for the parameters its file sets, the chain any
        updateSettings(pConfig);
        Logger::debug("created librashader filter chain for " + effectName);
    }

    RetroArchEffect::~RetroArchEffect()
    {
        if (chain && lib)
        {
            auto free = reinterpret_cast<PFN_libra_vk_filter_chain_free>(lib->vk_filter_chain_free);
            tracking  = &objects;
            free(&chain);
            tracking = nullptr;
        }
        destroyLeftovers();
    }

    void RetroArchEffect::destroyLeftovers()
    {
        if (!objects.views.empty() || !objects.images.empty())
            Logger::debug("destroying " + std::to_string(objects.images.size()) + " images librashader left");
        const NextDeviceFunctions next = functionsOf(pLogicalDevice->device);
        for (VkImageView view : objects.views)
            next.destroyImageView(pLogicalDevice->device, view, nullptr);
        for (VkImage image : objects.images)
            next.destroyImage(pLogicalDevice->device, image, nullptr);
        objects.views.clear();
        objects.images.clear();
    }

    bool RetroArchEffect::updateSettings(Config* config)
    {
        if (!chain || !lib->vk_filter_chain_set_param)
            return false;
        auto setParam = reinterpret_cast<PFN_libra_vk_filter_chain_set_param>(lib->vk_filter_chain_set_param);
        for (const auto& [name, value] : retroarchParameterValues(config, effectName, settingsList, true))
        {
            if (libra_error_t error = setParam(&chain, name.c_str(), value))
                Logger::warn("RetroArch shader parameter " + name + ": " + librashaderError(*lib, error));
        }
        return true;
    }

    void RetroArchEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        // input: from what the image was (as every effect leaves it) to sampled; output: written as a color attachment
        VkImageMemoryBarrier before[2] = {
            imageBarrier(inputImages[imageIndex],
                         VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_ACCESS_MEMORY_WRITE_BIT,
                         VK_ACCESS_SHADER_READ_BIT),
            imageBarrier(outputImages[imageIndex],
                         VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         0,
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT),
        };
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               2,
                                               before);

        const auto     now        = std::chrono::steady_clock::now();
        frame_vk_opt_t options    = {};
        options.version           = lib->optionsVersion();
        options.frame_direction   = 1;
        options.total_subframes   = 1;
        options.current_subframe  = 1;
        options.frames_per_second = 60.0f;
        options.frametime_delta   = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFrame).count());
        options.color_space       = colorSpace;
        options.brightness_nits   = 200.0f;
        lastFrame                 = now;

        const libra_image_vk_t input  = {inputImages[imageIndex], format, imageExtent.width, imageExtent.height};
        const libra_image_vk_t output = {outputImages[imageIndex], format, imageExtent.width, imageExtent.height};
        auto                   frame  = reinterpret_cast<PFN_libra_vk_filter_chain_frame>(lib->vk_filter_chain_frame);
        tracking                      = &objects; // it makes and destroys images of other sizes, history and feedback
        libra_error_t error           = frame(&chain, commandBuffer, frameCount++, input, output, nullptr, nullptr, &options);
        tracking                      = nullptr;
        if (error)
        {
            Logger::err("RetroArch shader " + effectName + ": " + librashaderError(*lib, error));
        }

        // as every effect leaves its images, and the output visible to what reads it next (the next effect, the overlay,
        // presentation)
        VkImageMemoryBarrier after[2] = {
            imageBarrier(
                inputImages[imageIndex], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_SHADER_READ_BIT, 0),
            imageBarrier(outputImages[imageIndex],
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                         VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT),
        };
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                               VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               2,
                                               after);
    }
} // namespace vkPost
