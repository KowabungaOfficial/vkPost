// libFuzzer harness for 1.0.0's text code: the on-screen boxes (layout, markup, the parts drawn), the settings menu's
// text with labels and tooltips from shaders, settings values typed in (vkpost set), and the config editing of the
// menu's save (Config::saveOptions), which has to read back what it wrote.
// Build and run (from the source directory, after meson setup build):
//   clang++ -g -O1 -std=c++20 -fsanitize=fuzzer,address,undefined -Isrc -Ibuild/src tests/fuzz/fuzz_text.cpp \
//       src/pixels.cpp src/settings.cpp src/supersampling.cpp src/config.cpp src/logger.cpp src/app_info.cpp src/effect_params.cpp \
//       src/translations.cpp src/lut_cube.cpp stb_image.o -o fuzz_text
//   mkdir -p corpus-text && ./fuzz_text -max_total_time=120 corpus-text
#include "config.hpp"
#include "logger.hpp"
#include "pixels.hpp"
#include "settings.hpp"
#include "supersampling.hpp"
#include "translations.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

namespace vkPost
{
    Logger Logger::s_instance;
}

namespace
{
    // takes bytes off the front of the input
    struct Input
    {
        const uint8_t* data;
        size_t         size;

        uint8_t byte()
        {
            if (!size)
                return 0;
            size--;
            return *data++;
        }

        std::string text(size_t most)
        {
            const size_t n = std::min<size_t>(byte() % (most + 1), size);
            std::string  s(reinterpret_cast<const char*>(data), n);
            data += n;
            size -= n;
            return s;
        }

        // a string of the characters given
        std::string from(const char* alphabet, size_t most)
        {
            const size_t n = byte() % (most + 1);
            const size_t k = std::char_traits<char>::length(alphabet);
            std::string  s;
            for (size_t i = 0; i < n && size; i++)
                s += alphabet[byte() % k];
            return s;
        }
    };

    // supersampling: any text, and any list of screen modes (Wine's, or something else of that size)
    void checkSupersampling(Input& input)
    {
        using namespace vkPost;
        const Supersampling supersampling = parseSupersampling(input.byte() % 2 ? input.from("0123456789.xXonf ", 14) : input.text(24));
        const std::string   choice        = supersamplingChoice(input.from("0123456789.x", 11));
        if (choice != "off" && !(std::atof(choice.c_str()) >= 1.25 && std::atof(choice.c_str()) <= 4.0))
            std::abort();
        auto           number = [&]() { return uint32_t(input.byte()) << 8 | input.byte(); };
        const uint32_t w = number(), h = number();
        uint32_t       scaledW = w, scaledH = h;
        supersampling.scale(scaledW, scaledH);
        if (scaledW < w || scaledH < h || (scaledW > 16384 && scaledW != w) || (scaledH > 16384 && scaledH != h) || (!supersampling.on() && (scaledW != w || scaledH != h)))
            std::abort();

        static const uint32_t sizes[][2] = {{1920, 800}, {1440, 960}, {960, 540}, {1280, 1024}, {1280, 720}, {1920, 1080}, {800, 600}, {1080, 1920}, {800, 1920}};
        const size_t          count      = input.byte() % 20;
        const bool            real       = input.byte() % 4;
        std::vector<uint8_t>  modes(count * 220);
        for (size_t i = 0; i < count; i++)
        {
            uint8_t* mode = &modes[i * 220];
            for (size_t k = 0; k < 220 && !real; k += 9)
                mode[k] = input.byte();
            const uint16_t size    = real ? 220 : number();
            const uint8_t  which   = input.byte();
            const uint32_t width   = which < 200 ? sizes[which % 9][0] : number();
            const uint32_t height  = which < 200 ? sizes[which % 9][1] : number();
            std::memcpy(mode + 68, &size, 2);
            std::memcpy(mode + 172, &width, 4);
            std::memcpy(mode + 176, &height, 4);
        }
        const std::vector<uint8_t> before = modes;
        uint32_t                   newW = 0, newH = 0, screenW = 0, screenH = 0;
        const bool                 changed = addSupersampledMode(modes.data(), count, 220, supersampling, newW, newH, &screenW, &screenH);
        size_t                     larger  = 0;
        bool                       whole   = false; // the desktop's size is there
        for (size_t i = 0; i < modes.size(); i += 220)
        {
            uint32_t width, height;
            std::memcpy(&width, &modes[i + 172], 4);
            std::memcpy(&height, &modes[i + 176], 4);
            if (std::equal(modes.begin() + i, modes.begin() + i + 220, before.begin() + i))
                continue;
            larger++;
            // only sizes change
            if (!std::equal(modes.begin() + i, modes.begin() + i + 172, before.begin() + i) || !std::equal(modes.begin() + i + 180, modes.begin() + i + 220, before.begin() + i + 180))
                std::abort();
            if (width == newW && height == newH)
            {
                whole = true;
                continue;
            }
            // the others are for windows: between the screen's and the desktop's, even, and larger by the same factors than one
            // of the sizes that were in the list
            bool from = false;
            for (size_t k = 0; k < before.size() && !from; k += 220)
            {
                uint32_t w0, h0;
                std::memcpy(&w0, &before[k + 172], 4);
                std::memcpy(&h0, &before[k + 176], 4);
                from = std::abs(double(w0) * newW / screenW - width) <= 1.01 && std::abs(double(h0) * newH / screenH - height) <= 1.01;
            }
            if (!from || (width | height) & 1 || width > newW || height > newH || uint64_t(width) * height <= uint64_t(screenW) * screenH)
                std::abort();
        }
        if (changed != whole || changed != (larger > 0))
            std::abort();

        // how large a picture is on the screen: never larger than it is, nor gone
        uint32_t picW = number(), picH = number();
        const uint32_t modeW = input.byte() % 2 ? number() : 0, modeH = number(), fullW = picW, fullH = picH;
        if (supersampledOnScreen(supersampling, w, h, modeW, modeH, picW, picH) ? !picW || !picH || picW > fullW || picH > fullH : picW != fullW || picH != fullH)
            std::abort();
    }

