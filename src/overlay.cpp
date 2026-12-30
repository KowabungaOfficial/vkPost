#include "overlay.hpp"

#include <algorithm>
#include <cstring>

#include "command_buffer.hpp"
#include "logical_swapchain.hpp"
#include "logger.hpp"
#include "pixels.hpp"
#include "util.hpp"

namespace vkPost
{
    namespace
    {
        VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
        {
            return (value + alignment - 1) / alignment * alignment;
        }

        // A conservative barrier: everything before (the effects, the application's rendering) to the transfers of the
        // overlay, or the overlay's transfers to presentation. The overlay is only active on demand, so simple is better.
        // force: a barrier even without a layout change, between two transfers that write the same image
        void transition(LogicalDevice*  pLogicalDevice,
                        VkCommandBuffer commandBuffer,
                        VkImage         image,
                        VkImageLayout&  layout,
                        VkImageLayout   newLayout,
                        bool            force = false)
        {
            if (layout == newLayout && !force)
                return;

            VkImageMemoryBarrier barrier = {};
            barrier.sType                = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask        = VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask =
                newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_ACCESS_MEMORY_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.oldLayout                       = layout;
            barrier.newLayout                       = newLayout;
            barrier.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                           = image;
            barrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel   = 0;
            barrier.subresourceRange.levelCount     = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount     = 1;

            pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                                   VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                                   newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
                                                                                                : VK_PIPELINE_STAGE_TRANSFER_BIT,
                                                   0,
                                                   0,
                                                   nullptr,
                                                   0,
                                                   nullptr,
                                                   1,
                                                   &barrier);
            layout = newLayout;
        }

