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

#include "stb_image.h"
#include "stb_image_dds.h"
#include "image_resize.h"

namespace vkPost
{
    namespace
    {
        // true, 1, on and yes in any case, like Config::getOption<bool>
        bool configBool(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
            return value == "true" || value == "1" || value == "on" || value == "yes";
        }

        // the index-th comma separated value of a config option, without surrounding spaces
        std::optional<std::string> specConstantComponent(Config* pConfig, const std::string& name, uint32_t index)
        {
            const std::string value = pConfig ? pConfig->getOption<std::string>(name) : std::string();
            if (value.empty())
            {
                return std::nullopt;
            }
            std::istringstream stream(value);
            std::string        item;
            for (uint32_t i = 0; std::getline(stream, item, ','); i++)
            {
                if (i == index)
                {
                    const size_t first = item.find_first_not_of(" \t");
                    const size_t last  = item.find_last_not_of(" \t");
                    if (first == std::string::npos)
                    {
                        return std::nullopt;
                    }
                    return item.substr(first, last - first + 1);
                }
            }
            return std::nullopt;
        }
    } // namespace

    ReshadeEffect::ReshadeEffect(LogicalDevice*       pLogicalDevice,
                                 VkFormat             format,
                                 VkExtent2D           imageExtent,
                                 std::vector<VkImage> inputImages,
                                 std::vector<VkImage> outputImages,
                                 Config*              pConfig,
                                 std::string          effectName,
                                 VkColorSpaceKHR      colorSpace)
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
        createReshadeModule();

