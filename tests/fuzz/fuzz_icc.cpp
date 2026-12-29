// libFuzzer harness for vkPost's ICC profile reader (src/icc_profile.cpp): screen profiles are files from anywhere
// (calibration software, downloads), a broken one has to end in an error message, never in a crash or a hang.
//   clang++ -g -O1 -std=c++20 -fsanitize=fuzzer,address,undefined -Isrc -Isrc/stb -Ibuild/src tests/fuzz/fuzz_icc.cpp \
//       src/icc_profile.cpp src/effect_params.cpp src/lut_cube.cpp src/config.cpp src/logger.cpp src/app_info.cpp \
//       stb_image.o -o fuzz_icc
#include "icc_profile.hpp"
#include "logger.hpp"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace vkPost
{
    Logger Logger::s_instance;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    vkPost::IccProfile profile;
    try
    {
        profile = vkPost::parseIccProfile(std::vector<uint8_t>(data, data + size));
    }
    catch (const std::runtime_error&)
    {
        return 0;
    }
    // a profile that was read gives a LUT of values in 0..1 (half floats: no sign, no more than 1.0, not NaN or
    // infinite), with and without its calibration curves
    for (bool calibration : {false, true})
    {
        vkPost::LutData lut;
        try
        {
            lut = vkPost::screenProfileLut(profile, calibration, 9);
        }
        catch (const std::runtime_error&)
        {
            return 0; // primaries that can't be inverted
        }
        if (lut.size != 9 || lut.rgba.size() != size_t(9 * 9 * 9 * 4))
            std::abort();
        for (uint16_t half : lut.rgba)
            if (half > 0x3C00)
                std::abort();
    }
    return 0;
}
