#include "pixels.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "font8x8.hpp"

namespace vkPost
{
    namespace
    {
        enum class Layout
        {
            Unsupported,
            BGRA8,
            RGBA8,
            A2B10G10R10, // R in the low bits
            A2R10G10B10, // B in the low bits
            RGBA16F,
        };

        Layout getLayout(VkFormat format)
        {
            switch (format)
            {
                case VK_FORMAT_B8G8R8A8_UNORM:
                case VK_FORMAT_B8G8R8A8_SRGB: return Layout::BGRA8;
                case VK_FORMAT_R8G8B8A8_UNORM:
                case VK_FORMAT_R8G8B8A8_SRGB:
                case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
                case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return Layout::RGBA8; // little endian: R is the lowest byte
                case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return Layout::A2B10G10R10;
                case VK_FORMAT_A2R10G10B10_UNORM_PACK32: return Layout::A2R10G10B10;
                case VK_FORMAT_R16G16B16A16_SFLOAT: return Layout::RGBA16F;
                default: return Layout::Unsupported;
            }
        }

        float srgbToLinear(float c)
        {
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }

        float linearToSrgb(float c)
        {
            c = std::clamp(c, 0.0f, 1.0f);
            return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        }

        // SMPTE ST 2084 (PQ), nits to the encoded value and back
        float pqEncode(float nits)
        {
            const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
            float       y = std::pow(std::clamp(nits / 10000.0f, 0.0f, 1.0f), m1);
            return std::pow((c1 + c2 * y) / (1.0f + c3 * y), m2);
        }

        float pqDecode(float value)
        {
            const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
            float       p = std::pow(std::clamp(value, 0.0f, 1.0f), 1.0f / m2);
            return 10000.0f * std::pow(std::max(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
        }

        const float hdrWhiteNits = 203.0f; // ITU-R BT.2408 reference white

        // the value to store for an sRGB color component in the color space of the swapchain
        float encode(float srgb, VkColorSpaceKHR colorSpace)
        {
            switch (colorSpace)
            {
                case VK_COLOR_SPACE_HDR10_ST2084_EXT: return pqEncode(srgbToLinear(srgb) * hdrWhiteNits);
                case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT: return srgbToLinear(srgb) * (hdrWhiteNits / 80.0f);
                default: return srgb;
            }
        }

        // the sRGB value (0..1) of a stored component
        float decode(float value, VkColorSpaceKHR colorSpace)
        {
            switch (colorSpace)
            {
                case VK_COLOR_SPACE_HDR10_ST2084_EXT: return linearToSrgb(pqDecode(value) / hdrWhiteNits);
                case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT: return linearToSrgb(value / (hdrWhiteNits / 80.0f));
                default: return std::clamp(value, 0.0f, 1.0f);
            }
        }

        uint16_t floatToHalf(float value)
        {
            uint32_t bits;
            std::memcpy(&bits, &value, 4);
            uint32_t sign     = (bits >> 16) & 0x8000;
            int32_t  exponent = int32_t((bits >> 23) & 0xFF) - 127 + 15;
            uint32_t mantissa = bits & 0x7FFFFF;
            if (exponent <= 0)
                return uint16_t(sign); // flush tiny values to zero
            if (exponent >= 31)
                return uint16_t(sign | 0x7C00);
            return uint16_t(sign | (exponent << 10) | (mantissa >> 13));
        }

        float halfToFloat(uint16_t half)
        {
            uint32_t sign     = uint32_t(half & 0x8000) << 16;
            uint32_t exponent = (half >> 10) & 0x1F;
            uint32_t mantissa = half & 0x3FF;
            uint32_t bits;
            if (exponent == 0)
            {
                if (mantissa == 0)
                {
                    bits = sign;
                }
                else
                {
                    // subnormal
                    exponent = 127 - 15 + 1;
                    while (!(mantissa & 0x400))
                    {
                        mantissa <<= 1;
                        exponent--;
                    }
                    bits = sign | (exponent << 23) | ((mantissa & 0x3FF) << 13);
                }
            }
            else if (exponent == 31)
            {
                bits = sign | 0x7F800000 | (mantissa << 13);
            }
            else
            {
                bits = sign | ((exponent - 15 + 127) << 23) | (mantissa << 13);
            }
            float value;
            std::memcpy(&value, &bits, 4);
            return value;
        }

        // writes one pixel of components that are already encoded for the color space
        void writePixel(uint8_t* out, Layout layout, float r, float g, float b)
        {
            auto byte = [](float v) { return uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            auto ten  = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 1023.0f)); };
            switch (layout)
            {
                case Layout::BGRA8:
                    out[0] = byte(b);
                    out[1] = byte(g);
                    out[2] = byte(r);
                    out[3] = 255;
                    break;
                case Layout::RGBA8:
                    out[0] = byte(r);
                    out[1] = byte(g);
                    out[2] = byte(b);
                    out[3] = 255;
                    break;
                case Layout::A2B10G10R10:
                {
                    uint32_t v = (3u << 30) | (ten(b) << 20) | (ten(g) << 10) | ten(r);
                    std::memcpy(out, &v, 4);
                    break;
                }
                case Layout::A2R10G10B10:
                {
                    uint32_t v = (3u << 30) | (ten(r) << 20) | (ten(g) << 10) | ten(b);
                    std::memcpy(out, &v, 4);
                    break;
                }
                case Layout::RGBA16F:
                {
                    uint16_t v[4] = {floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(1.0f)};
                    std::memcpy(out, v, 8);
                    break;
                }
                case Layout::Unsupported: break;
            }
        }
    } // namespace