        // like ReShade, refuse to run an effect whose textures are missing (checked before any Vulkan object is created)
        for (auto& texture : module.textures)
        {
            auto source =
                std::find_if(texture.annotations.begin(), texture.annotations.end(), [](const auto& a) { return a.name == "source"; });
            if (source != texture.annotations.end() && findTextureFile(source->value.string_data).empty())
            {
                throw std::runtime_error("texture " + source->value.string_data + " not found, set reshadeTexturePath to the Textures folder");
            }
        }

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
            textureMipLevels[module.textures[i].unique_name] = module.textures[i].levels;
            textureExtents[module.textures[i].unique_name]   = {module.textures[i].width, module.textures[i].height, 1};
            if (module.textures[i].semantic == "COLOR")
            {
                textureImageViewsUNORM[module.textures[i].unique_name] = inputImageViewsUNORM;
                renderImageViewsUNORM[module.textures[i].unique_name]  = inputImageViewsUNORM;

                textureImageViewsSRGB[module.textures[i].unique_name] = inputImageViewsSRGB;
                renderImageViewsSRGB[module.textures[i].unique_name]  = inputImageViewsSRGB;

                textureFormatsUNORM[module.textures[i].unique_name] = inputOutputFormatUNORM;
                textureFormatsSRGB[module.textures[i].unique_name]  = inputOutputFormatSRGB;
                continue;
            }
            if (module.textures[i].semantic == "DEPTH")
            {
                textureImageViewsUNORM[module.textures[i].unique_name] = inputImageViewsUNORM;
                renderImageViewsUNORM[module.textures[i].unique_name]  = inputImageViewsUNORM;

                textureImageViewsSRGB[module.textures[i].unique_name] = inputImageViewsSRGB;
                renderImageViewsSRGB[module.textures[i].unique_name]  = inputImageViewsSRGB;

                textureFormatsUNORM[module.textures[i].unique_name] = inputOutputFormatUNORM;
                textureFormatsSRGB[module.textures[i].unique_name]  = inputOutputFormatSRGB;
                continue;
            }
            VkExtent3D textureExtent = {module.textures[i].width, module.textures[i].height, 1};
            // TODO handle mip map levels correctly
            // TODO handle pooled textures better
            if (const auto source = std::find_if(
                    module.textures[i].annotations.begin(), module.textures[i].annotations.end(), [](const auto& a) { return a.name == "source"; });
                source == module.textures[i].annotations.end())
            {
                textureMemory.push_back(VK_NULL_HANDLE);
                std::vector<VkImage> images = createImages(pLogicalDevice,
                                                           1,
                                                           textureExtent,
                                                           convertReshadeFormat(module.textures[i].format),
                                                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                                               | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                           textureMemory.back(),
                                                           module.textures[i].levels);

                textureImages[module.textures[i].unique_name] = images;
                std::vector<VkImageView> imageViewsUNORM =
                    std::vector<VkImageView>(inputImages.size(),
                                             createImageViews(pLogicalDevice,
                                                              convertToUNORM(convertReshadeFormat(module.textures[i].format)),
                                                              images,
                                                              VK_IMAGE_VIEW_TYPE_2D,
                                                              VK_IMAGE_ASPECT_COLOR_BIT,
                                                              module.textures[i].levels)[0]);

                std::vector<VkImageView> imageViewsSRGB =
                    std::vector<VkImageView>(inputImages.size(),
                                             createImageViews(pLogicalDevice,
                                                              convertToSRGB(convertReshadeFormat(module.textures[i].format)),
                                                              images,
                                                              VK_IMAGE_VIEW_TYPE_2D,
                                                              VK_IMAGE_ASPECT_COLOR_BIT,
                                                              module.textures[i].levels)[0]);

                textureImageViewsUNORM[module.textures[i].unique_name] = imageViewsUNORM;
                textureImageViewsSRGB[module.textures[i].unique_name]  = imageViewsSRGB;

                if (module.textures[i].levels > 1)
                {

                    renderImageViewsUNORM[module.textures[i].unique_name] = std::vector<VkImageView>(
                        inputImages.size(),
                        createImageViews(pLogicalDevice, convertToUNORM(convertReshadeFormat(module.textures[i].format)), images)[0]);

                    renderImageViewsSRGB[module.textures[i].unique_name] = std::vector<VkImageView>(
                        inputImages.size(),
                        createImageViews(pLogicalDevice, convertToSRGB(convertReshadeFormat(module.textures[i].format)), images)[0]);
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
                textureMemory.push_back(VK_NULL_HANDLE);
                std::vector<VkImage> images =
                    createImages(pLogicalDevice,
                                 1,
                                 textureExtent,
                                 convertReshadeFormat(module.textures[i].format), // TODO search for format and save it
                                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                 textureMemory.back(),
                                 module.textures[i].levels);

                textureImages[module.textures[i].unique_name] = images;

                std::vector<VkImageView> imageViews = createImageViews(pLogicalDevice,
                                                                       convertToUNORM(convertReshadeFormat(module.textures[i].format)),
                                                                       images,
                                                                       VK_IMAGE_VIEW_TYPE_2D,
                                                                       VK_IMAGE_ASPECT_COLOR_BIT,
                                                                       module.textures[i].levels);

                std::vector<VkImageView> imageViewsUNORM = std::vector<VkImageView>(inputImages.size(), imageViews[0]);

                imageViews = createImageViews(pLogicalDevice,
                                              convertToSRGB(convertReshadeFormat(module.textures[i].format)),
                                              images,
                                              VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT,
                                              module.textures[i].levels);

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
                    case VK_FORMAT_R8_UNORM: desiredChannels = STBI_grey; break;
                    case VK_FORMAT_R8G8_UNORM:
                        desiredChannels = STBI_rgb_alpha; // TODO why doesn't STBI_grey_alpha work?
                        break;
                    case VK_FORMAT_R8G8B8A8_UNORM: desiredChannels = STBI_rgb_alpha; break;
                    case VK_FORMAT_R8G8B8A8_SRGB: desiredChannels = STBI_rgb_alpha; break;
                    default:
                        Logger::err("unsupported texture upload format" + std::to_string(textureFormatsUNORM[module.textures[i].unique_name]));
                        desiredChannels = 4;
                        break;
                }

                std::string filePath = findTextureFile(source->value.string_data);
                int         width    = 0;
                int         height   = 0;
                // RG textures are loaded as RGBA and packed afterwards
                int      loadChannels = desiredChannels;
                stbi_uc* pixels       = nullptr;

                FILE* const file = filePath.empty() ? nullptr : fopen(filePath.c_str(), "rb");
                if (file)
                {
                    int channels;
                    if (stbi_dds_test_file(file))
                        pixels = stbi_dds_load_from_file(file, &width, &height, &channels, loadChannels);
                    else
                        pixels = stbi_load_from_file(file, &width, &height, &channels, loadChannels);
                    fclose(file);
                }

                const size_t         texelCount = (size_t) textureExtent.width * textureExtent.height;
                std::vector<stbi_uc> textureData(texelCount * loadChannels, 0);
                if (!pixels)
                {
                    Logger::err("couldn't load texture " + source->value.string_data + (filePath.empty() ? "" : " from " + filePath)
                                + ", using a black texture");
                }
                else if (static_cast<uint32_t>(width) != textureExtent.width || static_cast<uint32_t>(height) != textureExtent.height)
                {
                    vkpost_resize_uint8(pixels, width, height, textureData.data(), textureExtent.width, textureExtent.height, loadChannels);
                }
                else
                {
                    std::memcpy(textureData.data(), pixels, textureData.size());
                }
                if (pixels)
                {
                    stbi_image_free(pixels);
                }

                // change RGBA to RG
                if (textureFormatsUNORM[module.textures[i].unique_name] == VK_FORMAT_R8G8_UNORM)
                {
                    for (size_t j = 0; j < texelCount; j++)
                    {
                        textureData[j * 2]     = textureData[j * 4];
                        textureData[j * 2 + 1] = textureData[j * 4 + 1];
                    }
                    textureData.resize(texelCount * 2);
                }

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

        imageSamplerDescriptorSetLayout = createImageSamplerDescriptorSetLayout(pLogicalDevice, module.samplers.size());
        uniformDescriptorSetLayout      = createUniformBufferDescriptorSetLayout(pLogicalDevice);
        Logger::debug("created descriptorSetLayouts");

        VkDescriptorPoolSize imagePoolSize;
        imagePoolSize.type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        // at least 1: a pool size can't be 0, and the pool's set count is derived from it
        imagePoolSize.descriptorCount = inputImages.size() * std::max<size_t>(module.samplers.size(), 1) * 3;

        VkDescriptorPoolSize bufferPoolSize;
        bufferPoolSize.type            = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bufferPoolSize.descriptorCount = inputImages.size() + 3;

        std::vector<VkDescriptorPoolSize> poolSizes = {imagePoolSize, bufferPoolSize};

        descriptorPool = createDescriptorPool(pLogicalDevice, poolSizes);
        Logger::debug("created descriptorPool");

        std::vector<VkDescriptorSetLayout> descriptorSetLayouts = {uniformDescriptorSetLayout, imageSamplerDescriptorSetLayout};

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

        // count the back buffer writes
        for (auto& pass : module.techniques[0].passes)
        {
            if (pass.render_target_names[0] == "")
            {
                outputWrites++;
            }
        }

        // if there is only one outputWrite, we can directly write to outputImages
        if (outputWrites > 1)
        {
            textureMemory.push_back(VK_NULL_HANDLE);
            backBufferImages = createImages(pLogicalDevice,
                                            inputImages.size(),
                                            {imageExtent.width, imageExtent.height, 1},
                                            format, // TODO search for format and save it
                                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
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

        for (bool outputToBackBuffer = outputWrites % 2 == 0; auto& pass : module.techniques[0].passes)
        {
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

            // Configure effect
            std::vector<VkSpecializationMapEntry> specMapEntrys;
            std::vector<char>                     specData;

            // Since ReShade 6.9 there is one entry per uniform, and every scalar component of it has its own
            // specialization constant ID, assigned consecutively: "name = 1.0,0.5,0.0" sets the components in order.
            // Components that aren't set in the config keep the shader's default.
            uint32_t specId = 0;
            for (auto& opt : module.spec_constants)
            {
                const uint32_t components = opt.type.components();
                for (uint32_t component = 0; component < components; component++, specId++)
                {
                    const std::optional<std::string> value =
                        opt.name.empty() ? std::nullopt : specConstantComponent(pConfig, opt.name, component);
                    if (!value)
                    {
                        continue;
                    }
                    std::istringstream stream(*value);
                    stream.imbue(std::locale::classic());
                    uint32_t bits = 0;
                    switch (opt.type.base)
                    {
                        case reshadefx::type::t_bool: bits = configBool(*value) ? 1 : 0; break;
                        case reshadefx::type::t_int:
                        case reshadefx::type::t_uint:
                        {
                            int64_t i = 0;
                            stream >> i;
                            bits = static_cast<uint32_t>(i);
                            break;
                        }
                        case reshadefx::type::t_float:
                        {
                            float f = 0.0f;
                            stream >> f;
                            std::memcpy(&bits, &f, sizeof(bits));
                            break;
                        }
                        default: continue;
                    }
                    const uint32_t offset = static_cast<uint32_t>(specData.size());
                    specData.resize(offset + sizeof(uint32_t));
                    std::memcpy(specData.data() + offset, &bits, sizeof(uint32_t));
                    specMapEntrys.push_back({specId, offset, sizeof(uint32_t)});
                }
            }

            VkSpecializationInfo specializationInfo;
            if (specMapEntrys.size() > 0)
            {
                specializationInfo = {.mapEntryCount = static_cast<uint32_t>(specMapEntrys.size()),
                                      .pMapEntries   = specMapEntrys.data(),
                                      .dataSize      = specData.size(),
                                      .pData         = specData.data()};
            }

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
            result = pLogicalDevice->vkd.CreateGraphicsPipelines(pLogicalDevice->device, VK_NULL_HANDLE, 1, &pipelineCreateInfo, nullptr, &pipeline);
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

    void ReshadeEffect::useDepthImage(VkImageView depthImageView)
    {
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
                        // Use a input image if there is no depth image to prevent a crash
                        imageInfo.imageView   = depthImageView ? depthImageView : inputImageViewsUNORM[j];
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

        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        memoryBarrier.image     = outputImages[imageIndex];
        memoryBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        memoryBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        if (outputWrites > 1)
        {
            memoryBarrier.image = backBufferImages[imageIndex];
            pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                                   VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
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

        bool backBufferNext = outputWrites % 2 == 0;
        for (size_t i = 0; i < graphicsPipelines.size(); i++)
        {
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

            pLogicalDevice->vkd.CmdDraw(commandBuffer, module.techniques[0].passes[i].num_vertices, 1, 0, 0);
            Logger::debug("after draw");

            pLogicalDevice->vkd.CmdEndRenderPass(commandBuffer);
            Logger::debug("after end renderpass");

            if (switchSamplers[i] && outputWrites > 1)
            {
                if (backBufferNext)
                {
                    pLogicalDevice->vkd.CmdBindDescriptorSets(
                        commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(backBufferDescriptorSets[imageIndex]), 0, nullptr);
                }
                else if (outputWrites > 2)
                {
                    pLogicalDevice->vkd.CmdBindDescriptorSets(
                        commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(outputDescriptorSets[imageIndex]), 0, nullptr);
                }
                backBufferNext = !backBufferNext;
            }

            // passes can opt out of mipmap generation with GenerateMipMaps = false (ReShade 5+)
            for (auto& renderTarget : module.techniques[0].passes[i].generate_mipmaps ? renderTargets[i] : std::vector<std::string>())
            {
                generateMipMaps(
                    pLogicalDevice, commandBuffer, textureImages[renderTarget][0], textureExtents[renderTarget], textureMipLevels[renderTarget]);
            }
        }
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
        // "a:b/**" -> a, b and every folder below b (like ReShade's search paths ending in **)
        std::vector<std::filesystem::path> expandSearchPaths(const std::string& value)
        {
            std::vector<std::filesystem::path> paths;
            std::stringstream                  stream(value);
            std::string                        entry;
            while (std::getline(stream, entry, ':'))
            {
                if (entry.empty())
                    continue;
                bool recursive = entry.size() >= 2 && entry.compare(entry.size() - 2, 2, "**") == 0;
                if (recursive)
                {
                    entry.erase(entry.size() - 2);
                    while (entry.size() > 1 && entry.back() == '/')
                        entry.pop_back();
                }
                std::error_code error;
                if (!std::filesystem::is_directory(entry, error))
                {
                    Logger::warn("ReShade search path " + entry + " is not a folder");
                    continue;
                }
                paths.push_back(entry);
                if (recursive)
                {
                    // bounded, a search path like ~/** must not hang the game
                    size_t count = 0;
                    for (auto it = std::filesystem::recursive_directory_iterator(
                             entry, std::filesystem::directory_options::skip_permission_denied, error);
                         !error && it != std::filesystem::recursive_directory_iterator() && count < 2000;
                         it.increment(error), count++)
                    {
                        if (it->is_directory(error))
                            paths.push_back(it->path());
                    }
                }
            }
            return paths;
        }

        // the shader's folder and the folders above it, so that e.g. Shaders/SweetFX/SMAA.fx finds Shaders/ReShade.fxh
        std::vector<std::filesystem::path> shaderAncestors(const std::filesystem::path& shaderFile, int levels)
        {
            std::vector<std::filesystem::path> paths;
            std::filesystem::path              dir = shaderFile.parent_path();
            for (int i = 0; i < levels && !dir.empty(); i++)
            {
                paths.push_back(dir);
                if (dir == dir.parent_path())
                    break;
                dir = dir.parent_path();
            }
            return paths;
        }
    } // namespace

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

    std::string ReshadeEffect::findTextureFile(const std::string& name)
    {
        // reshadeTexturePath (several paths separated by :, ending with ** searches the subfolders too),
        // else the usual reshade-shaders layout (a Textures folder next to the Shaders folder), else next to the shader
        std::vector<std::filesystem::path> searchPaths = expandSearchPaths(pConfig->getOption<std::string>("reshadeTexturePath"));
        const std::filesystem::path        shaderFile  = pConfig->getOption<std::string>(effectName);
        for (const auto& dir : shaderAncestors(shaderFile, 3))
        {
            auto textures = expandSearchPaths((dir.parent_path() / "Textures").string() + "/**");
            searchPaths.insert(searchPaths.end(), textures.begin(), textures.end());
        }
        searchPaths.push_back(shaderFile.parent_path());

        for (const auto& dir : searchPaths)
        {
            std::error_code error;
            if (std::filesystem::is_regular_file(dir / name, error))
            {
                return (dir / name).string();
            }
        }
        return std::string();
    }

    void ReshadeEffect::createReshadeModule()
    {
        const std::string shaderFile = pConfig->getOption<std::string>(effectName);
        if (shaderFile.empty())
        {
            throw std::runtime_error("unknown effect \"" + effectName
                                     + "\": it is not a built-in effect and no shader file is set for it (add " + effectName
                                     + " = /path/to/Shader.fx to the config)");
        }

        reshadefx::preprocessor preprocessor;
        preprocessor.add_macro_definition("__RESHADE__", std::to_string(INT_MAX));
        preprocessor.add_macro_definition("__RESHADE_PERFORMANCE_MODE__", "1");
        preprocessor.add_macro_definition("__RENDERER__", "0x20000");
        preprocessor.add_macro_definition("__VKPOST__", "1");
        // TODO add more macros

        preprocessor.add_macro_definition("BUFFER_WIDTH", std::to_string(imageExtent.width));
        preprocessor.add_macro_definition("BUFFER_HEIGHT", std::to_string(imageExtent.height));
        preprocessor.add_macro_definition("BUFFER_RCP_WIDTH", "(1.0 / BUFFER_WIDTH)");
        preprocessor.add_macro_definition("BUFFER_RCP_HEIGHT", "(1.0 / BUFFER_HEIGHT)");
        // macros of ReShade 5 and newer, many shaders (e.g. Deband.fx) need them
        std::string bitDepth = "8";
        switch (inputOutputFormatUNORM)
        {
            case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32: bitDepth = "10"; break;
            case VK_FORMAT_R16G16B16A16_SFLOAT: bitDepth = "16"; break;
            default: break;
        }
        std::string colorSpaceValue = "1"; // sRGB
        switch (colorSpace)
        {
            case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT: colorSpaceValue = "2"; break; // scRGB
            case VK_COLOR_SPACE_HDR10_ST2084_EXT: colorSpaceValue = "3"; break;
            case VK_COLOR_SPACE_HDR10_HLG_EXT: colorSpaceValue = "4"; break;
            default: break;
        }
        preprocessor.add_macro_definition("BUFFER_COLOR_DEPTH", bitDepth);
        preprocessor.add_macro_definition("BUFFER_COLOR_BIT_DEPTH", bitDepth);
        preprocessor.add_macro_definition("BUFFER_COLOR_SPACE", colorSpaceValue);

        VkPhysicalDeviceProperties deviceProperties;
        pLogicalDevice->vki.GetPhysicalDeviceProperties(pLogicalDevice->physicalDevice, &deviceProperties);
        preprocessor.add_macro_definition("__VENDOR__", std::to_string(deviceProperties.vendorID));
        preprocessor.add_macro_definition("__DEVICE__", std::to_string(deviceProperties.deviceID));
        preprocessor.add_macro_definition("__APPLICATION__", "0");

        // reshade::api::format values (the same as DXGI_FORMAT) of the common swapchain formats
        std::string colorFormat = "0";
        switch (inputOutputFormatUNORM)
        {
            case VK_FORMAT_R8G8B8A8_UNORM: colorFormat = "28"; break;
            case VK_FORMAT_B8G8R8A8_UNORM: colorFormat = "87"; break;
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32: colorFormat = "24"; break;
            case VK_FORMAT_R16G16B16A16_SFLOAT: colorFormat = "10"; break;
            default: break;
        }
        preprocessor.add_macro_definition("BUFFER_COLOR_FORMAT", colorFormat);

        // the same compatibility macros for shaders written for older ReShade versions as ReShade itself adds
        preprocessor.append_string("#define tex2Doffset(s, coords, offset) tex2D(s, coords, offset)\n"
                                   "#define tex2Dlodoffset(s, coords, offset) tex2Dlod(s, coords, offset)\n"
                                   "#define tex2Dgather(s, t, c) tex2Dgather##c(s, t)\n"
                                   "#define tex2Dgatheroffset(s, t, o, c) tex2Dgather##c(s, t, o)\n"
                                   "#define tex2Dgather0 tex2DgatherR\n"
                                   "#define tex2Dgather1 tex2DgatherG\n"
                                   "#define tex2Dgather2 tex2DgatherB\n"
                                   "#define tex2Dgather3 tex2DgatherA\n");
        // includes are searched in reshadeIncludePath (several paths separated by :, ** for subfolders),
        // then next to the shader and in the folders above it, where ReShade.fxh usually is
        for (const auto& dir : expandSearchPaths(pConfig->getOption<std::string>("reshadeIncludePath")))
        {
            preprocessor.add_include_path(dir);
        }
        for (const auto& dir : shaderAncestors(shaderFile, 3))
        {
            preprocessor.add_include_path(dir);
        }
        if (!preprocessor.append_file(shaderFile))
        {
            std::string errors = preprocessor.errors();
            throw std::runtime_error("failed to load shader file " + shaderFile + " for effect " + effectName
                                     + " (paths with spaces must be put in \"quotes\")" + (errors.empty() ? "" : ":\n" + errors));
        }

        reshadefx::parser parser;

        std::string errors = preprocessor.errors();
        if (errors != "")
        {
            Logger::warn(errors);
        }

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
        const std::string code = codegen->finalize_code();
        spirvCode.resize(code.size() / sizeof(uint32_t));
        std::memcpy(spirvCode.data(), code.data(), spirvCode.size() * sizeof(uint32_t));

        if (spirvCode.empty() || module.techniques.empty())
        {
            throw std::runtime_error("shader " + shaderFile + " for effect " + effectName + " does not contain a technique");
        }

        // features of newer ReShade versions that vkPost doesn't implement yet; better skip the effect than render garbage
        for (const auto& pass : module.techniques[0].passes)
        {
            if (!pass.cs_entry_point.empty())
            {
                throw std::runtime_error("shader " + shaderFile + " uses compute shaders, which vkPost doesn't support yet");
            }
        }
        if (usesNonConstantImageOffset(spirvCode))
        {
            throw std::runtime_error("shader " + shaderFile
                                     + " samples textures with offsets that are not constant, which Vulkan only allows for gather");
        }
        for (const auto& texture : module.textures)
        {
            if (texture.type != reshadefx::effect::texture_type::texture_2d)
            {
                throw std::runtime_error("shader " + shaderFile + " uses a 1D or 3D texture (" + texture.name + "), which vkPost doesn't support yet");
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
