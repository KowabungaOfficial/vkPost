#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vkPost
{
    // whether HDR screenshots can be saved as AVIF: libavif 1.x with an AV1 encoder is installed (why not in reason)
    bool avifAvailable(std::string* reason = nullptr);

    // Writes an HDR10 AVIF: the 16 bit RGB PQ code values (BT.2020) of convertToHdr10Rgb16 as 12-bit 4:4:4, marked as PQ
    // and BT.2020 with the content light level, as HDR viewers and browsers read it. Much smaller than the HDR PNG.
    // Returns an error message, empty on success.
    std::string writeHdr10Avif(const std::string&           path,
                               const std::vector<uint16_t>& rgb,
                               uint32_t                     width,
                               uint32_t                     height,
                               float                        maxContentLight,
                               float                        maxFrameAverageLight);
} // namespace vkPost