        int32_t findMemoryType(LogicalDevice* pLogicalDevice, uint32_t typeBits, VkMemoryPropertyFlags properties)
        {
            VkPhysicalDeviceMemoryProperties memoryProperties;
            pLogicalDevice->vki.GetPhysicalDeviceMemoryProperties(pLogicalDevice->physicalDevice, &memoryProperties);
            for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; i++)
            {
                if ((typeBits & (1u << i)) && (memoryProperties.memoryTypes[i].propertyFlags & properties) == properties)
                {
                    return int32_t(i);
                }
            }
            return -1;
        }
    } // namespace

    SwapchainOverlay::SwapchainOverlay(LogicalSwapchain* pLogicalSwapchain, bool canReadBack) :
        pLogicalSwapchain(pLogicalSwapchain), pLogicalDevice(pLogicalSwapchain->pLogicalDevice), canReadBack(canReadBack)
    {
        // the swapchain's own format (Auto HDR's HDR one), and the game's for the original image of screenshots
        bytesPerPixel         = overlayBytesPerPixel(pLogicalSwapchain->outputFormat);
        originalBytesPerPixel = overlayBytesPerPixel(pLogicalSwapchain->format);

        // a pool of its own: these command buffers are recorded again every frame and need to be reset individually
        VkCommandPoolCreateInfo poolInfo = {};
        poolInfo.sType                   = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags                   = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        poolInfo.queueFamilyIndex        = pLogicalDevice->queueFamilyIndex;
        VkResult result                  = pLogicalDevice->vkd.CreateCommandPool(pLogicalDevice->device, &poolInfo, nullptr, &commandPool);
        ASSERT_VULKAN(result);

        const uint32_t imageCount = pLogicalSwapchain->imageCount;
        commandBuffers.resize(imageCount, VK_NULL_HANDLE);
        if (result == VK_SUCCESS && imageCount)
        {
            VkCommandBufferAllocateInfo allocInfo = {};
            allocInfo.sType                       = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocInfo.commandPool                 = commandPool;
            allocInfo.level                       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount          = imageCount;
            result = pLogicalDevice->vkd.AllocateCommandBuffers(pLogicalDevice->device, &allocInfo, commandBuffers.data());
            ASSERT_VULKAN(result);
            for (auto commandBuffer : commandBuffers)
            {
                initializeDispatchTable(commandBuffer, pLogicalDevice->device);
            }
        }

        textBuffers.resize(imageCount);
        textKeys.resize(imageCount);
        textRegions.resize(imageCount);
        calibrationBuffers.resize(imageCount);
        calibrationKeys.resize(imageCount);
    }

    bool SwapchainOverlay::supportsCalibration() const
    {
        const VkColorSpaceKHR space = pLogicalSwapchain->outputColorSpace;
        return bytesPerPixel != 0 && (space == VK_COLOR_SPACE_HDR10_ST2084_EXT || space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
    }

    SwapchainOverlay::~SwapchainOverlay()
    {
        // the owner waits for all submissions before destroying the overlay
        for (auto& buffer : textBuffers)
        {
            destroyHostBuffer(buffer);
        }
        for (auto& buffer : calibrationBuffers)
        {
            destroyHostBuffer(buffer);
        }
        destroyHostBuffer(dividerBuffer);
        destroyHostBuffer(screenshotBuffer);
        destroyHostBuffer(originalBuffer);
        if (commandPool != VK_NULL_HANDLE)
        {
            // frees the command buffers too
            pLogicalDevice->vkd.DestroyCommandPool(pLogicalDevice->device, commandPool, nullptr);
        }
    }

    bool SwapchainOverlay::createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool preferCached, HostBuffer& buffer)
    {
        destroyHostBuffer(buffer);

        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType              = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size               = size;
        bufferInfo.usage              = usage;
        bufferInfo.sharingMode        = VK_SHARING_MODE_EXCLUSIVE;
        VkResult result               = pLogicalDevice->vkd.CreateBuffer(pLogicalDevice->device, &bufferInfo, nullptr, &buffer.buffer);
        if (result != VK_SUCCESS)
        {
            Logger::err("could not create a buffer of " + std::to_string(size) + " bytes: " + std::to_string(result));
            buffer.buffer = VK_NULL_HANDLE;
            return false;
        }

        VkMemoryRequirements requirements;
        pLogicalDevice->vkd.GetBufferMemoryRequirements(pLogicalDevice->device, buffer.buffer, &requirements);

        // reading back from uncached memory is slow, prefer cached memory for screenshots
        int32_t type = -1;
        if (preferCached)
        {
            type            = findMemoryType(pLogicalDevice,
                                  requirements.memoryTypeBits,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            buffer.coherent = true;
            if (type < 0)
            {
                type = findMemoryType(
                    pLogicalDevice, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
                buffer.coherent = false;
            }
        }
        if (type < 0)
        {
            type = findMemoryType(
                pLogicalDevice, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            buffer.coherent = true;
        }
        if (type < 0)
        {
            Logger::err("no host visible memory for a buffer");
            destroyHostBuffer(buffer);
            return false;
        }

        VkMemoryAllocateInfo allocInfo = {};
        allocInfo.sType                = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize       = requirements.size;
        allocInfo.memoryTypeIndex      = uint32_t(type);
        result                         = pLogicalDevice->vkd.AllocateMemory(pLogicalDevice->device, &allocInfo, nullptr, &buffer.memory);
        if (result != VK_SUCCESS)
        {
            Logger::err("could not allocate " + std::to_string(requirements.size) + " bytes: " + std::to_string(result));
            buffer.memory = VK_NULL_HANDLE;
            destroyHostBuffer(buffer);
            return false;
        }
        result = pLogicalDevice->vkd.BindBufferMemory(pLogicalDevice->device, buffer.buffer, buffer.memory, 0);
        if (result == VK_SUCCESS)
        {
            result = pLogicalDevice->vkd.MapMemory(pLogicalDevice->device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &buffer.data);
        }
        if (result != VK_SUCCESS)
        {
            Logger::err("could not map a buffer: " + std::to_string(result));
            destroyHostBuffer(buffer);
            return false;
        }
        buffer.size = size;
        return true;
    }

    void SwapchainOverlay::destroyHostBuffer(HostBuffer& buffer)
    {
        if (buffer.memory != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, buffer.memory, nullptr); // unmaps too
        }
        if (buffer.buffer != VK_NULL_HANDLE)
        {
            pLogicalDevice->vkd.DestroyBuffer(pLogicalDevice->device, buffer.buffer, nullptr);
        }
        buffer = HostBuffer();
    }

    void SwapchainOverlay::prepareText(uint32_t imageIndex, const OverlayFrame& frame, uint32_t scale)
    {
        const VkExtent2D extent = pLogicalSwapchain->outputExtent;
        const int32_t    margin = int32_t(12 * scale);

        std::string key = frame.message + '\x01' + frame.position + '\x01' + std::to_string(scale) + '\x01'
                          + (frame.split ? std::to_string(frame.splitAt) : std::string("-")) + (frame.pointer ? "\x01pointer" : "");
        if (textKeys[imageIndex] == key)
        {
            // the buffer of this image already holds these boxes; the pointer (the last one) moves
            if (frame.pointer && !textRegions[imageIndex].empty())
            {
                textRegions[imageIndex].back().x = frame.pointerX;
                textRegions[imageIndex].back().y = frame.pointerY;
            }
            return;
        }

        struct Box
        {
            TextBox box;
            int32_t x, y;
        };
        std::vector<Box> boxes;

        // keep the message within the window: at most as many columns as fit
        const uint32_t maxColumns = std::max<uint32_t>(4, (extent.width > uint32_t(2 * margin) ? extent.width - 2 * margin : 0) / (8 * scale));
        if (!frame.message.empty())
        {
            Box b;
            b.box       = layoutText(frame.message, scale, std::min<uint32_t>(maxColumns, 96), true);
            bool right  = frame.position.find("right") != std::string::npos;
            bool bottom = frame.position.find("bottom") != std::string::npos;
            b.x         = right ? int32_t(extent.width) - int32_t(b.box.width) - margin : margin;
            b.y         = bottom ? int32_t(extent.height) - int32_t(b.box.height) - margin : margin;
            boxes.push_back(std::move(b));
        }
        if (frame.split)
        {
            int32_t splitX = int32_t(frame.splitAt * extent.width);
            Box     left;
            left.box = layoutText("original", scale);
            left.x   = splitX - int32_t(left.box.width) - margin;
            left.y   = int32_t(extent.height) - int32_t(left.box.height) - margin;
            boxes.push_back(std::move(left));
            Box right;
            right.box = layoutText(std::string(1, TextTitle) + "vkPost", scale);
            right.x   = splitX + margin;
            right.y   = int32_t(extent.height) - int32_t(right.box.height) - margin;
            boxes.push_back(std::move(right));
        }
        if (frame.pointer)
        {
            Box pointer;
            pointer.box = pointerBox(extent.height);
            pointer.x   = frame.pointerX;
            pointer.y   = frame.pointerY;
            boxes.push_back(std::move(pointer));
        }

        VkDeviceSize            total = 0;
        std::vector<TextRegion> regions;
        for (auto& b : boxes)
        {
            TextRegion region;
            region.offset = total;
            region.width  = b.box.width;
            region.height = b.box.height;
            region.x      = b.x;
            region.y      = b.y;
            region.spans  = opaqueSpans(b.box);
            regions.push_back(region);
            total = alignUp(total + VkDeviceSize(b.box.width) * b.box.height * bytesPerPixel, 16);
        }

        HostBuffer& buffer = textBuffers[imageIndex];
        if (total > buffer.size)
        {
            if (!createHostBuffer(std::max<VkDeviceSize>(total, 64 * 1024), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, buffer))
            {
                textRegions[imageIndex].clear();
                textKeys[imageIndex].clear();
                return;
            }
        }
        for (size_t i = 0; i < boxes.size(); i++)
        {
            std::vector<uint8_t> pixels = packTextBox(boxes[i].box, pLogicalSwapchain->outputFormat, pLogicalSwapchain->outputColorSpace);
            std::memcpy(static_cast<uint8_t*>(buffer.data) + regions[i].offset, pixels.data(), pixels.size());
        }
        // host writes to coherent memory are visible to the queue submission that follows
        textRegions[imageIndex] = regions;
        textKeys[imageIndex]    = key;
    }

    VkCommandBuffer SwapchainOverlay::record(uint32_t imageIndex, const OverlayFrame& frame)
    {
        if (imageIndex >= commandBuffers.size() || commandBuffers[imageIndex] == VK_NULL_HANDLE || bytesPerPixel == 0)
        {
            return VK_NULL_HANDLE;
        }

        const bool screenshot  = frame.screenshot && canReadBack;
        const bool calibration = frame.calibration != 0 && supportsCalibration();
        if (frame.message.empty() && !frame.split && !frame.pointer && !screenshot && !calibration)
        {
            return VK_NULL_HANDLE;
        }

        // the swapchain's size, larger than the game's with upscaling
        const VkExtent2D extent     = pLogicalSwapchain->outputExtent;
        const VkExtent2D gameExtent = pLogicalSwapchain->imageExtent;
        VkImage          swapImage  = pLogicalSwapchain->images[imageIndex];
        VkImage          fakeImage  = pLogicalSwapchain->fakeImages[imageIndex];
        const uint32_t   scale      = frame.scale ? frame.scale : std::max(1u, (extent.height + 270) / 540);
        // the screenshot's image: the swapchain image, or with Auto HDR the SDR one before its pass
        const VkImage shotImage =
            screenshot && frame.screenshotSource != VK_NULL_HANDLE && originalBytesPerPixel ? frame.screenshotSource : swapImage;
        const uint32_t     shotBytes  = shotImage == swapImage ? bytesPerPixel : originalBytesPerPixel;
        const VkExtent2D   shotExtent = shotImage == swapImage ? extent : gameExtent;
        const VkDeviceSize shotSize   = VkDeviceSize(shotExtent.width) * shotExtent.height * shotBytes;

        if (!frame.message.empty() || frame.split || frame.pointer)
        {
            prepareText(imageIndex, frame, scale);
        }

        if (frame.split && dividerBuffer.buffer == VK_NULL_HANDLE && dividerWidth == 0)
        {
            // created once: earlier frames may still read it, so it is never replaced
            // red with a white edge on both sides, like the logo's outlined shapes
            const uint32_t scaleOf      = std::max(1u, (extent.height + 270) / 540);
            dividerWidth                = scaleOf + 2;
            const VkColorSpaceKHR space = pLogicalSwapchain->outputColorSpace;
            std::vector<uint8_t>  row;
            for (uint32_t x = 0; x < dividerWidth; x++)
            {
                const float*         color = x == 0 || x + 1 == dividerWidth ? palette::text : palette::red;
                std::vector<uint8_t> pixel = packSolid(1, color[0], color[1], color[2], pLogicalSwapchain->outputFormat, space);
                row.insert(row.end(), pixel.begin(), pixel.end());
            }
            std::vector<uint8_t> pixels;
            pixels.reserve(row.size() * extent.height);
            for (uint32_t y = 0; y < extent.height; y++)
                pixels.insert(pixels.end(), row.begin(), row.end());
            if (!pixels.empty() && createHostBuffer(pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, dividerBuffer))
            {
                std::memcpy(dividerBuffer.data, pixels.data(), pixels.size());
            }
        }

        if (screenshot)
        {
            if (screenshotBuffer.size < shotSize && !createHostBuffer(shotSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, screenshotBuffer))
            {
                return VK_NULL_HANDLE;
            }
            const VkDeviceSize originalSize = VkDeviceSize(gameExtent.width) * gameExtent.height * originalBytesPerPixel;
            if (frame.screenshotOriginal && originalBuffer.size < originalSize
                && !createHostBuffer(originalSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, originalBuffer))
            {
                return VK_NULL_HANDLE;
            }
        }

        VkCommandBuffer commandBuffer = commandBuffers[imageIndex];
        VkResult        result        = pLogicalDevice->vkd.ResetCommandBuffer(commandBuffer, 0);
        ASSERT_VULKAN(result);

        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result                             = pLogicalDevice->vkd.BeginCommandBuffer(commandBuffer, &beginInfo);
        ASSERT_VULKAN(result);

        VkImageLayout swapLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkImageLayout fakeLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkImageLayout shotLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; // of an Auto HDR screenshot's own image
        // the layout of the image the screenshot is copied from
        VkImageLayout& sourceLayout = shotImage == swapImage ? swapLayout : shotImage == fakeImage ? fakeLayout : shotLayout;

        VkImageSubresourceLayers subresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

        // the HDR calibration: black with the pattern in the middle, instead of the picture
        if (calibration)
        {
            const uint32_t    size   = std::max(1u, std::min(extent.width, extent.height) / 3);
            const std::string key    = std::to_string(frame.calibration) + " " + std::to_string(frame.calibrationNits) + " " + std::to_string(size);
            HostBuffer&       buffer = calibrationBuffers[imageIndex];
            if (calibrationKeys[imageIndex] != key)
            {
                std::vector<uint8_t> pixels = calibrationPattern(
                    frame.calibration, frame.calibrationNits, size, pLogicalSwapchain->outputFormat, pLogicalSwapchain->outputColorSpace);
                if (!pixels.empty()
                    && (buffer.size >= pixels.size() || createHostBuffer(pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, buffer)))
                {
                    std::memcpy(buffer.data, pixels.data(), pixels.size());
                    calibrationKeys[imageIndex] = key;
                }
                else
                {
                    calibrationKeys[imageIndex].clear();
                }
            }
            transition(pLogicalDevice, commandBuffer, swapImage, swapLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearColorValue black       = {};
            black.float32[3]              = 1.0f;
            VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            pLogicalDevice->vkd.CmdClearColorImage(commandBuffer, swapImage, swapLayout, &black, 1, &range);
            if (!calibrationKeys[imageIndex].empty())
            {
                transition(pLogicalDevice, commandBuffer, swapImage, swapLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
                VkBufferImageCopy copy = {};
                copy.bufferRowLength   = size;
                copy.bufferImageHeight = size;
                copy.imageSubresource  = subresource;
                copy.imageOffset       = {int32_t((extent.width - size) / 2), int32_t((extent.height - size) / 2), 0};
                copy.imageExtent       = {size, size, 1};
                pLogicalDevice->vkd.CmdCopyBufferToImage(commandBuffer, buffer.buffer, swapImage, swapLayout, 1, &copy);
            }
        }

        // before/after: the left part comes from the image the application rendered, without effects
        if (frame.split)
        {
            uint32_t splitX = std::min(extent.width, uint32_t(std::clamp(frame.splitAt, 0.0f, 1.0f) * extent.width));
            transition(pLogicalDevice, commandBuffer, fakeImage, fakeLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            transition(pLogicalDevice, commandBuffer, swapImage, swapLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            // with Auto HDR its pass drew the left part (the images have other formats)
            if (splitX > 0 && !pLogicalSwapchain->autoHdr && !pLogicalSwapchain->upscaled)
            {
                VkImageCopy copy    = {};
                copy.srcSubresource = subresource;
                copy.dstSubresource = subresource;
                copy.extent         = {splitX, extent.height, 1};
                pLogicalDevice->vkd.CmdCopyImage(commandBuffer, fakeImage, fakeLayout, swapImage, swapLayout, 1, &copy);
            }
            else if (splitX > 0 && !pLogicalSwapchain->autoHdr)
            {
                // upscaled: the game's picture stretched to the window, plain bilinear (the original without the upscaler)
                const uint32_t gameSplitX = std::max(1u, uint32_t(uint64_t(splitX) * gameExtent.width / extent.width));
                VkImageBlit    blit       = {};
                blit.srcSubresource       = subresource;
                blit.dstSubresource       = subresource;
                blit.srcOffsets[1]        = {int32_t(gameSplitX), int32_t(gameExtent.height), 1};
                blit.dstOffsets[1]        = {int32_t(splitX), int32_t(extent.height), 1};
                pLogicalDevice->vkd.CmdBlitImage(commandBuffer, fakeImage, fakeLayout, swapImage, swapLayout, 1, &blit, VK_FILTER_LINEAR);
            }
            if (dividerBuffer.buffer != VK_NULL_HANDLE && extent.width >= dividerWidth)
            {
                // the divider overlaps the copy
                transition(pLogicalDevice, commandBuffer, swapImage, swapLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, splitX > 0);
                VkBufferImageCopy copy = {};
                copy.bufferRowLength   = dividerWidth;
                copy.bufferImageHeight = extent.height;
                copy.imageSubresource  = subresource;
                int32_t dividerX       = std::clamp(int32_t(splitX) - int32_t(dividerWidth / 2), 0, int32_t(extent.width - dividerWidth));
                copy.imageOffset       = {dividerX, 0, 0};
                copy.imageExtent       = {dividerWidth, extent.height, 1};
                pLogicalDevice->vkd.CmdCopyBufferToImage(commandBuffer, dividerBuffer.buffer, swapImage, swapLayout, 1, &copy);
            }
        }

        // screenshots are taken before the message is drawn
        if (screenshot)
        {
            VkBufferImageCopy copy = {};
            copy.imageSubresource  = subresource;
            copy.imageExtent       = {shotExtent.width, shotExtent.height, 1};
            screenshotSize         = shotExtent;

            transition(pLogicalDevice, commandBuffer, shotImage, sourceLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            pLogicalDevice->vkd.CmdCopyImageToBuffer(commandBuffer, shotImage, sourceLayout, screenshotBuffer.buffer, 1, &copy);
            screenshotPending       = true;
            screenshotBytesPerPixel = shotBytes;
            screenshotFromSource    = shotImage != swapImage;

            if (frame.screenshotOriginal)
            {
                transition(pLogicalDevice, commandBuffer, fakeImage, fakeLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                copy.imageExtent = {gameExtent.width, gameExtent.height, 1};
                pLogicalDevice->vkd.CmdCopyImageToBuffer(commandBuffer, fakeImage, fakeLayout, originalBuffer.buffer, 1, &copy);
                originalPending = true;
            }

            VkMemoryBarrier hostBarrier = {};
            hostBarrier.sType           = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            hostBarrier.srcAccessMask   = VK_ACCESS_TRANSFER_WRITE_BIT;
            hostBarrier.dstAccessMask   = VK_ACCESS_HOST_READ_BIT;
            pLogicalDevice->vkd.CmdPipelineBarrier(
                commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hostBarrier, 0, nullptr, 0, nullptr);
        }

        // the message and the split view labels
        const HostBuffer& textBuffer = textBuffers[imageIndex];
        if ((!frame.message.empty() || frame.split || frame.pointer) && textBuffer.buffer != VK_NULL_HANDLE && !textRegions[imageIndex].empty())
        {
            std::vector<VkBufferImageCopy> copies;
            for (const auto& region : textRegions[imageIndex])
            {
                for (const BoxSpan& span : region.spans)
                {
                    // clip the part to the image, a window can be smaller than the message
                    const int32_t sx = region.x + int32_t(span.x), sy = region.y + int32_t(span.y);
                    int32_t       x0 = std::max(sx, 0), y0 = std::max(sy, 0);
                    int32_t       x1 = std::min(sx + int32_t(span.width), int32_t(extent.width));
                    int32_t       y1 = std::min(sy + int32_t(span.height), int32_t(extent.height));
                    if (x1 <= x0 || y1 <= y0)
                        continue;
                    VkBufferImageCopy copy = {};
                    copy.bufferOffset      = region.offset + (VkDeviceSize(y0 - region.y) * region.width + (x0 - region.x)) * bytesPerPixel;
                    copy.bufferRowLength   = region.width;
                    copy.bufferImageHeight = region.height;
                    copy.imageSubresource  = subresource;
                    copy.imageOffset       = {x0, y0, 0};
                    copy.imageExtent       = {uint32_t(x1 - x0), uint32_t(y1 - y0), 1};
                    copies.push_back(copy);
                }
            }
            if (!copies.empty())
            {
                // after the split view's copies the image is already a transfer destination, but they must finish first
                transition(pLogicalDevice, commandBuffer, swapImage, swapLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, frame.split);
                pLogicalDevice->vkd.CmdCopyBufferToImage(
                    commandBuffer, textBuffer.buffer, swapImage, swapLayout, uint32_t(copies.size()), copies.data());
            }
        }

        transition(pLogicalDevice, commandBuffer, fakeImage, fakeLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        transition(pLogicalDevice, commandBuffer, swapImage, swapLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        transition(pLogicalDevice, commandBuffer, shotImage, shotLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

        result = pLogicalDevice->vkd.EndCommandBuffer(commandBuffer);
        ASSERT_VULKAN(result);
        return result == VK_SUCCESS ? commandBuffer : VK_NULL_HANDLE;
    }

    bool SwapchainOverlay::readScreenshot(std::vector<uint8_t>& processed, std::vector<uint8_t>* original)
    {
        if (!screenshotPending)
        {
            return false;
        }
        const VkExtent2D   extent    = pLogicalSwapchain->imageExtent; // the original's, the game's size
        const VkDeviceSize imageSize = VkDeviceSize(screenshotSize.width) * screenshotSize.height * screenshotBytesPerPixel;

        auto read = [&](HostBuffer& buffer, std::vector<uint8_t>& out, VkDeviceSize size) {
            if (!buffer.coherent)
            {
                VkMappedMemoryRange range = {};
                range.sType               = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                range.memory              = buffer.memory;
                range.offset              = 0;
                range.size                = VK_WHOLE_SIZE;
                pLogicalDevice->vkd.InvalidateMappedMemoryRanges(pLogicalDevice->device, 1, &range);
            }
            out.resize(size);
            std::memcpy(out.data(), buffer.data, size);
        };

        read(screenshotBuffer, processed, imageSize);
        if (original && originalPending)
        {
            read(originalBuffer, *original, VkDeviceSize(extent.width) * extent.height * originalBytesPerPixel);
        }
        screenshotPending = false;
        originalPending   = false;
        return true;
    }
} // namespace vkPost
