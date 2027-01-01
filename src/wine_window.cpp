#include "wine_window.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <type_traits>

#include <dlfcn.h>
#include <link.h>

#include "app_info.hpp"
#include "logger.hpp"
#include "program_end.hpp"
#include "run_record.hpp"

namespace vkPost
{
    WindowKeeper::Do WindowKeeper::see(const Size& picture, const Size& screen, double times, const std::function<Kind()>& kind, WindowSizes& sizes, double now)
    {
        // (not always the size that it was to get: on a screen that is too small for the title it's less high)
        if (enlarged && now - since < 5.0 && picture.width > from.width && picture.height > from.height)
        {
            waiting = false;
            if (std::find(done.begin(), done.end(), picture) == done.end())
            {
                done.push_back(picture);
                sizes.add(int(picture.width), int(picture.height), int(from.width), int(from.height));
            }
            return Do::Nothing;
        }
        if (waiting)
        {
            if (picture == from && now - since < 3.0)
                return Do::Nothing;
            waiting = false;
            done.push_back(from);
            if (picture == from)
                return Do::Restore;
        }
        if (times <= 1.001 || picture.width < 257 || picture.height < 129 || picture.width > screen.width || picture.height > screen.height)
            return Do::Nothing;
        if (std::find(done.begin(), done.end(), picture) != done.end())
        {
            // a game that goes back to the size right away wants no other one
            if (enlarged && picture == from && now - since < 5.0)
                done.push_back(from);
            return Do::Nothing;
        }
        // what it was the last time
        int width = 0, height = 0;
        if (!enlarged && sizes.find(int(picture.width), int(picture.height), width, height))
        {
            done.push_back(picture);
            return Do::Nothing;
        }
        if (enlarged)
        {
            if (picture == from && now - since < 5.0)
            {
                done.push_back(picture);
                return Do::Nothing;
            }
            // later the player may have resized it. But one of these was chosen in the game
            static constexpr Size usual[] = {{640, 480},  {800, 600},  {1024, 768}, {1280, 720}, {1280, 800},  {1280, 960},  {1280, 1024}, {1360, 768}, {1366, 768},
                                             {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050}, {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600}, {3440, 1440}};
            if (std::none_of(std::begin(usual), std::end(usual), [&](const Size& size) {
                    return std::abs(int64_t(size.width) - int64_t(picture.width)) <= 1 && std::abs(int64_t(size.height) - int64_t(picture.height)) <= 1;
                }))
                return Do::Nothing;
        }
        const Kind is = kind();
        if (is == Kind::Unknown)
            return Do::Nothing;
        from = picture;
        to   = {uint32_t(std::lround(picture.width * times / 2.0)) * 2, uint32_t(std::lround(picture.height * times / 2.0)) * 2};
        if (is == Kind::Fixed)
        {
            done.push_back(picture);
            return Do::TellPlayer;
        }
        enlarged = waiting = true;
        since              = now;
        return Do::Enlarge;
    }

    namespace
    {
        // Windows' structures and numbers
        struct Rect
        {
            int32_t left, top, right, bottom;
        };
        struct WindowPlacement
        {
            uint32_t length, flags, show;
            int32_t  minimized[2], maximized[2];
            Rect     normal;
        };
        struct TitleBar
        {
            uint32_t size;
            Rect     bar;
            uint32_t states[6]; // the title bar, nothing, minimize, maximize, help, close
        };
        constexpr uint32_t stateUnavailable = 0x1, stateInvisible = 0x8000, shownNormal = 1;
        constexpr uint32_t noOrder = 0x4, noActivation = 0x10, noOwnerOrder = 0x200, later = 0x4000;

        // Wine's window library, which draws for the game in this process: its functions are those of Windows
        struct Wine
        {
            void* (*foreground)()                                                             = nullptr;
            void* (*next)(void*, void*, void*, void*, uint32_t)                               = nullptr;
            uintptr_t (*query)(void*, uint32_t)                                               = nullptr;
            int (*placement)(void*, WindowPlacement*)                                         = nullptr;
            int (*titleBar)(void*, TitleBar*)                                                 = nullptr;
            int (*setPosition)(void*, void*, int, int, int, int, uint32_t)                    = nullptr;
            char* (*thread)()                                                                 = nullptr;

