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
        struct Options
        {
            bool hdrFile   = false; // an HDR frame (HDR10 or scRGB) is also saved as an HDR file, <name>_hdr.avif or .png
            bool hdrAvif   = true;  // the HDR file as AVIF (if libavif is there, else PNG)
            bool clipboard = false; // the PNG into the clipboard
        };
        void queue(std::vector<uint8_t> pixels,
                   uint32_t             width,
                   uint32_t             height,
                   VkFormat             format,
                   VkColorSpaceKHR      colorSpace,
                   std::string          path,
                   Options              options = {});

        struct Result
        {
            std::string message; // for the screen and the log, in the language of the menu
            bool        error = false;
        };
        // the finished screenshots since the last call
        std::vector<Result> takeResults();

        // waits until every queued screenshot is written
        void flush();
        // the same before the program ends or the library is unloaded; screenshots after it aren't written
        void finish();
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
