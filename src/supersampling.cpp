#include "supersampling.hpp"
#include "number_text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <locale>
#include <sstream>
#include <utility>
#include <vector>

namespace vkPost
{
    namespace
    {
        constexpr double   mostTimes = 4.0;
        constexpr uint32_t mostSize  = 16384;
    } // namespace

    Supersampling parseSupersampling(const std::string& text, std::string* error)
    {
        Supersampling result;
        std::string   lower;
        for (char c : text)
            if (!isBlank(c))
                lower += lowerCase(c);
        if (lower.empty() || lower == "off" || lower == "false" || lower == "no" || lower == "0")
            return result;
        if (lower == "on" || lower == "true" || lower == "yes")
        {
            result.factor = 2.0;
            return result;
        }
        unsigned width = 0, height = 0;
        char     rest = 0;
        if (std::sscanf(lower.c_str(), "%5ux%5u%c", &width, &height, &rest) == 2 && width > 0 && height > 0)
        {
            result.width  = width;
            result.height = height;
            return result;
        }
        std::string        number = lower.back() == 'x' ? lower.substr(0, lower.size() - 1) : lower; // 2x
        std::istringstream stream(number);
        stream.imbue(std::locale::classic());
        double factor = 0.0;
        if (number.find_first_not_of("0123456789.") == std::string::npos && stream >> factor && stream.eof() && std::isfinite(factor) && factor >= 1.0 && factor <= 16.0)
        {
            result.factor = std::min(factor, mostTimes);
            return result;
        }
        if (error)
            *error = "supersampling: \"" + text + "\" isn't 1 to 4 (times the window's size), WIDTHxHEIGHT or off";
        return result;
    }

    void Supersampling::scale(uint32_t& w, uint32_t& h) const
    {
        if (!w || !h || !on())
            return;
        if (smaller)
        {
            w = std::clamp<uint32_t>(width ? width : uint32_t(std::lround(w * factor)), 1, w);
            h = std::clamp<uint32_t>(width ? height : uint32_t(std::lround(h * factor)), 1, h);
            return;
        }
        if (width)
        {
            w = std::max(w, std::min(width, mostSize));
            h = std::max(h, std::min(height, mostSize));
            return;
        }
        // with the window's shape, also where the largest size ends it
        const double times = std::max(1.0, std::min({factor, double(mostSize) / w, double(mostSize) / h}));
        w                  = std::max(w, uint32_t(std::lround(w * times)));
        h                  = std::max(h, uint32_t(std::lround(h * times)));
    }

    std::string Supersampling::text() const
    {
        return (smaller ? "smaller " : "") + (width ? std::to_string(width) + "x" + std::to_string(height) : numberText(factor, 9));
    }

    Supersampling Supersampling::ofText(const std::string& text)
    {
        constexpr const char* word = "smaller ";
        const size_t          length = std::strlen(word);
        if (text.compare(0, length, word) != 0)
            return parseSupersampling(text);
        Supersampling result;
        unsigned      w = 0, h = 0;
        char          rest = 0;
        if (std::sscanf(text.c_str() + length, "%5ux%5u%c", &w, &h, &rest) == 2 && w > 0 && h > 0)
        {
            result.width  = w;
            result.height = h;
        }
        else
        {
            std::istringstream stream(text.substr(length));
            stream.imbue(std::locale::classic());
            if (!(stream >> result.factor) || !(result.factor > 0.0 && result.factor <= 1.0))
                return {};
        }
        result.smaller = true;
        return result;
    }

    std::string supersamplingChoice(const std::string& text)
    {
        const Supersampling supersampling = parseSupersampling(text);
        if (!supersampling.on())
            return "off";
        double factor = supersampling.factor;
        if (supersampling.width) // the window isn't known here: as from a 1920x1080 one
            factor = supersampling.height / 1080.0;
        static const std::array<std::pair<double, const char*>, 7> choices = {
            {{1.25, "1.25"}, {1.5, "1.5"}, {1.75, "1.75"}, {2.0, "2"}, {2.5, "2.5"}, {3.0, "3"}, {4.0, "4"}}};
        const auto nearest = std::min_element(choices.begin(), choices.end(), [&](const auto& a, const auto& b) {
            return std::abs(a.first - factor) < std::abs(b.first - factor);
        });
        return nearest->second;
    }

    namespace
    {
        // Windows' DEVMODEW, as far as it's needed here
        constexpr size_t modeBytes = 220, modeSizeAt = 68, modeExtraAt = 70, modeWidthAt = 172, modeHeightAt = 176;

        template<typename T>
        T valueAt(const unsigned char* mode, size_t at)
        {
            T value;
            std::memcpy(&value, mode + at, sizeof(value));
            return value;
        }
    } // namespace

