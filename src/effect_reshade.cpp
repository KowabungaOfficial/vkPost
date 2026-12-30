#include "effect_reshade.hpp"

#include <cstring>
#include <locale>
#include <optional>
#include <climits>
#include <cstdlib>
#include <cassert>
#include <stdexcept>
#include <filesystem>
#include <sstream>

#include <set>
#include <variant>
#include <algorithm>

#include "image_view.hpp"
#include "descriptor_set.hpp"
#include "buffer.hpp"
#include "renderpass.hpp"
#include "graphics_pipeline.hpp"
#include "framebuffer.hpp"
#include "shader.hpp"
#include "sampler.hpp"
#include "image.hpp"
#include "format.hpp"

#include "util.hpp"
#include "reshade_common.hpp"

#include "stb_image.h"
#include "stb_image_dds.h"
#include "image_resize.h"

namespace vkPost
{
    ReshadeEffect::ReshadeEffect(LogicalDevice*       pLogicalDevice,
                                 VkFormat             format,
                                 VkExtent2D           imageExtent,
                                 std::vector<VkImage> inputImages,
                                 std::vector<VkImage> outputImages,
                                 Config*              pConfig,
                                 std::string          effectName,
                                 VkColorSpaceKHR      colorSpace,
                                 bool                 outputCopyable,
                                 std::vector<VkImage> originalImages,
                                 bool                 hudAlpha)
    {
        this->colorSpace = colorSpace;
        Logger::debug("in creating ReshadeEffect");

        this->pLogicalDevice   = pLogicalDevice;
        this->imageExtent      = imageExtent;
        this->inputImages      = inputImages;
        this->outputImages     = outputImages;
        this->pConfig          = pConfig;
        this->effectName       = effectName;
        inputOutputFormatUNORM = convertToUNORM(format);
        inputOutputFormatSRGB  = convertToSRGB(format);

        // Compile first: if the shader can't be loaded or compiled this throws before any Vulkan object exists,
        // and the effect chain replaces this effect with a pass-through instead of crashing the game.
        createReshadeModule(hudAlpha);

        // like ReShade, refuse to run an effect whose textures are missing (checked before any Vulkan object is created)
        checkReshadeTextureFiles(module, pConfig, effectName);

        VkShaderModuleCreateInfo shaderCreateInfo;
        shaderCreateInfo.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        shaderCreateInfo.pNext    = nullptr;
        shaderCreateInfo.flags    = 0;
        shaderCreateInfo.codeSize = spirvCode.size() * sizeof(uint32_t);
        shaderCreateInfo.pCode    = spirvCode.data();

        VkResult shaderResult = pLogicalDevice->vkd.CreateShaderModule(pLogicalDevice->device, &shaderCreateInfo, nullptr, &shaderModule);
        ASSERT_VULKAN(shaderResult);
        Logger::debug("created reshade shaderModule");

        inputImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, inputImages);
        inputImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, inputImages);
        Logger::debug("created input ImageViews");
        if (std::any_of(module.textures.begin(), module.textures.end(), [](const auto& t) { return t.semantic == originalSemantic; })
            && !originalImages.empty() && originalImages != inputImages)
        {
            this->originalImages    = originalImages;
            originalImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, originalImages);
            originalImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, originalImages);
        }
        outputImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, outputImages);
        outputImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, outputImages);
        Logger::debug("created ImageViews");

        enumerateReshadeUniforms(module);

        uniforms = createReshadeUniforms(module, pConfig);

        bufferSize = module.total_uniform_size;
        if (bufferSize)
        {
            uniformBuffers.resize(inputImages.size(), VK_NULL_HANDLE);
            uniformBufferMemory.resize(inputImages.size(), VK_NULL_HANDLE);
            uniformBufferData.resize(inputImages.size(), nullptr);
            for (size_t i = 0; i < inputImages.size(); i++)
            {
                createBuffer(pLogicalDevice,
                             bufferSize,
                             VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                             uniformBuffers[i],
                             uniformBufferMemory[i]);
                VkResult result =
                    pLogicalDevice->vkd.MapMemory(pLogicalDevice->device, uniformBufferMemory[i], 0, bufferSize, 0, &uniformBufferData[i]);
                ASSERT_VULKAN(result);
                // every uniform is written in updateEffect before the buffer is first used
                std::memset(uniformBufferData[i], 0, bufferSize);
            }
        }

        stencilFormat = getStencilFormat(pLogicalDevice);
        Logger::debug("Stencil Format: " + std::to_string(stencilFormat));
        textureMemory.push_back(VK_NULL_HANDLE);
        stencilImage = createImages(pLogicalDevice,
                                    1,
                                    {imageExtent.width, imageExtent.height, 1},
                                    stencilFormat,
                                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    textureMemory.back())[0];

        stencilImageView = createImageViews(
            pLogicalDevice, stencilFormat, {stencilImage}, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)[0];

        std::vector<std::vector<VkImageView>> imageViewVector;

        for (size_t i = 0; i < module.textures.size(); i++)
        {
            // 1D, 2D or 3D, and whether compute shaders write it (storage)
            VkImageType     imageType = VK_IMAGE_TYPE_2D;
            VkImageViewType viewType  = VK_IMAGE_VIEW_TYPE_2D;
            uint32_t        depth     = 1;
            switch (module.textures[i].type)
            {
                case reshadefx::effect::texture_type::texture_1d:
                    imageType = VK_IMAGE_TYPE_1D;
                    viewType  = VK_IMAGE_VIEW_TYPE_1D;
                    break;
                case reshadefx::effect::texture_type::texture_3d:
                    imageType = VK_IMAGE_TYPE_3D;
                    viewType  = VK_IMAGE_VIEW_TYPE_3D;
                    depth     = module.textures[i].depth;
                    break;
                default: break;
            }
            const VkImageUsageFlags storageUsage = module.textures[i].storage_access ? VK_IMAGE_USAGE_STORAGE_BIT : 0;
            // views for sampling and rendering don't include the storage usage (an sRGB format can't be a storage image)
            const VkImageUsageFlags sampledUsage = storageUsage ? VK_IMAGE_USAGE_SAMPLED_BIT : 0;
            textureViewTypes[module.textures[i].unique_name] = viewType;
            textureMipLevels[module.textures[i].unique_name] = module.textures[i].levels;
            textureExtents[module.textures[i].unique_name]   = {module.textures[i].width, module.textures[i].height, depth};
            if (module.textures[i].semantic == "COLOR" || module.textures[i].semantic == originalSemantic)
            {
                const bool  original   = module.textures[i].semantic == originalSemantic && !this->originalImages.empty();
                const auto& viewsUNORM = original ? originalImageViewsUNORM : inputImageViewsUNORM;
                const auto& viewsSRGB  = original ? originalImageViewsSRGB : inputImageViewsSRGB;

                textureImageViewsUNORM[module.textures[i].unique_name] = viewsUNORM;
                renderImageViewsUNORM[module.textures[i].unique_name]  = viewsUNORM;

                textureImageViewsSRGB[module.textures[i].unique_name] = viewsSRGB;
                renderImageViewsSRGB[module.textures[i].unique_name]  = viewsSRGB;

                textureFormatsUNORM[module.textures[i].unique_name] = inputOutputFormatUNORM;
                textureFormatsSRGB[module.textures[i].unique_name]  = inputOutputFormatSRGB;
                continue;
            }
            if (module.textures[i].semantic == "DEPTH")
            {
                if (!noDepthImageView)
                {
                    const VkExtent3D    one   = {1, 1, 1};
                    const unsigned char zero  = 0;
                    noDepthImage              = createImages(pLogicalDevice,
                                                1,
                                                one,
                                                VK_FORMAT_R8_UNORM,
                                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                noDepthMemory)[0];
                    uploadToImage(pLogicalDevice, noDepthImage, one, 1, &zero);
                    noDepthImageView = createImageViews(pLogicalDevice, VK_FORMAT_R8_UNORM, std::vector<VkImage>(1, noDepthImage))[0];
                }
                const std::vector<VkImageView> views(inputImages.size(), noDepthImageView);
                textureImageViewsUNORM[module.textures[i].unique_name] = views;
                textureImageViewsSRGB[module.textures[i].unique_name]  = views;
                textureFormatsUNORM[module.textures[i].unique_name]    = VK_FORMAT_R8_UNORM;
                textureFormatsSRGB[module.textures[i].unique_name]     = VK_FORMAT_R8_UNORM;
                continue;
            }
            VkExtent3D textureExtent = {module.textures[i].width, module.textures[i].height, depth};
            // TODO handle mip map levels correctly
            // TODO handle pooled textures better
            if (const auto source = std::find_if(
                    module.textures[i].annotations.begin(), module.textures[i].annotations.end(), [](const auto& a) { return a.name == "source"; });
                source == module.textures[i].annotations.end())
            {
                textureMemory.push_back(VK_NULL_HANDLE);
                const VkFormat textureFormat = convertReshadeFormat(module.textures[i].format);
                if (storageUsage)
                {
                    checkStorageFormat(module.textures[i]);
                }
                // render targets are 2D; 1D and 3D textures are only written by compute shaders
                const VkImageUsageFlags attachmentUsage = imageType == VK_IMAGE_TYPE_2D ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0;
                // the views of a texture compute shaders write are also its render targets (the same views at one level)
                const VkImageUsageFlags viewUsage = storageUsage ? VK_IMAGE_USAGE_SAMPLED_BIT | attachmentUsage : 0;
                std::vector<VkImage>    images          = createImages(pLogicalDevice,
                                                           1,
                                                           textureExtent,
                                                           textureFormat,
                                                           VK_IMAGE_USAGE_SAMPLED_BIT | attachmentUsage | storageUsage
                                                               | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                           textureMemory.back(),
                                                           module.textures[i].levels,
                                                           imageType);

                textureImages[module.textures[i].unique_name] = images;
                std::vector<VkImageView> imageViewsUNORM =
                    std::vector<VkImageView>(inputImages.size(),
                                             createImageViews(pLogicalDevice,
                                                              convertToUNORM(textureFormat),
                                                              images,
                                                              viewType,
                                                              VK_IMAGE_ASPECT_COLOR_BIT,
                                                              module.textures[i].levels,
                                                              0,
                                                              viewUsage)[0]);

                std::vector<VkImageView> imageViewsSRGB =
                    std::vector<VkImageView>(inputImages.size(),
                                             createImageViews(pLogicalDevice,
                                                              convertToSRGB(textureFormat),
                                                              images,
                                                              viewType,
                                                              VK_IMAGE_ASPECT_COLOR_BIT,
                                                              module.textures[i].levels,
                                                              0,
                                                              viewUsage)[0]);

                textureImageViewsUNORM[module.textures[i].unique_name] = imageViewsUNORM;
                textureImageViewsSRGB[module.textures[i].unique_name]  = imageViewsSRGB;

                if (module.textures[i].levels > 1 && imageType == VK_IMAGE_TYPE_2D)
                {

                    renderImageViewsUNORM[module.textures[i].unique_name] = std::vector<VkImageView>(
                        inputImages.size(),
                        createImageViews(pLogicalDevice, convertToUNORM(textureFormat), images, viewType, VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, viewUsage)[0]);

                    renderImageViewsSRGB[module.textures[i].unique_name] = std::vector<VkImageView>(
                        inputImages.size(),
                        createImageViews(pLogicalDevice, convertToSRGB(textureFormat), images, viewType, VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, viewUsage)[0]);
                }
                else
                {
                    renderImageViewsUNORM[module.textures[i].unique_name] = imageViewsUNORM;
                    renderImageViewsSRGB[module.textures[i].unique_name]  = imageViewsSRGB;
                }

                textureFormatsUNORM[module.textures[i].unique_name] = convertToUNORM(convertReshadeFormat(module.textures[i].format));
                textureFormatsSRGB[module.textures[i].unique_name]  = convertToSRGB(convertReshadeFormat(module.textures[i].format));
                changeImageLayout(pLogicalDevice, images, module.textures[i].levels);
                continue;
            }
            else
            {
                if (imageType != VK_IMAGE_TYPE_2D)
                {
                    throw std::runtime_error("texture " + module.textures[i].name + " loads an image file, which vkPost only does for 2D textures");
                }
                textureMemory.push_back(VK_NULL_HANDLE);
                // compute shaders can write textures that start with an image (e.g. a font atlas they add to)
                if (storageUsage)
                {
                    checkStorageFormat(module.textures[i]);
                }
                std::vector<VkImage> images =
                    createImages(pLogicalDevice,
                                 1,
                                 textureExtent,
                                 convertReshadeFormat(module.textures[i].format), // TODO search for format and save it
                                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | storageUsage,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                 textureMemory.back(),
                                 module.textures[i].levels);

                textureImages[module.textures[i].unique_name] = images;

                std::vector<VkImageView> imageViews = createImageViews(pLogicalDevice,
                                                                       convertToUNORM(convertReshadeFormat(module.textures[i].format)),
                                                                       images,
                                                                       VK_IMAGE_VIEW_TYPE_2D,
                                                                       VK_IMAGE_ASPECT_COLOR_BIT,
                                                                       module.textures[i].levels,
                                                                       0,
                                                                       sampledUsage);

                std::vector<VkImageView> imageViewsUNORM = std::vector<VkImageView>(inputImages.size(), imageViews[0]);

                imageViews = createImageViews(pLogicalDevice,
                                              convertToSRGB(convertReshadeFormat(module.textures[i].format)),
                                              images,
                                              VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT,
                                              module.textures[i].levels,
                                              0,
                                              sampledUsage);

                std::vector<VkImageView> imageViewsSRGB = std::vector<VkImageView>(inputImages.size(), imageViews[0]);

                textureImageViewsUNORM[module.textures[i].unique_name] = imageViewsUNORM;
                textureImageViewsSRGB[module.textures[i].unique_name]  = imageViewsSRGB;

                renderImageViewsUNORM[module.textures[i].unique_name] = imageViewsUNORM;
                renderImageViewsSRGB[module.textures[i].unique_name]  = imageViewsSRGB;

                textureFormatsUNORM[module.textures[i].unique_name] = convertToUNORM(convertReshadeFormat(module.textures[i].format));
                textureFormatsSRGB[module.textures[i].unique_name]  = convertToSRGB(convertReshadeFormat(module.textures[i].format));

                int desiredChannels;
                switch (textureFormatsUNORM[module.textures[i].unique_name])
                {
                    case VK_FORMAT_R8_UNORM: desiredChannels = 1; break;
                    case VK_FORMAT_R8G8_UNORM: desiredChannels = 2; break;
                    case VK_FORMAT_R8G8B8A8_UNORM: desiredChannels = 4; break;
                    case VK_FORMAT_R8G8B8A8_SRGB: desiredChannels = 4; break;
                    default:
                        Logger::err("unsupported texture upload format" + std::to_string(textureFormatsUNORM[module.textures[i].unique_name]));
                        desiredChannels = 4;
                        break;
                }

                std::vector<uint8_t> textureData =
                    loadReshadeTextureImage(findReshadeTextureFile(pConfig, effectName, source->value.string_data),
                                            source->value.string_data,
                                            textureExtent.width,
                                            textureExtent.height,
                                            desiredChannels);

                uploadToImage(pLogicalDevice, images[0], textureExtent, textureData.size(), textureData.data(), module.textures[i].levels);
            }
        }

        for (size_t i = 0; i < module.samplers.size(); i++)
        {
            reshadefx::effect::sampler info = module.samplers[i];

            VkSampler sampler = createReshadeSampler(pLogicalDevice, info);

            samplers.push_back(sampler);

            imageViewVector.push_back(info.srgb ? textureImageViewsSRGB[info.texture_name] : textureImageViewsUNORM[info.texture_name]);
        }

        for (const auto* pass : passList.passes)
        {
            usesCompute |= !pass->cs_entry_point.empty();
        }
        const VkShaderStageFlags computeStage = usesCompute ? VK_SHADER_STAGE_COMPUTE_BIT : 0;
        imageSamplerDescriptorSetLayout       = createImageSamplerDescriptorSetLayout(pLogicalDevice, module.samplers.size(), computeStage);
        uniformDescriptorSetLayout            = createUniformBufferDescriptorSetLayout(pLogicalDevice, computeStage);
        Logger::debug("created descriptorSetLayouts");

        // compute shaders write storage objects: a view of one mip level of a texture each, as descriptor set 2
        for (const auto& storage : module.storages)
        {
            auto image = textureImages.find(storage.texture_name);
            if (image == textureImages.end())
            {
                throw std::runtime_error("storage " + storage.name + " uses a texture compute shaders can't write (the back buffer or depth)");
            }
            const auto& texture = *std::find_if(module.textures.begin(), module.textures.end(), [&](const auto& t) { return t.unique_name == storage.texture_name; });
            storageImageViews.push_back(createImageViews(pLogicalDevice,
                                                         convertToUNORM(convertReshadeFormat(texture.format)),
                                                         image->second,
                                                         textureViewTypes[storage.texture_name],
                                                         VK_IMAGE_ASPECT_COLOR_BIT,
                                                         1,
                                                         storage.level,
                                                         VK_IMAGE_USAGE_STORAGE_BIT)[0]);
        }
        if (!module.storages.empty())
        {
            std::vector<VkDescriptorSetLayoutBinding> bindings(module.storages.size());
            for (uint32_t i = 0; i < bindings.size(); i++)
            {
                bindings[i]                 = {};
                bindings[i].binding         = i;
                bindings[i].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                bindings[i].descriptorCount = 1;
                bindings[i].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;
            }
            VkDescriptorSetLayoutCreateInfo layoutCreateInfo = {};
            layoutCreateInfo.sType                           = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            layoutCreateInfo.bindingCount                    = static_cast<uint32_t>(bindings.size());
            layoutCreateInfo.pBindings                       = bindings.data();
            VkResult result = pLogicalDevice->vkd.CreateDescriptorSetLayout(pLogicalDevice->device, &layoutCreateInfo, nullptr, &storageDescriptorSetLayout);
            ASSERT_VULKAN(result);
        }
        if (usesCompute)
        {
            // the effect's command buffers run on the game's graphics queue
            uint32_t familyCount = 0;
            pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &familyCount, families.data());
            if (pLogicalDevice->queueFamilyIndex >= familyCount || !(families[pLogicalDevice->queueFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT))
            {
                throw std::runtime_error("the shader uses compute shaders, which the game's queue can't run");
            }
        }

        VkDescriptorPoolSize imagePoolSize;
        imagePoolSize.type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        // at least 1: a pool size can't be 0, and the pool's set count is derived from it
        imagePoolSize.descriptorCount = inputImages.size() * std::max<size_t>(module.samplers.size(), 1) * 3;

        VkDescriptorPoolSize bufferPoolSize;
        bufferPoolSize.type            = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bufferPoolSize.descriptorCount = inputImages.size() + 3;

        std::vector<VkDescriptorPoolSize> poolSizes = {imagePoolSize, bufferPoolSize};
        if (!module.storages.empty())
        {
            poolSizes.push_back({VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, static_cast<uint32_t>(module.storages.size())});
        }

        descriptorPool = createDescriptorPool(pLogicalDevice, poolSizes);
        Logger::debug("created descriptorPool");

        std::vector<VkDescriptorSetLayout> descriptorSetLayouts = {uniformDescriptorSetLayout, imageSamplerDescriptorSetLayout};
        if (storageDescriptorSetLayout)
        {
            descriptorSetLayouts.push_back(storageDescriptorSetLayout);
        }

        pipelineLayout = createGraphicsPipelineLayout(pLogicalDevice, descriptorSetLayouts);

        Logger::debug("created Pipeline layout");

        Logger::debug("output writes: " + std::to_string(outputWrites));
        if (bufferSize)
        {
            for (VkBuffer buffer : uniformBuffers)
            {
                bufferDescriptorSets.push_back(writeBufferDescriptorSet(pLogicalDevice, descriptorPool, uniformDescriptorSetLayout, buffer));
            }
        }

        inputDescriptorSets =
            allocateAndWriteImageSamplerDescriptorSets(pLogicalDevice, descriptorPool, imageSamplerDescriptorSetLayout, samplers, imageViewVector, inputImages.size());

        if (storageDescriptorSetLayout)
        {
            // the storage images are the same for every swapchain image: one set
            VkDescriptorSetAllocateInfo allocateInfo = {};
            allocateInfo.sType                       = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            allocateInfo.descriptorPool              = descriptorPool;
            allocateInfo.descriptorSetCount          = 1;
            allocateInfo.pSetLayouts                 = &storageDescriptorSetLayout;
            VkResult result = pLogicalDevice->vkd.AllocateDescriptorSets(pLogicalDevice->device, &allocateInfo, &storageDescriptorSet);
            ASSERT_VULKAN(result);
            std::vector<VkDescriptorImageInfo> imageInfos(storageImageViews.size());
            std::vector<VkWriteDescriptorSet>  writes(storageImageViews.size());
            for (uint32_t i = 0; i < storageImageViews.size(); i++)
            {
                imageInfos[i]                 = {VK_NULL_HANDLE, storageImageViews[i], VK_IMAGE_LAYOUT_GENERAL};
                writes[i]                     = {};
                writes[i].sType               = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet              = storageDescriptorSet;
                writes[i].dstBinding          = i;
                writes[i].descriptorCount     = 1;
                writes[i].descriptorType      = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                writes[i].pImageInfo          = &imageInfos[i];
            }
            pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }

        // count the back buffer writes
        for (const auto* pass : passList.passes)
        {
            if (pass->cs_entry_point.empty() && pass->render_target_names[0] == "")
            {
                outputWrites++;
                copyToOutput = false;
            }
            else if (outputWrites > 0)
            {
                copyToOutput = copyToOutput || std::any_of(pass->sampler_bindings.begin(), pass->sampler_bindings.end(), [&](const auto& binding) {
                                   const std::string& name = module.samplers[binding.index].texture_name;
                                   return std::any_of(module.textures.begin(), module.textures.end(), [&](const auto& texture) {
                                       return texture.unique_name == name && texture.semantic == "COLOR";
                                   });
                               });
            }
        }
        // the copy at the end counts as a write
        if (copyToOutput)
            outputWrites++;

        // if there is only one outputWrite, we can directly write to outputImages
        if (outputWrites > 1)
        {
            textureMemory.push_back(VK_NULL_HANDLE);
            backBufferImages = createImages(pLogicalDevice,
                                            inputImages.size(),
                                            {imageExtent.width, imageExtent.height, 1},
                                            format, // TODO search for format and save it
                                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                                                | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                            textureMemory.back());

            backBufferImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, backBufferImages);
            backBufferImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, backBufferImages);

            std::replace(imageViewVector.begin(), imageViewVector.end(), inputImageViewsSRGB, backBufferImageViewsSRGB);
            std::replace(imageViewVector.begin(), imageViewVector.end(), inputImageViewsUNORM, backBufferImageViewsUNORM);

            backBufferDescriptorSets = allocateAndWriteImageSamplerDescriptorSets(
                pLogicalDevice, descriptorPool, imageSamplerDescriptorSetLayout, samplers, imageViewVector, inputImages.size());
        }
        if (outputWrites > 2)
        {
            std::replace(imageViewVector.begin(), imageViewVector.end(), backBufferImageViewsSRGB, outputImageViewsSRGB);
            std::replace(imageViewVector.begin(), imageViewVector.end(), backBufferImageViewsUNORM, outputImageViewsUNORM);
            outputDescriptorSets = allocateAndWriteImageSamplerDescriptorSets(
                pLogicalDevice, descriptorPool, imageSamplerDescriptorSetLayout, samplers, imageViewVector, inputImages.size());
        }

        Logger::debug("after writing ImageSamplerDescriptorSets");

        bool firstTimeStencilAccess = true; // Used to clear the sttencil attachment on the first time

        // the values of the uniforms, the same for every pass
        std::vector<VkSpecializationMapEntry> specMapEntrys;
        std::vector<char>                     specData;
        settingsList = reshadeSettings(module, pConfig, effectName);
        for (const auto& [specId, bits] : reshadeSpecConstants(module, pConfig, effectName))
        {
            const uint32_t offset = static_cast<uint32_t>(specData.size());
            specData.resize(offset + sizeof(uint32_t));
            std::memcpy(specData.data() + offset, &bits, sizeof(uint32_t));
            specMapEntrys.push_back({specId, offset, sizeof(uint32_t)});
        }
        VkSpecializationInfo specializationInfo = {};
        if (specMapEntrys.size() > 0)
        {
            specializationInfo = {.mapEntryCount = static_cast<uint32_t>(specMapEntrys.size()),
                                  .pMapEntries   = specMapEntrys.data(),
                                  .dataSize      = specData.size(),
                                  .pData         = specData.data()};
        }

        std::vector<VkImage> currentBackBuffer = inputImages; // the images with the back buffer so far
        for (bool outputToBackBuffer = outputWrites % 2 == 0; const auto* passPointer : passList.passes)
        {
            const auto& pass = *passPointer;
            keepSources.emplace_back();
            keepTargets.emplace_back();
            if (!pass.cs_entry_point.empty())
            {
                // a compute pass: no render pass, a compute pipeline; the textures it writes at level 0 get their mip maps
                std::vector<std::string> written;
                for (const auto& binding : pass.storage_bindings)
                {
                    const auto& storage = module.storages[binding.index];
                    if (storage.level == 0 && std::find(written.begin(), written.end(), storage.texture_name) == written.end())
                        written.push_back(storage.texture_name);
                }
                renderTargets.push_back(written);
                renderPasses.push_back(VK_NULL_HANDLE); // keepSources/keepTargets stay empty
                renderPassBeginInfos.push_back({});
                framebuffers.emplace_back();
                switchSamplers.push_back(false);
                computePasses.push_back(true);

                VkComputePipelineCreateInfo computeCreateInfo = {};
                computeCreateInfo.sType                       = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
                computeCreateInfo.stage.sType                 = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                computeCreateInfo.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
                computeCreateInfo.stage.module                = shaderModule;
                computeCreateInfo.stage.pName                 = pass.cs_entry_point.c_str();
                computeCreateInfo.stage.pSpecializationInfo   = specMapEntrys.empty() ? nullptr : &specializationInfo;
                computeCreateInfo.layout                      = pipelineLayout;
                computeCreateInfo.basePipelineIndex           = -1;
                VkPipeline pipeline;
                VkResult   result = pLogicalDevice->vkd.CreateComputePipelines(
                    pLogicalDevice->device, pLogicalDevice->pipelineCache, 1, &computeCreateInfo, nullptr, &pipeline);
                ASSERT_VULKAN(result);
                graphicsPipelines.push_back(pipeline);
                Logger::debug("compute entry: " + pass.cs_entry_point);
                continue;
            }
            computePasses.push_back(false);

            std::vector<VkAttachmentReference>               attachmentReferences;
            std::vector<VkAttachmentDescription>             attachmentDescriptions;
            std::vector<VkPipelineColorBlendAttachmentState> attachmentBlendStates;
            std::vector<std::vector<VkImageView>>            attachmentImageViews;
            std::vector<std::string>                         currentRenderTargets;

            for (int i = 0; i < 8; i++)
            {
                std::string target = pass.render_target_names[i];
                Logger::debug("render target:" + target);

                VkAttachmentDescription attachmentDescription;
                attachmentDescription.flags   = 0;
                attachmentDescription.format  = pass.srgb_write_enable ? textureFormatsSRGB[target] : textureFormatsUNORM[target];
                attachmentDescription.samples = VK_SAMPLE_COUNT_1_BIT;
                attachmentDescription.loadOp  = pass.clear_render_targets ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                : pass.blend_enable[i]    ? VK_ATTACHMENT_LOAD_OP_LOAD
                                                                          : VK_ATTACHMENT_LOAD_OP_DONT_CARE;

                attachmentDescription.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
                attachmentDescription.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                attachmentDescription.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                attachmentDescription.initialLayout  = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                attachmentDescription.finalLayout    = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                if (target == "" && i == 0)
                {
                    attachmentDescription.format        = pass.srgb_write_enable ? inputOutputFormatSRGB : inputOutputFormatUNORM;
                    attachmentDescription.loadOp        = VK_ATTACHMENT_LOAD_OP_LOAD;
                    attachmentDescription.storeOp       = VK_ATTACHMENT_STORE_OP_STORE;
                    attachmentDescription.initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    attachmentDescription.finalLayout   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
                else if (target == "")
                {
                    break;
                }

                attachmentDescriptions.push_back(attachmentDescription);

                VkAttachmentReference attachmentReference;
                attachmentReference.attachment = i;
                attachmentReference.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

                attachmentReferences.push_back(attachmentReference);

                VkPipelineColorBlendAttachmentState colorBlendAttachment;
                // since ReShade 5 the blend state is set per render target
                colorBlendAttachment.blendEnable         = pass.blend_enable[i];
                colorBlendAttachment.srcColorBlendFactor = convertReshadeBlendFactor(pass.source_color_blend_factor[i]);
                colorBlendAttachment.dstColorBlendFactor = convertReshadeBlendFactor(pass.dest_color_blend_factor[i]);
                colorBlendAttachment.colorBlendOp        = convertReshadeBlendOp(pass.color_blend_op[i]);
                colorBlendAttachment.srcAlphaBlendFactor = convertReshadeBlendFactor(pass.source_alpha_blend_factor[i]);
                colorBlendAttachment.dstAlphaBlendFactor = convertReshadeBlendFactor(pass.dest_alpha_blend_factor[i]);
                colorBlendAttachment.alphaBlendOp        = convertReshadeBlendOp(pass.alpha_blend_op[i]);
                colorBlendAttachment.colorWriteMask      = pass.render_target_write_mask[i];

                attachmentBlendStates.push_back(colorBlendAttachment);

                attachmentImageViews.push_back(pass.srgb_write_enable ? renderImageViewsSRGB[target] : renderImageViewsUNORM[target]);
                if (target != "")
                {
                    currentRenderTargets.push_back(target);
                }
            }

            renderTargets.push_back(currentRenderTargets);

            VkRect2D scissor;
            scissor.offset        = {0, 0};
            scissor.extent.width  = pass.viewport_width ? pass.viewport_width : imageExtent.width;
            scissor.extent.height = pass.viewport_height ? pass.viewport_height : imageExtent.height;

            Logger::debug(std::to_string(scissor.extent.width) + " x " + std::to_string(scissor.extent.height));

            VkViewport viewport;
            viewport.x        = 0.0f;
            viewport.y        = 0.0f;
            viewport.width    = static_cast<float>(scissor.extent.width);
            viewport.height   = static_cast<float>(scissor.extent.height);
            viewport.minDepth = 0.0f;
            viewport.maxDepth = 1.0f;

            uint32_t depthAttachmentCount = 0;

            if (scissor.extent.width == imageExtent.width && scissor.extent.height == imageExtent.height)
            {
                depthAttachmentCount = 1;

                attachmentImageViews.push_back(std::vector<VkImageView>(inputImages.size(), stencilImageView));

                VkAttachmentReference attachmentReference;
                attachmentReference.attachment = attachmentReferences.size();
                attachmentReference.layout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

                attachmentReferences.push_back(attachmentReference);

                VkAttachmentDescription attachmentDescription;
                attachmentDescription.flags          = 0;
                attachmentDescription.format         = stencilFormat;
                attachmentDescription.samples        = VK_SAMPLE_COUNT_1_BIT;
                attachmentDescription.loadOp         = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                attachmentDescription.storeOp        = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                attachmentDescription.stencilLoadOp  = firstTimeStencilAccess ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                attachmentDescription.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
                attachmentDescription.initialLayout  = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                attachmentDescription.finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

                firstTimeStencilAccess = false;

                attachmentDescriptions.push_back(attachmentDescription);
            }

            // renderpass

            VkSubpassDescription subpassDescription;
            subpassDescription.flags                   = 0;
            subpassDescription.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpassDescription.inputAttachmentCount    = 0;
            subpassDescription.pInputAttachments       = nullptr;
            subpassDescription.colorAttachmentCount    = attachmentReferences.size() - depthAttachmentCount;
            subpassDescription.pColorAttachments       = attachmentReferences.data();
            subpassDescription.pResolveAttachments     = nullptr;
            subpassDescription.pDepthStencilAttachment = depthAttachmentCount ? &attachmentReferences.back() : nullptr;
            subpassDescription.preserveAttachmentCount = 0;
            subpassDescription.pPreserveAttachments    = nullptr;

            // Passes are only ordered by this dependency: earlier passes write render targets that this pass samples,
            // loads (blending) or overwrites, and earlier passes may still sample what this pass writes.
            const VkPipelineStageFlags passStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                                    | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                                                    | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            VkSubpassDependency subpassDependency;
            subpassDependency.srcSubpass      = VK_SUBPASS_EXTERNAL;
            subpassDependency.dstSubpass      = 0;
            subpassDependency.srcStageMask    = passStages;
            subpassDependency.dstStageMask    = passStages;
            subpassDependency.srcAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            subpassDependency.dstAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT
                                              | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                              | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            subpassDependency.dependencyFlags = 0;

            // and the results must be visible to later passes, mip map generation and the next effect
            VkSubpassDependency outgoingDependency;
            outgoingDependency.srcSubpass      = 0;
            outgoingDependency.dstSubpass      = VK_SUBPASS_EXTERNAL;
            outgoingDependency.srcStageMask    = passStages;
            outgoingDependency.dstStageMask    = passStages | VK_PIPELINE_STAGE_TRANSFER_BIT;
            outgoingDependency.srcAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            outgoingDependency.dstAccessMask   = subpassDependency.dstAccessMask | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            outgoingDependency.dependencyFlags = 0;

            VkSubpassDependency subpassDependencies[] = {subpassDependency, outgoingDependency};

            VkRenderPassCreateInfo renderPassCreateInfo;
            renderPassCreateInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            renderPassCreateInfo.pNext           = nullptr;
            renderPassCreateInfo.flags           = 0;
            renderPassCreateInfo.attachmentCount = attachmentDescriptions.size();
            renderPassCreateInfo.pAttachments    = attachmentDescriptions.data();
            renderPassCreateInfo.subpassCount    = 1;
            renderPassCreateInfo.pSubpasses      = &subpassDescription;
            renderPassCreateInfo.dependencyCount = 2;
            renderPassCreateInfo.pDependencies   = subpassDependencies;

            VkRenderPass renderPass;
            VkResult     result = pLogicalDevice->vkd.CreateRenderPass(pLogicalDevice->device, &renderPassCreateInfo, nullptr, &renderPass);
            ASSERT_VULKAN(result);
            renderPasses.push_back(renderPass);

            VkRenderPassBeginInfo renderPassBeginInfo;
            renderPassBeginInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            renderPassBeginInfo.pNext           = nullptr;
            renderPassBeginInfo.renderPass      = renderPass;
            renderPassBeginInfo.framebuffer     = VK_NULL_HANDLE; // changed at apply time
            renderPassBeginInfo.renderArea      = scissor;
            renderPassBeginInfo.clearValueCount = attachmentDescriptions.size();
            renderPassBeginInfo.pClearValues    = nullptr; // set at record time, see applyEffect

            renderPassBeginInfos.push_back(renderPassBeginInfo);

            // framebuffers

            if (pass.render_target_names[0] == "")
            {
                // pixels the pass doesn't write must show the back buffer as it is
                const std::vector<VkImage>& target = outputToBackBuffer ? backBufferImages : outputImages;
                // (one triangle covers the screen, as ReShade's own vertex shader draws it; more vertices are letters, sprites
                // or other parts of it)
                const bool coversScreen = pass.num_vertices == 3
                                          && (pass.topology == reshadefx::effect::primitive_topology::triangle_list
                                              || pass.topology == reshadefx::effect::primitive_topology::triangle_strip);
                if (pass.blend_enable[0] || pass.stencil_enable || !coversScreen || (pass.render_target_write_mask[0] & 0xf) != 0xf
                    || spirvEntryPointDiscards(spirvCode, pass.ps_entry_point))
                {
                    if (currentBackBuffer == outputImages && !outputCopyable)
                    {
                        Logger::warn("pass " + std::to_string(keepSources.size()) + " of effect " + effectName
                                     + " keeps pixels, but the swapchain images can't be copied from; they may show older frames");
                    }
                    else
                    {
                        keepSources.back() = currentBackBuffer;
                        keepTargets.back() = target;
                    }
                }
                currentBackBuffer = target;
                std::vector<VkImageView> backBufferImageViews = pass.srgb_write_enable ? backBufferImageViewsSRGB : backBufferImageViewsUNORM;
                std::vector<VkImageView> outputImageViews     = pass.srgb_write_enable ? outputImageViewsSRGB : outputImageViewsUNORM;
                framebuffers.push_back(createFramebuffers(
                    pLogicalDevice,
                    renderPass,
                    imageExtent,
                    {outputToBackBuffer ? backBufferImageViews : outputImageViews, std::vector<VkImageView>(inputImages.size(), stencilImageView)}));
                outputToBackBuffer = !outputToBackBuffer;
                switchSamplers.push_back(true);
            }
            else
            {
                framebuffers.push_back(createFramebuffers(pLogicalDevice, renderPass, scissor.extent, attachmentImageViews));
                switchSamplers.push_back(false);
            }

            // pipeline

            VkPipelineShaderStageCreateInfo shaderStageCreateInfoVert;
            shaderStageCreateInfoVert.sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            shaderStageCreateInfoVert.pNext               = nullptr;
            shaderStageCreateInfoVert.flags               = 0;
            shaderStageCreateInfoVert.stage               = VK_SHADER_STAGE_VERTEX_BIT;
            shaderStageCreateInfoVert.module              = shaderModule;
            shaderStageCreateInfoVert.pName               = pass.vs_entry_point.c_str();
            shaderStageCreateInfoVert.pSpecializationInfo = (specMapEntrys.size() > 0) ? &specializationInfo : nullptr;

            VkPipelineShaderStageCreateInfo shaderStageCreateInfoFrag;
            shaderStageCreateInfoFrag.sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            shaderStageCreateInfoFrag.pNext               = nullptr;
            shaderStageCreateInfoFrag.flags               = 0;
            shaderStageCreateInfoFrag.stage               = VK_SHADER_STAGE_FRAGMENT_BIT;
            shaderStageCreateInfoFrag.module              = shaderModule;
            shaderStageCreateInfoFrag.pName               = pass.ps_entry_point.c_str();
            shaderStageCreateInfoFrag.pSpecializationInfo = (specMapEntrys.size() > 0) ? &specializationInfo : nullptr;

            VkPipelineShaderStageCreateInfo shaderStages[] = {shaderStageCreateInfoVert, shaderStageCreateInfoFrag};

            VkPipelineVertexInputStateCreateInfo vertexInputCreateInfo;
            vertexInputCreateInfo.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vertexInputCreateInfo.pNext                           = nullptr;
            vertexInputCreateInfo.flags                           = 0;
            vertexInputCreateInfo.vertexBindingDescriptionCount   = 0;
            vertexInputCreateInfo.pVertexBindingDescriptions      = nullptr;
            vertexInputCreateInfo.vertexAttributeDescriptionCount = 0;
            vertexInputCreateInfo.pVertexAttributeDescriptions    = nullptr;

            VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            switch (pass.topology)
            {
                case reshadefx::effect::primitive_topology::point_list: topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
                case reshadefx::effect::primitive_topology::line_list: topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
                case reshadefx::effect::primitive_topology::line_strip: topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
                case reshadefx::effect::primitive_topology::triangle_list: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
                case reshadefx::effect::primitive_topology::triangle_strip: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
                default: Logger::err("unsupported primitiv type" + convertToString((uint8_t) pass.topology)); break;
            }

            VkPipelineInputAssemblyStateCreateInfo inputAssemblyCreateInfo;
            inputAssemblyCreateInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            inputAssemblyCreateInfo.pNext                  = nullptr;
            inputAssemblyCreateInfo.flags                  = 0;
            inputAssemblyCreateInfo.topology               = topology;
            inputAssemblyCreateInfo.primitiveRestartEnable = VK_FALSE;

            VkPipelineViewportStateCreateInfo viewportStateCreateInfo;
            viewportStateCreateInfo.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            viewportStateCreateInfo.pNext         = nullptr;
            viewportStateCreateInfo.flags         = 0;
            viewportStateCreateInfo.viewportCount = 1;
            viewportStateCreateInfo.pViewports    = &viewport;
            viewportStateCreateInfo.scissorCount  = 1;
            viewportStateCreateInfo.pScissors     = &scissor;

            VkPipelineRasterizationStateCreateInfo rasterizationCreateInfo;
            rasterizationCreateInfo.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rasterizationCreateInfo.pNext                   = nullptr;
            rasterizationCreateInfo.flags                   = 0;
            rasterizationCreateInfo.depthClampEnable        = VK_FALSE;
            rasterizationCreateInfo.rasterizerDiscardEnable = VK_FALSE;
            rasterizationCreateInfo.polygonMode             = VK_POLYGON_MODE_FILL;
            rasterizationCreateInfo.cullMode                = VK_CULL_MODE_NONE;
            rasterizationCreateInfo.frontFace               = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rasterizationCreateInfo.depthBiasEnable         = VK_FALSE;
            rasterizationCreateInfo.depthBiasConstantFactor = 0.0f;
            rasterizationCreateInfo.depthBiasClamp          = 0.0f;
            rasterizationCreateInfo.depthBiasSlopeFactor    = 0.0f;
            rasterizationCreateInfo.lineWidth               = 1.0f;

            VkPipelineMultisampleStateCreateInfo multisampleCreateInfo;
            multisampleCreateInfo.sType                 = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            multisampleCreateInfo.pNext                 = nullptr;
            multisampleCreateInfo.flags                 = 0;
            multisampleCreateInfo.rasterizationSamples  = VK_SAMPLE_COUNT_1_BIT;
            multisampleCreateInfo.sampleShadingEnable   = VK_FALSE;
            multisampleCreateInfo.minSampleShading      = 1.0f;
            multisampleCreateInfo.pSampleMask           = nullptr;
            multisampleCreateInfo.alphaToCoverageEnable = VK_FALSE;
            multisampleCreateInfo.alphaToOneEnable      = VK_FALSE;

            VkPipelineColorBlendStateCreateInfo colorBlendCreateInfo;
            colorBlendCreateInfo.sType             = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            colorBlendCreateInfo.pNext             = nullptr;
            colorBlendCreateInfo.flags             = 0;
            colorBlendCreateInfo.logicOpEnable     = VK_FALSE;
            colorBlendCreateInfo.logicOp           = VK_LOGIC_OP_NO_OP;
            colorBlendCreateInfo.attachmentCount   = attachmentBlendStates.size();
            colorBlendCreateInfo.pAttachments      = attachmentBlendStates.data();
            colorBlendCreateInfo.blendConstants[0] = 0.0f;
            colorBlendCreateInfo.blendConstants[1] = 0.0f;
            colorBlendCreateInfo.blendConstants[2] = 0.0f;
            colorBlendCreateInfo.blendConstants[3] = 0.0f;

            VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo;
            dynamicStateCreateInfo.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
            dynamicStateCreateInfo.pNext             = nullptr;
            dynamicStateCreateInfo.flags             = 0;
            dynamicStateCreateInfo.dynamicStateCount = 0;
            dynamicStateCreateInfo.pDynamicStates    = nullptr;

            VkPipelineDepthStencilStateCreateInfo depthStencilStateCreateInfo = {};

            depthStencilStateCreateInfo.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            depthStencilStateCreateInfo.pNext                 = nullptr;
            depthStencilStateCreateInfo.depthTestEnable       = VK_FALSE;
            depthStencilStateCreateInfo.depthWriteEnable      = VK_FALSE;
            depthStencilStateCreateInfo.depthCompareOp        = VK_COMPARE_OP_ALWAYS;
            depthStencilStateCreateInfo.depthBoundsTestEnable = VK_FALSE;
            depthStencilStateCreateInfo.stencilTestEnable     = pass.stencil_enable;
            depthStencilStateCreateInfo.front.failOp          = convertReshadeStencilOp(pass.stencil_fail_op);
            depthStencilStateCreateInfo.front.passOp          = convertReshadeStencilOp(pass.stencil_pass_op);
            depthStencilStateCreateInfo.front.depthFailOp     = convertReshadeStencilOp(pass.stencil_depth_fail_op);
            depthStencilStateCreateInfo.front.compareOp       = convertReshadeCompareOp(pass.stencil_comparison_func);
            depthStencilStateCreateInfo.front.compareMask     = pass.stencil_read_mask;
            depthStencilStateCreateInfo.front.writeMask       = pass.stencil_write_mask;
            depthStencilStateCreateInfo.front.reference       = pass.stencil_reference_value;
            depthStencilStateCreateInfo.back                  = depthStencilStateCreateInfo.front;
            depthStencilStateCreateInfo.minDepthBounds        = 0.0f;
            depthStencilStateCreateInfo.maxDepthBounds        = 1.0f;

            VkGraphicsPipelineCreateInfo pipelineCreateInfo;
            pipelineCreateInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pipelineCreateInfo.pNext               = nullptr;
            pipelineCreateInfo.flags               = 0;
            pipelineCreateInfo.stageCount          = 2;
            pipelineCreateInfo.pStages             = shaderStages;
            pipelineCreateInfo.pVertexInputState   = &vertexInputCreateInfo;
            pipelineCreateInfo.pInputAssemblyState = &inputAssemblyCreateInfo;
            pipelineCreateInfo.pTessellationState  = nullptr;
            pipelineCreateInfo.pViewportState      = &viewportStateCreateInfo;
            pipelineCreateInfo.pRasterizationState = &rasterizationCreateInfo;
            pipelineCreateInfo.pMultisampleState   = &multisampleCreateInfo;
            pipelineCreateInfo.pDepthStencilState  = &depthStencilStateCreateInfo;
            pipelineCreateInfo.pColorBlendState    = &colorBlendCreateInfo;
            pipelineCreateInfo.pDynamicState       = &dynamicStateCreateInfo;
            pipelineCreateInfo.layout              = pipelineLayout;
            pipelineCreateInfo.renderPass          = renderPass;
            pipelineCreateInfo.subpass             = 0;
            pipelineCreateInfo.basePipelineHandle  = VK_NULL_HANDLE;
            pipelineCreateInfo.basePipelineIndex   = -1;

            VkPipeline pipeline;
            result = pLogicalDevice->vkd.CreateGraphicsPipelines(pLogicalDevice->device, pLogicalDevice->pipelineCache, 1, &pipelineCreateInfo, nullptr, &pipeline);
            ASSERT_VULKAN(result);

            graphicsPipelines.push_back(pipeline);

            Logger::debug("vertex   entry: " + pass.vs_entry_point);
            Logger::debug("fragment entry: " + pass.ps_entry_point);
        }
        Logger::debug("finished creating Reshade effect");
    }

    void ReshadeEffect::updateEffect(uint32_t imageIndex)
    {
        if (bufferSize && imageIndex < uniformBufferData.size())
        {
            for (auto& uniform : uniforms)
            {
                uniform->update(uniformBufferData[imageIndex]);
            }
        }
    }

    bool ReshadeEffect::usesDepth() const
    {
        return std::any_of(module.textures.begin(), module.textures.end(), [](const auto& texture) { return texture.semantic == "DEPTH"; });
    }

    void ReshadeEffect::useDepthImage(VkImageView depthImageView)
    {
        for (auto& uniform : uniforms)
            uniform->setDepthReady(depthImageView != VK_NULL_HANDLE);

        std::vector<std::string> depthTextureNames;

        for (auto& texture : module.textures)
        {
            if (texture.semantic == "DEPTH")
            {
                depthTextureNames.push_back(texture.unique_name);
            }
        }

        for (size_t i = 0; i < module.samplers.size(); i++)
        {
            reshadefx::effect::sampler info = module.samplers[i];
            for (auto& name : depthTextureNames)
            {
                if (info.texture_name == name)
                {
                    for (uint32_t j = 0; j < inputImages.size(); j++)
                    {
                        VkDescriptorImageInfo imageInfo;
                        imageInfo.sampler = samplers[i];
                        imageInfo.imageView   = depthImageView ? depthImageView : noDepthImageView;
                        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                        VkWriteDescriptorSet writeDescriptorSet = {};

                        writeDescriptorSet.sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                        writeDescriptorSet.pNext            = nullptr;
                        writeDescriptorSet.dstSet           = inputDescriptorSets[j];
                        writeDescriptorSet.dstBinding       = i;
                        writeDescriptorSet.dstArrayElement  = 0;
                        writeDescriptorSet.descriptorCount  = 1;
                        writeDescriptorSet.descriptorType   = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                        writeDescriptorSet.pImageInfo       = &imageInfo;
                        writeDescriptorSet.pBufferInfo      = nullptr;
                        writeDescriptorSet.pTexelBufferView = nullptr;

                        pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, 1, &writeDescriptorSet, 0, nullptr);
                        if (outputWrites > 1)
                        {
                            writeDescriptorSet.dstSet = backBufferDescriptorSets[j];
                            pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, 1, &writeDescriptorSet, 0, nullptr);
                        }
                        if (outputWrites > 2)
                        {
                            writeDescriptorSet.dstSet = outputDescriptorSets[j];
                            pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, 1, &writeDescriptorSet, 0, nullptr);
                        }
                    }
                    break;
                }
            }
        }
    }
    void ReshadeEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        Logger::debug("applying ReshadeEffect to command buffer" + convertToString(commandBuffer));
        // Used to make the Image accessable by the shader
        VkImageMemoryBarrier memoryBarrier;
        memoryBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        memoryBarrier.pNext               = nullptr;
        memoryBarrier.srcAccessMask       = VK_ACCESS_MEMORY_WRITE_BIT;
        memoryBarrier.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        memoryBarrier.oldLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        memoryBarrier.newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        memoryBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        memoryBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        memoryBarrier.image               = inputImages[imageIndex];

        memoryBarrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        memoryBarrier.subresourceRange.baseMipLevel   = 0;
        memoryBarrier.subresourceRange.levelCount     = 1;
        memoryBarrier.subresourceRange.baseArrayLayer = 0;
        memoryBarrier.subresourceRange.layerCount     = 1;

        // Reverses the first Barrier
        VkImageMemoryBarrier secondBarrier;
        secondBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        secondBarrier.pNext               = nullptr;
        secondBarrier.srcAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        secondBarrier.dstAccessMask       = 0;
        secondBarrier.oldLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        secondBarrier.newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        secondBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        secondBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        secondBarrier.image               = inputImages[imageIndex];

        secondBarrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        secondBarrier.subresourceRange.baseMipLevel   = 0;
        secondBarrier.subresourceRange.levelCount     = 1;
        secondBarrier.subresourceRange.baseArrayLayer = 0;
        secondBarrier.subresourceRange.layerCount     = 1;

        // compute passes may read the input first
        const VkPipelineStageFlags readStages     = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | (usesCompute ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0);
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, readStages, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        if (!originalImages.empty())
        {
            // the game's picture, which the first effect read before
            memoryBarrier.image = originalImages[imageIndex];
            pLogicalDevice->vkd.CmdPipelineBarrier(
                commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, readStages, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        }
        memoryBarrier.image     = outputImages[imageIndex];
        memoryBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        memoryBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, readStages, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        if (outputWrites > 1)
        {
            memoryBarrier.image = backBufferImages[imageIndex];
            pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                                   VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                                   readStages,
                                                   0,
                                                   0,
                                                   nullptr,
                                                   0,
                                                   nullptr,
                                                   1,
                                                   &memoryBarrier);
        }

        // stencil image
        memoryBarrier.image                       = stencilImage;
        memoryBarrier.srcAccessMask               = 0;
        memoryBarrier.dstAccessMask               = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        memoryBarrier.oldLayout                   = VK_IMAGE_LAYOUT_UNDEFINED;
        memoryBarrier.newLayout                   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        memoryBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT | VK_IMAGE_ASPECT_DEPTH_BIT;

        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               1,
                                               &memoryBarrier);

        Logger::debug("after the first pipeline barrier");

        pLogicalDevice->vkd.CmdBindDescriptorSets(
            commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(inputDescriptorSets[imageIndex]), 0, nullptr);
        Logger::debug("after binding image sampler");

        if (bufferSize)
        {
            pLogicalDevice->vkd.CmdBindDescriptorSets(
                commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &bufferDescriptorSets[imageIndex], 0, nullptr);
            Logger::debug("after binding uniform buffer");
        }

        recordPasses(passList.setupCount, passList.passes.size(), imageIndex, commandBuffer);
        // no pass writes the back buffer (a technique that only fills textures, for a later one or a shared one like iMMERSE's
        // Launchpad): the picture goes on as it is
        if (outputWrites == 0)
            recordImageCopy(inputImages[imageIndex], outputImages[imageIndex], commandBuffer);
        else if (copyToOutput)
            recordImageCopy(backBufferImages[imageIndex], outputImages[imageIndex], commandBuffer);
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               1,
                                               &secondBarrier);
        if (!originalImages.empty())
        {
            secondBarrier.image = originalImages[imageIndex];
            pLogicalDevice->vkd.CmdPipelineBarrier(
                commandBuffer, readStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &secondBarrier);
        }
        secondBarrier.image = outputImages[imageIndex];
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               1,
                                               &secondBarrier);
        Logger::debug("after the second pipeline barrier");
    }

    void ReshadeEffect::recordSetup(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        setupPending = false;
        // the stencil attachment of render passes
        VkImageMemoryBarrier stencilBarrier        = {};
        stencilBarrier.sType                       = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        stencilBarrier.dstAccessMask               = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        stencilBarrier.oldLayout                   = VK_IMAGE_LAYOUT_UNDEFINED;
        stencilBarrier.newLayout                   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        stencilBarrier.srcQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
        stencilBarrier.dstQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
        stencilBarrier.image                       = stencilImage;
        stencilBarrier.subresourceRange            = {VK_IMAGE_ASPECT_STENCIL_BIT | VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0, nullptr, 1, &stencilBarrier);
        pLogicalDevice->vkd.CmdBindDescriptorSets(
            commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(inputDescriptorSets[imageIndex]), 0, nullptr);
        if (bufferSize)
        {
            pLogicalDevice->vkd.CmdBindDescriptorSets(
                commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &bufferDescriptorSets[imageIndex], 0, nullptr);
        }
        recordPasses(0, passList.setupCount, imageIndex, commandBuffer);
        // everything the passes wrote is read by the frames that follow
        VkMemoryBarrier memoryBarrier = {};
        memoryBarrier.sType           = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        memoryBarrier.srcAccessMask   = VK_ACCESS_MEMORY_WRITE_BIT;
        memoryBarrier.dstAccessMask   = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memoryBarrier, 0, nullptr, 0, nullptr);
    }

    void ReshadeEffect::recordPasses(size_t begin, size_t end, uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        // passes that run once don't write the back buffer, so the back buffer switching only concerns the others
        bool            backBufferNext    = outputWrites % 2 == 0;
        VkDescriptorSet currentSamplerSet = inputDescriptorSets[imageIndex]; // the one bound for graphics passes, for compute
        for (size_t i = begin; i < end; i++)
        {
            const auto& pass = *passList.passes[i];
            if (computePasses[i])
            {
                recordComputePass(commandBuffer, pass, graphicsPipelines[i], imageIndex, currentSamplerSet);
                for (auto& written : pass.generate_mipmaps ? renderTargets[i] : std::vector<std::string>())
                {
                    generateMipMaps(pLogicalDevice,
                                    commandBuffer,
                                    textureImages[written][0],
                                    textureExtents[written],
                                    textureMipLevels[written],
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
                }
                continue;
            }
            if (!keepTargets[i].empty())
            {
                recordBackBufferCopy(i, imageIndex, commandBuffer);
            }
            renderPassBeginInfos[i].framebuffer = framebuffers[i][imageIndex];
            // Clear values must point to memory that is valid while recording. This used to point to an array on the stack
            // of the constructor, so the driver read whatever was there later (garbage depth and stencil clear values).
            // At most 8 render targets and the stencil attachment.
            VkClearValue clearValues[9]          = {};
            renderPassBeginInfos[i].pClearValues = renderPassBeginInfos[i].clearValueCount <= 9 ? clearValues : nullptr;

            Logger::debug("before beginn renderpass");
            pLogicalDevice->vkd.CmdBeginRenderPass(commandBuffer, &renderPassBeginInfos[i], VK_SUBPASS_CONTENTS_INLINE);
            Logger::debug("after beginn renderpass");

            pLogicalDevice->vkd.CmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipelines[i]);
            Logger::debug("after bind pipeliene");

            pLogicalDevice->vkd.CmdDraw(commandBuffer, pass.num_vertices, 1, 0, 0);
            Logger::debug("after draw");

            pLogicalDevice->vkd.CmdEndRenderPass(commandBuffer);
            Logger::debug("after end renderpass");

            if (switchSamplers[i] && outputWrites > 1)
            {
                if (backBufferNext)
                {
                    currentSamplerSet = backBufferDescriptorSets[imageIndex];
                    pLogicalDevice->vkd.CmdBindDescriptorSets(
                        commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(backBufferDescriptorSets[imageIndex]), 0, nullptr);
                }
                else if (outputWrites > 2)
                {
                    currentSamplerSet = outputDescriptorSets[imageIndex];
                    pLogicalDevice->vkd.CmdBindDescriptorSets(
                        commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(outputDescriptorSets[imageIndex]), 0, nullptr);
                }
                backBufferNext = !backBufferNext;
            }

            // passes can opt out of mipmap generation with GenerateMipMaps = false (ReShade 5+)
            for (auto& renderTarget : pass.generate_mipmaps ? renderTargets[i] : std::vector<std::string>())
            {
                generateMipMaps(pLogicalDevice,
                                commandBuffer,
                                textureImages[renderTarget][0],
                                textureExtents[renderTarget],
                                textureMipLevels[renderTarget],
                                usesCompute ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0);
            }
        }
    }

    void ReshadeEffect::checkStorageFormat(const reshadefx::effect::texture& texture)
    {
        const VkFormat     format = convertToUNORM(convertReshadeFormat(texture.format));
        VkFormatProperties formatProperties;
        pLogicalDevice->vki.GetPhysicalDeviceFormatProperties(pLogicalDevice->physicalDevice, format, &formatProperties);
        if (!(formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
        {
            throw std::runtime_error("compute shaders can't write the format of texture " + texture.name + " on this GPU");
        }
        // the formats SPIR-V has without the StorageImageExtendedFormats capability
        switch (format)
        {
            case VK_FORMAT_R8G8B8A8_UNORM:
            case VK_FORMAT_R16G16B16A16_SFLOAT:
            case VK_FORMAT_R32G32B32A32_SFLOAT:
            case VK_FORMAT_R32_SFLOAT:
            case VK_FORMAT_R32_UINT:
            case VK_FORMAT_R32_SINT:
            case VK_FORMAT_R32G32B32A32_UINT:
            case VK_FORMAT_R32G32B32A32_SINT:
            case VK_FORMAT_R16G16B16A16_UINT:
            case VK_FORMAT_R16G16B16A16_SINT:
            case VK_FORMAT_R8G8B8A8_UINT:
            case VK_FORMAT_R8G8B8A8_SINT: return;
            default:
                if (!pLogicalDevice->storageImageExtendedFormats)
                {
                    throw std::runtime_error("compute shaders write texture " + texture.name
                                             + " in a format that needs shaderStorageImageExtendedFormats, which this GPU doesn't have");
                }
        }
    }

    void ReshadeEffect::recordBackBufferCopy(size_t pass, uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        recordImageCopy(keepSources[pass][imageIndex], keepTargets[pass][imageIndex], commandBuffer);
    }

    // a copy of a back buffer image to another one, both for sampling before and after it
    void ReshadeEffect::recordImageCopy(VkImage source, VkImage target, VkCommandBuffer commandBuffer)
    {
        VkImageMemoryBarrier barriers[2] = {};
        for (auto& barrier : barriers)
        {
            barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }
        barriers[0].image         = source;
        barriers[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barriers[0].oldLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[0].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        // the old contents of the target don't matter, earlier passes may still read them
        barriers[1].image         = target;
        barriers[1].srcAccessMask = 0;
        barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barriers[1].oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[1].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        const VkPipelineStageFlags earlier = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                             | (usesCompute ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0);
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer, earlier, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

        VkImageCopy copy    = {};
        copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent         = {imageExtent.width, imageExtent.height, 1};
        pLogicalDevice->vkd.CmdCopyImage(commandBuffer,
                                         source,
                                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         target,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                         1,
                                         &copy);

        barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barriers[0].oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barriers[0].newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barriers[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[1].oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[1].newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; // the render pass starts from this layout
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                                                   | (usesCompute ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0),
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               2,
                                               barriers);
    }

    void ReshadeEffect::recordComputePass(VkCommandBuffer                  commandBuffer,
                                          const reshadefx::effect::pass& pass,
                                          VkPipeline                       pipeline,
                                          uint32_t                         imageIndex,
                                          VkDescriptorSet                  samplerSet)
    {
        // the mip levels the pass writes go from the layout for sampling to the one for storage and back afterwards
        std::vector<VkImageMemoryBarrier> barriers;
        for (const auto& binding : pass.storage_bindings)
        {
            const auto& storage = module.storages[binding.index];
            VkImage     image   = textureImages[storage.texture_name][0];
            if (std::any_of(barriers.begin(), barriers.end(), [&](const auto& b) { return b.image == image && b.subresourceRange.baseMipLevel == storage.level; }))
                continue;
            VkImageMemoryBarrier barrier = {};
            barrier.sType                = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask        = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask        = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            barrier.oldLayout            = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.newLayout            = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                = image;
            barrier.subresourceRange     = {VK_IMAGE_ASPECT_COLOR_BIT, storage.level, 1, 0, 1};
            barriers.push_back(barrier);
        }
        // what earlier passes rendered, copied or wrote is read here
        VkMemoryBarrier memoryBarrier = {};
        memoryBarrier.sType           = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        memoryBarrier.srcAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        memoryBarrier.dstAccessMask   = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        const VkPipelineStageFlags earlierStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                                   | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               earlierStages,
                                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                               0,
                                               1,
                                               &memoryBarrier,
                                               0,
                                               nullptr,
                                               static_cast<uint32_t>(barriers.size()),
                                               barriers.data());

        pLogicalDevice->vkd.CmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        if (bufferSize)
        {
            pLogicalDevice->vkd.CmdBindDescriptorSets(
                commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &bufferDescriptorSets[imageIndex], 0, nullptr);
        }
        pLogicalDevice->vkd.CmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 1, 1, &samplerSet, 0, nullptr);
        if (storageDescriptorSet)
        {
            pLogicalDevice->vkd.CmdBindDescriptorSets(
                commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 2, 1, &storageDescriptorSet, 0, nullptr);
        }
        // DispatchSizeX/Y/Z: the number of thread groups
        pLogicalDevice->vkd.CmdDispatch(commandBuffer, pass.viewport_width, pass.viewport_height, std::max<uint32_t>(pass.viewport_dispatch_z, 1));

        // the written levels are sampled, rendered to, copied (mip maps) or written again by later passes
        for (auto& barrier : barriers)
        {
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
                                    | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
            barrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        memoryBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        memoryBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
                                      | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                               earlierStages | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                                                   | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                               0,
                                               1,
                                               &memoryBarrier,
                                               0,
                                               nullptr,
                                               static_cast<uint32_t>(barriers.size()),
                                               barriers.data());
    }

    ReshadeEffect::~ReshadeEffect()
    {
        Logger::debug("destroying ReshadeEffect" + convertToString(this));
        for (auto& pipeline : graphicsPipelines)
        {
            pLogicalDevice->vkd.DestroyPipeline(pLogicalDevice->device, pipeline, nullptr);
        }

        for (size_t i = 0; i < uniformBuffers.size(); i++)
        {
            if (uniformBufferMemory[i] != VK_NULL_HANDLE)
            {
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, uniformBufferMemory[i], nullptr); // also unmaps
            }
            pLogicalDevice->vkd.DestroyBuffer(pLogicalDevice->device, uniformBuffers[i], nullptr);
        }

        pLogicalDevice->vkd.DestroyPipelineLayout(pLogicalDevice->device, pipelineLayout, nullptr);
        for (auto& renderPass : renderPasses)
        {
            pLogicalDevice->vkd.DestroyRenderPass(pLogicalDevice->device, renderPass, nullptr);
        }

        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, imageSamplerDescriptorSetLayout, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, uniformDescriptorSetLayout, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, storageDescriptorSetLayout, nullptr);
        for (auto imageView : storageImageViews)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }

        pLogicalDevice->vkd.DestroyShaderModule(pLogicalDevice->device, shaderModule, nullptr);

        pLogicalDevice->vkd.DestroyDescriptorPool(pLogicalDevice->device, descriptorPool, nullptr);
        for (auto& imageView : outputImageViewsSRGB)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        for (auto& imageView : outputImageViewsUNORM)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }

        for (auto& imageView : backBufferImageViewsSRGB)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        for (auto& imageView : backBufferImageViewsUNORM)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }

        for (auto& fbs : framebuffers)
        {
            for (auto& fb : fbs)
            {
                pLogicalDevice->vkd.DestroyFramebuffer(pLogicalDevice->device, fb, nullptr);
            }
        }

        // the input views are also in the texture maps when the effect samples the back buffer, but not otherwise
        // (an effect that only draws, like a full-screen color), so they leaked for such effects (from vkBasalt)
        std::set<VkImageView> imageViewSet(inputImageViewsSRGB.begin(), inputImageViewsSRGB.end());
        imageViewSet.insert(inputImageViewsUNORM.begin(), inputImageViewsUNORM.end());
        imageViewSet.insert(originalImageViewsSRGB.begin(), originalImageViewsSRGB.end());
        imageViewSet.insert(originalImageViewsUNORM.begin(), originalImageViewsUNORM.end());

        for (auto& it : textureImageViewsSRGB)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }
        for (auto& it : textureImageViewsUNORM)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }

        for (auto& it : renderImageViewsSRGB)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }
        for (auto& it : renderImageViewsUNORM)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }

        for (auto imageView : imageViewSet)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, stencilImageView, nullptr);

        for (auto& it : textureImages)
        {
            for (auto image : it.second)
            {
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            }
        }

        for (auto& image : backBufferImages)
        {
            pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
        }

        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, stencilImage, nullptr);
        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, noDepthImage, nullptr);
        pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, noDepthMemory, nullptr);

        for (auto& sampler : samplers)
        {
            pLogicalDevice->vkd.DestroySampler(pLogicalDevice->device, sampler, nullptr);
        }

        for (auto& memory : textureMemory)
        {
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, memory, nullptr);
        }
    }

    namespace
    {
        // Vulkan only allows the Offset image operand (an offset that isn't a compile time constant) for gather operations
        bool usesNonConstantImageOffset(const std::vector<uint32_t>& code)
        {
            const uint32_t imageOperandsOffsetMask = 0x10;
            for (size_t i = 5; i < code.size();)
            {
                const uint32_t opcode    = code[i] & 0xFFFF;
                const uint32_t wordCount = code[i] >> 16;
                if (wordCount == 0 || i + wordCount > code.size())
                    break;
                size_t operandsIndex = 0; // index of the image operands mask, after result type, result, image and coordinate
                switch (opcode)
                {
                    case 87: // OpImageSampleImplicitLod
                    case 88: // OpImageSampleExplicitLod
                    case 91: // OpImageSampleProjImplicitLod
                    case 92: // OpImageSampleProjExplicitLod
                    case 95: // OpImageFetch
                    case 98: // OpImageRead
                        operandsIndex = 5;
                        break;
                    case 89: // OpImageSampleDrefImplicitLod
                    case 90: // OpImageSampleDrefExplicitLod
                    case 93: // OpImageSampleProjDrefImplicitLod
                    case 94: // OpImageSampleProjDrefExplicitLod
                        operandsIndex = 6;
                        break;
                    default: break;
                }
                if (operandsIndex && operandsIndex < wordCount && (code[i + operandsIndex] & imageOperandsOffsetMask))
                    return true;
                i += wordCount;
            }
            return false;
        }
    } // namespace

    void ReshadeEffect::createReshadeModule(bool hudAlpha)
    {
        const std::string shaderFile = reshadeShaderFile(pConfig, effectName);

        ReshadeTarget target;
        target.width  = imageExtent.width;
        target.height = imageExtent.height;
        switch (inputOutputFormatUNORM)
        {
            case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32: target.bitDepth = "10"; break;
            case VK_FORMAT_R16G16B16A16_SFLOAT: target.bitDepth = "16"; break;
            default: break;
        }
        switch (colorSpace)
        {
            case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT: target.colorSpace = "2"; break; // scRGB
            case VK_COLOR_SPACE_HDR10_ST2084_EXT: target.colorSpace = "3"; break;
            case VK_COLOR_SPACE_HDR10_HLG_EXT: target.colorSpace = "4"; break;
            default: break;
        }
        // reshade::api::format values (the same as DXGI_FORMAT) of the common swapchain formats
        switch (inputOutputFormatUNORM)
        {
            case VK_FORMAT_R8G8B8A8_UNORM: target.colorFormat = "28"; break;
            case VK_FORMAT_B8G8R8A8_UNORM: target.colorFormat = "87"; break;
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32: target.colorFormat = "24"; break;
            case VK_FORMAT_R16G16B16A16_SFLOAT: target.colorFormat = "10"; break;
            default: break;
        }
        VkPhysicalDeviceProperties deviceProperties;
        pLogicalDevice->vki.GetPhysicalDeviceProperties(pLogicalDevice->physicalDevice, &deviceProperties);
        target.vendor   = deviceProperties.vendorID;
        target.device   = deviceProperties.deviceID;
        target.renderer = "0x20000";
        target.hudAlpha = hudAlpha;

        reshadefx::preprocessor preprocessor;
        preprocessReshadeShader(preprocessor, pConfig, effectName, target);

        reshadefx::parser parser;
        std::string       errors;

        parser.set_codegen_spirv(true /* vulkan semantics */,
                                 true /* debug info */,
                                 true /* uniforms to spec constants */,
                                 false /* 16 bit types */,
                                 true /* flip vertex shader */);
        bool                       parsed  = parser.parse(preprocessor.output());
        const reshadefx::codegen*  codegen = parser.output();

        errors = parser.errors();
        // the parser reports some errors (e.g. sampling a render target of the same pass) without failing
        if (!parsed || errors.find(": error") != std::string::npos)
        {
            throw std::runtime_error("failed to compile " + shaderFile + " for effect " + effectName + ":\n" + errors);
        }
        if (errors != "")
        {
            Logger::warn(errors);
        }
        if (!codegen)
        {
            throw std::runtime_error("failed to compile " + shaderFile + " for effect " + effectName + ": no code generated");
        }
        module                 = codegen->module();
        limitMipLevels(module);
        const std::string code = codegen->finalize_code();
        spirvCode.resize(code.size() / sizeof(uint32_t));
        std::memcpy(spirvCode.data(), code.data(), spirvCode.size() * sizeof(uint32_t));

        if (spirvCode.empty() || module.techniques.empty())
        {
            throw std::runtime_error("shader " + shaderFile + " for effect " + effectName + " does not contain a technique");
        }
        technique = reshadeTechniqueIndex(module, pConfig, effectName);
        passList  = reshadePassList(module, technique);
        setupPending = passList.setupCount > 0;
        if (passList.techniques.size() > 1)
        {
            std::string names;
            for (const auto& name : passList.techniques)
                names += (names.empty() ? "" : ", ") + name;
            Logger::info("effect " + effectName + " runs the techniques " + names);
        }

        if (usesNonConstantImageOffset(spirvCode))
        {
            throw std::runtime_error("shader " + shaderFile
                                     + " samples textures with offsets that are not constant, which Vulkan only allows for gather");
        }
        for (const auto& texture : module.textures)
        {
            if (texture.type != reshadefx::effect::texture_type::texture_2d && !texture.semantic.empty())
            {
                throw std::runtime_error("shader " + shaderFile + " uses the " + texture.semantic + " texture as 1D or 3D texture " + texture.name);
            }
            if (texture.semantic == "DEPTH"
                && std::any_of(passList.passes.begin(), passList.passes.end(), [&](const auto* pass) {
                       return std::find(std::begin(pass->render_target_names), std::end(pass->render_target_names), texture.unique_name)
                              != std::end(pass->render_target_names);
                   }))
            {
                throw std::runtime_error("shader " + shaderFile + " renders to the depth buffer (" + texture.name + "), which only the game does");
            }
            if (texture.semantic.empty() && convertReshadeFormat(texture.format) == VK_FORMAT_UNDEFINED)
            {
                throw std::runtime_error("shader " + shaderFile + " uses an unsupported texture format for " + texture.name);
            }
        }

    }

    VkFormat ReshadeEffect::convertReshadeFormat(reshadefx::effect::texture_format texFormat)
    {
        switch (texFormat)
        {
            case reshadefx::effect::texture_format::r8: return VK_FORMAT_R8_UNORM;
            case reshadefx::effect::texture_format::r16: return VK_FORMAT_R16_UNORM;
            case reshadefx::effect::texture_format::r16f: return VK_FORMAT_R16_SFLOAT;
            case reshadefx::effect::texture_format::r32f: return VK_FORMAT_R32_SFLOAT;
            case reshadefx::effect::texture_format::r32u: return VK_FORMAT_R32_UINT;
            case reshadefx::effect::texture_format::r32i: return VK_FORMAT_R32_SINT;
            case reshadefx::effect::texture_format::rg8: return VK_FORMAT_R8G8_UNORM;
            case reshadefx::effect::texture_format::rg16: return VK_FORMAT_R16G16_UNORM;
            case reshadefx::effect::texture_format::rg16f: return VK_FORMAT_R16G16_SFLOAT;
            case reshadefx::effect::texture_format::rg32f: return VK_FORMAT_R32G32_SFLOAT;
            case reshadefx::effect::texture_format::rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
            case reshadefx::effect::texture_format::rgba16: return VK_FORMAT_R16G16B16A16_UNORM;
            case reshadefx::effect::texture_format::rgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
            case reshadefx::effect::texture_format::rgba32f: return VK_FORMAT_R32G32B32A32_SFLOAT;
            case reshadefx::effect::texture_format::rgba32u: return VK_FORMAT_R32G32B32A32_UINT;
            case reshadefx::effect::texture_format::rgba32i: return VK_FORMAT_R32G32B32A32_SINT;
            case reshadefx::effect::texture_format::rgb10a2: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
            case reshadefx::effect::texture_format::rg11b10f: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
            default: return VK_FORMAT_UNDEFINED;
        }
    }

    VkCompareOp ReshadeEffect::convertReshadeCompareOp(reshadefx::effect::stencil_func compareOp)
    {
        switch (compareOp)
        {
            case reshadefx::effect::stencil_func::never: return VK_COMPARE_OP_NEVER;
            case reshadefx::effect::stencil_func::less: return VK_COMPARE_OP_LESS;
            case reshadefx::effect::stencil_func::equal: return VK_COMPARE_OP_EQUAL;
            case reshadefx::effect::stencil_func::less_equal: return VK_COMPARE_OP_LESS_OR_EQUAL;
            case reshadefx::effect::stencil_func::greater: return VK_COMPARE_OP_GREATER;
            case reshadefx::effect::stencil_func::not_equal: return VK_COMPARE_OP_NOT_EQUAL;
            case reshadefx::effect::stencil_func::greater_equal: return VK_COMPARE_OP_GREATER_OR_EQUAL;
            case reshadefx::effect::stencil_func::always: return VK_COMPARE_OP_ALWAYS;
            default: return VK_COMPARE_OP_ALWAYS;
        }
    }

    VkStencilOp ReshadeEffect::convertReshadeStencilOp(reshadefx::effect::stencil_op stencilOp)
    {
        switch (stencilOp)
        {
            case reshadefx::effect::stencil_op::zero: return VK_STENCIL_OP_ZERO;
            case reshadefx::effect::stencil_op::keep: return VK_STENCIL_OP_KEEP;
            case reshadefx::effect::stencil_op::replace: return VK_STENCIL_OP_REPLACE;
            case reshadefx::effect::stencil_op::increment_saturate: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            case reshadefx::effect::stencil_op::decrement_saturate: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            case reshadefx::effect::stencil_op::invert: return VK_STENCIL_OP_INVERT;
            case reshadefx::effect::stencil_op::increment: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
            case reshadefx::effect::stencil_op::decrement: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
            default: return VK_STENCIL_OP_KEEP;
        }
    }

    VkBlendOp ReshadeEffect::convertReshadeBlendOp(reshadefx::effect::blend_op blendOp)
    {
        switch (blendOp)
        {
            case reshadefx::effect::blend_op::add: return VK_BLEND_OP_ADD;
            case reshadefx::effect::blend_op::subtract: return VK_BLEND_OP_SUBTRACT;
            case reshadefx::effect::blend_op::reverse_subtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
            case reshadefx::effect::blend_op::min: return VK_BLEND_OP_MIN;
            case reshadefx::effect::blend_op::max: return VK_BLEND_OP_MAX;
            default: return VK_BLEND_OP_ADD;
        }
    }

    VkBlendFactor ReshadeEffect::convertReshadeBlendFactor(reshadefx::effect::blend_factor blendFactor)
    {
        switch (blendFactor)
        {
            case reshadefx::effect::blend_factor::zero: return VK_BLEND_FACTOR_ZERO;
            case reshadefx::effect::blend_factor::one: return VK_BLEND_FACTOR_ONE;
            case reshadefx::effect::blend_factor::source_color: return VK_BLEND_FACTOR_SRC_COLOR;
            case reshadefx::effect::blend_factor::one_minus_source_color: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            case reshadefx::effect::blend_factor::dest_color: return VK_BLEND_FACTOR_DST_COLOR;
            case reshadefx::effect::blend_factor::one_minus_dest_color: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
            case reshadefx::effect::blend_factor::source_alpha: return VK_BLEND_FACTOR_SRC_ALPHA;
            case reshadefx::effect::blend_factor::one_minus_source_alpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            case reshadefx::effect::blend_factor::dest_alpha: return VK_BLEND_FACTOR_DST_ALPHA;
            case reshadefx::effect::blend_factor::one_minus_dest_alpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
            default: return VK_BLEND_FACTOR_ZERO;
        }
    }
} // namespace vkPost
