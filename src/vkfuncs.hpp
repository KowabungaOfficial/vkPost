
#ifndef VK_EXT_descriptor_heap
// (headers before 1.4.340) DXVK 3 and VKD3D-Proton write their samplers into memory with it, instead of making them
struct VkHostAddressRangeEXT;
typedef VkResult(VKAPI_PTR* PFN_vkWriteSamplerDescriptorsEXT)(VkDevice, uint32_t, const VkSamplerCreateInfo*, const VkHostAddressRangeEXT*);
#endif

#define VK_INSTANCE_FUNCS \
    FORVKFUNC(CreateWaylandSurfaceKHR) \
    FORVKFUNC(CreateXcbSurfaceKHR) \
    FORVKFUNC(CreateXlibSurfaceKHR) \
    FORVKFUNC(DestroyInstance) \
    FORVKFUNC(DestroySurfaceKHR) \
    FORVKFUNC(EnumerateDeviceExtensionProperties) \
    FORVKFUNC(GetInstanceProcAddr) \
    FORVKFUNC(GetPhysicalDeviceFeatures) \
    FORVKFUNC(GetPhysicalDeviceFormatProperties) \
    FORVKFUNC(GetPhysicalDeviceMemoryProperties) \
    FORVKFUNC(GetPhysicalDeviceQueueFamilyProperties) \
    FORVKFUNC(GetPhysicalDeviceProperties) \
    FORVKFUNC(GetPhysicalDeviceSurfaceCapabilitiesKHR) \
    FORVKFUNC(GetPhysicalDeviceSurfaceCapabilities2KHR) \
    FORVKFUNC(GetPhysicalDeviceSurfaceFormatsKHR)

// functions that older Vulkan headers don't have (Debian 12, Ubuntu 22.04)
#ifdef VK_EXT_mesh_shader
#define VKPOST_MESH_SHADER_FUNCS \
    FORVKFUNC(CmdDrawMeshTasksEXT) \
    FORVKFUNC(CmdDrawMeshTasksIndirectEXT) \
    FORVKFUNC(CmdDrawMeshTasksIndirectCountEXT)
#else
#define VKPOST_MESH_SHADER_FUNCS
#endif
#ifdef VK_KHR_dynamic_rendering_local_read
#define VKPOST_LOCAL_READ_FUNCS \
    FORVKFUNC(CmdSetRenderingAttachmentLocationsKHR) \
    FORVKFUNC(CmdSetRenderingInputAttachmentIndicesKHR)
#else
#define VKPOST_LOCAL_READ_FUNCS
#endif
#ifdef VK_VERSION_1_4
#define VKPOST_NEWER_DEVICE_FUNCS \
    VKPOST_MESH_SHADER_FUNCS \
    VKPOST_LOCAL_READ_FUNCS \
    FORVKFUNC(CmdSetRenderingAttachmentLocations) \
    FORVKFUNC(CmdSetRenderingInputAttachmentIndices)
#else
#define VKPOST_NEWER_DEVICE_FUNCS VKPOST_MESH_SHADER_FUNCS VKPOST_LOCAL_READ_FUNCS
#endif