    uint32_t overlayBytesPerPixel(VkFormat format)
    {
        switch (getLayout(format))
        {
            case Layout::RGBA16F: return 8;
            case Layout::Unsupported: return 0;
            default: return 4;
        }
    }

    TextBox layoutText(const std::string& text, uint32_t scale, uint32_t maxColumns)
    {
        scale = std::max(scale, 1u);

        std::vector<std::string> lines;
        size_t                   start = 0;
        while (true)
        {
            size_t end = text.find('\n', start);
            lines.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
            if (end == std::string::npos)
                break;
            start = end + 1;
        }

        maxColumns     = std::max(maxColumns, 4u);
        size_t columns = 1;
        for (auto& line : lines)
        {
            if (line.size() > maxColumns)
            {
                line = line.substr(0, maxColumns - 3) + "...";
            }
            columns = std::max(columns, line.size());
        }

        const uint32_t padding    = 5 * scale;
        const uint32_t accent     = 2 * scale;
        const uint32_t lineHeight = 10 * scale; // 8 rows of glyph and 2 of spacing

        TextBox box;
        box.width  = accent + 2 * padding + uint32_t(columns) * 8 * scale;
        box.height = 2 * padding + uint32_t(lines.size()) * lineHeight - 2 * scale;
        box.roles.assign(size_t(box.width) * box.height, TextBox::Background);

        for (uint32_t y = 0; y < box.height; y++)
        {
            for (uint32_t x = 0; x < accent; x++)
            {
                box.roles[size_t(y) * box.width + x] = TextBox::Accent;
            }
        }

        for (size_t l = 0; l < lines.size(); l++)
        {
            for (size_t c = 0; c < lines[l].size(); c++)
            {
                unsigned char ch = static_cast<unsigned char>(lines[l][c]);
                if (ch < 0x20 || ch > 0x7E)
                {
                    ch = '?';
                }
                const unsigned char* glyph = font8x8[ch - 0x20];
                uint32_t             x0    = accent + padding + uint32_t(c) * 8 * scale;
                uint32_t             y0    = padding + uint32_t(l) * lineHeight;
                for (uint32_t gy = 0; gy < 8; gy++)
                {
                    for (uint32_t gx = 0; gx < 8; gx++)
                    {
                        if (!(glyph[gy] & (1u << gx)))
                            continue;
                        for (uint32_t sy = 0; sy < scale; sy++)
                        {
                            uint8_t* row = &box.roles[size_t(y0 + gy * scale + sy) * box.width + x0 + gx * scale];
                            std::memset(row, TextBox::Text, scale);
                        }
                    }
                }
            }
        }
        return box;
    }

