#ifndef EFFECT_RESHADE_HPP_INCLUDED
#define EFFECT_RESHADE_HPP_INCLUDED
#include <map>
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <memory>

#include "vulkan_include.hpp"

#include "effect.hpp"
#include "reshade_common.hpp"
#include "config.hpp"
#include "reshade_uniforms.hpp"

#include "logical_device.hpp"

#include "reshade/effect_parser.hpp"
#include "reshade/effect_codegen.hpp"
#include "reshade/effect_preprocessor.hpp"

namespace vkPost
{
    class ReshadeEffect : public Effect
    {
    public:
        ReshadeEffect(LogicalDevice*       pLogicalDevice,
                      VkFormat             format,
                      VkExtent2D           imageExtent,
                      std::vector<VkImage> inputImages,
                      std::vector<VkImage> outputImages,
                      Config*              pConfig,
                      std::string          effectName,
                      VkColorSpaceKHR      colorSpace     = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                      bool                 outputCopyable = true, // outputImages can be copied from (transfer source)
                      std::vector<VkImage> originalImages = {},   // the game's own picture (VKPOST_ORIGINAL); none: inputImages
                      bool                 hudAlpha       = false); // see ReshadeTarget
        void virtual applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        bool virtual needsSetup() override { return setupPending; }
        void virtual recordSetup(uint32_t imageIndex, VkCommandBuffer commandBuffer) override;
        void virtual updateEffect(uint32_t imageIndex) override;
        void virtual useDepthImage(VkImageView depthImageView) override;
        bool usesDepth() const override;
        const std::vector<Setting>* settings() const override { return &settingsList; }
        virtual ~ReshadeEffect();

    private:
        std::vector<Setting>     settingsList;
        LogicalDevice*           pLogicalDevice = nullptr;
        std::vector<VkImage>     inputImages;
        std::vector<VkImage>     outputImages;
        std::vector<VkImage>     originalImages; // only if a texture has the semantic for it and they aren't inputImages
        std::vector<VkImageView> originalImageViewsSRGB;
        std::vector<VkImageView> originalImageViewsUNORM;
        std::vector<VkImageView> inputImageViewsSRGB;
        std::vector<VkImageView> inputImageViewsUNORM;
        std::vector<VkImageView> outputImageViewsSRGB;
        std::vector<VkImageView> outputImageViewsUNORM;

        std::unordered_map<std::string, std::vector<VkImage>>     textureImages;
        std::unordered_map<std::string, std::vector<VkImageView>> textureImageViewsUNORM;
        std::unordered_map<std::string, std::vector<VkImageView>> textureImageViewsSRGB;
        std::unordered_map<std::string, std::vector<VkImageView>> renderImageViewsSRGB;
        std::unordered_map<std::string, std::vector<VkImageView>> renderImageViewsUNORM;

        std::unordered_map<std::string, VkFormat>   textureFormatsUNORM;
        std::unordered_map<std::string, VkFormat>   textureFormatsSRGB;
        std::unordered_map<std::string, uint32_t>   textureMipLevels;
        std::unordered_map<std::string, VkExtent3D> textureExtents;

        std::vector<VkDescriptorSet> inputDescriptorSets;
        std::vector<VkDescriptorSet> outputDescriptorSets;
        std::vector<VkDescriptorSet> backBufferDescriptorSets;

        std::vector<std::vector<VkFramebuffer>> framebuffers;