            bool found() const
            {
                return foreground && next && query && placement && titleBar && setPosition && thread;
            }
        };
        const Wine& wine()
        {
            static const Wine functions = []() {
                std::string paths[2];
                dl_iterate_phdr(
                    [](dl_phdr_info* info, size_t, void* out) {
                        const char* name = info->dlpi_name ? std::strrchr(info->dlpi_name, '/') : nullptr;
                        auto*       found = static_cast<std::string*>(out);
                        if (name && !std::strcmp(name, "/win32u.so"))
                            found[0] = info->dlpi_name;
                        else if (name && !std::strcmp(name, "/ntdll.so"))
                            found[1] = info->dlpi_name;
                        return 0;
                    },
                    paths);
                Wine  all;
                void* windows = paths[0].empty() ? nullptr : dlopen(paths[0].c_str(), RTLD_NOW | RTLD_NOLOAD);
                void* system  = paths[1].empty() ? nullptr : dlopen(paths[1].c_str(), RTLD_NOW | RTLD_NOLOAD);
                if (!windows || !system)
                    return all;
                const auto get = [](auto& function, void* library, const char* name) {
                    function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name));
                };
                get(all.foreground, windows, "NtUserGetForegroundWindow");
                get(all.next, windows, "NtUserFindWindowEx");
                get(all.query, windows, "NtUserQueryWindow");
                get(all.placement, windows, "NtUserGetWindowPlacement");
                get(all.titleBar, windows, "NtUserGetTitleBarInfo");
                get(all.setPosition, windows, "NtUserSetWindowPos");
                get(all.thread, system, "NtCurrentTeb");
                return all;
            }();
            return functions;
        }

        // this program's window with a title that shows a picture of this size, the one in front if there are more
        void* windowOf(const WindowKeeper::Size& picture, WindowPlacement& placement)
        {
            const Wine& w      = wine();
            char*       thread = w.thread();
            if (!thread)
                return nullptr;
            // (the process of a thread, in the block that Windows has for each)
            const uintptr_t process = *reinterpret_cast<uintptr_t*>(thread + (sizeof(void*) == 8 ? 0x40 : 0x20));
            const auto      shows   = [&](void* window) {
                if (!window || (w.query(window, 0) & 0xFFFFFFFF) != (process & 0xFFFFFFFF))
                    return false;
                placement        = {};
                placement.length = sizeof(placement);
                if (!w.placement(window, &placement) || placement.show != shownNormal)
                    return false;
                const int64_t frameWidth  = int64_t(placement.normal.right) - placement.normal.left - picture.width;
                const int64_t frameHeight = int64_t(placement.normal.bottom) - placement.normal.top - picture.height;
                return frameWidth >= 0 && frameWidth <= 64 && frameHeight > 0 && frameHeight <= 160;
            };
            if (void* window = w.foreground(); shows(window))
                return window;
            void* window = nullptr;
            for (int i = 0; i < 200 && (window = w.next(nullptr, window, nullptr, nullptr, 0)); i++)
                if (shows(window))
                    return window;
            return nullptr;
        }

        std::string text(const WindowKeeper::Size& size)
        {
            return std::to_string(size.width) + "x" + std::to_string(size.height);
        }
    } // namespace

    std::string wineWindowFrame(uint32_t width, uint32_t height, bool onScreen)
    {
        static std::atomic<uint32_t> frames{0};
        static std::atomic<uint32_t> lastSize{0}, misses{0};
        // (the first ones may be of a window that isn't there for long. And a game without such a window isn't asked that often)
        const uint32_t frame = frames++, size = width << 16 ^ height;
        if (lastSize.exchange(size) != size)
            misses = 0;
        if (frame < 20 || frame % (misses < 50 ? 10 : 200))
            return "";
        static const auto windowsScreen = reinterpret_cast<int (*)(uint32_t*, uint32_t*, uint32_t*, uint32_t*)>(dlsym(RTLD_DEFAULT, "vkPostWindowsScreen"));
        if (!windowsScreen || !wine().found())
            return "";
        WindowKeeper::Size screen, desktop;
        if (!windowsScreen(&screen.width, &screen.height, &desktop.width, &desktop.height) || !screen.width || !screen.height)
            return "";
        const double times = std::max(double(desktop.width) / screen.width, double(desktop.height) / screen.height);

        if (onScreen)
        {
            width  = uint32_t(std::lround(width * times));
            height = uint32_t(std::lround(height * times));
        }
        static std::mutex            mutex;
        std::unique_lock<std::mutex> lock(mutex, std::try_to_lock);
        if (!lock.owns_lock())
            return "";
        static WindowKeeper keeper;
        static WindowSizes  sizes = WindowSizes::load();
        static void*        changed = nullptr;
        static Rect         was     = {};

        const WindowKeeper::Size picture = {width, height};
        WindowPlacement          placement;
        void*                    window = nullptr;
        const auto               kind   = [&]() {
            window = windowOf(picture, placement);
            if (!window)
            {
                misses++;
                return WindowKeeper::Kind::Unknown;
            }
            TitleBar bar = {};
            bar.size     = sizeof(bar);
            // one that can be maximized can have any size
            return wine().titleBar(window, &bar) && !(bar.states[3] & (stateUnavailable | stateInvisible)) ? WindowKeeper::Kind::Resizable : WindowKeeper::Kind::Fixed;
        };
        const std::string before = sizes.text();
        const double      now    = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto        what   = keeper.see(picture, screen, times, kind, sizes, now);
        if (sizes.text() != before)
            sizes.save();
        // the window's thread does it when it gets to it: this one may be the one that it waits for
        constexpr uint32_t how = noOrder | noActivation | noOwnerOrder | later;
        if (what == WindowKeeper::Do::Enlarge)
        {
            const Rect& now   = placement.normal;
            const int   outerWidth = now.right - now.left + int(keeper.target().width) - int(width), outerHeight = now.bottom - now.top + int(keeper.target().height) - int(height);
            // around the same point, as far as there's room
            const int x = std::clamp((now.left + now.right - outerWidth) / 2, std::min(now.left, 0), std::max(0, int(desktop.width) - outerWidth));
            const int y = std::clamp((now.top + now.bottom - outerHeight) / 2, std::min(now.top, 0), std::max(0, int(desktop.height) - outerHeight));
            changed     = window;
            was         = now;
            Logger::info("supersampling: the window gets " + text(keeper.target()) + " pixels, so that it's as large on the screen as with " + text(picture) + " before");
            wine().setPosition(window, nullptr, x, y, outerWidth, outerHeight, how);
        }
        else if (what == WindowKeeper::Do::Restore && changed)
        {
            Logger::warn("supersampling: the game goes on drawing " + text(picture) + " in its window, whatever size it has");
            wine().setPosition(changed, nullptr, was.left, was.top, was.right - was.left, was.bottom - was.top, how);
            changed = nullptr;
        }
        else if (what == WindowKeeper::Do::TellPlayer)
        {
            const std::string message = "supersampling: choose " + text(keeper.target()) + " in the game for a window as large as before";
            Logger::info(message + " (it's " + text({uint32_t(std::lround(width / times)), uint32_t(std::lround(height / times))}) + " on the screen now)");
            // on the screen once, not with every start
            const std::string folder = RunRecord::folder();
            const std::string file   = folder.empty() ? "" : folder.substr(0, folder.rfind('/')) + "/told-" + RunRecord::fileName(currentAppName());
            if (!file.empty() && !std::ifstream(file))
            {
                std::ofstream(file) << message << "\n";
                return message;
            }
        }
        return "";
    }
} // namespace vkPost
