#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vulkan_include.hpp"

namespace vkPost
{
    // The directory for screenshots: screenshotDir from the config if set, else the XDG pictures directory
    // ($XDG_CONFIG_HOME/user-dirs.dirs, ~/Pictures if there is none) + "/vkPost"
    std::string getDefaultScreenshotDirectory();

    // <dir>/<app>_<date>_<time>-<milliseconds><suffix>.png
    std::string makeScreenshotPath(const std::string& directory, const std::string& appName, const std::string& suffix);

    // Converts and writes PNG files on a background thread, so a screenshot doesn't stall the game for the encoding.
    // Results are picked up with takeResults(), e.g. to show them on screen.
    namespace ScreenshotWriter
    {
        // hdrFile: an HDR frame (HDR10 or scRGB) is also saved as an HDR PNG, <name>_hdr.png
        void queue(std::vector<uint8_t> pixels,
                   uint32_t             width,
                   uint32_t             height,
                   VkFormat             format,
                   VkColorSpaceKHR      colorSpace,
                   std::string          path,
                   bool                 hdrFile = false);

        // messages about finished screenshots since the last call
        std::vector<std::string> takeResults();

        // waits until every queued screenshot is written
        void flush();
    } // namespace ScreenshotWriter

    // Writes an 8-bit RGB PNG, creating the directory if needed. Returns an error message, empty on success.
    std::string writePng(const std::string& path, const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height);

    // Writes an HDR10 PNG: 16 bit RGB PQ code values in BT.2020, marked with a cICP chunk (as HDR viewers and browsers
    // read them) and the content light level (cLLi). Returns an error message, empty on success.
    std::string writeHdr10Png(const std::string&           path,
                              const std::vector<uint16_t>& rgb,
                              uint32_t                     width,
                              uint32_t                     height,
                              float                        maxContentLight,
                              float                        maxFrameAverageLight);
} // namespace vkPost