    std::string tempPath()
    {
        static std::string path;
        if (path.empty())
        {
            char pattern[] = "/tmp/vkpost-fuzz-text-XXXXXX";
            int  fd        = mkstemp(pattern);
            close(fd);
            path = pattern;
            setenv("VKPOST_LOG_LEVEL", "none", 1);
            setenv("XDG_CONFIG_HOME", "/nonexistent", 1);
            setenv("XDG_DATA_HOME", "/nonexistent", 1);
            unsetenv("VKPOST_CONFIG");
            unsetenv("VKBASALT_CONFIG");
            unsetenv("VKPOST_APP_NAME");
        }
        return path;
    }

    void checkBox(const vkPost::TextBox& box)
    {
        using namespace vkPost;
        if (box.width == 0 || box.height == 0 || box.roles.size() != size_t(box.width) * box.height)
            std::abort();
        // the parts drawn cover each pixel that isn't transparent exactly once, and none outside the box
        std::vector<uint8_t> covered(box.roles.size(), 0);
        for (const BoxSpan& span : opaqueSpans(box))
        {
            if (span.width == 0 || span.height == 0 || span.x + span.width > box.width || span.y + span.height > box.height)
                std::abort();
            for (uint32_t y = span.y; y < span.y + span.height; y++)
                for (uint32_t x = span.x; x < span.x + span.width; x++)
                    if (covered[size_t(y) * box.width + x]++)
                        std::abort();
        }
        for (size_t i = 0; i < box.roles.size(); i++)
            if (box.roles[i] > TextBox::Transparent || bool(covered[i]) != (box.roles[i] != TextBox::Transparent))
                std::abort();
        if (packTextBox(box, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR).size() != box.roles.size() * 4)
            std::abort();
    }

    bool hasMarkup(const std::string& text)
    {
        for (char c : text)
        {
            const unsigned char u = static_cast<unsigned char>(c);
            if ((u < 0x20 && c != '\n') || u == 0x7F)
                return true;
        }
        return false;
    }
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    using namespace vkPost;
    Input in{data, size};
    Input again{data, size};
    checkSupersampling(again);

    // a box of any text
    {
        const uint32_t    scale   = in.byte() % 4;
        const uint32_t    columns = in.byte() % 110;
        const bool        arrow   = in.byte() & 1;
        const std::string text    = in.text(400);
        checkBox(layoutText(text, scale, columns, arrow));
        // text from outside can't bring markup, and without markup the text is what's left
        const std::string clean = withoutMarkup(text);
        if (hasMarkup(clean) || clean.size() != text.size() || plainText(clean) != clean)
            std::abort();
    }

