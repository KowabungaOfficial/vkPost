#include "effect_upscale.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "effect_params.hpp"
#include "effect_simple.hpp"
#include "fake_swapchain.hpp"
#include "logger.hpp"
#include "shader_sources.hpp"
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
        if (lower == "sharp" || lower == "sharp-bilinear" || lower == "sharpbilinear")
            return UpscaleMode::Sharp;
        if (lower == "integer" || lower == "int" || lower == "nearest")
            return UpscaleMode::Integer;
        if (lower == "bilinear" || lower == "linear")
            return UpscaleMode::Bilinear;
        if (error)
            *error = "upscale: unknown upscaler \"" + value + "\" (fsr, nis, sharp, integer, bilinear or off)";
        return UpscaleMode::Off;
    }

    VkExtent2D upscaleRenderSize(Config* config, UpscaleMode mode, VkExtent2D window)
    {
        VkExtent2D        size       = window;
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
                                 std::shared_ptr<Effect>         before) : pLogicalDevice(pLogicalDevice), before(std::move(before))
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
        else if (mode == UpscaleMode::Nis)
        {
            SpecConstants constants = nisConstantsFor(pConfig->getOption<float>("upscaleSharpness", 0.5f), encoding);
            constants.addFloat(float(inputExtent.width));
            constants.addFloat(float(inputExtent.height));
            constants.addFloat(float(outputExtent.width));
            constants.addFloat(float(outputExtent.height));
            passes.push_back(
                std::make_shared<FragmentEffect>(pLogicalDevice, format, outputExtent, inputImages, outputImages, pConfig, nisscale_frag, constants));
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
    }
} // namespace vkPost
