#include "supersampling.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <locale>
#include <sstream>
#include <utility>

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
        for (unsigned char c : text)
            if (!std::isspace(c))
                lower += char(std::tolower(c));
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

    bool addSupersampledMode(void* modes, size_t count, size_t size, const Supersampling& supersampling, uint32_t& width, uint32_t& height)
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

        // Proton's sizes that hardly any screen has, in the order they are missed least
        static const std::pair<uint32_t, uint32_t> odd[] = {{1920, 800}, {3840, 1600}, {1440, 960}, {1920, 1280}, {2560, 1080}, {1280, 1024}, {960, 540}, {1440, 900}};
        // first one of another shape than the screen's, which would have black bars; a small screen may only have one of its own
        for (const bool sameShape : {false, true})
        {
            for (const auto& [oddW, oddH] : odd)
            {
                // (a screen that stands upright has them turned)
                const uint32_t w = screenW >= screenH ? oddW : oddH, h = screenW >= screenH ? oddH : oddW;
                if ((w == screenW && h == screenH) || (uint64_t(w) * screenH == uint64_t(h) * screenW) != sameShape)
                    continue;
                bool changed = false;
                for (size_t i = 0; i < count; i++)
                {
                    unsigned char* mode = bytes + i * size;
                    if (valueAt<uint32_t>(mode, modeWidthAt) != w || valueAt<uint32_t>(mode, modeHeightAt) != h)
                        continue;
                    std::memcpy(mode + modeWidthAt, &width, sizeof(width));
                    std::memcpy(mode + modeHeightAt, &height, sizeof(height));
                    changed = true;
                }
                if (changed)
                    return true;
            }
        }
        return false;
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
} // namespace vkPost