    bool addSupersampledMode(void* modes, size_t count, size_t size, const Supersampling& supersampling, uint32_t& width, uint32_t& height,
                             uint32_t* screenWidth, uint32_t* screenHeight)
    {
        if (!modes || size != modeBytes || count < 2 || count > 10000 || !supersampling.on())
            return false;
        unsigned char* bytes   = static_cast<unsigned char*>(modes);
        uint32_t       screenW = 0, screenH = 0; // the largest one: the screen's own
        for (size_t i = 0; i < count; i++)
        {
            const unsigned char* mode = bytes + i * size;
            const uint32_t       w = valueAt<uint32_t>(mode, modeWidthAt), h = valueAt<uint32_t>(mode, modeHeightAt);
            if (valueAt<uint16_t>(mode, modeSizeAt) != modeBytes || valueAt<uint16_t>(mode, modeExtraAt) != 0 || w == 0 || h == 0 || w > 65535 || h > 65535)
                return false;
            if (uint64_t(w) * h > uint64_t(screenW) * screenH)
            {
                screenW = w;
                screenH = h;
            }
        }
        width  = screenW;
        height = screenH;
        supersampling.scale(width, height);
        // even numbers, as every mode has
        width += width & 1;
        height += height & 1;
        if (width <= screenW && height <= screenH)
            return false;

        if (screenWidth && screenHeight)
        {
            *screenWidth  = screenW;
            *screenHeight = screenH;
        }

        const auto shapeOfScreen = [&](uint32_t w, uint32_t h) { return uint64_t(w) * screenH == uint64_t(h) * screenW; };
        const auto has           = [&](uint32_t w, uint32_t h) {
            for (size_t i = 0; i < count; i++)
                if (valueAt<uint32_t>(bytes + i * size, modeWidthAt) == w && valueAt<uint32_t>(bytes + i * size, modeHeightAt) == h)
                    return true;
            return false;
        };
        // Proton's sizes that hardly any screen has, in the order they are missed least
        static const std::pair<uint32_t, uint32_t> odd[] = {{1920, 800}, {3840, 1600}, {1440, 960}, {1920, 1280}, {2560, 1080}, {1280, 1024}, {960, 540}, {1440, 900}};
        // one of them (every entry of it) becomes this one
        const auto change = [&](uint32_t newW, uint32_t newH, bool sameShape) {
            for (const auto& [oddW, oddH] : odd)
            {
                // (a screen that stands upright has them turned)
                const uint32_t w = screenW >= screenH ? oddW : oddH, h = screenW >= screenH ? oddH : oddW;
                if ((w == screenW && h == screenH) || shapeOfScreen(w, h) != sameShape || !has(w, h))
                    continue;
                for (size_t i = 0; i < count; i++)
                {
                    unsigned char* mode = bytes + i * size;
                    if (valueAt<uint32_t>(mode, modeWidthAt) != w || valueAt<uint32_t>(mode, modeHeightAt) != h)
                        continue;
                    std::memcpy(mode + modeWidthAt, &newW, sizeof(newW));
                    std::memcpy(mode + modeHeightAt, &newH, sizeof(newH));
                }
                return true;
            }
            return false;
        };
        // the sizes that windows mostly have: the largest two of the screen's shape in the list, but for the screen's own
        std::vector<std::pair<uint32_t, uint32_t>> windows;
        for (size_t i = 0; i < count; i++)
        {
            const uint32_t w = valueAt<uint32_t>(bytes + i * size, modeWidthAt), h = valueAt<uint32_t>(bytes + i * size, modeHeightAt);
            if (shapeOfScreen(w, h) && w < screenW && std::find(windows.begin(), windows.end(), std::pair(w, h)) == windows.end())
                windows.emplace_back(w, h);
        }
        std::sort(windows.rbegin(), windows.rend());
        // first one of another shape than the screen's, which would have black bars; a small screen may only have one of its own
        if (!change(width, height, false) && !change(width, height, true))
            return false;
        for (size_t i = 0, added = 0; i < windows.size() && added < 2; i++)
        {
            const uint32_t w = uint32_t(std::lround(double(windows[i].first) * width / screenW / 2)) * 2, h = uint32_t(std::lround(double(windows[i].second) * height / screenH / 2)) * 2;
            if (!has(w, h) && uint64_t(w) * h > uint64_t(screenW) * screenH && change(w, h, false))
                added++;
        }
        return true;
    }

    bool supersampledOnScreen(const Supersampling& supersampling, uint32_t screenWidth, uint32_t screenHeight, uint32_t modeWidth, uint32_t modeHeight,
                              uint32_t& width, uint32_t& height)
    {
        if (!supersampling.on() || !screenWidth || !screenHeight || !width || !height)
            return false;
        if (!modeWidth || !modeHeight)
        {
            modeWidth  = screenWidth;
            modeHeight = screenHeight;
            supersampling.scale(modeWidth, modeHeight);
            modeWidth += modeWidth & 1;
            modeHeight += modeHeight & 1;
        }
        const double times = std::min(double(screenWidth) / modeWidth, double(screenHeight) / modeHeight);
        if (times > 0.999)
            return false;
        width  = std::max(1u, uint32_t(std::lround(width * times)));
        height = std::max(1u, uint32_t(std::lround(height * times)));
        return true;
    }

