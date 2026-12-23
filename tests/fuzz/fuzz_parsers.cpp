// libFuzzer harness for the parsers that read user files: the config file, .cube LUTs and key names.
// Build and run (from the source directory, after meson setup build):
//   clang++ -g -O1 -std=c++17 -fsanitize=fuzzer,address,undefined -Isrc -Ibuild/src tests/fuzz/fuzz_parsers.cpp \
//       src/config.cpp src/logger.cpp src/lut_cube.cpp src/keyboard_input.cpp src/keyboard_input_x11.cpp -lX11 -o fuzz_parsers
//   mkdir -p corpus && cp config/vkPost.conf corpus/ && ./fuzz_parsers -max_total_time=120 corpus
#include "config.hpp"
#include "keyboard_input.hpp"
#include "logger.hpp"
#include "lut_cube.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace vkPost
{
    Logger Logger::s_instance;
}

namespace
{
    std::string writeTemp(const uint8_t* data, size_t size)
    {
        static std::string path;
        if (path.empty())
        {
            char pattern[] = "/tmp/vkpost-fuzz-XXXXXX";
            int  fd        = mkstemp(pattern);
            close(fd);
            path = pattern;
            setenv("VKPOST_LOG_LEVEL", "none", 1);
            setenv("XDG_CONFIG_HOME", "/nonexistent", 1);
            setenv("XDG_DATA_HOME", "/nonexistent", 1);
            unsetenv("VKPOST_CONFIG");
            unsetenv("VKBASALT_CONFIG");
        }
        FILE* f = std::fopen(path.c_str(), "wb");
        std::fwrite(data, 1, size, f);
        std::fclose(f);
        return path;
    }
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    using namespace vkPost;
    std::string path = writeTemp(data, size);

    // config file
    setenv("VKPOST_CONFIG_FILE", path.c_str(), 1);
    {
        Config config;
        for (const char* key : {"effects", "casSharpness", "toggleKey", "presets", "lutFile", "a", "smaaMaxSearchSteps"})
        {
            config.getOption<std::string>(key);
            config.getOption<float>(key, 1.0f);
            config.getOption<int32_t>(key, 1);
            config.getOption<bool>(key, false);
            config.getOption<std::vector<std::string>>(key);
        }
        for (const auto& preset : config.getPresetNames())
        {
            config.setActivePreset(preset);
            config.getOption<std::vector<std::string>>("effects");
        }
    }

    // the same bytes as VKPOST_CONFIG
    {
        std::string env(reinterpret_cast<const char*>(data), size);
        if (env.find('\0') == std::string::npos)
        {
            setenv("VKPOST_CONFIG", env.c_str(), 1);
            Config config;
            config.getOption<std::vector<std::string>>("effects");
            unsetenv("VKPOST_CONFIG");
        }
    }

    // .cube LUT
    try
    {
        LutCube lut(path);
        if (lut.colorCube.size() != size_t(lut.size) * lut.size * lut.size * 4)
            std::abort();
    }
    catch (const std::exception&)
    {
    }

    // key names
    parseKeyBinding(std::string(reinterpret_cast<const char*>(data), std::min<size_t>(size, 64)));
    return 0;
}
