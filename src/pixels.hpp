#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vulkan_include.hpp"

namespace vkPost
{
    // Bytes per pixel of the swapchain formats vkPost can draw messages into and take screenshots of, 0 for others
    uint32_t overlayBytesPerPixel(VkFormat format);

    // vkPost's colors (sRGB, 0..1), those of the logo in the README: its red, outlined in white, on a dark background
    namespace palette
    {
        constexpr float background[3] = {0.086f, 0.078f, 0.078f};
        constexpr float text[3]       = {0.969f, 0.925f, 0.929f}; // the logo's white
        constexpr float red[3]        = {0.643f, 0.118f, 0.133f}; // the logo's red, rgb(164, 30, 34)
        constexpr float lightRed[3]   = {0.910f, 0.361f, 0.369f}; // the red for text on the dark background
        constexpr float muted[3]      = {0.600f, 0.561f, 0.565f};
    } // namespace palette

    // A text box laid out with the built-in 8x8 font: one role per pixel. The box has rounded corners and a white
    // outline like the logo; the pixels outside the corners are Transparent and not drawn (see opaqueSpans).
    struct TextBox
    {
        enum Role : uint8_t
        {
            Background  = 0,
            Text        = 1,
            Accent      = 2, // a red strip behind a line: the title and the selected line
            AccentText  = 3, // red text
            Muted       = 4,
            Border      = 5,
            Transparent = 6,
        };
        uint32_t             width  = 0;
        uint32_t             height = 0;
        std::vector<uint8_t> roles; // width * height
        // where the text is: the top of each line's glyphs, the left of the first column, the size of a glyph
        std::vector<uint32_t> lineTops;
        uint32_t              textLeft  = 0;
        uint32_t              glyphSize = 8;
    };

    // Markup in the text of a box:
    //   at the start of a line: TextTitle (a red strip, like a header), TextSelected (a red strip), TextMuted (gray text)
    //   TextRed ... TextPlain: red text, until the end of the line
    //   TextArrow: the arrow of the README's headings, a triangle pointing right
    constexpr char TextTitle    = '\x01';
    constexpr char TextSelected = '\x02';
    constexpr char TextMuted    = '\x03';
    constexpr char TextRed      = '\x0E';
    constexpr char TextPlain    = '\x0F';
    constexpr char TextArrow    = '\x7F';

    // the text without markup, the arrow as ">" (for logs and tests)
    std::string plainText(const std::string& text);

    // text from outside (file names, settings of shaders, messages) with its control characters replaced by "?", so
    // that it can't contain markup
    std::string withoutMarkup(const std::string& text);

    // Lays out text (lines separated by \n, characters outside of printable ASCII and markup shown as ?) at an integer
    // scale, with padding, rounded corners and an outline. Lines longer than maxColumns are cut off with "...".
    // arrow: the README's arrow before the first line, in red.
    TextBox layoutText(const std::string& text, uint32_t scale, uint32_t maxColumns = 96, bool arrow = false);

    // The line and column of a message under a point of the image, as the overlays place its box (Vulkan and OpenGL: the
    // position, a margin of 12 times the scale, the README's arrow before the first line); scale 0 is the one the overlays
    // choose for the image's height. False if the point isn't on a line of the box.
    struct MessageHit
    {
        int line   = -1;
        int column = -1;
    };
    bool hitMessage(
        const std::string& text, uint32_t width, uint32_t height, uint32_t scale, const std::string& position, int32_t x, int32_t y, MessageHit& hit);

    // The mouse's pointer for an image of that height, an arrow whose tip is at the top left: for games that have locked the
    // mouse, where nothing else shows it
    TextBox pointerBox(uint32_t imageHeight);

    // the parts of a box to draw: rectangles in box coordinates that leave out the rounded corners
    struct BoxSpan
    {
        uint32_t x, y, width, height;
    };
    std::vector<BoxSpan> opaqueSpans(const TextBox& box);

    // Converts the box to pixels of the format, colors chosen for the color space (SDR, HDR10 PQ, scRGB).
    // Returns an empty vector for unsupported formats.
    std::vector<uint8_t> packTextBox(const TextBox& box, VkFormat format, VkColorSpaceKHR colorSpace);

    // count pixels of one sRGB color (0..1) in the format and color space
    std::vector<uint8_t> packSolid(uint32_t count, float r, float g, float b, VkFormat format, VkColorSpaceKHR colorSpace);

    // The HDR calibration's test pattern, size x size pixels for the middle of an HDR10 or scRGB swapchain image (on black):
    //   kind 1 (peak brightness): a square at nits with a grid of smaller ones at the brightest signal (10000 nits); they
    //          disappear once nits is the brightest the screen shows
    //   kind 2 (paper white): a page at nits (SDR white) with gray steps of an SDR picture (sRGB 25%, 50%, 75%) on it
    // Empty for SDR color spaces and unsupported formats.
    std::vector<uint8_t> calibrationPattern(int kind, float nits, uint32_t size, VkFormat format, VkColorSpaceKHR colorSpace);

    // Converts image data as copied from a swapchain image (tightly packed rows) to 8-bit RGB for a PNG.
    // HDR content is clipped to SDR white. Returns false for unsupported formats.
    bool convertToRgb8(const uint8_t* data, uint32_t width, uint32_t height, VkFormat format, VkColorSpaceKHR colorSpace, std::vector<uint8_t>& rgb);

    // An HDR frame (HDR10 or scRGB) as HDR10: 16 bit PQ code values in BT.2020, with the brightest pixel's light and the
    // frame's average (nits, for the content light level of the file). False for SDR frames and unsupported formats.
    bool convertToHdr10Rgb16(const uint8_t*         data,
                             uint32_t               width,
                             uint32_t               height,
                             VkFormat               format,
                             VkColorSpaceKHR        colorSpace,
                             std::vector<uint16_t>& rgb,
                             float&                 maxContentLight,
                             float&                 maxFrameAverageLight);
} // namespace vkPost