    namespace
    {
        // dmFields is at 72
        constexpr size_t settingsBytes = modeBytes - 72, settingsXAt = 76 - 72, settingsYAt = 80 - 72, settingsWidthAt = modeWidthAt - 72,
                         settingsHeightAt = modeHeightAt - 72;
    } // namespace

    bool ScreenSettings::read(const void* data, size_t bytes)
    {
        if (!data || bytes != settingsBytes)
            return false;
        const unsigned char* settings = static_cast<const unsigned char*>(data);

        x      = valueAt<int32_t>(settings, settingsXAt);
        y      = valueAt<int32_t>(settings, settingsYAt);
        width  = valueAt<uint32_t>(settings, settingsWidthAt);
        height = valueAt<uint32_t>(settings, settingsHeightAt);
        return width > 0 && height > 0 && width <= 65535 && height <= 65535;
    }

    bool ScreenSettings::enlarge(const Supersampling& supersampling, const ScreenSettings& first, const ScreenSettings& firstLarger)
    {
        const uint32_t oldWidth = width, oldHeight = height;
        supersampling.scale(width, height);
        // even numbers, as every mode has
        width += width & 1;
        height += height & 1;
        if (width <= oldWidth && height <= oldHeight)
            return false;
        // a screen on the left or above moves by its own size
        const bool known = first.width && first.height;
        auto       moved = [](int32_t at, uint32_t larger, uint32_t before) { return int32_t(std::lround(double(at) * larger / before)); };
        x                = x > 0 && known ? moved(x, firstLarger.width, first.width) : moved(x, width, oldWidth);
        y                = y > 0 && known ? moved(y, firstLarger.height, first.height) : moved(y, height, oldHeight);
        return true;
    }

    void ScreenSettings::write(void* data) const
    {
        unsigned char* settings = static_cast<unsigned char*>(data);
        std::memcpy(settings + settingsXAt, &x, sizeof(x));
        std::memcpy(settings + settingsYAt, &y, sizeof(y));
        std::memcpy(settings + settingsWidthAt, &width, sizeof(width));
        std::memcpy(settings + settingsHeightAt, &height, sizeof(height));
    }

    bool enlargeMonitor(const Supersampling& supersampling, void* edid, size_t bytes)
    {
        // the first block, and in it the first of four descriptions of 18 bytes: the resolution that the monitor likes best
        constexpr size_t        block = 128, timingAt = 54;
        constexpr unsigned char start[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
        unsigned char* const    all    = static_cast<unsigned char*>(edid);
        if (!edid || bytes < block || bytes % block != 0 || std::memcmp(all, start, sizeof(start)) != 0)
            return false;
        // the pixel clock (10 kHz), then pixels and blank ones for both directions: the low 8 bits of each, then the high 4 of both
        unsigned char* const timing = all + timingAt;
        const uint32_t       clock  = timing[0] | timing[1] << 8;
        const uint32_t       width = timing[2] | (timing[4] & 0xF0) << 4, blankWidth = timing[3] | (timing[4] & 0x0F) << 8;
        const uint32_t       height = timing[5] | (timing[7] & 0xF0) << 4, blankHeight = timing[6] | (timing[7] & 0x0F) << 8;
        uint32_t             newWidth = width, newHeight = height;
        if (!clock || !width || !height)
            return false;
        supersampling.scale(newWidth, newHeight);
        newWidth += newWidth & 1;
        newHeight += newHeight & 1;
        if ((newWidth <= width && newHeight <= height) || newWidth > 4095 || newHeight > 4095)
            return false;
        // the same number of pictures a second, if that fits
        const double   more     = double(newWidth + blankWidth) * (newHeight + blankHeight) / (double(width + blankWidth) * (height + blankHeight));
        const uint32_t newClock = uint32_t(std::min(65535.0, std::round(clock * more)));
        timing[0]               = uint8_t(newClock);
        timing[1]               = uint8_t(newClock >> 8);
        timing[2]               = uint8_t(newWidth);
        timing[4]               = uint8_t((newWidth >> 8) << 4 | (timing[4] & 0x0F));
        timing[5]               = uint8_t(newHeight);
        timing[7]               = uint8_t((newHeight >> 8) << 4 | (timing[7] & 0x0F));
        // all bytes of a block add up to 0
        uint8_t sum = 0;
        for (size_t i = 0; i < block - 1; i++)
            sum = uint8_t(sum + all[i]);
        all[block - 1] = uint8_t(0x100 - sum);
        return true;
    }
} // namespace vkPost