    // the UTF-8 helpers of the translations: lengths in characters, cut or padded, wrapped; the arguments of a text
    {
        const std::string text    = in.text(300);
        const size_t      length  = in.byte() % 80;
        const size_t      columns = 1 + in.byte() % 60;
        const std::string fitted  = fitText(text, length);
        if (textLength(fitted) != length || textLength(text) > text.size())
            std::abort();
        for (const std::string& line : wrapText(text, columns))
            if (textLength(line) > columns && line.find(' ') != std::string::npos)
                std::abort(); // only a single word longer than the line may be longer
        const std::string argument = in.text(40);
        const std::string filled   = tr("saved %1 settings to %2", {argument, text});
        if (filled.find(argument) == std::string::npos || filled.find(text) == std::string::npos)
            std::abort();
    }

    // the menu with settings whose labels, tooltips and effect names come from shaders
    {
        std::vector<Setting> settings;
        const int            count = in.byte() % 6;
        for (int i = 0; i < count; i++)
        {
            Setting s;
            s.effect     = in.text(12);
            s.key        = s.effect + "." + in.from("abcXYZ_09", 8);
            s.label      = in.text(40);
            s.tooltip    = in.text(150);
            const int t  = in.byte() % 4;
            s.type       = t == 0 ? Setting::Type::Float : t == 1 ? Setting::Type::Int : t == 2 ? Setting::Type::Bool : Setting::Type::Choice;
            s.components = s.type == Setting::Type::Float ? 1 + in.byte() % 4 : 1;
            s.min        = int8_t(in.byte());
            s.max        = s.min + in.byte();
            s.step       = (in.byte() % 50) / 10.0;
            if (s.type == Setting::Type::Choice)
                for (int c = 0, n = 1 + in.byte() % 4; c < n; c++)
                    s.choices.push_back(in.text(10));
            s.values   = std::vector<double>(s.components, s.min);
            s.defaults = s.values;
            // a value typed in: parse() either takes it or leaves the setting as it was
            const std::vector<double> before = s.values;
            const std::string         typed  = in.text(30);
            if (!s.parse(typed) && s.values != before)
                std::abort();
            s.configValue();
            for (int c = 0; c < s.components; c++)
            {
                s.shownValue(c);
                s.nudge(c, (in.byte() & 1) ? 1 : -1, in.byte() & 1);
            }
            settings.push_back(s);
        }
        const std::string menu = settingsMenuText(settings, in.byte() % 30, in.text(30), {}, in.text(40));
        checkBox(layoutText(menu, 1 + in.byte() % 2, 96, true));
        // the only markup in the menu is the menu's own: none comes from the shader's text
        const std::string plain = plainText(menu);
        if (hasMarkup(plain))
            std::abort();
        settingsText(settings);
    }

    // saving into a config file: what's written is read back, in its section
    {
        const std::string text    = in.text(600);
        const std::string section = (in.byte() & 1) ? in.from("abc", 3) : std::string();
        std::vector<std::pair<std::string, std::string>> values;
        for (int i = 0, n = 1 + in.byte() % 3; i < n; i++)
        {
            std::string key = in.from("abcXY_09.", 6);
            if (key.empty())
                key = "k";
            // keys are names, values anything a setting's value can be (with characters that need quotes)
            std::string value = in.from("abc019.,_-/: #=;\t", 12);
            // one value per key, as saveOptions gets them (from a map)
            values.push_back({"q" + key + std::to_string(i), value});
        }
        const std::string edited = setConfigOptionsInText(text, section, values);

        const std::string path = tempPath();
        FILE*             f    = std::fopen(path.c_str(), "wb");
        std::fwrite(edited.data(), 1, edited.size(), f);
        std::fclose(f);
        setenv("VKPOST_CONFIG_FILE", path.c_str(), 1);
        Config config;
        if (!section.empty() && !config.setActivePreset(section))
        {
            std::fprintf(stderr, "the section [%s] isn't there after saving\n", section.c_str());
            std::abort();
        }
        for (size_t v = 0; v < values.size(); v++)
        {
            // quotes keep spaces and tabs at the ends; what a config can't keep, saving leaves out
            const std::string expected = values[v].second;
            const std::string got      = config.getOption<std::string>(values[v].first, "<missing>");
            // an empty value is no value: the option's default
            if (got != expected && !(expected.empty() && got == "<missing>"))
            {
                std::fprintf(stderr, "saved %s = [%s] in [%s], read back [%s]\n", values[v].first.c_str(), expected.c_str(), section.c_str(),
                             got.c_str());
                std::abort();
            }
        }
    }
    return 0;
}
