#include "supersampled_modes.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>

#include <dlfcn.h>

#include "app_info.hpp"
#include "config.hpp"
#include "logger.hpp"
#include "program_end.hpp"
#include "supersampling.hpp"

namespace vkPost::gl
{
    namespace
    {
        // Proton 10 and later: Wine's window library never changes the screen's mode, it scales the picture to the screen,
        // so a mode the screen doesn't have works like any other. Its own setting for the list says that it's one of them
        bool scalesEveryMode(const char* library)
        {
            std::ifstream     file(library, std::ios::binary);
            const std::string content{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            return content.find("EmulateModelist") != std::string::npos;
        }

        // supersampling from the config for this program, and whether it can be done here
        Supersampling configured(const char* library)
        {
            // Wine's own programs of the desktop
            const std::string app = currentAppName();
            for (const char* own : {"explorer", "tabtip", "start", "wineboot", "rundll32", "services", "winedevice", "conhost"})
                if (app == own)
                    return {};
            Config              config(true);
            std::string         error;
            const Supersampling supersampling = parseSupersampling(config.getOption<std::string>("supersampling", "off"), &error);
            if (!error.empty())
                Logger::err(error);
            if (!supersampling.on())
                return {};
            if (std::getenv("GAMESCOPE_WAYLAND_DISPLAY"))
            {
                Logger::warn("supersampling: gamescope scales Windows games itself, set the resolution there (on the Steam Deck: Game "
                             "Resolution in the game's properties in Steam, elsewhere gamescope's -w and -h)");
                return {};
            }
            if (!scalesEveryMode(library))
            {
                Logger::warn("supersampling: Windows games need Proton 10 or later (or gamescope)");
                return {};
            }
            return supersampling;
        }
    } // namespace

    void addSupersampledMode(void* modes, size_t count, size_t size, const void* caller) noexcept
    {
        try
        {
            Dl_info from = {};
            if (!inWine() || !dladdr(caller, &from) || !from.dli_fname)
                return;
            const char* name = std::strrchr(from.dli_fname, '/');
            if (std::strcmp(name ? name + 1 : from.dli_fname, "win32u.so") != 0)
                return;
            static std::mutex           mutex;
            std::lock_guard<std::mutex> lock(mutex);
            static const Supersampling  supersampling = configured(from.dli_fname);
            uint32_t                    width = 0, height = 0;
            if (!vkPost::addSupersampledMode(modes, count, size, supersampling, width, height))
                return;
            static uint32_t toldWidth = 0, toldHeight = 0;
            if (width != toldWidth || height != toldHeight)
                Logger::info("supersampling: " + std::to_string(width) + "x" + std::to_string(height)
                             + " is in the game's list of resolutions, choose it there (fullscreen)");
            toldWidth  = width;
            toldHeight = height;
        }
        catch (...)
        {
            // the list stays as it is
        }
    }
} // namespace vkPost::gl