    std::vector<uint8_t> packTextBox(const TextBox& box, VkFormat format, VkColorSpaceKHR colorSpace)
    {
        Layout   layout = getLayout(format);
        uint32_t bpp    = overlayBytesPerPixel(format);
        if (layout == Layout::Unsupported)
            return {};

        // background, text, accent as sRGB colors
        const float colors[3][3] = {{0.07f, 0.075f, 0.09f}, {0.94f, 0.94f, 0.92f}, {0.23f, 0.78f, 0.69f}};
        uint8_t     pixels[3][8];
        for (int i = 0; i < 3; i++)
        {
            writePixel(pixels[i], layout, encode(colors[i][0], colorSpace), encode(colors[i][1], colorSpace), encode(colors[i][2], colorSpace));
        }

        std::vector<uint8_t> out(box.roles.size() * bpp);
        for (size_t i = 0; i < box.roles.size(); i++)
        {
            std::memcpy(&out[i * bpp], pixels[std::min<uint8_t>(box.roles[i], 2)], bpp);
        }
        return out;
    }

    std::vector<uint8_t> packSolid(uint32_t count, float r, float g, float b, VkFormat format, VkColorSpaceKHR colorSpace)
    {
        Layout   layout = getLayout(format);
        uint32_t bpp    = overlayBytesPerPixel(format);
        if (layout == Layout::Unsupported)
            return {};
        uint8_t pixel[8];
        writePixel(pixel, layout, encode(r, colorSpace), encode(g, colorSpace), encode(b, colorSpace));
        std::vector<uint8_t> out(size_t(count) * bpp);
        for (size_t i = 0; i < count; i++)
        {
            std::memcpy(&out[i * bpp], pixel, bpp);
        }
        return out;
    }

    bool convertToRgb8(const uint8_t* data, uint32_t width, uint32_t height, VkFormat format, VkColorSpaceKHR colorSpace, std::vector<uint8_t>& rgb)
    {
        Layout layout = getLayout(format);
        if (layout == Layout::Unsupported)
            return false;

        const size_t count = size_t(width) * height;
        rgb.resize(count * 3);
        const bool sdr = colorSpace != VK_COLOR_SPACE_HDR10_ST2084_EXT && colorSpace != VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;

        // a lookup table for the 10 bit formats, the pow calls are too slow for millions of pixels
        std::vector<uint8_t> table10;
        if (layout == Layout::A2B10G10R10 || layout == Layout::A2R10G10B10)
        {
            table10.resize(1024);
            for (uint32_t i = 0; i < 1024; i++)
            {
                table10[i] = uint8_t(std::lround(decode(i / 1023.0f, colorSpace) * 255.0f));
            }
        }

        for (size_t i = 0; i < count; i++)
        {
            uint8_t* out = &rgb[i * 3];
            switch (layout)
            {
                case Layout::BGRA8:
                    out[0] = data[i * 4 + 2];
                    out[1] = data[i * 4 + 1];
                    out[2] = data[i * 4 + 0];
                    break;
                case Layout::RGBA8: std::memcpy(out, &data[i * 4], 3); break;
                case Layout::A2B10G10R10:
                case Layout::A2R10G10B10:
                {
                    uint32_t v;
                    std::memcpy(&v, &data[i * 4], 4);
                    uint32_t low = v & 0x3FF, mid = (v >> 10) & 0x3FF, high = (v >> 20) & 0x3FF;
                    bool     rLow = layout == Layout::A2B10G10R10;
                    out[0]        = table10[rLow ? low : high];
                    out[1]        = table10[mid];
                    out[2]        = table10[rLow ? high : low];
                    break;
                }
                case Layout::RGBA16F:
                {
                    uint16_t h[3];
                    std::memcpy(h, &data[i * 8], 6);
                    for (int c = 0; c < 3; c++)
                    {
                        float v = halfToFloat(h[c]);
                        out[c]  = uint8_t(std::lround((sdr ? std::clamp(v, 0.0f, 1.0f) : decode(v, colorSpace)) * 255.0f));
                    }
                    break;
                }
                case Layout::Unsupported: return false;
            }
        }
        return true;
    }
} // namespace vkPost
