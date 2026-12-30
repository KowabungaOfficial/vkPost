#pragma once

#include <string>
#include <vector>

#include "vulkan_include.hpp"

#include "logical_device.hpp"
#include "pixels.hpp"

namespace vkPost
{
    struct LogicalSwapchain;

    // What is drawn on top of a frame after the effects, and what is copied out of it
    struct OverlayFrame
    {
        std::string message;                             // on-screen message, empty for none
        std::string position           = "top-left";     // top-left, top-right, bottom-left, bottom-right
        uint32_t    scale              = 0;              // 0: from the image height
        bool        pointer            = false;          // the mouse's pointer, with its tip at pointerX, pointerY
        int32_t     pointerX           = 0;
        int32_t     pointerY           = 0;
        bool        split              = false;          // left half without effects, right half with effects
        float       splitAt            = 0.5f;           // where the split is, 0..1 of the width
        bool        screenshot         = false;          // copy the final image (without the message) for a screenshot
        bool        screenshotOriginal = false;          // also copy the image without effects
        VkImage     screenshotSource   = VK_NULL_HANDLE; // Auto HDR: the screenshot's image, SDR in the game's format
        int         calibration        = 0;              // the HDR calibration's pattern instead of the picture (1, 2)
        float       calibrationNits    = 0.0f;           // see calibrationPattern()
    };

    // Per-swapchain resources for the on-screen messages, the before/after split view and screenshots.
    // Everything is done with copies (no shaders), in a command buffer submitted right after the effects.
    class SwapchainOverlay
    {
    public:
        SwapchainOverlay(LogicalSwapchain* pLogicalSwapchain, bool canReadBack);
        ~SwapchainOverlay();

        // whether messages can be drawn in the swapchain's format
        bool supportsText() const
        {
            return bytesPerPixel != 0;
        }
        // whether the HDR calibration's pattern can be shown: an HDR10 or scRGB swapchain
        bool supportsCalibration() const;
        // whether screenshots can be taken: a supported format and swapchain images that can be copied from
        bool supportsScreenshots() const
        {
            return bytesPerPixel != 0 && canReadBack;
        }

        // Records the commands for imageIndex, whose previous submission must be finished. Returns VK_NULL_HANDLE if
        // there is nothing to do this frame.
        VkCommandBuffer record(uint32_t imageIndex, const OverlayFrame& frame);

        // After the submission with the screenshot copy finished: the copied pixels, tightly packed in the swapchain's format
        // (or in the game's, if screenshotIsGameFormat())
        bool readScreenshot(std::vector<uint8_t>& processed, std::vector<uint8_t>* original);

        // whether the last screenshot was taken from the SDR picture before Auto HDR's pass
        // the size of the pending screenshot (the original's is the game's, imageExtent)
        VkExtent2D screenshotExtent() const
        {
            return screenshotSize;
        }
        bool screenshotIsGameFormat() const
        {
            return screenshotFromSource;
        }

    private:
        struct HostBuffer
        {
            VkBuffer       buffer   = VK_NULL_HANDLE;
            VkDeviceMemory memory   = VK_NULL_HANDLE;
            void*          data     = nullptr;
            VkDeviceSize   size     = 0;
            bool           coherent = true;
        };

        struct TextRegion
        {
            VkDeviceSize         offset;
            uint32_t             width;
            uint32_t             height;
            int32_t              x;
            int32_t              y;
            std::vector<BoxSpan> spans; // what to copy of it: not the rounded corners
        };

        LogicalSwapchain* pLogicalSwapchain;
        LogicalDevice*    pLogicalDevice = nullptr;
        bool              canReadBack;
        uint32_t          bytesPerPixel;
        uint32_t          originalBytesPerPixel; // of the game's images (the swapchain's can be another with Auto HDR)

        VkCommandPool                commandPool = VK_NULL_HANDLE;
        std::vector<VkCommandBuffer> commandBuffers;

        // the text boxes of a frame, per image because earlier frames may still read theirs
        std::vector<HostBuffer>              textBuffers;
        std::vector<std::string>             textKeys; // what textBuffers holds
        std::vector<std::vector<TextRegion>> textRegions;

        HostBuffer dividerBuffer; // a vertical line for the split view

        // the HDR calibration's pattern, per image like the text
        std::vector<HostBuffer>  calibrationBuffers;
        std::vector<std::string> calibrationKeys;
        uint32_t                 dividerWidth = 0;

        HostBuffer screenshotBuffer;
        HostBuffer originalBuffer;
        bool       screenshotPending       = false;
        bool       originalPending         = false;
        uint32_t   screenshotBytesPerPixel = 0;      // of the pending screenshot
        VkExtent2D screenshotSize          = {0, 0}; // of the pending screenshot (the window's, or the game's)
        bool       screenshotFromSource    = false;  // it is of OverlayFrame::screenshotSource (the game's format)

        bool createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool preferCached, HostBuffer& buffer);
        void destroyHostBuffer(HostBuffer& buffer);
        void prepareText(uint32_t imageIndex, const OverlayFrame& frame, uint32_t scale);
    };
} // namespace vkPost
