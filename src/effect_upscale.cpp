#include "effect_upscale.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "descriptor_set.hpp"
#include "effect_reshade.hpp"
#include "reshade_common.hpp"
#include "effect_params.hpp"
#include "effect_simple.hpp"
#include "fake_swapchain.hpp"
#include "image.hpp"
#include "image_view.hpp"
#include "nis_coefficients.hpp"
#include "logger.hpp"
#include "shader_sources.hpp"
#include "spec_info.hpp"
#include "supersampling.hpp"
#include "util.hpp"

namespace vkPost
{
    UpscaleMode parseUpscaleMode(const std::string& value, std::string* error)
    {
        std::string lower = value;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
        if (lower.empty() || lower == "off" || lower == "0" || lower == "false" || lower == "no")
            return UpscaleMode::Off;
        if (lower == "fsr" || lower == "fsr1" || lower == "easu" || lower == "on")
            return UpscaleMode::Fsr;
        if (lower == "nis")
            return UpscaleMode::Nis;
        if (lower == "temporal" || lower == "taau")
            return UpscaleMode::Temporal;
        if (lower == "sharp" || lower == "sharp-bilinear" || lower == "sharpbilinear")
            return UpscaleMode::Sharp;
        if (lower == "integer" || lower == "int" || lower == "nearest")
            return UpscaleMode::Integer;
        if (lower == "bilinear" || lower == "linear")
            return UpscaleMode::Bilinear;
        if (error)
            *error = "upscale: unknown upscaler \"" + value + "\" (fsr, nis, temporal, sharp, integer, bilinear or off)";
        return UpscaleMode::Off;
    }

    VkExtent2D upscaleRenderSize(Config* config, UpscaleMode mode, VkExtent2D window)
    {
        VkExtent2D size = window;
        if (mode == UpscaleMode::Supersample)
        {
            parseSupersampling(config->getOption<std::string>("supersampling", "off")).scale(size.width, size.height);
            return size;
        }
        const std::string resolution = config->getOption<std::string>("renderResolution", "");
        unsigned          width = 0, height = 0;
        char              rest = 0;
        if (!resolution.empty() && std::sscanf(resolution.c_str(), "%ux%u%c", &width, &height, &rest) == 2 && width > 0 && height > 0)
        {
            size = {width, height};
        }
        else
        {
            const float scale = std::clamp(config->getOption<float>("renderScale", mode == UpscaleMode::Integer ? 0.5f : 0.75f), 0.25f, 1.0f);
            size              = {uint32_t(std::lround(window.width * scale)), uint32_t(std::lround(window.height * scale))};
        }
        size.width  = std::clamp<uint32_t>(size.width, 1, std::max(1u, window.width));
        size.height = std::clamp<uint32_t>(size.height, 1, std::max(1u, window.height));
        return size;
    }

    namespace
    {
        // NVIDIA Image Scaling's upscaler: its filter banks in a texture (set 1)
        class NisScaleEffect : public SimpleEffect
        {
        public:
            NisScaleEffect(LogicalDevice*       pLogicalDevice,
                           VkFormat             format,
                           VkExtent2D           imageExtent,
                           std::vector<VkImage> inputImages,
                           std::vector<VkImage> outputImages,
                           Config*              pConfig,
                           const SpecConstants& constants)
            {
                vertexCode   = full_screen_triangle_vert;
                fragmentCode = nisscale_frag;
                std::vector<VkSpecializationMapEntry> mapEntries;
                VkSpecializationInfo                  fragmentSpecializationInfo = specializationInfo(constants, mapEntries);
                pVertexSpecInfo                                                  = nullptr;
                pFragmentSpecInfo                                                = &fragmentSpecializationInfo;

                // 6 taps wide, the 64 phases of the scaler and then the 64 of the sharpening
                std::vector<float> texels;
                for (const auto& row : nisCoefScale)
                    texels.insert(texels.end(), row, row + 6);
                for (const auto& row : nisCoefUsm)
                    texels.insert(texels.end(), row, row + 6);
                const VkExtent3D extent = {6, 128, 1};
                coefficientImage        = createImages(pLogicalDevice,
                                                1,
                                                extent,
                                                VK_FORMAT_R32_SFLOAT,
                                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                coefficientMemory)[0];
                uploadToImage(
                    pLogicalDevice, coefficientImage, extent, texels.size() * sizeof(float), reinterpret_cast<const unsigned char*>(texels.data()));
                coefficientView = createImageViews(pLogicalDevice, VK_FORMAT_R32_SFLOAT, std::vector<VkImage>(1, coefficientImage))[0];

                coefficientLayout = createImageSamplerDescriptorSetLayout(pLogicalDevice, 1);
                descriptorSetLayouts.push_back(coefficientLayout);
                VkDescriptorPoolSize poolSize = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
                coefficientPool               = createDescriptorPool(pLogicalDevice, {poolSize});

                init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);

