#include "supersampled_modes.hpp"

#include <atomic>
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
#include "runtime_control.hpp"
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

        // Wine's own programs of the desktop
        bool ofTheDesktop()
        {
            const std::string app = currentAppName();
            for (const char* own : {"explorer", "tabtip", "start", "wineboot", "rundll32", "services", "winedevice", "conhost"})
                if (app == own)
                    return true;
            return false;
        }

        // supersampling from the config for this program, and whether it can be done here
        Supersampling configured(const char* library)
        {
            // (Wine's desktop starts before the game, whose name the vkpost command knows)
            const char*         game = ofTheDesktop() ? std::getenv("VKPOST_WINDOWS_GAME") : nullptr;
            Config              config(true, game ? game : "");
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

    namespace
    {
        // the library a function of ours was called from, if it's Wine's window library
        const char* windowLibrary(const void* caller)
        {
            Dl_info from = {};
            if (!inWine() || !dladdr(caller, &from) || !from.dli_fname)
                return nullptr;
            const char* name = std::strrchr(from.dli_fname, '/');
            return std::strcmp(name ? name + 1 : from.dli_fname, "win32u.so") == 0 ? from.dli_fname : nullptr;
        }

        bool named(const char16_t* name, size_t bytes, const char* expected)
        {
            const size_t length = std::strlen(expected);
            if (!name || bytes != length * sizeof(char16_t))
                return false;
            for (size_t i = 0; i < length; i++)
                if (name[i] != static_cast<unsigned char>(expected[i]))
                    return false;
            return true;
        }
    } // namespace

    namespace
    {
        // of the first screen, where games are
        std::atomic<uint64_t> currentMode{0}, screenSize{0}, largerSize{0};
        // of the screen whose list was made last
        thread_local uint64_t listedScreen = 0, listedLarger = 0;

        const Supersampling& configuredOnce(const char* library)
        {
            static const Supersampling supersampling = configured(library);
            return supersampling;
        }
    }

    bool windowsScreen(uint32_t& width, uint32_t& height, uint32_t& desktopWidth, uint32_t& desktopHeight) noexcept
    {
        const uint64_t screen = screenSize, mode = currentMode, desktop = mode ? mode : largerSize.load();
        width         = uint32_t(screen >> 32);
        height        = uint32_t(screen);
        desktopWidth  = uint32_t(desktop >> 32);
        desktopHeight = uint32_t(desktop);
        return screen != 0;
    }

    void windowsMode(uint32_t& width, uint32_t& height) noexcept
    {
        const uint64_t mode = currentMode;
        width               = uint32_t(mode >> 32);
        height              = uint32_t(mode);
    }

    bool scalesForProton(const void* caller) noexcept
    {
        try
        {
            const char* driver = std::getenv("WINE_GRAPHICS_DRIVER");
            if (!driver || std::strcmp(driver, "wayland") != 0 || !windowLibrary(caller))
                return false;
            Config            config(true);
            const std::string upscale = config.getOption<std::string>("upscale", "off");
            return !isBypassed(&config) && !upscale.empty() && upscale != "off" && !config.getOption<std::string>("renderResolution", "").empty()
                   && !parseSupersampling(config.getOption<std::string>("supersampling", "off")).on();
        }
        catch (...)
        {
            return false;
        }
    }

    bool largerDesktop(const void* key, const char16_t* name, size_t nameBytes, const void* data, size_t bytes, void* value, const void* caller) noexcept
    {
        // Wine finds a screen: "Physical" is what it really has. The first time "Registry" follows, the desktop's resolution
        // (which it goes back to after a game), then "Current", what programs see now. Later "Registry" isn't written there,
        // and "Current" is what a program has chosen. But after every change of a screen it finds all of them again, and puts
        // those beside the first one where they really are
        thread_local const void*    screen = nullptr;
        thread_local ScreenSettings real;
        thread_local bool           first = false;
        try
        {
            if (named(name, nameBytes, "EDID") && data && bytes <= largestValue)
            {
                const char* library = windowLibrary(caller);
                if (!library)
                    return false;
                std::memcpy(value, data, bytes);
                const Supersampling supersampling = configuredOnce(library);
                return supersampling.on() && enlargeMonitor(supersampling, value, bytes);
            }
            ScreenSettings settings;
            if (!settings.read(data, bytes))
                return false;
            const bool physical = named(name, nameBytes, "Physical"), current = named(name, nameBytes, "Current");
            if (!physical && !current && !named(name, nameBytes, "Registry"))
                return false;
            const char* library = windowLibrary(caller);
            if (!library)
                return false;
            const bool firstScreen = settings.x == 0 && settings.y == 0;
            if (current && firstScreen)
                currentMode = uint64_t(settings.width) << 32 | settings.height;
            if (physical)
            {
                screen = key;
                real   = settings;
                first  = false;
                if (firstScreen && listedScreen == (uint64_t(real.width) << 32 | real.height))
                {
                    screenSize = listedScreen;
                    largerSize = listedLarger;
                }
                return false;
            }
            // what a program has chosen, for the log
            static std::atomic<uint64_t> told{0};
            if (current && firstScreen && !(screen && screen == key) && told.exchange(currentMode) != currentMode && configuredOnce(library).on())
                Logger::info("supersampling: the resolution is " + std::to_string(settings.width) + "x" + std::to_string(settings.height) + " now");
            const bool found = screen && screen == key, asItIs = settings.width == real.width && settings.height == real.height;
            if (!current)
                first = found && asItIs;
            else
                screen = nullptr;
            if (!found)
                return false;
            const Supersampling supersampling = configuredOnce(library);
            if (!supersampling.on())
                return false;
            thread_local ScreenSettings primary, primaryLarger;
            ScreenSettings              larger = real;
            if (!larger.enlarge(supersampling, primary, primaryLarger))
                return false;
            if (real.x == 0 && real.y == 0)
            {
                primary       = real;
                primaryLarger = larger;
            }
            const bool enlarged = settings.width == larger.width && settings.height == larger.height;
            if (enlarged && settings.x == real.x && settings.y == real.y && (larger.x != real.x || larger.y != real.y))
            {
                std::memcpy(value, data, bytes);
                larger.write(value);
                return true;
            }
            if (!first || !asItIs)
                return false;
            settings = larger;
            if (current && firstScreen)
                currentMode = uint64_t(settings.width) << 32 | settings.height;
            std::memcpy(value, data, bytes);
            settings.write(value);
            if (current)
                Logger::info("supersampling: the Windows desktop has " + std::to_string(settings.width) + "x" + std::to_string(settings.height)
                             + " pixels, the screen " + std::to_string(real.width) + "x" + std::to_string(real.height));
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    void addSupersampledMode(void* modes, size_t count, size_t size, const void* caller) noexcept
    {
        try
        {
            const char* library = windowLibrary(caller);
            if (!library)
                return;
            static std::mutex           mutex;
            std::lock_guard<std::mutex> lock(mutex);
            uint32_t                    width = 0, height = 0, screenWidth = 0, screenHeight = 0;
            if (!vkPost::addSupersampledMode(modes, count, size, configuredOnce(library), width, height, &screenWidth, &screenHeight))
                return;
            listedScreen = uint64_t(screenWidth) << 32 | screenHeight;
            listedLarger = uint64_t(width) << 32 | height;
            // (the first screen's list is the first one)
            if (!screenSize)
            {
                screenSize = listedScreen;
                largerSize = listedLarger;
            }
            // (Wine's desktop sets the one that it starts with)
            static const bool desktop   = ofTheDesktop();
            static uint32_t   toldWidth = 0, toldHeight = 0;
            if (!desktop && (width != toldWidth || height != toldHeight))
                Logger::info("supersampling: " + std::to_string(width) + "x" + std::to_string(height)
                             + " is in the game's list of resolutions");
            toldWidth  = width;
            toldHeight = height;
        }
        catch (...)
        {
            // the list stays as it is
        }
    }
} // namespace vkPost::gl