#define VK_DEVICE_FUNCS \
    FORVKFUNC(AllocateCommandBuffers) \
    FORVKFUNC(AllocateDescriptorSets) \
    FORVKFUNC(AcquireNextImageKHR) \
    FORVKFUNC(AcquireNextImage2KHR) \
    FORVKFUNC(AllocateMemory) \
    FORVKFUNC(BeginCommandBuffer) \
    FORVKFUNC(BindBufferMemory) \
    FORVKFUNC(BindImageMemory) \
    FORVKFUNC(CmdBeginRenderPass) \
    FORVKFUNC(CmdBeginRenderPass2) \
    FORVKFUNC(CmdBeginRenderPass2KHR) \
    FORVKFUNC(CmdBeginRendering) \
    FORVKFUNC(CmdBeginRenderingKHR) \
    FORVKFUNC(CmdBindDescriptorSets) \
    FORVKFUNC(CmdBindPipeline) \
    FORVKFUNC(CmdBlitImage) \
    FORVKFUNC(CmdClearAttachments) \
    FORVKFUNC(CmdClearColorImage) \
    FORVKFUNC(CmdClearDepthStencilImage) \
    FORVKFUNC(CmdCopyBufferToImage) \
    FORVKFUNC(CmdCopyImage) \
    FORVKFUNC(CmdCopyImageToBuffer) \
    FORVKFUNC(CmdDispatch) \
    FORVKFUNC(CmdDraw) \
    FORVKFUNC(CmdDrawIndexed) \
    FORVKFUNC(CmdDrawIndexedIndirect) \
    FORVKFUNC(CmdDrawIndexedIndirectCount) \
    FORVKFUNC(CmdDrawIndexedIndirectCountAMD) \
    FORVKFUNC(CmdDrawIndexedIndirectCountKHR) \
    FORVKFUNC(CmdDrawIndirect) \
    FORVKFUNC(CmdDrawIndirectCount) \
    FORVKFUNC(CmdDrawIndirectCountAMD) \
    FORVKFUNC(CmdDrawIndirectCountKHR) \
    FORVKFUNC(CmdDrawMultiEXT) \
    FORVKFUNC(CmdDrawMultiIndexedEXT) \
    FORVKFUNC(CmdBeginConditionalRenderingEXT) \
    FORVKFUNC(CmdEndConditionalRenderingEXT) \
    FORVKFUNC(CmdBeginQuery) \
    FORVKFUNC(CmdEndQuery) \
    FORVKFUNC(CmdBeginQueryIndexedEXT) \
    FORVKFUNC(CmdEndQueryIndexedEXT) \
    FORVKFUNC(CmdBeginTransformFeedbackEXT) \
    FORVKFUNC(CmdEndTransformFeedbackEXT) \
    FORVKFUNC(CmdEndRendering) \
    FORVKFUNC(CmdEndRenderingKHR) \
    VKPOST_NEWER_DEVICE_FUNCS \
    FORVKFUNC(CmdEndRenderPass) \
    FORVKFUNC(CmdEndRenderPass2) \
    FORVKFUNC(CmdEndRenderPass2KHR) \
    FORVKFUNC(CmdExecuteCommands) \
    FORVKFUNC(CmdPipelineBarrier) \
    FORVKFUNC(CmdPipelineBarrier2) \
    FORVKFUNC(CmdPipelineBarrier2KHR) \
    FORVKFUNC(CmdResetQueryPool) \
    FORVKFUNC(CmdWriteTimestamp) \
    FORVKFUNC(CreateQueryPool) \
    FORVKFUNC(DestroyQueryPool) \
    FORVKFUNC(GetQueryPoolResults) \
    FORVKFUNC(CreateBuffer) \
    FORVKFUNC(CreateCommandPool) \
    FORVKFUNC(CreateComputePipelines) \
    FORVKFUNC(CreateDescriptorPool) \
    FORVKFUNC(CreateDescriptorSetLayout) \
    FORVKFUNC(CreateFence) \
    FORVKFUNC(CreateFramebuffer) \
    FORVKFUNC(CreateGraphicsPipelines) \
    FORVKFUNC(CreateImage) \
    FORVKFUNC(CreateImageView) \
    FORVKFUNC(CreatePipelineCache) \
    FORVKFUNC(CreatePipelineLayout) \
    FORVKFUNC(CreateRenderPass) \
    FORVKFUNC(CreateRenderPass2) \
    FORVKFUNC(CreateRenderPass2KHR) \
    FORVKFUNC(CreateSampler) \
    FORVKFUNC(CreateSemaphore) \
    FORVKFUNC(CreateShaderModule) \
    FORVKFUNC(CreateSwapchainKHR) \
    FORVKFUNC(SetHdrMetadataEXT) \
    FORVKFUNC(DestroyBuffer) \
    FORVKFUNC(DestroyCommandPool) \
    FORVKFUNC(DestroyDescriptorPool) \
    FORVKFUNC(DestroyDescriptorSetLayout) \
    FORVKFUNC(DestroyDevice) \
    FORVKFUNC(DestroyFence) \
    FORVKFUNC(DestroyFramebuffer) \
    FORVKFUNC(DestroyImage) \
    FORVKFUNC(DestroyImageView) \
    FORVKFUNC(DestroyPipeline) \
    FORVKFUNC(DestroyPipelineCache) \
    FORVKFUNC(DestroyPipelineLayout) \
    FORVKFUNC(DestroyRenderPass) \
    FORVKFUNC(DestroySampler) \
    FORVKFUNC(DestroySemaphore) \
    FORVKFUNC(DestroyShaderModule) \
    FORVKFUNC(DestroySwapchainKHR) \
    FORVKFUNC(EndCommandBuffer) \
    FORVKFUNC(FreeCommandBuffers) \
    FORVKFUNC(FreeMemory) \
    FORVKFUNC(GetBufferMemoryRequirements) \
    FORVKFUNC(GetDeviceProcAddr) \
    FORVKFUNC(GetDeviceQueue) \
    FORVKFUNC(GetPipelineCacheData) \
    FORVKFUNC(GetDeviceQueue2) \
    FORVKFUNC(GetDeviceImageMemoryRequirements) \
    FORVKFUNC(GetDeviceImageMemoryRequirementsKHR) \
    FORVKFUNC(GetImageMemoryRequirements) \
    FORVKFUNC(GetSwapchainImagesKHR) \
    FORVKFUNC(InvalidateMappedMemoryRanges) \
    FORVKFUNC(MapMemory) \
    FORVKFUNC(QueuePresentKHR) \
    FORVKFUNC(QueueSubmit) \
    FORVKFUNC(QueueSubmit2) \
    FORVKFUNC(QueueSubmit2KHR) \
    FORVKFUNC(QueueWaitIdle) \
    FORVKFUNC(ResetCommandBuffer) \
    FORVKFUNC(ResetFences) \
    FORVKFUNC(UnmapMemory) \
    FORVKFUNC(UpdateDescriptorSets) \
    FORVKFUNC(WriteSamplerDescriptorsEXT) \
    FORVKFUNC(WaitForFences)
