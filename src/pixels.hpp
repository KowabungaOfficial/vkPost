#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vulkan_include.hpp"

namespace vkPost
{
    // Bytes per pixel of the swapchain formats vkPost can draw messages into and take screenshots of, 0 for others
    uint32_t overlayBytesPerPixel(VkFormat format);

    // A text box laid out with the built-in 8x8 font: one role per pixel
    struct TextBox
    {
        enum Role : uint8_t
        {
            Background = 0,
            Text       = 1,
            Accent     = 2,
        };
        uint32_t             width  = 0;
        uint32_t             height = 0;
        std::vector<uint8_t> roles; // width * height
    };

    // Lays out text (lines separated by \n, characters outside of printable ASCII shown as ?) at an integer scale,
    // with padding and an accent bar on the left. Lines longer than maxColumns are cut off with "...".
    TextBox layoutText(const std::string& text, uint32_t scale, uint32_t maxColumns = 96);

    // Converts the box to pixels of the format, colors chosen for the color space (SDR, HDR10 PQ, scRGB).
    // Returns an empty vector for unsupported formats.
    std::vector<uint8_t> packTextBox(const TextBox& box, VkFormat format, VkColorSpaceKHR colorSpace);

    // count pixels of one sRGB color (0..1) in the format and color space
    std::vector<uint8_t> packSolid(uint32_t count, float r, float g, float b, VkFormat format, VkColorSpaceKHR colorSpace);

    // Converts image data as copied from a swapchain image (tightly packed rows) to 8-bit RGB for a PNG.
    // HDR content is clipped to SDR white. Returns false for unsupported formats.
    bool convertToRgb8(const uint8_t* data, uint32_t width, uint32_t height, VkFormat format, VkColorSpaceKHR colorSpace, std::vector<uint8_t>& rgb);
} // namespace vkPost
