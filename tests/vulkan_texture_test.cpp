// What a Vulkan game's textures look like with anisotropicFiltering and textureLodBias (src/sampler_settings.hpp): a texture
// whose mipmaps have a gray of their own each. Prints, for samplers as games make them, which level is read for a picture that
// is four times as small (2 without the settings), and for one that is eight times as small in one direction only (3, or 0
// with anisotropic filtering):
//
//   repeat 2.0 3.0
//
// With the test layer's VKPOST_TEST_DESCRIPTOR_HEAP=1 also what a game that writes its samplers into memory gets
// (vkWriteSamplerDescriptorsEXT): "heap <anisotropy> <bias>".
// usage: vkpost-vulkan-texture-test [features2]     (the device is made with VkPhysicalDeviceFeatures2)
#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "texture_test.frag.h"
#include "texture_test.vert.h"

#define VK(call) \
    if (const VkResult result = call; result != VK_SUCCESS) \
    { \
        std::printf("%s: %d\n", #call, result); \
        return 1; \
    }

int main(int argc, char** argv)
{
    const bool        features2 = argc > 1 && std::strcmp(argv[1], "features2") == 0;
    VkApplicationInfo app       = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion              = VK_API_VERSION_1_2;
    VkInstanceCreateInfo instanceInfo = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo     = &app;
    VkInstance instance;
    VK(vkCreateInstance(&instanceInfo, nullptr, &instance));
    uint32_t         one = 1;
    VkPhysicalDevice gpu;
    if (vkEnumeratePhysicalDevices(instance, &one, &gpu) < 0 || !one)
        return 1;
    const float             priority  = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount              = 1;
    queueInfo.pQueuePriorities        = &priority;
    VkPhysicalDeviceFeatures2 features   = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkDeviceCreateInfo        deviceInfo = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount      = 1;
    deviceInfo.pQueueCreateInfos         = &queueInfo;
    if (features2)
        deviceInfo.pNext = &features;
    VkDevice device;
    VK(vkCreateDevice(gpu, &deviceInfo, nullptr, &device));
    if (features.features.samplerAnisotropy)
        std::printf("the game's own structure has changed\n");
    VkQueue queue;
    vkGetDeviceQueue(device, 0, 0, &queue);

    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    auto allocate = [&](const VkMemoryRequirements& needs, VkMemoryPropertyFlags flags) {
        VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        info.allocationSize       = needs.size;
        for (uint32_t i = memory.memoryTypeCount; i-- > 0;)
            if ((needs.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags)
                info.memoryTypeIndex = i;
        VkDeviceMemory result = VK_NULL_HANDLE;
        vkAllocateMemory(device, &info, nullptr, &result);
        return result;
    };
    constexpr uint32_t size = 256, levels = 9, shown = 32;
    VkImageCreateInfo  imageInfo = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType          = VK_IMAGE_TYPE_2D;
    imageInfo.format             = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent             = {size, size, 1};
    imageInfo.mipLevels          = levels;
    imageInfo.arrayLayers        = 1;
    imageInfo.samples            = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.usage              = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImage image;
    VK(vkCreateImage(device, &imageInfo, nullptr, &image));
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(device, image, &needs);
    VK(vkBindImageMemory(device, image, allocate(needs, 0), 0));
    VkImageViewCreateInfo viewInfo = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image                 = image;
    viewInfo.viewType              = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format                = imageInfo.format;
    viewInfo.subresourceRange      = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    VkImageView view;
    VK(vkCreateImageView(device, &viewInfo, nullptr, &view));
    // where it's drawn
    VkImageCreateInfo targetInfo = imageInfo;
    targetInfo.extent            = {shown, shown, 1};
    targetInfo.mipLevels         = 1;
    targetInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImage target;
    VK(vkCreateImage(device, &targetInfo, nullptr, &target));
    vkGetImageMemoryRequirements(device, target, &needs);
    VK(vkBindImageMemory(device, target, allocate(needs, 0), 0));
    VkImageViewCreateInfo targetViewInfo       = viewInfo;
    targetViewInfo.image                       = target;
    targetViewInfo.subresourceRange.levelCount = 1;
    VkImageView targetView;
    VK(vkCreateImageView(device, &targetViewInfo, nullptr, &targetView));
    VkAttachmentDescription attachment = {};
    attachment.format                  = targetInfo.format;
    attachment.samples                 = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp           = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp          = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.finalLayout             = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference  reference   = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription   subpass     = {};
    subpass.pipelineBindPoint          = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount       = 1;
    subpass.pColorAttachments          = &reference;
    VkSubpassDependency dependency     = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo passInfo    = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    passInfo.attachmentCount           = 1;
    passInfo.pAttachments              = &attachment;
    passInfo.subpassCount              = 1;
    passInfo.pSubpasses                = &subpass;
    passInfo.dependencyCount           = 1;
    passInfo.pDependencies             = &dependency;
    VkRenderPass pass;
    VK(vkCreateRenderPass(device, &passInfo, nullptr, &pass));
    VkFramebufferCreateInfo framebufferInfo = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebufferInfo.renderPass              = pass;
    framebufferInfo.attachmentCount         = 1;
    framebufferInfo.pAttachments            = &targetView;
    framebufferInfo.width = framebufferInfo.height = shown;
    framebufferInfo.layers                         = 1;
    VkFramebuffer framebuffer;
    VK(vkCreateFramebuffer(device, &framebufferInfo, nullptr, &framebuffer));

    VkBufferCreateInfo bufferInfo = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size               = shown * shown * 4;
    bufferInfo.usage              = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer;
    VK(vkCreateBuffer(device, &bufferInfo, nullptr, &buffer));
    vkGetBufferMemoryRequirements(device, buffer, &needs);
    VkDeviceMemory bufferMemory = allocate(needs, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK(vkBindBufferMemory(device, buffer, bufferMemory, 0));
    unsigned char* numbers;
    VK(vkMapMemory(device, bufferMemory, 0, bufferInfo.size, 0, reinterpret_cast<void**>(&numbers)));

    VkDescriptorSetLayoutBinding    binding = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount                    = 1;
    setInfo.pBindings                       = &binding;
    VkDescriptorSetLayout setLayout;
    VK(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout));
    VkPushConstantRange        constants  = {VK_SHADER_STAGE_VERTEX_BIT, 0, 8};
    VkPipelineLayoutCreateInfo layoutInfo = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount             = 1;
    layoutInfo.pSetLayouts                = &setLayout;
    layoutInfo.pushConstantRangeCount     = 1;
    layoutInfo.pPushConstantRanges        = &constants;
    VkPipelineLayout layout;
    VK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout));
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    for (int i = 0; i < 2; i++)
    {
        VkShaderModuleCreateInfo shaderInfo = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shaderInfo.codeSize                 = i ? sizeof(texture_test_frag) : sizeof(texture_test_vert);
        shaderInfo.pCode                    = i ? texture_test_frag : texture_test_vert;
        stages[i].stage                     = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].pName                     = "main";
        VK(vkCreateShaderModule(device, &shaderInfo, nullptr, &stages[i].module));
    }
    VkPipelineVertexInputStateCreateInfo   vertexInput   = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly      = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology                                    = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const VkViewport                       viewport      = {0, 0, float(shown), float(shown), 0, 1};
    const VkRect2D                         scissor       = {{0, 0}, {shown, shown}};
    VkPipelineViewportStateCreateInfo      viewportState = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewportState.viewportCount = viewportState.scissorCount = 1;
    viewportState.pViewports                                 = &viewport;
    viewportState.pScissors                                  = &scissor;
    VkPipelineRasterizationStateCreateInfo rasterization     = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterization.lineWidth                                  = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample         = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples                         = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blendAttachment      = {};
    blendAttachment.colorWriteMask                           = 0xf;
    VkPipelineColorBlendStateCreateInfo blend                = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount                                    = 1;
    blend.pAttachments                                       = &blendAttachment;
    VkGraphicsPipelineCreateInfo pipelineInfo                = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipelineInfo.stageCount                                  = 2;
    pipelineInfo.pStages                                     = stages;
    pipelineInfo.pVertexInputState                           = &vertexInput;
    pipelineInfo.pInputAssemblyState                         = &assembly;
    pipelineInfo.pViewportState                              = &viewportState;
    pipelineInfo.pRasterizationState                         = &rasterization;
    pipelineInfo.pMultisampleState                           = &multisample;
    pipelineInfo.pColorBlendState                            = &blend;
    pipelineInfo.layout                                      = layout;
    pipelineInfo.renderPass                                  = pass;
    VkPipeline pipeline;
    VK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline));
    VkDescriptorPoolSize       poolSize = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32};
    VkDescriptorPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets                        = 32;
    poolInfo.poolSizeCount                  = 1;
    poolInfo.pPoolSizes                     = &poolSize;
    VkDescriptorPool pool;
    VK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
    VkCommandPoolCreateInfo commandPoolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool           commandPool;
    VK(vkCreateCommandPool(device, &commandPoolInfo, nullptr, &commandPool));
    auto submit = [&](const std::function<void(VkCommandBuffer)>& record) {
        VkCommandBufferAllocateInfo info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool                 = commandPool;
        info.commandBufferCount          = 1;
        VkCommandBuffer commands;
        vkAllocateCommandBuffers(device, &info, &commands);
        VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(commands, &begin);
        record(commands);
        vkEndCommandBuffer(commands);
        VkSubmitInfo submitInfo       = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers    = &commands;
        vkQueueSubmit(queue, 1, &submitInfo, VK_NULL_HANDLE);
        vkQueueWaitIdle(queue);
    };
    submit([&](VkCommandBuffer commands) {
        VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask        = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.newLayout            = VK_IMAGE_LAYOUT_GENERAL;
        barrier.image                = image;
        barrier.subresourceRange     = viewInfo.subresourceRange;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        for (uint32_t level = 0; level < levels; level++)
        {
            const float             gray  = level / 10.0f;
            VkClearColorValue       color = {{gray, gray, gray, 1.0f}};
            VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
            vkCmdClearColorImage(commands, image, VK_IMAGE_LAYOUT_GENERAL, &color, 1, &range);
        }
    });

    auto levelsOf = [&](const char* name, const VkSamplerCreateInfo& info) {
        VkSampler sampler;
        if (vkCreateSampler(device, &info, nullptr, &sampler) != VK_SUCCESS)
            return false;
        VkDescriptorSetAllocateInfo allocateInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocateInfo.descriptorPool              = pool;
        allocateInfo.descriptorSetCount          = 1;
        allocateInfo.pSetLayouts                 = &setLayout;
        VkDescriptorSet set;
        vkAllocateDescriptorSets(device, &allocateInfo, &set);
        VkDescriptorImageInfo imageDescriptor = {sampler, view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet  write           = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet                          = set;
        write.descriptorCount                 = 1;
        write.descriptorType                  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo                      = &imageDescriptor;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        float found[2];
        for (int direction = 0; direction < 2; direction++)
        {
            // (texels for a pixel)
            const float part[2] = {(direction ? 1.0f : 4.0f) * shown / size, (direction ? 8.0f : 4.0f) * shown / size};
            submit([&](VkCommandBuffer commands) {
                VkClearValue          clear = {};
                VkRenderPassBeginInfo begin = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                begin.renderPass            = pass;
                begin.framebuffer           = framebuffer;
                begin.renderArea            = scissor;
                begin.clearValueCount       = 1;
                begin.pClearValues          = &clear;
                vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
                vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
                vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, part);
                vkCmdDraw(commands, 3, 1, 0, 0);
                vkCmdEndRenderPass(commands);
                VkBufferImageCopy copy = {};
                copy.imageSubresource  = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageExtent       = targetInfo.extent;
                vkCmdCopyImageToBuffer(commands, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
            });
            float sum = 0.0f;
            for (uint32_t i = 0; i < shown * shown; i++)
                sum += numbers[4 * i];
            found[direction] = sum / (shown * shown) / 25.5f;
        }
        std::printf("%s %.1f %.1f\n", name, found[0], found[1]);
        vkDestroySampler(device, sampler, nullptr);
        return true;
    };
    VkSamplerCreateInfo info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.minFilter = info.magFilter = VK_FILTER_LINEAR;
    info.mipmapMode                 = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.maxLod                     = VK_LOD_CLAMP_NONE;
    bool ok                         = levelsOf("repeat", info);
    VkSamplerCreateInfo other       = info;
    other.addressModeU = other.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ok                                      = levelsOf("clamp", other) && ok;
    other                                   = info;
    other.minFilter = other.magFilter = VK_FILTER_NEAREST;
    other.mipmapMode                  = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ok                                = levelsOf("nearest", other) && ok;
    other                             = info;
    other.maxLod                      = 0.25f; // what stands for OpenGL's textures without mipmaps
    ok                                = levelsOf("plain", other) && ok;
    other                             = info;
    other.mipLodBias                  = 0.5f;
    ok                                = levelsOf("bias", other) && ok;

    using Write = VkResult(VKAPI_PTR*)(VkDevice, uint32_t, const VkSamplerCreateInfo*, const void*);
    if (const auto write = reinterpret_cast<Write>(vkGetDeviceProcAddr(device, "vkWriteSamplerDescriptorsEXT")))
    {
        struct
        {
            void*  address;
            size_t size;
        } ranges[2];
        float written[2][2] = {};
        for (int i = 0; i < 2; i++)
            ranges[i] = {written[i], sizeof(written[i])};
        VkSamplerCreateInfo infos[2] = {info, info};
        infos[1].compareEnable       = VK_TRUE;
        if (write(device, 2, infos, ranges) != VK_SUCCESS)
            return 1;
        std::printf("heap %.1f %.1f\nheap-shadow %.1f %.1f\n", written[0][0], written[0][1], written[1][0], written[1][1]);
        if (infos[0].anisotropyEnable || infos[0].mipLodBias != 0.0f)
            std::printf("the game's own structure has changed\n");
    }
    return ok ? 0 : 1;
}
