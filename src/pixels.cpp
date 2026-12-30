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

        // BT.709 (sRGB) and BT.2020 primaries, linear light (ITU-R BT.2087)
        const float rec709To2020[3][3] = {{0.6274040f, 0.3292820f, 0.0433136f}, {0.0690970f, 0.9195400f, 0.0113612f}, {0.0163916f, 0.0880132f, 0.8955950f}};
        const float rec2020To709[3][3] = {{1.6604910f, -0.5876411f, -0.0728499f}, {-0.1245505f, 1.1328999f, -0.0083494f}, {-0.0181508f, -0.1005789f, 1.1187297f}};

        void multiply(const float m[3][3], const float in[3], float out[3])
        {
            for (int r = 0; r < 3; r++)
                out[r] = m[r][0] * in[0] + m[r][1] * in[1] + m[r][2] * in[2];
        }

        // an sRGB color (0..1) as the color space stores it: HDR10 in BT.2020, at reference white
        void encodeColor(float r, float g, float b, VkColorSpaceKHR colorSpace, float out[3])
        {
            if (colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT)
            {
                const float linear[3] = {srgbToLinear(r), srgbToLinear(g), srgbToLinear(b)};
                float       wide[3];
                multiply(rec709To2020, linear, wide);
                for (int c = 0; c < 3; c++)
                    out[c] = pqEncode(std::max(wide[c], 0.0f) * hdrWhiteNits);
                return;
            }
            const float in[3] = {r, g, b};
            for (int c = 0; c < 3; c++)
                out[c] = colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT ? srgbToLinear(in[c]) * (hdrWhiteNits / 80.0f) : in[c];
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
                else if (ch >= 0x80)
                {
                    // UTF-8 (the translations): Latin-1's letters, others as ?
                    uint32_t code = 0;
                    size_t   more = ch >= 0xF0 ? 3 : ch >= 0xE0 ? 2 : ch >= 0xC0 ? 1 : 0;
                    code          = more == 3 ? ch & 0x07 : more == 2 ? ch & 0x0F : ch & 0x1F;
                    for (size_t k = 0; k < more && i + 1 < text.size() && (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80; k++)
                        code = (code << 6) | (static_cast<unsigned char>(text[++i]) & 0x3F);
                    line.glyphs.push_back({more && code >= 0xA0 && code <= 0xFF ? font8x8Latin1[code - 0xA0] : font8x8['?' - 0x20], red});
                }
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
        box.lineTops  = lineY;
        box.textLeft  = inset;
        box.glyphSize = 8 * scale;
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

    TextBox pointerBox(uint32_t imageHeight)
    {
        // (without a gap in a row: opaqueSpans() makes one part of each)
        static const char* const arrow[] = {
            "#",           "##",          "#.#",         "#..#",        "#...#",       "#....#",
            "#.....#",     "#......#",    "#.......#",   "#........#",  "#.....#####", "#..#..#",
            "#.###..#",    "########",    "     #..#",   "     #..#",   "      ##",
        };
        constexpr uint32_t rows  = sizeof(arrow) / sizeof(arrow[0]), columns = 11;
        const uint32_t     scale = std::max(imageHeight, 480u) / 40 / rows + (std::max(imageHeight, 480u) / 40 % rows > 0);
        TextBox            box;
        box.width  = columns * scale;
        box.height = rows * scale;
        box.roles.assign(size_t(box.width) * box.height, TextBox::Transparent);
        for (uint32_t y = 0; y < box.height; y++)
        {
            const char*    row   = arrow[y / scale];
            const uint32_t cells = uint32_t(std::strlen(row));
            for (uint32_t x = 0; x < cells * scale; x++)
                if (row[x / scale] != ' ')
                    box.roles[size_t(y) * box.width + x] = row[x / scale] == '#' ? TextBox::Background : TextBox::Text;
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
            float encoded[3];
            encodeColor(colors[i][0], colors[i][1], colors[i][2], colorSpace, encoded);
            writePixel(pixels[i], layout, encoded[0], encoded[1], encoded[2]);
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
        float   encoded[3];
        encodeColor(r, g, b, colorSpace, encoded);
        writePixel(pixel, layout, encoded[0], encoded[1], encoded[2]);
        std::vector<uint8_t> out(size_t(count) * bpp);
        for (size_t i = 0; i < count; i++)
        {
            std::memcpy(&out[i * bpp], pixel, bpp);
        }
        return out;
    }

    bool hitMessage(const std::string& text, uint32_t width, uint32_t height, uint32_t scale, const std::string& position, int32_t x, int32_t y,
                    MessageHit& hit)
    {
        hit = MessageHit();
        if (text.empty() || width == 0 || height == 0)
            return false;
        scale                     = scale ? scale : std::max(1u, (height + 270) / 540);
        const int32_t  margin     = int32_t(12 * scale);
        const uint32_t maxColumns = std::max<uint32_t>(4, (width > uint32_t(2 * margin) ? width - 2 * margin : 0) / (8 * scale));
        const TextBox  box        = layoutText(text, scale, std::min<uint32_t>(maxColumns, 96), true);
        const bool     right      = position.find("right") != std::string::npos;
        const bool     bottom     = position.find("bottom") != std::string::npos;
        const int32_t  boxX       = right ? int32_t(width) - int32_t(box.width) - margin : margin;
        const int32_t  boxY       = bottom ? int32_t(height) - int32_t(box.height) - margin : margin;
        const int32_t  inX = x - boxX, inY = y - boxY;
        if (inX < 0 || inY < 0 || inX >= int32_t(box.width) || inY >= int32_t(box.height))
            return false;
        // a line is its glyphs and the spacing around them
        for (size_t l = 0; l < box.lineTops.size(); l++)
        {
            const int32_t top = int32_t(box.lineTops[l]) - int32_t(scale);
            if (inY >= top && inY < top + int32_t(10 * scale))
            {
                hit.line   = int(l);
                hit.column = std::max(0, (inX - int32_t(box.textLeft)) / int32_t(8 * scale)) - (l == 0 ? 2 : 0); // the arrow
                return true;
            }
        }
        return false;
    }

    std::vector<uint8_t> calibrationPattern(int kind, float nits, uint32_t size, VkFormat format, VkColorSpaceKHR colorSpace)
    {
        const Layout   layout = getLayout(format);
        const uint32_t bpp    = overlayBytesPerPixel(format);
        const bool     pq     = colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
        const bool     scrgb  = colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
        if (layout == Layout::Unsupported || (!pq && !scrgb) || size == 0 || (kind != 1 && kind != 2))
            return {};
        // a gray of that light: the same in BT.709 and BT.2020
        auto gray = [&](float light) {
            std::vector<uint8_t> pixel(bpp);
            const float          value = pq ? pqEncode(std::clamp(light, 0.0f, 10000.0f)) : std::max(light, 0.0f) / 80.0f;
            writePixel(pixel.data(), layout, value, value, value);
            return pixel;
        };
        const std::vector<uint8_t> background = gray(nits);
        std::vector<uint8_t>       out(size_t(size) * size * bpp);
        for (size_t i = 0; i < size_t(size) * size; i++)
            std::memcpy(&out[i * bpp], background.data(), bpp);
        auto fill = [&](uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, const std::vector<uint8_t>& pixel) {
            for (uint32_t y = y0; y < std::min(size, y0 + h); y++)
                for (uint32_t x = x0; x < std::min(size, x0 + w); x++)
                    std::memcpy(&out[(size_t(y) * size + x) * bpp], pixel.data(), bpp);
        };
        if (kind == 1)
        {
            // 3 x 3 squares of the brightest signal, a seventh of the square each, with gaps of the same size
            const std::vector<uint8_t> brightest = gray(10000.0f);
            const uint32_t             cell      = std::max(1u, size / 7);
            for (uint32_t row = 0; row < 3; row++)
                for (uint32_t column = 0; column < 3; column++)
                    fill(cell * (1 + 2 * column), cell * (1 + 2 * row), cell, cell, brightest);
        }
        else
        {
            // a page of SDR white with three gray bars on it, as an SDR app would show them with this paper white
            const uint32_t bar = std::max(1u, size / 8);
            const float    steps[3] = {0.25f, 0.5f, 0.75f};
            for (int i = 0; i < 3; i++)
                fill(bar, bar * uint32_t(1 + 2 * i), size - 2 * bar, bar, gray(nits * srgbToLinear(steps[i])));
        }
        return out;
    }

    namespace
    {
        // the linear light of an HDR pixel, BT.2020 in nits (HDR10) or BT.709 relative to 80 nits (scRGB)
        struct HdrDecoder
        {
            Layout             layout;
            bool               pq;
            std::vector<float> table10; // 10 bit PQ value to nits

            HdrDecoder(Layout layout, VkColorSpaceKHR colorSpace)
                : layout(layout), pq(colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT)
            {
                if (layout == Layout::A2B10G10R10 || layout == Layout::A2R10G10B10)
                {
                    table10.resize(1024);
                    for (uint32_t i = 0; i < 1024; i++)
                        table10[i] = pq ? pqDecode(i / 1023.0f) : i / 1023.0f * 80.0f;
                }
            }

            // linear BT.2020 in nits
            void nits2020(const uint8_t* data, size_t i, float out[3]) const
            {
                float values[3];
                if (layout == Layout::RGBA16F)
                {
                    uint16_t h[3];
                    std::memcpy(h, &data[i * 8], 6);
                    for (int c = 0; c < 3; c++)
                    {
                        const float v = halfToFloat(h[c]);
                        values[c]     = std::isfinite(v) ? (pq ? pqDecode(v) : v * 80.0f) : 0.0f;
                    }
                }
                else
                {
                    uint32_t v;
                    std::memcpy(&v, &data[i * 4], 4);
                    const uint32_t low = v & 0x3FF, mid = (v >> 10) & 0x3FF, high = (v >> 20) & 0x3FF;
                    const bool     rLow = layout == Layout::A2B10G10R10;
                    values[0]           = table10[rLow ? low : high];
                    values[1]           = table10[mid];
                    values[2]           = table10[rLow ? high : low];
                }
                if (pq)
                {
                    std::memcpy(out, values, sizeof(values));
                    return;
                }
                // scRGB is BT.709, also below 0 for colors outside of it
                multiply(rec709To2020, values, out);
            }
        };

        // SDR screenshots of HDR frames: highlights above most of SDR white are rolled off towards the frame's brightest
        // instead of clipped (an extended Reinhard shoulder on the luminance, which keeps the hue)
        float shoulder(float luminance, float brightest)
        {
            const float knee = 0.8f;
            if (luminance <= knee || brightest <= 1.0f)
                return luminance;
            const float x = (luminance - knee) / (1.0f - knee), white = (brightest - knee) / (1.0f - knee);
            return knee + (1.0f - knee) * std::min(1.0f, x * (1.0f + x / (white * white)) / (1.0f + x));
        }
    } // namespace

    bool convertToRgb8(const uint8_t* data, uint32_t width, uint32_t height, VkFormat format, VkColorSpaceKHR colorSpace, std::vector<uint8_t>& rgb)
    {
        Layout layout = getLayout(format);
        if (layout == Layout::Unsupported)
            return false;

        const size_t count = size_t(width) * height;
        rgb.resize(count * 3);
        const bool sdr = colorSpace != VK_COLOR_SPACE_HDR10_ST2084_EXT && colorSpace != VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;

        if (!sdr && (layout == Layout::RGBA16F || layout == Layout::A2B10G10R10 || layout == Layout::A2R10G10B10))
        {
            // HDR: to BT.709 relative to reference white, the highlights rolled off, sRGB encoded through a table
            const HdrDecoder decoder(layout, colorSpace);
            auto             relative709 = [&](size_t i, float out[3]) {
                float wide[3];
                decoder.nits2020(data, i, wide);
                multiply(rec2020To709, wide, out);
                for (int c = 0; c < 3; c++)
                    out[c] = std::max(out[c], 0.0f) / hdrWhiteNits;
            };
            float brightest = 0.0f;
            for (size_t i = 0; i < count; i++)
            {
                float c[3];
                relative709(i, c);
                brightest = std::max(brightest, 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]);
            }
            std::vector<uint8_t> toSrgb(4097);
            for (uint32_t i = 0; i <= 4096; i++)
                toSrgb[i] = uint8_t(std::lround(linearToSrgb(i / 4096.0f) * 255.0f));
            for (size_t i = 0; i < count; i++)
            {
                float c[3];
                relative709(i, c);
                const float luminance = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                const float scale     = luminance > 0.0f ? shoulder(luminance, brightest) / luminance : 1.0f;
                for (int k = 0; k < 3; k++)
                    rgb[i * 3 + k] = toSrgb[size_t(std::lround(std::clamp(c[k] * scale, 0.0f, 1.0f) * 4096.0f))];
            }
            return true;
        }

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

    bool convertToHdr10Rgb16(const uint8_t* data, uint32_t width, uint32_t height, VkFormat format, VkColorSpaceKHR colorSpace, std::vector<uint16_t>& rgb,
                             float& maxContentLight, float& maxFrameAverageLight)
    {
        const Layout layout = getLayout(format);
        const bool   hdr    = colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT || colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
        if (!hdr || (layout != Layout::RGBA16F && layout != Layout::A2B10G10R10 && layout != Layout::A2R10G10B10))
            return false;
        const size_t count = size_t(width) * height;
        rgb.resize(count * 3);
        const HdrDecoder decoder(layout, colorSpace);
        // PQ code values through a table of nits (16384 steps of the PQ curve, then interpolated)
        maxContentLight     = 0.0f;
        double averageTotal = 0.0;
        for (size_t i = 0; i < count; i++)
        {
            float nits[3];
            decoder.nits2020(data, i, nits);
            float brightest = 0.0f;
            for (int c = 0; c < 3; c++)
            {
                nits[c]         = std::clamp(nits[c], 0.0f, 10000.0f);
                brightest       = std::max(brightest, nits[c]);
                rgb[i * 3 + c]  = uint16_t(std::lround(pqEncode(nits[c]) * 65535.0f));
            }
            maxContentLight = std::max(maxContentLight, brightest);
            averageTotal += brightest;
        }
        maxFrameAverageLight = count ? float(averageTotal / double(count)) : 0.0f;
        return true;
    }
} // namespace vkPost
