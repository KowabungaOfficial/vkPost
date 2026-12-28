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

    std::string plainText(const std::string& text)
    {
        std::string plain;
        plain.reserve(text.size());
        for (char c : text)
        {
            if (c == TextArrow)
                plain += '>';
            else if (c != TextTitle && c != TextSelected && c != TextMuted && c != TextRed && c != TextPlain)
                plain += c;
        }
        return plain;
    }

    std::string withoutMarkup(const std::string& text)
    {
        std::string out = text;
        for (char& c : out)
        {
            const unsigned char u = static_cast<unsigned char>(c);
            if ((u < 0x20 && c != '\n') || u == 0x7F)
                c = '?';
        }
        return out;
    }

    namespace
    {
        // the README's arrow: a triangle pointing right, in the 8x8 font's bit order (bit x is column x)
        constexpr unsigned char arrowGlyph[8] = {0x06, 0x0E, 0x1E, 0x3E, 0x1E, 0x0E, 0x06, 0x00};

        enum class LineStyle
        {
            Normal,
            Title,
            Selected,
            Muted
        };

        struct Glyph
        {
            const unsigned char* bits;
            bool                 red;
        };

        struct Line
        {
            LineStyle          style = LineStyle::Normal;
            std::vector<Glyph> glyphs;
        };

        Line parseLine(const std::string& text)
        {
            Line   line;
            size_t i = 0;
            if (!text.empty() && (text[0] == TextTitle || text[0] == TextSelected || text[0] == TextMuted))
            {
                line.style = text[0] == TextTitle ? LineStyle::Title : text[0] == TextSelected ? LineStyle::Selected : LineStyle::Muted;
                i          = 1;
            }
            bool red = false;
            for (; i < text.size(); i++)
            {
                const unsigned char ch = static_cast<unsigned char>(text[i]);
                if (text[i] == TextRed)
                    red = true;
                else if (text[i] == TextPlain)
                    red = false;
                else if (text[i] == TextArrow)
                    line.glyphs.push_back({arrowGlyph, true});
                else
                    line.glyphs.push_back({font8x8[(ch < 0x20 || ch > 0x7E ? '?' : ch) - 0x20], red});
            }
            return line;
        }
    } // namespace

    TextBox layoutText(const std::string& text, uint32_t scale, uint32_t maxColumns, bool arrow)
    {
        scale = std::max(scale, 1u);

        std::vector<Line> lines;
        size_t            start = 0;
        while (true)
        {
            size_t end = text.find('\n', start);
            lines.push_back(parseLine(text.substr(start, end == std::string::npos ? std::string::npos : end - start)));
            if (end == std::string::npos)
                break;
            start = end + 1;
        }
        if (arrow)
        {
            const Glyph space = {font8x8[0], false};
            lines[0].glyphs.insert(lines[0].glyphs.begin(), {{arrowGlyph, true}, space});
        }

        maxColumns     = std::max(maxColumns, 4u);
        size_t columns = 1;
        for (auto& line : lines)
        {
            if (line.glyphs.size() > maxColumns)
            {
                line.glyphs.resize(maxColumns - 3);
                const Glyph dot = {font8x8['.' - 0x20], false};
                line.glyphs.insert(line.glyphs.end(), {dot, dot, dot});
            }
            columns = std::max(columns, line.glyphs.size());
        }

        const uint32_t border     = scale;
        const uint32_t padding    = 5 * scale;
        const uint32_t lineHeight = 10 * scale; // 8 rows of glyph and 2 of spacing
        const uint32_t inset      = border + padding;

        // where each line goes: a title in the first line is a header, a red strip from the outline down to a little below
        // its text, with some space after it
        const bool            header = lines[0].style == LineStyle::Title;
        std::vector<uint32_t> lineY(lines.size());
        uint32_t              headerEnd = 0;
        // a box of only a title is all header, as large as a box of a line
        const bool onlyTitle = header && lines.size() == 1;
        for (size_t l = 0; l < lines.size(); l++)
        {
            if (l == 0)
                lineY[l] = header && !onlyTitle ? border + 4 * scale : inset;
            else if (l == 1 && header)
                lineY[l] = headerEnd + 4 * scale;
            else
                lineY[l] = lineY[l - 1] + lineHeight;
            if (l == 0 && header)
                headerEnd = onlyTitle ? lineY[0] + 8 * scale + inset - border : lineY[0] + 11 * scale;
        }

        TextBox box;
        box.width  = 2 * inset + uint32_t(columns) * 8 * scale;
        box.height = std::max(lineY.back() + 8 * scale + inset, headerEnd + border);
        box.roles.assign(size_t(box.width) * box.height, TextBox::Background);
        auto at = [&](uint32_t x, uint32_t y) -> uint8_t& { return box.roles[size_t(y) * box.width + x]; };

        // the red strips behind the header and the selected lines, from outline to outline
        for (size_t l = 0; l < lines.size(); l++)
        {
            uint32_t top = 0, bottom = 0;
            if (l == 0 && header)
                top = border, bottom = headerEnd;
            else if (lines[l].style == LineStyle::Title || lines[l].style == LineStyle::Selected)
                top = lineY[l] - scale, bottom = lineY[l] + 9 * scale;
            bottom = std::min(bottom, box.height - border);
            for (uint32_t y = top; y < bottom; y++)
                for (uint32_t x = border; x < box.width - border; x++)
                    at(x, y) = TextBox::Accent;
        }

        for (size_t l = 0; l < lines.size(); l++)
        {
            const bool onRed = lines[l].style == LineStyle::Title || lines[l].style == LineStyle::Selected;
            for (size_t c = 0; c < lines[l].glyphs.size(); c++)
            {
                const Glyph&   glyph = lines[l].glyphs[c];
                const uint8_t  role  = onRed ? TextBox::Text
                                       : glyph.red ? TextBox::AccentText
                                       : lines[l].style == LineStyle::Muted ? TextBox::Muted
                                                                            : TextBox::Text;
                const uint32_t x0    = inset + uint32_t(c) * 8 * scale;
                const uint32_t y0    = lineY[l];
                for (uint32_t gy = 0; gy < 8; gy++)
                {
                    for (uint32_t gx = 0; gx < 8; gx++)
                    {
                        if (!(glyph.bits[gy] & (1u << gx)))
                            continue;
                        for (uint32_t sy = 0; sy < scale; sy++)
                        {
                            uint8_t* row = &at(x0 + gx * scale, y0 + gy * scale + sy);
                            std::memset(row, role, scale);
                        }
                    }
                }
            }
        }

        // rounded corners with the outline following them
        const float radius = float(std::min({4 * scale, box.width / 2, box.height / 2}));
        for (uint32_t y = 0; y < box.height; y++)
        {
            for (uint32_t x = 0; x < box.width; x++)
            {
                const float cx = x + 0.5f < radius ? radius : (x + 0.5f > box.width - radius ? box.width - radius : x + 0.5f);
                const float cy = y + 0.5f < radius ? radius : (y + 0.5f > box.height - radius ? box.height - radius : y + 0.5f);
                const float d  = std::hypot(x + 0.5f - cx, y + 0.5f - cy); // from the inner rectangle the corners round
                const bool  corner = cx != x + 0.5f && cy != y + 0.5f;
                if (corner && d > radius)
                    at(x, y) = TextBox::Transparent;
                else if ((corner && d > radius - border) || x < border || y < border || x >= box.width - border || y >= box.height - border)
                    at(x, y) = TextBox::Border;
            }
        }
        return box;
    }

    std::vector<BoxSpan> opaqueSpans(const TextBox& box)
    {
        std::vector<BoxSpan> spans;
        for (uint32_t y = 0; y < box.height; y++)
        {
            uint32_t first = 0;
            while (first < box.width && box.roles[size_t(y) * box.width + first] == TextBox::Transparent)
                first++;
            uint32_t last = box.width;
            while (last > first && box.roles[size_t(y) * box.width + last - 1] == TextBox::Transparent)
                last--;
            if (last <= first)
                continue;
            // rows with the same inset make one rectangle
            if (!spans.empty() && spans.back().x == first && spans.back().width == last - first && spans.back().y + spans.back().height == y)
                spans.back().height++;
            else
                spans.push_back({first, y, last - first, 1});
        }
        return spans;
    }

    std::vector<uint8_t> packTextBox(const TextBox& box, VkFormat format, VkColorSpaceKHR colorSpace)
    {
        Layout   layout = getLayout(format);
        uint32_t bpp    = overlayBytesPerPixel(format);
        if (layout == Layout::Unsupported)
            return {};

        // the colors of the roles, in their order; a transparent pixel isn't drawn, it gets the background
        const float* colors[7] = {palette::background, palette::text, palette::red, palette::lightRed, palette::muted, palette::text, palette::background};
        uint8_t      pixels[7][8];
        for (int i = 0; i < 7; i++)
        {
            writePixel(pixels[i], layout, encode(colors[i][0], colorSpace), encode(colors[i][1], colorSpace), encode(colors[i][2], colorSpace));
        }

        std::vector<uint8_t> out(box.roles.size() * bpp);
        for (size_t i = 0; i < box.roles.size(); i++)
        {
            std::memcpy(&out[i * bpp], pixels[std::min<uint8_t>(box.roles[i], 6)], bpp);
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