        VkDescriptorSetLayout                 uniformDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout                 imageSamplerDescriptorSetLayout = VK_NULL_HANDLE;
        VkShaderModule                        shaderModule = VK_NULL_HANDLE;
        VkDescriptorPool                      descriptorPool = VK_NULL_HANDLE;
        std::vector<VkRenderPass>             renderPasses;
        std::vector<std::vector<std::string>> renderTargets;
        std::vector<VkRenderPassBeginInfo>    renderPassBeginInfos;
        VkPipelineLayout                      pipelineLayout = VK_NULL_HANDLE;
        std::vector<VkPipeline>               graphicsPipelines; // per pass, compute pipelines for compute passes
        std::vector<bool>                     computePasses;     // per pass: it runs a compute shader
        // per pass that writes the back buffer but may leave pixels as they are (blending, stencil, discard): the images
        // with the current back buffer, copied to the pass's target before it (ReShade renders into the back buffer itself)
        std::vector<std::vector<VkImage>>     keepSources;
        std::vector<std::vector<VkImage>>     keepTargets;
        std::vector<bool>                     switchSamplers;
        // compute shaders: the storage images (descriptor set 2 of ReShade's SPIR-V), one view per storage object
        bool                                  usesCompute                = false;
        VkDescriptorSetLayout                 storageDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorSet                       storageDescriptorSet       = VK_NULL_HANDLE;
        std::vector<VkImageView>              storageImageViews;
        std::map<std::string, VkImageViewType> textureViewTypes;
        VkExtent2D                            imageExtent;
        std::vector<VkSampler>                samplers;
        Config*                               pConfig;
        std::string                           effectName;
        reshadefx::effect::effect_module                     module;
        size_t                                               technique = 0; // the technique of module that runs
        ReshadePassList                                      passList;      // its passes, and those of hidden techniques
        bool                                                 setupPending = false; // passes that run once haven't run yet
        std::vector<uint32_t>                        spirvCode;
        VkColorSpaceKHR                              colorSpace;
        std::vector<VkDeviceMemory>           textureMemory;

        VkFormat    inputOutputFormatUNORM;
        VkFormat    inputOutputFormatSRGB;
        VkFormat    stencilFormat;
        VkImage     stencilImage = VK_NULL_HANDLE;
        VkImageView stencilImageView = VK_NULL_HANDLE;
        // how often the shader writes to the reshade back buffer
        // we need to flip the "backbuffer" after each write if there is a next one
        int                      outputWrites = 0;
        // passes after the last write read the back buffer (what they see has to be the result, as in ReShade: they keep it
        // for the next frame, say): the last write goes to an image that can be read, which is copied to the output then
        bool                     copyToOutput = false;
        std::vector<VkImage>     backBufferImages;
        std::vector<VkImageView> backBufferImageViewsUNORM;
        std::vector<VkImageView> backBufferImageViewsSRGB;
        // what a shader's DEPTH texture is without a depth buffer: 0, as in ReShade
        VkImage        noDepthImage     = VK_NULL_HANDLE;
        VkDeviceMemory noDepthMemory    = VK_NULL_HANDLE;
        VkImageView    noDepthImageView = VK_NULL_HANDLE;
        // one uniform buffer per swapchain image: the CPU writes the buffer of a frame while earlier frames still run
        std::vector<VkBuffer>        uniformBuffers;
        std::vector<VkDeviceMemory>  uniformBufferMemory;
        std::vector<void*>           uniformBufferData; // persistently mapped
        uint32_t                     bufferSize = 0;
        std::vector<VkDescriptorSet> bufferDescriptorSets;

        std::vector<std::shared_ptr<ReshadeUniform>> uniforms;

        void          createReshadeModule(bool hudAlpha);
        // records passes [begin, end) of passList
        void          recordPasses(size_t begin, size_t end, uint32_t imageIndex, VkCommandBuffer commandBuffer);
        void          recordBackBufferCopy(size_t pass, uint32_t imageIndex, VkCommandBuffer commandBuffer);
        void          recordImageCopy(VkImage source, VkImage target, VkCommandBuffer commandBuffer);
        void          checkStorageFormat(const reshadefx::effect::texture& texture); // throws if compute shaders can't write it
        void          recordComputePass(VkCommandBuffer                  commandBuffer,
                                        const reshadefx::effect::pass& pass,
                                        VkPipeline                       pipeline,
                                        uint32_t                         imageIndex,
                                        VkDescriptorSet                  samplerSet);
        VkFormat      convertReshadeFormat(reshadefx::effect::texture_format texFormat);
        VkCompareOp   convertReshadeCompareOp(reshadefx::effect::stencil_func compareOp);
        VkStencilOp   convertReshadeStencilOp(reshadefx::effect::stencil_op stencilOp);
        VkBlendOp     convertReshadeBlendOp(reshadefx::effect::blend_op blendOp);
        VkBlendFactor convertReshadeBlendFactor(reshadefx::effect::blend_factor blendFactor);
    };
} // namespace vkPost

#endif // EFFECT_RESHADE_HPP_INCLUDED