                coefficientSet = allocateAndWriteImageSamplerDescriptorSets(
                    pLogicalDevice,
                    coefficientPool,
                    coefficientLayout,
                    {sampler},
                    std::vector<std::vector<VkImageView>>(1, std::vector<VkImageView>(1, coefficientView)))[0];
            }

            ~NisScaleEffect()
            {
                pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, coefficientView, nullptr);
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, coefficientImage, nullptr);
                pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, coefficientLayout, nullptr);
                pLogicalDevice->vkd.DestroyDescriptorPool(pLogicalDevice->device, coefficientPool, nullptr);
                pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, coefficientMemory, nullptr);
            }

            void applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override
            {
                pLogicalDevice->vkd.CmdBindDescriptorSets(
                    commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &coefficientSet, 0, nullptr);
                SimpleEffect::applyEffect(imageIndex, commandBuffer);
            }

        private:
            VkImage               coefficientImage  = VK_NULL_HANDLE;
            VkDeviceMemory        coefficientMemory = VK_NULL_HANDLE;
            VkImageView           coefficientView   = VK_NULL_HANDLE;
            VkDescriptorSetLayout coefficientLayout = VK_NULL_HANDLE;
            VkDescriptorPool      coefficientPool   = VK_NULL_HANDLE;
            VkDescriptorSet       coefficientSet    = VK_NULL_HANDLE;
        };

        // ffxFsrPopulateEasuConstants for the whole image
        SpecConstants easuConstants(VkExtent2D in, VkExtent2D out)
        {
            const float   inW = float(in.width), inH = float(in.height), outW = float(out.width), outH = float(out.height);
            SpecConstants constants;
            constants.addFloat(inW / outW);
            constants.addFloat(inH / outH);
            constants.addFloat(0.5f * inW / outW - 0.5f);
            constants.addFloat(0.5f * inH / outH - 0.5f);
            constants.addFloat(1.0f / inW);
            constants.addFloat(1.0f / inH);
            constants.addFloat(1.0f / inW);
            constants.addFloat(-1.0f / inH);
            constants.addFloat(-1.0f / inW);
            constants.addFloat(2.0f / inH);
            constants.addFloat(1.0f / inW);
            constants.addFloat(2.0f / inH);
            constants.addFloat(0.0f / inW);
            constants.addFloat(4.0f / inH);
            return constants;
        }
    } // namespace

    UpscaleEffect::UpscaleEffect(LogicalDevice*                  pLogicalDevice,
                                 UpscaleMode                     mode,
                                 VkFormat                        format,
                                 VkExtent2D                      inputExtent,
                                 VkExtent2D                      outputExtent,
                                 std::vector<VkImage>            inputImages,
                                 std::vector<VkImage>            outputImages,
                                 const VkSwapchainCreateInfoKHR& swapchainCreateInfo,
                                 Config*                         pConfig,
                                 int                             encoding,
                                 std::shared_ptr<Effect>         before,
                                 bool                            hudMask) : pLogicalDevice(pLogicalDevice), before(std::move(before))
    {
        if (mode == UpscaleMode::Fsr)
        {
            const float          sharpness   = std::clamp(pConfig->getOption<float>("upscaleSharpness", 0.8f), 0.0f, 1.0f);
            std::vector<VkImage> easuOutputs = outputImages;
            if (sharpness > 0.0f)
            {
                VkSwapchainCreateInfoKHR info = swapchainCreateInfo;
                info.imageFormat              = format;
                info.imageExtent              = outputExtent;
                info.imageUsage               = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                fullImages                    = createFakeSwapchainImages(pLogicalDevice, info, uint32_t(outputImages.size()), fullMemory);
                easuOutputs                   = fullImages;
            }
            passes.push_back(std::make_shared<FragmentEffect>(
                pLogicalDevice, format, outputExtent, inputImages, easuOutputs, pConfig, easu_frag, easuConstants(inputExtent, outputExtent)));
            if (sharpness > 0.0f)
            {
                SpecConstants rcas;
                rcas.addFloat(sharpness);
                rcas.addBool(false);
                rcas.addInt(encoding == 1 ? 1 : 0);
                rcas.addBool(encoding != 0); // HDR: no highlights brighter than the picture's
                passes.push_back(
                    std::make_shared<FragmentEffect>(pLogicalDevice, format, outputExtent, fullImages, outputImages, pConfig, rcas_frag, rcas));
            }
        }
        else if (mode == UpscaleMode::Temporal)
        {
            // a ReShade FX effect of the window's size reading the game's picture of its size (sampled by coordinates)
            const int sharpness = int(std::lround(std::clamp(pConfig->getOption<float>("upscaleSharpness", 0.5f), 0.0f, 1.0f) * 100.0f));
            passes.push_back(std::make_shared<ReshadeEffect>(pLogicalDevice,
                                                             format,
                                                             outputExtent,
                                                             inputImages,
                                                             outputImages,
                                                             pConfig,
                                                             temporalUpscaleEffectName(inputExtent.width, inputExtent.height, sharpness, hudMask),
                                                             encoding == 1   ? VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT
                                                             : encoding == 2 ? VK_COLOR_SPACE_HDR10_ST2084_EXT
                                                                             : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                                             false));
        }
        else if (mode == UpscaleMode::Nis)
        {
            SpecConstants constants = nisConstantsFor(pConfig->getOption<float>("upscaleSharpness", 0.5f), encoding);
            constants.addFloat(float(inputExtent.width));
            constants.addFloat(float(inputExtent.height));
            constants.addFloat(float(outputExtent.width));
            constants.addFloat(float(outputExtent.height));
            passes.push_back(std::make_shared<NisScaleEffect>(pLogicalDevice, format, outputExtent, inputImages, outputImages, pConfig, constants));
        }
        else
        {
            SpecConstants constants;
            constants.addInt(mode == UpscaleMode::Sharp ? 1 : mode == UpscaleMode::Integer ? 2 : 0);
            constants.addFloat(float(inputExtent.width));
            constants.addFloat(float(inputExtent.height));
            constants.addFloat(float(outputExtent.width));
            constants.addFloat(float(outputExtent.height));
            passes.push_back(
                std::make_shared<FragmentEffect>(pLogicalDevice, format, outputExtent, inputImages, outputImages, pConfig, upscale_frag, constants));
        }
    }

    UpscaleEffect::~UpscaleEffect()
    {
        passes.clear();
        before.reset();
        for (VkImage image : fullImages)
            pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
        if (fullMemory != VK_NULL_HANDLE)
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, fullMemory, nullptr);
    }

    void UpscaleEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        if (before)
            before->applyEffect(imageIndex, commandBuffer);
        for (auto& pass : passes)
            pass->applyEffect(imageIndex, commandBuffer);
    }

    void UpscaleEffect::updateEffect(uint32_t imageIndex)
    {
        if (before)
            before->updateEffect(imageIndex);
        for (auto& pass : passes)
            pass->updateEffect(imageIndex);
    }

    bool UpscaleEffect::needsSetup()
    {
        bool needed = before && before->needsSetup();
        for (auto& pass : passes)
            needed = needed || pass->needsSetup();
        return needed;
    }

    void UpscaleEffect::recordSetup(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        if (before && before->needsSetup())
            before->recordSetup(imageIndex, commandBuffer);
        for (auto& pass : passes)
            if (pass->needsSetup())
                pass->recordSetup(imageIndex, commandBuffer);
    }

    SupersampleEffect::SupersampleEffect(LogicalDevice*                  pLogicalDevice,
                                         VkFormat                        format,
                                         VkExtent2D                      gameExtent,
                                         VkExtent2D                      windowExtent,
                                         std::vector<VkImage>            gameImages,
                                         std::vector<VkImage>            outputImages,
                                         const VkSwapchainCreateInfoKHR& swapchainCreateInfo,
                                         Config*                         pConfig,
                                         int                             encoding) : pLogicalDevice(pLogicalDevice)
    {
        constexpr VkFormat       lightFormat = VK_FORMAT_R16G16B16A16_SFLOAT; // (every graphics card can draw into it)
        const VkExtent2D         across      = {windowExtent.width, gameExtent.height};
        VkSwapchainCreateInfoKHR info        = swapchainCreateInfo;
        info.imageFormat                     = lightFormat;
        info.imageExtent                     = across;
        info.imageUsage                      = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        acrossImages                         = createFakeSwapchainImages(pLogicalDevice, info, uint32_t(gameImages.size()), acrossMemory);

        const float sharpness = std::clamp(pConfig->getOption<float>("supersamplingSharpness", 0.7f), 0.0f, 1.0f);
        auto        constants = [&](bool down) {
            SpecConstants result;
            result.addBool(down);
            result.addFloat(float(down ? gameExtent.height : gameExtent.width));
            result.addFloat(float(down ? windowExtent.height : windowExtent.width));
            result.addFloat(sharpness);
            result.addInt(encoding);
            return result;
        };
        try
        {
            passes.push_back(std::make_shared<FragmentEffect>(
                pLogicalDevice, lightFormat, across, gameImages, acrossImages, pConfig, supersample_frag, constants(false), format));
            passes.push_back(std::make_shared<FragmentEffect>(
                pLogicalDevice, format, windowExtent, acrossImages, outputImages, pConfig, supersample_frag, constants(true), lightFormat));
        }
        catch (...)
        {
            destroy();
            throw;
        }
    }

    SupersampleEffect::~SupersampleEffect()
    {
        destroy();
    }

    void SupersampleEffect::destroy()
    {
        passes.clear();
        for (VkImage image : acrossImages)
            pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
        acrossImages.clear();
        if (acrossMemory != VK_NULL_HANDLE)
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, acrossMemory, nullptr);
    }

    void SupersampleEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        for (auto& pass : passes)
            pass->applyEffect(imageIndex, commandBuffer);
    }
} // namespace vkPost
