#include "x11_screen.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "app_info.hpp"
#include "config.hpp"
#include "larger_screen.hpp"
#include "logger.hpp"
#include "offscreen.hpp"
#include "program_end.hpp"
#include "real_function.hpp"
#include "run_record.hpp"
#include "runtime_control.hpp"
#include "supersampling.hpp"
#include "upscaling.hpp"
#include "x11_client.hpp"
#include "x11_types.hpp"

using namespace vkPost;
using namespace vkPost::gl;
using namespace vkPost::gl::x11types;

namespace
{
    template<typename T>
    T as(void* function)
    {
        return reinterpret_cast<T>(function);
    }

#define VKPOST_REAL(name, library) RealFunction real_##name{#name, library};
    // libX11's; the types come from its header
#define VKPOST_X11(X) \
    X(XOpenDisplay) X(XCloseDisplay) X(XCreateWindow) X(XCreateSimpleWindow) X(XDestroyWindow) X(XMoveWindow) X(XResizeWindow) X(XMoveResizeWindow) \
    X(XConfigureWindow) X(XReconfigureWMWindow) X(XReparentWindow) X(XGetWindowAttributes) X(XGetGeometry) X(XQueryPointer) \
    X(XTranslateCoordinates) X(XWarpPointer) X(XSetWMNormalHints) X(XSetWMSizeHints) X(XSetNormalHints) X(XSetWMProperties) \
    X(Xutf8SetWMProperties) X(XmbSetWMProperties) X(XSetStandardProperties) X(XGetWMNormalHints) X(XGetWindowProperty) X(XNextEvent) X(XPeekEvent) \
    X(XIfEvent) X(XCheckIfEvent) X(XPeekIfEvent) X(XWindowEvent) X(XCheckWindowEvent) X(XMaskEvent) X(XCheckMaskEvent) X(XCheckTypedEvent) \
    X(XCheckTypedWindowEvent) X(XGetEventData) X(XSendEvent) X(XPutBackEvent) X(XPutImage) X(XDrawString) X(XDrawImageString) \
    X(Xutf8DrawString) X(XmbDrawString) X(XGetImage) X(XGetSubImage)
#define VKPOST_X11_REAL(name) VKPOST_REAL(name, X11)
    VKPOST_X11(VKPOST_X11_REAL)
#define VKPOST_CALL(name) as<decltype(&::name)>(real_##name.get())

    VKPOST_REAL(XSetEventQueueOwner, X11)
    VKPOST_REAL(XShmPutImage, XEXT)
    VKPOST_REAL(XShmGetImage, XEXT)
    VKPOST_REAL(XdbeAllocateBackBufferName, XEXT)
    VKPOST_REAL(XRRGetScreenResources, XRANDR)
    VKPOST_REAL(XRRGetScreenResourcesCurrent, XRANDR)
    VKPOST_REAL(XRRGetOutputInfo, XRANDR)
    VKPOST_REAL(XRRGetCrtcInfo, XRANDR)
    VKPOST_REAL(XRRSetCrtcConfig, XRANDR)
    VKPOST_REAL(XRRSetScreenSize, XRANDR)
    VKPOST_REAL(XRRGetScreenSizeRange, XRANDR)
    VKPOST_REAL(XRRGetMonitors, XRANDR)
    VKPOST_REAL(XRRConfigSizes, XRANDR)
    VKPOST_REAL(XRRSizes, XRANDR)
    VKPOST_REAL(XRRSetScreenConfig, XRANDR)
    VKPOST_REAL(XRRSetScreenConfigAndRate, XRANDR)
    VKPOST_REAL(XineramaQueryScreens, XINERAMA)
    VKPOST_REAL(XF86VidModeGetModeLine, XVIDMODE)
    VKPOST_REAL(XF86VidModeGetAllModeLines, XVIDMODE)
    VKPOST_REAL(XF86VidModeSwitchToMode, XVIDMODE)
    VKPOST_REAL(XF86VidModeGetViewPort, XVIDMODE)
    VKPOST_REAL(XF86VidModeSetViewPort, XVIDMODE)
    VKPOST_REAL(XIQueryPointer, XINPUT)
    VKPOST_REAL(XIWarpPointer, XINPUT)
    VKPOST_REAL(XFixesCreatePointerBarrier, XFIXES)
    VKPOST_REAL(XGetXCBConnection, X11XCB)

    // What a real function of the X libraries calls itself isn't the game: it may be another function that has a hook
    thread_local int inside = 0;
    struct Inside
    {
        Inside()
        {
            inside++;
        }
        ~Inside()
        {
            inside--;
        }
    };

    struct WindowInfo
    {
        int  askedWidth = 0, askedHeight = 0; // what the game made it
        int  toldWidth = 0, toldHeight = 0;   // what the game knows
        int  realWidth = 0, realHeight = 0;   // as far as it was seen
        bool real = false;                    // no OpenGL window: it is what it is
        bool drawn = false;                   // OpenGL draws into it
        // A window that fits on the screen is as large there as the game made it, and the game sees that it has become that much
        // larger, as if the window manager had done it
        bool kept = false;
        bool child = false; // in another window
        bool fixed = false; // the game draws at the size it asked for, whatever it's told: this is its size, while it has it
        int  again = 0;     // how often the game wanted its own size back
        int  steadyWidth = 0, steadyHeight = 0, steady = 0; // what it was told, and for how many frames
        int  frames = 0;                                    // it has drawn
        int  lastWidth = 0, lastHeight = 0, lastRealWidth = 0, lastRealHeight = 0; // that it was told as a window, and didn't choose

        bool ownSize() const
        {
            return realWidth == askedWidth && realHeight == askedHeight;
        }
        // the game sees what it is, and will
        bool staysItself() const
        {
            return real || (fixed && ownSize());
        }
        // the same, or the game wasn't told yet that it's larger
        bool itself() const
        {
            return staysItself() || (kept && ownSize() && toldWidth == askedWidth && toldHeight == askedHeight);
        }
    };

    // A connection to the X server with a larger screen. Never freed: other threads may still be about to use it.
    // No X function is called with its lock: Xlib has a lock of its own, which the game may have already.
    struct Connection
    {
        std::atomic<Display*> display{nullptr};
        std::atomic<bool>     off{false}; // everything is real again
        LargerScreen          screen;
        int                   rootWidth = 0, rootHeight = 0; // real
        int                   randrEvents = -1, inputOpcode = -1;
        Atom                  workArea = 0, frameExtents = 0, desktopGeometry = 0, desktopViewport = 0, dndPosition = 0, moveResize = 0, moveResizeWindow = 0;

        std::mutex                                                  mutex;
        std::unordered_map<Window, WindowInfo>                      windows;
        std::set<Window>                                            roots;
        std::set<XID>                                               noWindows; // that OpenGL drew into: pixmaps, pbuffers
        LargerPointer                                               pointer;
        std::unordered_map<XID, std::pair<unsigned, unsigned>>      modes; // real sizes
        std::map<void*, std::vector<ScreenSize>>                    sizes; // of RandR 1.0's lists
        WindowSizes                                                 windowSizes; // that only vkPost gave to windows
        bool                                                        windowSizesChanged = false;
        x11screen::Size                                             latestTold, latestReal; // of the window that was drawn last, as above
        int                                                         frames = 0;             // in all windows
    };
    constexpr int            maxConnections = 32;
    std::atomic<Connection*> connections[maxConnections];
    std::atomic<int>         largerCount{0}; // the connections that have a larger screen

    Connection* connectionOf(Display* display)
    {
        if (!largerCount.load(std::memory_order_relaxed) || inside)
            return nullptr;
        for (auto& slot : connections)
        {
            Connection* c = slot.load(std::memory_order_acquire);
            if (c && c->display.load(std::memory_order_relaxed) == display)
                return c->off.load(std::memory_order_relaxed) ? nullptr : c;
        }
        return nullptr;
    }

    const char* moduleOf(const void* address)
    {
        Dl_info info = {};
        return dladdr(address, &info) && info.dli_fname ? info.dli_fname : "";
    }

    bool startsWith(const char* text, const char* start)
    {
        return std::strncmp(text, start, std::strlen(start)) == 0;
    }

    // The graphics driver, overlays and vkPost call libX11 too, with the game's connection: they need the real numbers
    bool isDriver(const char* module)
    {
        const char* slash = std::strrchr(module, '/');
        const char* file  = slash ? slash + 1 : module;
        for (const char* start : {"libGL", "libEGL", "libOpenGL", "libnvidia", "libgallium", "libvulkan", "libvkpost", "libMangoHud", "gameoverlayrenderer", "libOpenCL"})
            if (startsWith(file, start))
                return true;
        return std::strstr(file, "_dri.so") != nullptr;
    }

    // What the functions in place of X11's do with their tables must not end the game when there's no memory for it: an exception
    // would go through Xlib and the game
    template<typename F>
    void whenThereIsMemory(F&& f)
    {
        try
        {
            f();
        }
        catch (const std::bad_alloc&)
        {
        }
    }

    bool fromDriver(const void* caller)
    {
        // the answers of the addresses that were asked last
        static std::atomic<uintptr_t> known[64];
        const uintptr_t               address = uintptr_t(caller);
        auto&                         slot    = known[(address >> 4 ^ address >> 10) % 64];
        const uintptr_t               entry   = slot.load(std::memory_order_relaxed);
        if (entry >> 1 == address << 1 >> 1 && entry)
            return entry & 1;
        const bool driver = isDriver(moduleOf(caller));
        slot.store(address << 1 | (driver ? 1 : 0), std::memory_order_relaxed);
        return driver;
    }

    // whether a file has one of these texts in it
    bool fileHas(const char* path, std::initializer_list<const char*> texts)
    {
        const int file = open(path, O_RDONLY | O_CLOEXEC);
        if (file < 0)
            return false;
        struct stat status = {};
        bool        found  = false;
        if (fstat(file, &status) == 0 && status.st_size > 0)
        {
            void* content = mmap(nullptr, size_t(status.st_size), PROT_READ, MAP_PRIVATE, file, 0);
            if (content != MAP_FAILED)
            {
                for (const char* text : texts)
                    found = found || memmem(content, size_t(status.st_size), text, std::strlen(text));
                munmap(content, size_t(status.st_size));
            }
        }
        close(file);
        return found;
    }

    // Whether the program may draw with OpenGL: it has a library for it, or the one that connects (the program itself, with
    // SDL or GLFW in it) loads OpenGL later. Not the small programs that a game's start script calls (xrandr, wmctrl).
    bool knowsOpenGL(const std::string& caller)
    {
        bool found = false;
        dl_iterate_phdr(
            [](dl_phdr_info* info, size_t, void* result) {
                const char* slash = info->dlpi_name ? std::strrchr(info->dlpi_name, '/') : nullptr;
                const char* file  = slash ? slash + 1 : info->dlpi_name ? info->dlpi_name : "";
                for (const char* start : {"libGL", "libEGL", "libOpenGL", "libepoxy", "libSDL", "libglfw"})
                    if (startsWith(file, start))
                        *static_cast<bool*>(result) = true;
                return 0;
            },
            &found);
        const auto loads = [](const char* path) { return fileHas(path, {"libGL.so", "glXGetProcAddress", "libEGL.so"}); };
        return found || loads("/proc/self/exe") || (!caller.empty() && loads(caller.c_str()));
    }

    // Chromium and everything that is made with it (browsers, Electron apps) has an option of that name. It asks for the kind of
    // session, too, but knows its windows by other ways than vkPost changes
    bool isChromium()
    {
        struct stat status = {};
        return stat("/proc/self/exe", &status) == 0 && status.st_size > (50 << 20) && fileHas("/proc/self/exe", {"ozone-platform"});
    }

    // toolkits draw their windows themselves, without OpenGL or into a part of them, and Firefox (libxul) is one, too
    bool isToolkit(const std::string& module)
    {
        const size_t slash = module.rfind('/');
        const char*  file  = module.c_str() + (slash == std::string::npos ? 0 : slash + 1);
        for (const char* start : {"libgdk", "libgtk", "libQt", "libqxcb", "libwx", "libfltk", "libawt", "libcairo", "libva", "libvdpau", "libcanberra", "libpulse",
                                  "libxdo", "libibus", "libfcitx", "libcef", "libxul"})
            if (startsWith(file, start))
                return true;
        return false;
    }

    std::atomic<const char*> reason{""};

    // Java programs with LWJGL 2 (Minecraft up to 1.12) start xrandr and read what it says about the screen. A program with a
    // larger screen has a file in memory with this name and its `supersampling`, which goes with it, and xrandr looks for it
    // in the programs that it was started by.
    constexpr char   markName[] = "vkPost-supersampling=";
    std::atomic<int> mark{-1};

    void setMark(const std::string& supersampling)
    {
#ifdef SYS_memfd_create
        const int file = int(syscall(SYS_memfd_create, (markName + supersampling).c_str(), 1u /* MFD_CLOEXEC */));
        int       none = -1;
        if (file >= 0 && !mark.compare_exchange_strong(none, file))
            close(file);
#endif
    }
    void removeMark()
    {
        if (const int file = mark.exchange(-1); file >= 0)
            close(file);
    }

    std::string nameOfProgram()
    {
        std::error_code error;
        return std::filesystem::read_symlink("/proc/self/exe", error).filename().string();
    }

    // `supersampling` of the game that started this program, itself or with a shell, "" if there is none
    std::string markOfGame()
    {
        pid_t pid = getppid();
        for (int up = 0; up < 4 && pid > 1; up++)
        {
            const std::string process = "/proc/" + std::to_string(pid);
            std::error_code   error;
            for (std::filesystem::directory_iterator it(process + "/fd", error), end; !error && it != end; it.increment(error))
            {
                std::error_code   none;
                const std::string target = std::filesystem::read_symlink(it->path(), none).string();
                const size_t      start  = target.find(markName);
                if (none || start == std::string::npos || !startsWith(target.c_str(), "/memfd:"))
                    continue;
                const std::string value = target.substr(start + sizeof(markName) - 1);
                return value.substr(0, value.rfind(" (deleted)")); // (Linux writes that behind it)
            }
            // the parent's parent: the 4th entry, behind the name in brackets
            std::ifstream file(process + "/stat");
            std::string   line;
            std::getline(file, line);
            const size_t bracket = line.rfind(')');
            char         state   = 0;
            int          parent  = 0;
            if (bracket == std::string::npos || std::sscanf(line.c_str() + bracket + 1, " %c %d", &state, &parent) != 2)
                break;
            pid = parent;
        }
        return "";
    }

    // the config of this program, read once: supersampling or upscaling, and nothing else that stands in its way
    const Supersampling& configured()
    {
        static const Supersampling* const result = [] {
            auto* supersampling = new Supersampling();
            if (inWine())
                return supersampling; // the game gets a larger resolution there, see supersampled_modes.hpp
            Config                config(true);
            std::string           error;
            Supersampling         wanted = parseSupersampling(config.getOption<std::string>("supersampling", "off"), &error);
            if (!error.empty())
                Logger::err(error);
            if (!wanted.on())
                wanted = upscaledScreen(&config);
            if (wanted.on() && !isBypassed(&config))
                *supersampling = wanted;
            return supersampling;
        }();
        return *result;
    }

    // the setting that it's for, for the log
    std::string word()
    {
        return configured().smaller ? "upscale" : "supersampling";
    }

    // with the lock
    WindowInfo* infoOf(Connection& c, Window window)
    {
        auto it = c.windows.find(window);
        return it == c.windows.end() ? nullptr : &it->second;
    }
    // Windows of other programs count as larger, too: their positions have to fit
    bool isLarger(Connection& c, Window window)
    {
        const WindowInfo* info = infoOf(c, window);
        return !info || !info->itself();
    }

    void sizeToLarger(Connection& c, Window window, int& width, int& height)
    {
        if (c.roots.count(window))
        {
            width  = c.screen.largerWidth(width);
            height = c.screen.largerHeight(height);
            return;
        }
        WindowInfo* info = infoOf(c, window);
        if (info)
        {
            info->realWidth  = width;
            info->realHeight = height;
        }
        if (info && info->real)
            return;
        if (!info || !info->staysItself())
        {
            const bool kept = info && info->kept;
            width           = c.screen.largerWidth(width, info && !kept ? info->askedWidth : 0);
            height          = c.screen.largerHeight(height, info && !kept ? info->askedHeight : 0);
        }
        if (info)
        {
            info->toldWidth  = width;
            info->toldHeight = height;
        }
    }

    double secondsNow()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // the mouse in a window and on the screen
    void mouseToLarger(Connection& c, Window window, double& x, double& y)
    {
        const WindowInfo* info = infoOf(c, window);
        if (info && info->itself())
            return;
        const bool root = c.roots.count(window);
        c.pointer.position(c.screen, root ? 0 : window, x, y, root ? c.rootWidth : info ? info->realWidth : 0, root ? c.rootHeight : info ? info->realHeight : 0,
                           root ? c.screen.largerWidth(c.rootWidth) : info ? info->toldWidth : 0,
                           root ? c.screen.largerHeight(c.rootHeight) : info ? info->toldHeight : 0, x, y, secondsNow());
    }
    template<typename T>
    void mouseToLarger(Connection& c, Window window, T& x, T& y)
    {
        double dx = x, dy = y;
        mouseToLarger(c, window, dx, dy);
        x = T(std::lround(dx));
        y = T(std::lround(dy));
    }

    // Events as the game sees them. window: 0 without one
    void eventToLarger(Connection& c, XEvent& e)
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        const LargerScreen&         s = c.screen;
        const auto                  x = [&](int& value) { value = s.largerX(value); };
        const auto                  y = [&](int& value) { value = s.largerY(value); };
        switch (e.type)
        {
            case KeyPress:
            case KeyRelease:
            case ButtonPress:
            case ButtonRelease:
            case MotionNotify:
                // (the same places in all of them)
                mouseToLarger(c, e.xmotion.window, e.xmotion.x, e.xmotion.y);
                mouseToLarger(c, e.xmotion.root, e.xmotion.x_root, e.xmotion.y_root);
                break;
            case EnterNotify:
            case LeaveNotify:
                mouseToLarger(c, e.xcrossing.window, e.xcrossing.x, e.xcrossing.y);
                mouseToLarger(c, e.xcrossing.root, e.xcrossing.x_root, e.xcrossing.y_root);
                break;
            case Expose:
                if (isLarger(c, e.xexpose.window))
                {
                    x(e.xexpose.x);
                    y(e.xexpose.y);
                    x(e.xexpose.width);
                    y(e.xexpose.height);
                }
                break;
            case CreateNotify:
                x(e.xcreatewindow.x);
                y(e.xcreatewindow.y);
                if (isLarger(c, e.xcreatewindow.window))
                {
                    x(e.xcreatewindow.width);
                    y(e.xcreatewindow.height);
                }
                break;
            case ConfigureNotify:
                x(e.xconfigure.x);
                y(e.xconfigure.y);
                sizeToLarger(c, e.xconfigure.window, e.xconfigure.width, e.xconfigure.height);
                break;
            case ReparentNotify:
                x(e.xreparent.x);
                y(e.xreparent.y);
                break;
            case GravityNotify:
                x(e.xgravity.x);
                y(e.xgravity.y);
                break;
            case ResizeRequest:
                x(e.xresizerequest.width);
                y(e.xresizerequest.height);
                break;
            case DestroyNotify: c.windows.erase(e.xdestroywindow.window); break;
            case ClientMessage:
                if (e.xclient.message_type == c.dndPosition && e.xclient.format == 32)
                {
                    const long at    = e.xclient.data.l[2];
                    e.xclient.data.l[2] = long(s.largerX(int(at >> 16 & 0xffff)) & 0xffff) << 16 | (s.largerY(int(at & 0xffff)) & 0xffff);
                }
                break;
            default:
                if (c.randrEvents < 0)
                    break;
                if (e.type == c.randrEvents) // RRScreenChangeNotify
                {
                    auto&    change = reinterpret_cast<ScreenChangeEvent&>(e);
                    unsigned width = unsigned(change.width), height = unsigned(change.height);
                    s.largerMode(width, height);
                    change.width  = int(width);
                    change.height = int(height);
                }
                else if (e.type == c.randrEvents + 1) // RRNotify, RRNotify_CrtcChange
                {
                    auto& change = reinterpret_cast<CrtcChangeEvent&>(e);
                    if (change.subtype == 0)
                    {
                        x(change.x);
                        y(change.y);
                        change.width  = unsigned(s.largerX(int(change.width)));
                        change.height = unsigned(s.largerY(int(change.height)));
                    }
                }
        }
    }

    bool staysOnScreen(const Connection& c, int width, int height)
    {
        if (width <= 256 && height <= 256)
            return false;
        // (with upscaling a window that is as large as the screen the game sees is meant to fill the screen)
        if (c.screen.smaller())
            return !(width == c.screen.width() && height == c.screen.height())
                   && !(width == c.screen.largerWidth(c.rootWidth) && height == c.screen.largerHeight(c.rootHeight));
        return c.screen.fits(width, height);
    }

    // How large a window of this size really is, with the lock. kept: it stays as large as the game made it, if there's room for
    // it. (tiny ones are for trying out things, and a window in another one is a part of that one)
    x11screen::Size realSize(Connection& c, const WindowInfo* info, int width, int height, bool child, bool parentKept, bool& kept)
    {
        const LargerScreen& s    = c.screen;
        x11screen::Size     real = {s.realWidth(width), s.realHeight(height)};
        kept                     = false;
        // back from fullscreen
        if (info && width == info->lastWidth && height == info->lastHeight)
            return {info->lastRealWidth, info->lastRealHeight};
        // the same window again (for other OpenGL settings), with the size that the old one had, however short it was there
        if (!info && !child && width > 0 && width == c.latestTold.width && height == c.latestTold.height)
            return c.latestReal;
        // what a game asks for while it starts may be what it was told the last time. Later the player has chosen it, also if
        // the game opens another window for it
        const bool chosen = (info ? info->frames : c.frames) > 300;
        if (!chosen && c.windowSizes.find(width, height, real.width, real.height))
            return real;
        kept = child ? parentKept : staysOnScreen(c, width, height);
        if (!kept)
            return real;
        if (chosen && c.windowSizes.remove(width, height))
            c.windowSizesChanged = true;
        return {width, height};
    }

    // events that the game sends or puts back
    void eventToReal(Connection& c, XEvent& e)
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        const LargerScreen&         s = c.screen;
        const auto                  x = [&](int& value) { value = s.realX(value); };
        const auto                  y = [&](int& value) { value = s.realY(value); };
        switch (e.type)
        {
            case KeyPress:
            case KeyRelease:
            case ButtonPress:
            case ButtonRelease:
            case MotionNotify:
                if (isLarger(c, e.xmotion.window))
                {
                    x(e.xmotion.x);
                    y(e.xmotion.y);
                }
                x(e.xmotion.x_root);
                y(e.xmotion.y_root);
                break;
            case EnterNotify:
            case LeaveNotify:
                if (isLarger(c, e.xcrossing.window))
                {
                    x(e.xcrossing.x);
                    y(e.xcrossing.y);
                }
                x(e.xcrossing.x_root);
                y(e.xcrossing.y_root);
                break;
            case Expose:
                if (isLarger(c, e.xexpose.window))
                {
                    x(e.xexpose.x);
                    y(e.xexpose.y);
                    x(e.xexpose.width);
                    y(e.xexpose.height);
                }
                break;
            case ConfigureNotify:
                x(e.xconfigure.x);
                y(e.xconfigure.y);
                if (isLarger(c, e.xconfigure.window))
                {
                    e.xconfigure.width  = s.realWidth(e.xconfigure.width);
                    e.xconfigure.height = s.realHeight(e.xconfigure.height);
                }
                break;
            case ClientMessage:
                if (e.xclient.format != 32)
                    break;
                if (e.xclient.message_type == c.moveResize) // _NET_WM_MOVERESIZE: where the mouse is
                {
                    e.xclient.data.l[0] = s.realX(int(e.xclient.data.l[0]));
                    e.xclient.data.l[1] = s.realY(int(e.xclient.data.l[1]));
                }
                else if (e.xclient.message_type == c.moveResizeWindow) // _NET_MOVERESIZE_WINDOW: flags, then the place and size
                {
                    e.xclient.data.l[1] = s.realX(int(e.xclient.data.l[1]));
                    e.xclient.data.l[2] = s.realY(int(e.xclient.data.l[2]));
                    // (the flags of the two sizes: 1 << 10 and 1 << 11)
                    WindowInfo* info = (e.xclient.data.l[0] & 0xC00) == 0xC00 ? infoOf(c, e.xclient.window) : nullptr;
                    const int   width = int(e.xclient.data.l[3]), height = int(e.xclient.data.l[4]);
                    auto        size = x11screen::Size{s.realWidth(width), s.realHeight(height)};
                    if (info && !info->real)
                    {
                        size              = realSize(c, info, width, height, info->child, info->kept, info->kept);
                        info->askedWidth  = width;
                        info->askedHeight = height;
                    }
                    e.xclient.data.l[3] = size.width;
                    e.xclient.data.l[4] = size.height;
                }
                else if (e.xclient.message_type == c.dndPosition)
                {
                    const long at       = e.xclient.data.l[2];
                    e.xclient.data.l[2] = long(s.realX(int(at >> 16 & 0xffff)) & 0xffff) << 16 | (s.realY(int(at & 0xffff)) & 0xffff);
                }
                break;
            default: break;
        }
    }

    // the sizes a window manager keeps a window to
    XSizeHints hintsToReal(Connection& c, Window window, const XSizeHints& from)
    {
        const LargerScreen& s     = c.screen;
        XSizeHints          hints = from;
        hints.x           = s.realX(from.x);
        hints.y           = s.realY(from.y);
        hints.width       = s.realWidth(from.width);
        hints.height      = s.realHeight(from.height);
        hints.min_width   = s.realWidth(from.min_width);
        hints.min_height  = s.realHeight(from.min_height);
        hints.max_width   = s.realWidth(from.max_width);
        hints.max_height  = s.realHeight(from.max_height);
        hints.width_inc   = s.realWidth(from.width_inc);
        hints.height_inc  = s.realHeight(from.height_inc);
        hints.base_width  = s.realWidth(from.base_width);
        hints.base_height = s.realHeight(from.base_height);
        std::lock_guard<std::mutex> lock(c.mutex);
        const WindowInfo*           info = infoOf(c, window);
        if ((from.flags & PMinSize) && (from.flags & PMaxSize) && from.min_width == from.max_width && from.min_height == from.max_height)
        {
            // a window that can't be resized: this is its size (the game resizes it after it said so)
            bool       kept = false;
            const auto real = realSize(c, info, from.max_width, from.max_height, info && info->child, info && info->kept, kept);
            hints.min_width = hints.max_width = real.width;
            hints.min_height = hints.max_height = real.height;
            if (kept)
                hints.width_inc = hints.height_inc = 1;
        }
        else if (info && info->kept)
        {
            hints.max_width  = std::max(hints.max_width, std::min(from.max_width, info->askedWidth));
            hints.max_height = std::max(hints.max_height, std::min(from.max_height, info->askedHeight));
        }
        return hints;
    }
    void hintsToLarger(const LargerScreen& s, XSizeHints& hints)
    {
        hints.x           = s.largerX(hints.x);
        hints.y           = s.largerY(hints.y);
        hints.width       = s.largerWidth(hints.width);
        hints.height      = s.largerHeight(hints.height);
        hints.min_width   = s.largerWidth(hints.min_width);
        hints.min_height  = s.largerHeight(hints.min_height);
        hints.max_width   = s.largerWidth(hints.max_width);
        hints.max_height  = s.largerHeight(hints.max_height);
        hints.width_inc   = s.largerWidth(hints.width_inc);
        hints.height_inc  = s.largerHeight(hints.height_inc);
        hints.base_width  = s.largerWidth(hints.base_width);
        hints.base_height = s.largerHeight(hints.base_height);
    }

    // The game sees that its window was resized, although the X server has nothing to say about it
    void tellGame(Display* display, Window window, const XWindowAttributes& now)
    {
        XEvent told                       = {};
        told.xconfigure.type              = ConfigureNotify;
        told.xconfigure.display           = display;
        told.xconfigure.event             = window;
        told.xconfigure.window            = window;
        told.xconfigure.x                 = now.x;
        told.xconfigure.y                 = now.y;
        told.xconfigure.width             = now.width;
        told.xconfigure.height            = now.height;
        told.xconfigure.border_width      = now.border_width;
        told.xconfigure.override_redirect = now.override_redirect;
        VKPOST_CALL(XSendEvent)(display, window, False, StructureNotifyMask, &told);
    }
    void tellGame(Display* display, Window window)
    {
        Inside            in;
        XWindowAttributes now = {};
        if (VKPOST_CALL(XGetWindowAttributes)(display, window, &now))
            tellGame(display, window, now);
    }

    // This window (0: all of them, and the screen) is what it is from now on: as large as the game made it, unless the window
    // manager has other plans. The game sees that its window was resized
    void makeReal(Connection& c, Window window)
    {
        Display* display = c.display;
        struct Change
        {
            Window window;
            int    width, height;
        };
        std::vector<Change> changes;
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            for (auto& [id, info] : c.windows)
            {
                if ((window && id != window) || info.real)
                    continue;
                info.real = true;
                changes.push_back({id, info.askedWidth, info.askedHeight});
            }
        }
        Inside in;
        for (const Change& change : changes)
        {
            XSizeHints hints    = {};
            long       supplied = 0;
            if (change.width > 0 && VKPOST_CALL(XGetWMNormalHints)(display, change.window, &hints, &supplied))
            {
                if (hints.min_width == hints.max_width && hints.min_height == hints.max_height)
                {
                    hints.min_width = hints.max_width = change.width;
                    hints.min_height = hints.max_height = change.height;
                }
                else
                {
                    hintsToLarger(c.screen, hints);
                }
                VKPOST_CALL(XSetWMNormalHints)(display, change.window, &hints);
            }
            XWindowAttributes now = {};
            if (!VKPOST_CALL(XGetWindowAttributes)(display, change.window, &now))
                continue;
            const bool resized = change.width > 0 && change.height > 0 && (now.width != change.width || now.height != change.height);
            if (resized)
                VKPOST_CALL(XResizeWindow)(display, change.window, unsigned(change.width), unsigned(change.height));
            // in fullscreen it stays as large as it was, and nobody would tell the game
            if (resized && (now.width < c.screen.realWidth(c.screen.width()) || now.height < c.screen.realHeight(c.screen.height())))
                continue;
            tellGame(display, change.window, now);
        }
        if (!window)
        {
            c.off = true;
            removeMark();
            for (int i = 0; i < ScreenCount(display); i++)
            {
                Screen* screen = ScreenOfDisplay(display, i);
                screen->width  = c.screen.realWidth(screen->width);
                screen->height = c.screen.realHeight(screen->height);
            }
        }
    }

    // The game draws into a window itself (a message box, a game without OpenGL): there's nothing to scale there
    void drawnInto(Display* display, Drawable drawable, const void* caller)
    {
        Connection* c = connectionOf(display);
        if (!c || fromDriver(caller))
            return;
        {
            std::lock_guard<std::mutex> lock(c->mutex);
            const WindowInfo*           info = infoOf(*c, drawable);
            if (!info || info->real || info->drawn)
                return;
        }
        makeReal(*c, drawable);
    }

    // whether this library or program, which looks for its screen, is to get a larger one
    bool wantsLarger(const std::string& caller)
    {
        if (isDriver(caller.c_str()) || isToolkit(caller) || !configured().on())
            return false;
        static const std::string app = currentAppName();
        // programs that games run in: what they show has its own screen
        for (const char* other : {"gamescope", "gamescope-wl", "gamescopereaper", "sway", "weston", "Hyprland", "kwin_wayland", "kwin_x11", "gnome-shell", "cage", "labwc", "Xwayland",
                                  "Xephyr", "steam", "steamwebhelper", "mangoapp"})
            if (app == other)
                return false;
        static const bool chromium = isChromium();
        if (chromium || !knowsOpenGL(caller))
            return false;
        if (RunRecord::lastApi(app) == "vulkan")
        {
            reason = "it drew with Vulkan the last time, start it again";
            return false;
        }
        return true;
    }

    // Another library that was preloaded before vkPost's and answers dlsym() itself (MangoHud's --dlsym): the game's functions
    // come from it, and vkPost would never see a frame
    std::string libraryInFront()
    {
        void*             first = realDlsym(RTLD_DEFAULT, "dlsym");
        const std::string module = moduleOf(first), own = moduleOf(reinterpret_cast<const void*>(&connectionOf));
        const size_t      slash = module.rfind('/');
        const std::string file  = slash == std::string::npos ? module : module.substr(slash + 1);
        for (const char* fine : {"libc.", "libdl", "libasan", "libubsan", "libtsan", "libclang_rt"})
            if (startsWith(file.c_str(), fine))
                return "";
        return module == own ? "" : file;
    }

    // Says that this program was sent to X11, until it gets there: if that's still there with its next start, it couldn't
    std::string sentToX11File()
    {
        const std::string folder = RunRecord::folder();
        return folder.empty() ? "" : folder.substr(0, folder.rfind('/')) + "/no-x11-" + RunRecord::fileName(currentAppName());
    }

    // a program connects to the X server: with a larger screen?
    void connected(Display* display, const std::string& caller)
    {
        static const std::string  game  = nameOfProgram() == "xrandr" ? markOfGame() : "";
        static const Supersampling games = Supersampling::ofText(game);
        if (!games.on())
        {
            if (!wantsLarger(caller))
                return;
            if (const std::string other = libraryInFront(); !other.empty())
            {
                if (reason.exchange(nullptr)) // (once)
                    Logger::warn(word() + ": not possible with " + other + " loaded before vkPost's library (start the game with vkpost, which loads its own first)");
                return;
            }
            if (const std::string file = sentToX11File(); !file.empty())
                unlink(file.c_str());
        }
        if (ScreenCount(display) < 1)
            return;
        Inside   in;
        uint32_t width = 0, height = 0;
        // (OpenSceneGraph connects to screen -1 to count them, which X11 allows)
        const int number = DefaultScreen(display);
        Screen*   screen = ScreenOfDisplay(display, number >= 0 && number < ScreenCount(display) ? number : 0);
        if (!x11::monitorSize(width, height) || width > uint32_t(screen->width) || height > uint32_t(screen->height))
        {
            width  = uint32_t(screen->width);
            height = uint32_t(screen->height);
        }
        const LargerScreen numbers(games.on() ? games : configured(), int(width), int(height));
        if (!numbers.on())
        {
            reason = "the screen has that many pixels itself";
            return;
        }
        auto* added       = new Connection();
        added->screen     = numbers;
        added->rootWidth  = screen->width;
        added->rootHeight = screen->height;
        if (!games.on())
            added->windowSizes = WindowSizes::load();
        for (int i = 0; i < ScreenCount(display); i++)
            added->roots.insert(ScreenOfDisplay(display, i)->root);
        int opcode = 0, events = 0, errors = 0;
        if (XQueryExtension(display, "RANDR", &opcode, &events, &errors))
            added->randrEvents = events;
        if (XQueryExtension(display, "XInputExtension", &opcode, &events, &errors))
            added->inputOpcode = opcode;
        const char* names[] = {"_NET_WORKAREA", "_NET_FRAME_EXTENTS", "_NET_DESKTOP_GEOMETRY", "_NET_DESKTOP_VIEWPORT", "XdndPosition", "_NET_WM_MOVERESIZE",
                               "_NET_MOVERESIZE_WINDOW"};
        Atom        atoms[7] = {};
        XInternAtoms(display, const_cast<char**>(names), 7, False, atoms);
        added->workArea         = atoms[0];
        added->frameExtents     = atoms[1];
        added->desktopGeometry  = atoms[2];
        added->desktopViewport  = atoms[3];
        added->dndPosition      = atoms[4];
        added->moveResize       = atoms[5];
        added->moveResizeWindow = atoms[6];
        added->display          = display;
        // (other threads may be connecting right now)
        const bool placed = std::any_of(std::begin(connections), std::end(connections), [&](std::atomic<Connection*>& slot) {
            Connection* none = nullptr;
            return slot.compare_exchange_strong(none, added);
        });
        if (!placed) // more connections than any game has: this one stays as it is
        {
            delete added;
            return;
        }
        for (int i = 0; i < ScreenCount(display); i++)
        {
            Screen* each = ScreenOfDisplay(display, i);
            each->width  = numbers.largerWidth(each->width);
            each->height = numbers.largerHeight(each->height);
        }
        largerCount++;
        static std::once_flag once;
        std::call_once(once, [&]() {
            if (games.on()) // (the game reads what this program says)
                return;
            setMark(configured().text());
            Logger::info(word() + ": the game sees a " + std::to_string(numbers.width()) + "x" + std::to_string(numbers.height()) + " screen, it is "
                         + std::to_string(width) + "x" + std::to_string(height));
        });
    }

    // where and how large a new window really is
    struct Place
    {
        int  x = 0, y = 0, width = 0, height = 0;
        bool kept = false, child = false;
    };
    // The game thinks of a window with this place and size on its larger screen. One that keeps its size is around the same point
    // of the real screen, as far as there's room
    void aroundTheSamePoint(const Connection& c, int x, int y, Place& place)
    {
        if (place.child)
            return;
        place.x = std::clamp(c.screen.realX(x + place.width / 2) - place.width / 2, 0, std::max(0, c.rootWidth - place.width));
        place.y = std::clamp(c.screen.realY(y + place.height / 2) - place.height / 2, 0, std::max(0, c.rootHeight - place.height));
    }
    Place placeOf(Connection& c, Window parent, int x, int y, int width, int height)
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        const WindowInfo*           in    = infoOf(c, parent);
        Place                       place = {c.screen.realX(x), c.screen.realY(y), 0, 0};
        place.child                       = !c.roots.count(parent);
        const auto size                   = realSize(c, nullptr, width, height, place.child, in && in->kept, place.kept);
        place.width                       = size.width;
        place.height                      = size.height;
        if (place.kept)
            aroundTheSamePoint(c, x, y, place);
        return place;
    }

    void created(Connection& c, Window window, unsigned width, unsigned height, const Place& place)
    {
        if (!window)
            return;
        std::lock_guard<std::mutex> lock(c.mutex);
        WindowInfo*                 added = nullptr;
        whenThereIsMemory([&] { added = &c.windows[window]; });
        if (!added)
            return;
        WindowInfo& info = *added;
        info             = WindowInfo();
        info.askedWidth = info.toldWidth = int(width);
        info.askedHeight = info.toldHeight = int(height);
        info.realWidth                     = place.width;
        info.realHeight                    = place.height;
        info.kept                          = place.kept;
        info.child                         = place.child;
        if (!place.kept && !place.child && staysOnScreen(c, int(width), int(height)))
        {
            // a size that it was told before: also where the game says that the window can't be resized, or asks for it again
            info.lastWidth      = int(width);
            info.lastHeight     = int(height);
            info.lastRealWidth  = place.width;
            info.lastRealHeight = place.height;
        }
    }

    // The game sizes its window (0: it doesn't say): how large it really gets. place: where the game puts it, if it does
    struct Asked
    {
        int  width, height;
        bool tell = false; // the window has that size already, so nobody will tell the game that it sees another one
    };
    Asked asked(Connection& c, Window window, int width, int height, Place* place = nullptr)
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        WindowInfo*                 info = infoOf(c, window);
        Place                       from;
        if (place)
        {
            from     = *place;
            place->x = c.screen.realX(from.x);
            place->y = c.screen.realY(from.y);
        }
        if (!info || (width <= 0 && height <= 0))
            return {c.screen.realWidth(width), c.screen.realHeight(height)};
        // (a game that doesn't listen to its window's events draws at the size it asked for, right away)
        if (width > 0)
            info->askedWidth = info->toldWidth = width;
        if (height > 0)
            info->askedHeight = info->toldHeight = height;
        if (info->real)
            return {width, height};
        const auto real = realSize(c, info, info->askedWidth, info->askedHeight, info->child, info->kept, info->kept);
        Asked      size = {width > 0 ? real.width : width, height > 0 ? real.height : height};
        if (info->kept && place)
        {
            *place = {place->x, place->y, real.width, real.height, true, info->child};
            aroundTheSamePoint(c, from.x, from.y, *place);
        }
        if (info->kept && !info->staysItself() && real.width == info->realWidth && real.height == info->realHeight)
        {
            // it wants this size, and no other
            if (++info->again > 3)
                info->fixed = true;
            else
                size.tell = true;
        }
        return size;
    }

    bool largerWindow(Connection& c, Window window)
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        return isLarger(c, window);
    }

    using Predicate = Bool (*)(Display*, XEvent*, XPointer);
    struct Asking
    {
        Connection* connection;
        Predicate   predicate;
        XPointer    argument;
    };
    // The game's function that looks for an event, called by libX11: it sees the event as the game does
    Bool askGame(Display* display, XEvent* event, XPointer argument)
    {
        const Asking& asking = *reinterpret_cast<Asking*>(argument);
        XEvent        copy   = *event;
        eventToLarger(*asking.connection, copy);
        const int before = inside;
        inside           = 0;
        const Bool yes   = asking.predicate(display, &copy, asking.argument);
        inside           = before;
        return yes;
    }

    // the name of a mode of the screen, as XRandR gives it ("3840x2160"). Kept: the list of modes is freed as one
    char* modeName(unsigned width, unsigned height, unsigned& length)
    {
        static std::mutex             mutex;
        static std::set<std::string>* names = new std::set<std::string>();
        const std::string             name  = std::to_string(width) + "x" + std::to_string(height);
        std::lock_guard<std::mutex>   lock(mutex);
        length = unsigned(name.size());
        return const_cast<char*>(names->insert(name).first->c_str());
    }

    void resourcesToLarger(Connection& c, ScreenResources* resources)
    {
        if (!resources)
            return;
        std::lock_guard<std::mutex> lock(c.mutex);
        for (int i = 0; i < resources->nmode; i++)
        {
            ModeInfo& mode   = resources->modes[i];
            whenThereIsMemory([&] { c.modes[mode.id] = {mode.width, mode.height}; });
            c.screen.largerMode(mode.width, mode.height);
            whenThereIsMemory([&] { mode.name = modeName(mode.width, mode.height, mode.nameLength); });
        }
    }

    // The entry of the current mode in RandR 1.0's list of sizes
    int currentSize(void* config)
    {
        unsigned short rotation = 0;
        auto           current  = as<unsigned short (*)(void*, unsigned short*)>(realDlsym(RTLD_DEFAULT, "XRRConfigCurrentConfiguration"));
        return current ? current(config, &rotation) : 0;
    }

    // Every size of RandR 1.0's list is the screen's, larger: a game that chooses another one doesn't change it
    ScreenSize* sizesToLarger(Connection& c, void* key, const ScreenSize* sizes, int count, int current)
    {
        if (!sizes || count <= 0)
            return const_cast<ScreenSize*>(sizes);
        std::lock_guard<std::mutex> lock(c.mutex);
        std::vector<ScreenSize>&    own = c.sizes[key];
        ScreenSize                  size = sizes[current >= 0 && current < count ? current : 0];
        unsigned                    width = unsigned(size.width), height = unsigned(size.height);
        c.screen.largerMode(width, height);
        size.width  = int(width);
        size.height = int(height);
        whenThereIsMemory([&] { own.assign(size_t(count), size); });
        return own.size() < size_t(count) ? const_cast<ScreenSize*>(sizes) : own.data();
    }
} // namespace

namespace vkPost::gl::x11screen
{
    bool active()
    {
        return largerCount.load(std::memory_order_relaxed) > 0;
    }

    bool useX11(const void* caller, bool connects)
    {
        // the first answer is the answer: a program that asks for the kind of session and connects then
        static std::mutex mutex;
        static int        decided = 0; // 1 yes, 2 no
        if (!configured().on())
            return false;
        // (another thread that asks at the same moment doesn't wait: this one may need the dynamic loader, which the other one
        // may be in)
        std::unique_lock<std::mutex> lock(mutex, std::try_to_lock);
        if (!lock.owns_lock() || decided == 2)
            return false;
        const std::string module = moduleOf(caller);
        if (decided == 1 ? isDriver(module.c_str()) || isToolkit(module) : !wantsLarger(module))
            return false; // (the question of a toolkit doesn't decide for the game)
        static std::string file; // see sentToX11File()
        if (!decided)
        {
            decided = 2;
            reason  = nullptr; // if there is one, it's said here
            // SDL is told what to use
            for (const char* variable : {"SDL_VIDEODRIVER", "SDL_VIDEO_DRIVER"})
            {
                const char* drivers = std::getenv(variable);
                if (drivers && *drivers && !std::strstr(drivers, "x11"))
                {
                    Logger::warn(word() + ": not in this game, " + variable + " keeps it from using X11 (XWayland)");
                    return false;
                }
            }
            if (!libraryInFront().empty())
                return false; // (said when it connects to X11)
            if (!x11::available())
            {
                Logger::warn(word() + ": OpenGL games need X11 for it, and there is no XWayland here");
                return false;
            }
            file = sentToX11File();
            if (!file.empty() && access(file.c_str(), F_OK) == 0)
            {
                Logger::warn(word() + ": not in this game, it didn't start with X11 (XWayland). To try it again, remove " + file);
                return false;
            }
            Logger::info(word() + ": the game uses X11 (XWayland) for it, not Wayland");
            decided = 1;
            reason  = "";
        }
        if (connects && !file.empty() && !active())
        {
            std::error_code error;
            std::filesystem::create_directories(std::filesystem::path(file).parent_path(), error);
            std::ofstream(file) << "vkPost sent this game to X11 for supersampling or upscaling, and it hasn't connected to it yet\n";
        }
        return true;
    }

    bool isConnection(void* display)
    {
        return connectionOf(static_cast<Display*>(display)) != nullptr;
    }

    std::string setting()
    {
        return word();
    }

    const char* whyNot()
    {
        return reason.load();
    }

    static void tellOwnSize(int width, int height)
    {
        const std::string size = std::to_string(width) + "x" + std::to_string(height);
        if (configured().smaller)
            return Logger::warn("upscale: not in this window, the game draws it at " + size + " whatever size it has. Choose a smaller resolution in the game's settings, or fullscreen");
        Logger::warn("supersampling: not in this window, the game draws it at " + size
                     + " whatever size it has. It works in fullscreen, and in a window with a resolution that is larger than the screen's");
    }

    bool larger(void* display, unsigned long window, Size& told, Size& screen, Size* own)
    {
        if (!active())
            return false;
        WindowSizes sizes;
        bool        save = false, found = false;
        // (a game can have one connection for its windows and another one for OpenGL: Allegro 5 does)
        for (const bool any : {false, true})
        {
            if (found || (any && !display))
                break;
            for (auto& slot : connections)
            {
                Connection* c = slot.load(std::memory_order_acquire);
                if (!c || !c->display.load() || c->off || (!any && display && c->display.load() != display))
                    continue;
                std::lock_guard<std::mutex> lock(c->mutex);
                WindowInfo*                 info = infoOf(*c, window);
                if (!info)
                    continue;
                if (info->real)
                    return false;
                info->drawn = true;
                told        = {info->toldWidth, info->toldHeight};
                // (with upscaling the picture has room for a game that draws at its own size)
                screen      = c->screen.smaller() ? Size{c->screen.realWidth(c->screen.width()), c->screen.realHeight(c->screen.height())}
                                                  : Size{c->screen.width(), c->screen.height()};
                if (own) // (once per frame)
                {
                    const bool others = told.width != info->askedWidth || told.height != info->askedHeight;
                    *own = others && info->kept && info->realWidth == info->askedWidth && info->realHeight == info->askedHeight ? Size{info->askedWidth, info->askedHeight} : Size{};
                    c->frames = std::min(c->frames + 1, 1000);
                    if (++info->frames == 300 && !others && info->kept && !info->fixed && info->ownSize())
                    {
                        // (it looks at no event, and asks for no size)
                        info->fixed = true;
                        tellOwnSize(told.width, told.height);
                    }
                    // (the game asked for it, but it was vkPost's from before)
                    const bool given  = others || (!info->kept && staysOnScreen(*c, told.width, told.height));
                    const bool window = given && !info->child && c->screen.fits(info->realWidth, info->realHeight)
                                        && (info->realWidth < c->screen.realWidth(c->screen.width()) || info->realHeight < c->screen.realHeight(c->screen.height()));
                    if (window)
                    {
                        info->lastWidth      = told.width;
                        info->lastHeight     = told.height;
                        info->lastRealWidth  = info->realWidth;
                        info->lastRealHeight = info->realHeight;
                        c->latestTold        = told;
                        c->latestReal        = {info->realWidth, info->realHeight};
                    }
                    // a size that stays may be one that the game saves
                    if (told.width != info->steadyWidth || told.height != info->steadyHeight)
                    {
                        info->steadyWidth  = told.width;
                        info->steadyHeight = told.height;
                        info->steady       = 0;
                    }
                    else if (++info->steady == 60)
                    {
                        whenThereIsMemory([&] {
                            if ((window && c->windowSizes.add(told.width, told.height, info->realWidth, info->realHeight)) || c->windowSizesChanged)
                            {
                                sizes                 = c->windowSizes;
                                c->windowSizesChanged = false;
                                save                  = true;
                            }
                        });
                    }
                }
                found = told.width > 0 && told.height > 0;
                break;
            }
        }
        if (save)
            whenThereIsMemory([&] { sizes.save(); });
        return found;
    }

    void drawsAtItsOwnSize(unsigned long window)
    {
        for (auto& slot : connections)
        {
            Connection* c = slot.load(std::memory_order_acquire);
            if (!c || !c->display.load() || c->off)
                continue;
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                WindowInfo*                 info = infoOf(*c, window);
                if (!info || info->real || info->fixed)
                    continue;
                info->fixed = true;
                if (!info->staysItself())
                    continue;
                info->toldWidth  = info->askedWidth;
                info->toldHeight = info->askedHeight;
                tellOwnSize(info->askedWidth, info->askedHeight);
            }
            tellGame(c->display, window);
        }
    }

    void* askAbout(void* display, unsigned long drawable)
    {
        if (!active() || !drawable)
            return nullptr;
        void* found = nullptr;
        for (auto& slot : connections)
        {
            Connection* c = slot.load(std::memory_order_acquire);
            if (!c || !c->display.load() || c->off)
                continue;
            std::lock_guard<std::mutex> lock(c->mutex);
            if (infoOf(*c, drawable) || c->roots.count(drawable) || c->noWindows.count(drawable))
                return nullptr;
            if (!found && (!display || c->display.load() == display))
                found = c->display.load();
        }
        return found;
    }

    void isWindow(void* connection, unsigned long drawable, bool window)
    {
        Connection* c = connectionOf(static_cast<Display*>(connection));
        if (!c)
            return;
        {
            std::lock_guard<std::mutex> lock(c->mutex);
            if (window)
                c->windows[drawable] = WindowInfo();
            else
                c->noWindows.insert(drawable);
        }
        if (!window)
            return;
        reason = "it wasn't opened with X11 by the game itself, SDL or GLFW";
        makeReal(*c, drawable);
    }

    void tellSize(unsigned long window, int& width, int& height)
    {
        for (auto& slot : connections)
        {
            Connection* c = slot.load(std::memory_order_acquire);
            if (!c || !c->display.load() || c->off)
                continue;
            std::lock_guard<std::mutex> lock(c->mutex);
            WindowInfo* info = infoOf(*c, window);
            if (!info)
                continue;
            // A new window: an event tells the game that it has become larger. Until then it's what the game made it, for those
            // that look whether they got what they asked for
            if (info->frames == 0 && info->kept && info->itself())
                return;
            return sizeToLarger(*c, window, width, height);
        }
    }

    void giveUp(unsigned long window)
    {
        for (auto& slot : connections)
        {
            Connection* c = slot.load(std::memory_order_acquire);
            if (!c || !c->display.load() || c->off)
                continue;
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                if (!infoOf(*c, window))
                    continue;
            }
            makeReal(*c, window);
        }
    }

    void vulkanWindow()
    {
        for (auto& slot : connections)
        {
            Connection* c = slot.load(std::memory_order_acquire);
            if (c && c->display.load() && !c->off)
                makeReal(*c, 0);
        }
    }
} // namespace vkPost::gl::x11screen

// ---- libX11 ------------------------------------------------------------------------------------------------------------

VKPOST_EXPORT Display* XOpenDisplay(const char* name)
{
    auto real = VKPOST_CALL(XOpenDisplay);
    if (!real)
        return nullptr;
    Display* display = real(name);
    if (display && !inside)
    {
        try
        {
            connected(display, moduleOf(__builtin_return_address(0)));
        }
        catch (const std::exception& e)
        {
            Logger::err(word() + ": " + e.what());
        }
    }
    return display;
}

VKPOST_EXPORT int XCloseDisplay(Display* display)
{
    offscreen::displayCloses(display);
    for (auto& slot : connections)
    {
        Connection* c = slot.load(std::memory_order_acquire);
        if (c && c->display.load() == display)
        {
            c->display = nullptr;
            slot.store(nullptr, std::memory_order_release);
            largerCount--;
        }
    }
    return VKPOST_CALL(XCloseDisplay)(display);
}

VKPOST_EXPORT Window XCreateWindow(Display* display, Window parent, int x, int y, unsigned width, unsigned height, unsigned border, int depth, unsigned type,
                                   Visual* visual, unsigned long mask, XSetWindowAttributes* attributes)
{
    auto        real = VKPOST_CALL(XCreateWindow);
    Connection* c    = connectionOf(display);
    if (!c || fromDriver(__builtin_return_address(0)))
        return real(display, parent, x, y, width, height, border, depth, type, visual, mask, attributes);
    const Place  place = placeOf(*c, parent, x, y, int(width), int(height));
    Inside       in;
    const Window window = real(display, parent, place.x, place.y, unsigned(place.width), unsigned(place.height), border, depth, type, visual, mask, attributes);
    created(*c, window, width, height, place);
    return window;
}

VKPOST_EXPORT Window XCreateSimpleWindow(Display* display, Window parent, int x, int y, unsigned width, unsigned height, unsigned border, unsigned long color,
                                         unsigned long background)
{
    auto        real = VKPOST_CALL(XCreateSimpleWindow);
    Connection* c    = connectionOf(display);
    if (!c || fromDriver(__builtin_return_address(0)))
        return real(display, parent, x, y, width, height, border, color, background);
    const Place  place = placeOf(*c, parent, x, y, int(width), int(height));
    Inside       in;
    const Window window = real(display, parent, place.x, place.y, unsigned(place.width), unsigned(place.height), border, color, background);
    created(*c, window, width, height, place);
    return window;
}

VKPOST_EXPORT int XDestroyWindow(Display* display, Window window)
{
    if (Connection* c = connectionOf(display))
    {
        offscreen::windowGoes(window);
        std::lock_guard<std::mutex> lock(c->mutex);
        c->windows.erase(window);
    }
    return VKPOST_CALL(XDestroyWindow)(display, window);
}

VKPOST_EXPORT int XMoveWindow(Display* display, Window window, int x, int y)
{
    if (Connection* c = connectionOf(display))
    {
        x = c->screen.realX(x);
        y = c->screen.realY(y);
    }
    return VKPOST_CALL(XMoveWindow)(display, window, x, y);
}

VKPOST_EXPORT int XResizeWindow(Display* display, Window window, unsigned width, unsigned height)
{
    Connection* c = connectionOf(display);
    if (!c)
        return VKPOST_CALL(XResizeWindow)(display, window, width, height);
    const Asked size   = asked(*c, window, int(width), int(height));
    const int   result = VKPOST_CALL(XResizeWindow)(display, window, unsigned(size.width), unsigned(size.height));
    if (size.tell)
        tellGame(display, window);
    return result;
}

VKPOST_EXPORT int XMoveResizeWindow(Display* display, Window window, int x, int y, unsigned width, unsigned height)
{
    Connection* c = connectionOf(display);
    if (!c)
        return VKPOST_CALL(XMoveResizeWindow)(display, window, x, y, width, height);
    Place       place  = {x, y, 0, 0};
    const Asked size   = asked(*c, window, int(width), int(height), &place);
    const int   result = VKPOST_CALL(XMoveResizeWindow)(display, window, place.x, place.y, unsigned(size.width), unsigned(size.height));
    if (size.tell)
        tellGame(display, window);
    return result;
}

namespace
{
    XWindowChanges changesToReal(Connection& c, Window window, unsigned mask, const XWindowChanges& from, bool& tell)
    {
        XWindowChanges changes = from;
        Place          place   = {from.x, from.y, 0, 0};
        const bool     sized   = mask & (CWWidth | CWHeight);
        const Asked    size    = asked(c, window, mask & CWWidth ? from.width : 0, mask & CWHeight ? from.height : 0, sized && (mask & CWX) && (mask & CWY) ? &place : nullptr);
        changes.x              = sized && (mask & CWX) && (mask & CWY) ? place.x : c.screen.realX(from.x);
        changes.y              = sized && (mask & CWX) && (mask & CWY) ? place.y : c.screen.realY(from.y);
        changes.width          = size.width;
        changes.height         = size.height;
        tell                   = sized && size.tell;
        return changes;
    }
} // namespace

VKPOST_EXPORT int XConfigureWindow(Display* display, Window window, unsigned mask, XWindowChanges* changes)
{
    Connection* c = connectionOf(display);
    if (!c || !changes)
        return VKPOST_CALL(XConfigureWindow)(display, window, mask, changes);
    bool           tell   = false;
    XWindowChanges own    = changesToReal(*c, window, mask, *changes, tell);
    const int      result = VKPOST_CALL(XConfigureWindow)(display, window, mask, &own);
    if (tell)
        tellGame(display, window);
    return result;
}

VKPOST_EXPORT Status XReconfigureWMWindow(Display* display, Window window, int screen, unsigned mask, XWindowChanges* changes)
{
    Connection* c = connectionOf(display);
    if (!c || !changes)
        return VKPOST_CALL(XReconfigureWMWindow)(display, window, screen, mask, changes);
    bool           tell = false;
    XWindowChanges own  = changesToReal(*c, window, mask, *changes, tell);
    Inside         in;
    const Status   result = VKPOST_CALL(XReconfigureWMWindow)(display, window, screen, mask, &own);
    if (tell)
        tellGame(display, window);
    return result;
}

VKPOST_EXPORT int XReparentWindow(Display* display, Window window, Window parent, int x, int y)
{
    if (Connection* c = connectionOf(display))
    {
        x = c->screen.realX(x);
        y = c->screen.realY(y);
    }
    return VKPOST_CALL(XReparentWindow)(display, window, parent, x, y);
}

VKPOST_EXPORT Status XGetWindowAttributes(Display* display, Window window, XWindowAttributes* attributes)
{
    Connection*  c = connectionOf(display);
    Inside       in;
    const Status result = VKPOST_CALL(XGetWindowAttributes)(display, window, attributes);
    if (!c || !result || !attributes || fromDriver(__builtin_return_address(0)))
        return result;
    std::lock_guard<std::mutex> lock(c->mutex);
    attributes->x = c->screen.largerX(attributes->x);
    attributes->y = c->screen.largerY(attributes->y);
    sizeToLarger(*c, window, attributes->width, attributes->height);
    return result;
}

VKPOST_EXPORT Status XGetGeometry(Display* display, Drawable drawable, Window* root, int* x, int* y, unsigned* width, unsigned* height, unsigned* border, unsigned* depth)
{
    Connection*  c = connectionOf(display);
    Inside       in;
    const Status result = VKPOST_CALL(XGetGeometry)(display, drawable, root, x, y, width, height, border, depth);
    if (!c || !result || fromDriver(__builtin_return_address(0)))
        return result;
    std::lock_guard<std::mutex> lock(c->mutex);
    // pixmaps have their own size, and other programs' windows can't be told from them
    if (!infoOf(*c, drawable) && !c->roots.count(drawable))
        return result;
    int w = int(*width), h = int(*height);
    sizeToLarger(*c, drawable, w, h);
    *width  = unsigned(w);
    *height = unsigned(h);
    *x      = c->screen.largerX(*x);
    *y      = c->screen.largerY(*y);
    return result;
}

VKPOST_EXPORT Bool XQueryPointer(Display* display, Window window, Window* root, Window* child, int* rootX, int* rootY, int* x, int* y, unsigned* buttons)
{
    Connection* c = connectionOf(display);
    Inside      in;
    const Bool  result = VKPOST_CALL(XQueryPointer)(display, window, root, child, rootX, rootY, x, y, buttons);
    if (!c || fromDriver(__builtin_return_address(0)))
        return result;
    std::lock_guard<std::mutex> lock(c->mutex);
    mouseToLarger(*c, *root, *rootX, *rootY);
    if (result) // (on another screen they are 0)
        mouseToLarger(*c, window, *x, *y);
    return result;
}

VKPOST_EXPORT Bool XTranslateCoordinates(Display* display, Window from, Window to, int x, int y, int* toX, int* toY, Window* child)
{
    Connection* c = connectionOf(display);
    if (!c || fromDriver(__builtin_return_address(0)))
        return VKPOST_CALL(XTranslateCoordinates)(display, from, to, x, y, toX, toY, child);
    if (largerWindow(*c, from))
    {
        x = c->screen.realX(x);
        y = c->screen.realY(y);
    }
    Inside     in;
    const Bool result = VKPOST_CALL(XTranslateCoordinates)(display, from, to, x, y, toX, toY, child);
    if (result && largerWindow(*c, to))
    {
        *toX = c->screen.largerX(*toX);
        *toY = c->screen.largerY(*toY);
    }
    return result;
}

VKPOST_EXPORT int XWarpPointer(Display* display, Window from, Window to, int fromX, int fromY, unsigned fromWidth, unsigned fromHeight, int x, int y)
{
    Connection* c = connectionOf(display);
    if (c)
    {
        const LargerScreen& s = c->screen;
        if (from && largerWindow(*c, from))
        {
            fromX      = s.realX(fromX);
            fromY      = s.realY(fromY);
            fromWidth  = unsigned(s.realWidth(int(fromWidth)));
            fromHeight = unsigned(s.realHeight(int(fromHeight)));
        }
        std::lock_guard<std::mutex> lock(c->mutex);
        if (!to)
        {
            x = s.realX(x);
            y = s.realY(y);
        }
        else if (isLarger(*c, to))
        {
            c->pointer.warp(s, c->roots.count(to) ? 0 : to, x, y, x, y, secondsNow());
        }
    }
    return VKPOST_CALL(XWarpPointer)(display, from, to, fromX, fromY, fromWidth, fromHeight, x, y);
}

#define VKPOST_HINTS(call, hints) \
    Connection* c = connectionOf(display); \
    Inside      in; \
    if (c && hints && largerWindow(*c, window)) \
    { \
        XSizeHints own = hintsToReal(*c, window, *hints); \
        hints          = &own; \
        call; \
        return; \
    } \
    call;

VKPOST_EXPORT void XSetWMNormalHints(Display* display, Window window, XSizeHints* hints)
{
    VKPOST_HINTS(VKPOST_CALL(XSetWMNormalHints)(display, window, hints), hints)
}

VKPOST_EXPORT void XSetWMSizeHints(Display* display, Window window, XSizeHints* hints, Atom property)
{
    VKPOST_HINTS(VKPOST_CALL(XSetWMSizeHints)(display, window, hints, property), hints)
}

VKPOST_EXPORT int XSetNormalHints(Display* display, Window window, XSizeHints* hints)
{
    [&]() { VKPOST_HINTS(VKPOST_CALL(XSetNormalHints)(display, window, hints), hints) }();
    return 1;
}

VKPOST_EXPORT void XSetWMProperties(Display* display, Window window, XTextProperty* name, XTextProperty* icon, char** arguments, int count, XSizeHints* hints,
                                    XWMHints* wm, XClassHint* classes)
{
    VKPOST_HINTS(VKPOST_CALL(XSetWMProperties)(display, window, name, icon, arguments, count, hints, wm, classes), hints)
}

VKPOST_EXPORT void Xutf8SetWMProperties(Display* display, Window window, const char* name, const char* icon, char** arguments, int count, XSizeHints* hints,
                                        XWMHints* wm, XClassHint* classes)
{
    VKPOST_HINTS(VKPOST_CALL(Xutf8SetWMProperties)(display, window, name, icon, arguments, count, hints, wm, classes), hints)
}

VKPOST_EXPORT void XmbSetWMProperties(Display* display, Window window, const char* name, const char* icon, char** arguments, int count, XSizeHints* hints,
                                      XWMHints* wm, XClassHint* classes)
{
    VKPOST_HINTS(VKPOST_CALL(XmbSetWMProperties)(display, window, name, icon, arguments, count, hints, wm, classes), hints)
}

VKPOST_EXPORT int XSetStandardProperties(Display* display, Window window, const char* name, const char* icon, Pixmap pixmap, char** arguments, int count,
                                         XSizeHints* hints)
{
    [&]() { VKPOST_HINTS(VKPOST_CALL(XSetStandardProperties)(display, window, name, icon, pixmap, arguments, count, hints), hints) }();
    return 1;
}

VKPOST_EXPORT Status XGetWMNormalHints(Display* display, Window window, XSizeHints* hints, long* supplied)
{
    Connection*  c = connectionOf(display);
    Inside       in;
    const Status result = VKPOST_CALL(XGetWMNormalHints)(display, window, hints, supplied);
    if (c && result && largerWindow(*c, window))
        hintsToLarger(c->screen, *hints);
    return result;
}

VKPOST_EXPORT int XGetWindowProperty(Display* display, Window window, Atom property, long offset, long length, Bool remove, Atom type, Atom* actualType, int* format,
                                     unsigned long* count, unsigned long* after, unsigned char** data)
{
    const int   result = VKPOST_CALL(XGetWindowProperty)(display, window, property, offset, length, remove, type, actualType, format, count, after, data);
    Connection* c      = connectionOf(display);
    if (!c || result != Success || *format != 32 || !*data || offset != 0)
        return result;
    long* values = reinterpret_cast<long*>(*data);
    if (property == c->workArea || property == c->desktopGeometry || property == c->desktopViewport)
    {
        for (unsigned long i = 0; i < *count; i++)
            values[i] = i % 2 ? c->screen.largerY(int(values[i])) : c->screen.largerX(int(values[i]));
    }
    else if (property == c->frameExtents) // left, right, top, bottom
    {
        for (unsigned long i = 0; i < *count && i < 4; i++)
            values[i] = i < 2 ? c->screen.largerX(int(values[i])) : c->screen.largerY(int(values[i]));
    }
    return result;
}

// ---- its events ----

VKPOST_EXPORT int XNextEvent(Display* display, XEvent* event)
{
    const int result = VKPOST_CALL(XNextEvent)(display, event);
    if (Connection* c = connectionOf(display))
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT int XPeekEvent(Display* display, XEvent* event)
{
    const int result = VKPOST_CALL(XPeekEvent)(display, event);
    if (Connection* c = connectionOf(display))
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT int XWindowEvent(Display* display, Window window, long mask, XEvent* event)
{
    const int result = VKPOST_CALL(XWindowEvent)(display, window, mask, event);
    if (Connection* c = connectionOf(display))
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT int XMaskEvent(Display* display, long mask, XEvent* event)
{
    const int result = VKPOST_CALL(XMaskEvent)(display, mask, event);
    if (Connection* c = connectionOf(display))
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT Bool XCheckWindowEvent(Display* display, Window window, long mask, XEvent* event)
{
    const Bool result = VKPOST_CALL(XCheckWindowEvent)(display, window, mask, event);
    if (Connection* c = result ? connectionOf(display) : nullptr)
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT Bool XCheckMaskEvent(Display* display, long mask, XEvent* event)
{
    const Bool result = VKPOST_CALL(XCheckMaskEvent)(display, mask, event);
    if (Connection* c = result ? connectionOf(display) : nullptr)
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT Bool XCheckTypedEvent(Display* display, int type, XEvent* event)
{
    const Bool result = VKPOST_CALL(XCheckTypedEvent)(display, type, event);
    if (Connection* c = result ? connectionOf(display) : nullptr)
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT Bool XCheckTypedWindowEvent(Display* display, Window window, int type, XEvent* event)
{
    const Bool result = VKPOST_CALL(XCheckTypedWindowEvent)(display, window, type, event);
    if (Connection* c = result ? connectionOf(display) : nullptr)
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT int XIfEvent(Display* display, XEvent* event, Predicate predicate, XPointer argument)
{
    Connection* c = connectionOf(display);
    if (!c)
        return VKPOST_CALL(XIfEvent)(display, event, predicate, argument);
    Asking asking{c, predicate, argument};
    Inside in;
    const int result = VKPOST_CALL(XIfEvent)(display, event, askGame, reinterpret_cast<XPointer>(&asking));
    eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT Bool XCheckIfEvent(Display* display, XEvent* event, Predicate predicate, XPointer argument)
{
    Connection* c = connectionOf(display);
    if (!c)
        return VKPOST_CALL(XCheckIfEvent)(display, event, predicate, argument);
    Asking asking{c, predicate, argument};
    Inside in;
    const Bool result = VKPOST_CALL(XCheckIfEvent)(display, event, askGame, reinterpret_cast<XPointer>(&asking));
    if (result)
        eventToLarger(*c, *event);
    return result;
}

VKPOST_EXPORT int XPeekIfEvent(Display* display, XEvent* event, Predicate predicate, XPointer argument)
{
    Connection* c = connectionOf(display);
    if (!c)
        return VKPOST_CALL(XPeekIfEvent)(display, event, predicate, argument);
    Asking asking{c, predicate, argument};
    Inside in;
    const int result = VKPOST_CALL(XPeekIfEvent)(display, event, askGame, reinterpret_cast<XPointer>(&asking));
    eventToLarger(*c, *event);
    return result;
}

// XInput 2: the event's content comes with this call, once for each event
VKPOST_EXPORT Bool XGetEventData(Display* display, XGenericEventCookie* cookie)
{
    const Bool  result = VKPOST_CALL(XGetEventData)(display, cookie);
    Connection* c      = result ? connectionOf(display) : nullptr;
    if (!c || cookie->extension != c->inputOpcode || !cookie->data)
        return result;
    std::lock_guard<std::mutex> lock(c->mutex);
    if ((cookie->evtype >= xiKeyPress && cookie->evtype <= xiLeave + 2) || (cookie->evtype >= xiTouchBegin && cookie->evtype <= xiTouchEnd))
    {
        auto& event = *static_cast<DeviceEvent*>(cookie->data);
        mouseToLarger(*c, event.event, event.event_x, event.event_y);
        mouseToLarger(*c, event.root, event.root_x, event.root_y);
    }
    else if (cookie->evtype == xiBarrierHit || cookie->evtype == xiBarrierLeave)
    {
        auto& event = *static_cast<BarrierEvent*>(cookie->data);
        mouseToLarger(*c, event.root, event.root_x, event.root_y);
    }
    return result;
}

VKPOST_EXPORT Status XSendEvent(Display* display, Window window, Bool propagate, long mask, XEvent* event)
{
    Connection* c = connectionOf(display);
    if (!c || !event)
        return VKPOST_CALL(XSendEvent)(display, window, propagate, mask, event);
    XEvent own = *event;
    eventToReal(*c, own);
    return VKPOST_CALL(XSendEvent)(display, window, propagate, mask, &own);
}

VKPOST_EXPORT int XPutBackEvent(Display* display, XEvent* event)
{
    Connection* c = connectionOf(display);
    if (!c || !event)
        return VKPOST_CALL(XPutBackEvent)(display, event);
    XEvent own = *event;
    eventToReal(*c, own);
    return VKPOST_CALL(XPutBackEvent)(display, &own);
}

// Events through libxcb (XlibOwnsEventQueue is 0): vkPost doesn't see them
VKPOST_EXPORT void XSetEventQueueOwner(Display* display, int owner)
{
    if (Connection* c = owner != 0 ? connectionOf(display) : nullptr)
    {
        Logger::warn(word() + ": not in this game, it gets its events in a way vkPost can't follow (libxcb). gamescope can do it");
        makeReal(*c, 0);
    }
    if (auto real = as<void (*)(Display*, int)>(real_XSetEventQueueOwner.get()))
        real(display, owner);
}

// ---- windows that aren't OpenGL's ----

VKPOST_EXPORT int XPutImage(Display* display, Drawable drawable, GC gc, XImage* image, int fromX, int fromY, int x, int y, unsigned width, unsigned height)
{
    drawnInto(display, drawable, __builtin_return_address(0));
    return VKPOST_CALL(XPutImage)(display, drawable, gc, image, fromX, fromY, x, y, width, height);
}

VKPOST_EXPORT int XDrawString(Display* display, Drawable drawable, GC gc, int x, int y, const char* text, int length)
{
    drawnInto(display, drawable, __builtin_return_address(0));
    return VKPOST_CALL(XDrawString)(display, drawable, gc, x, y, text, length);
}

VKPOST_EXPORT int XDrawImageString(Display* display, Drawable drawable, GC gc, int x, int y, const char* text, int length)
{
    drawnInto(display, drawable, __builtin_return_address(0));
    return VKPOST_CALL(XDrawImageString)(display, drawable, gc, x, y, text, length);
}

VKPOST_EXPORT void Xutf8DrawString(Display* display, Drawable drawable, XFontSet fonts, GC gc, int x, int y, const char* text, int length)
{
    drawnInto(display, drawable, __builtin_return_address(0));
    VKPOST_CALL(Xutf8DrawString)(display, drawable, fonts, gc, x, y, text, length);
}

VKPOST_EXPORT void XmbDrawString(Display* display, Drawable drawable, XFontSet fonts, GC gc, int x, int y, const char* text, int length)
{
    drawnInto(display, drawable, __builtin_return_address(0));
    VKPOST_CALL(XmbDrawString)(display, drawable, fonts, gc, x, y, text, length);
}

VKPOST_EXPORT Bool XShmPutImage(Display* display, Drawable drawable, GC gc, XImage* image, int fromX, int fromY, int x, int y, unsigned width, unsigned height, Bool event)
{
    drawnInto(display, drawable, __builtin_return_address(0));
    auto real = as<Bool (*)(Display*, Drawable, GC, XImage*, int, int, int, int, unsigned, unsigned, Bool)>(real_XShmPutImage.get());
    return real ? real(display, drawable, gc, image, fromX, fromY, x, y, width, height, event) : False;
}

VKPOST_EXPORT XID XdbeAllocateBackBufferName(Display* display, Window window, unsigned char action)
{
    drawnInto(display, window, __builtin_return_address(0));
    auto real = as<XID (*)(Display*, Window, unsigned char)>(real_XdbeAllocateBackBufferName.get());
    return real ? real(display, window, action) : 0;
}

// ---- what a window or the screen shows ----

namespace
{
    // Whether a picture of this window (or the screen) is one of a larger one
    bool isLargerPicture(Connection& c, Drawable drawable)
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        const WindowInfo*           info = infoOf(c, drawable);
        return info ? !info->itself() : c.roots.count(drawable) != 0;
    }

    // The part of the window that the game asks for, from as many pixels as it really has, as large as the game thinks it is.
    // The real part never reaches over the window's edges by rounding: the X server ends a program that asks for more
    bool readLarger(Connection& c, Display* display, Drawable drawable, int x, int y, int width, int height, unsigned long planes, int format, XImage& into, int intoX,
                    int intoY)
    {
        const LargerScreen& s     = c.screen;
        const int           fromX = int(std::floor(s.realX(double(x)))), fromY = int(std::floor(s.realY(double(y))));
        const int           toX = std::max(fromX + 1, int(std::floor(s.realX(double(x + width)) + 0.001))), toY = std::max(fromY + 1, int(std::floor(s.realY(double(y + height)) + 0.001)));
        XImage*             real = VKPOST_CALL(XGetImage)(display, drawable, fromX, fromY, unsigned(toX - fromX), unsigned(toY - fromY), planes, format);
        if (!real)
            return false;
        for (int row = 0; row < height && row + intoY < into.height; row++)
        {
            const int realRow = std::clamp(int(s.realY(y + row + 0.5)) - fromY, 0, real->height - 1);
            for (int column = 0; column < width && column + intoX < into.width; column++)
                XPutPixel(&into, column + intoX, row + intoY, XGetPixel(real, std::clamp(int(s.realX(x + column + 0.5)) - fromX, 0, real->width - 1), realRow));
        }
        XDestroyImage(real);
        return true;
    }
} // namespace

VKPOST_EXPORT XImage* XGetImage(Display* display, Drawable drawable, int x, int y, unsigned width, unsigned height, unsigned long planes, int format)
{
    Connection* c = connectionOf(display);
    if (!c || fromDriver(__builtin_return_address(0)) || !isLargerPicture(*c, drawable))
        return VKPOST_CALL(XGetImage)(display, drawable, x, y, width, height, planes, format);
    Inside            in;
    XWindowAttributes attributes = {};
    if (!VKPOST_CALL(XGetWindowAttributes)(display, drawable, &attributes))
        return nullptr;
    XImage* image = XCreateImage(display, attributes.visual, unsigned(attributes.depth), format, 0, nullptr, width, height, BitmapPad(display), 0);
    if (!image)
        return nullptr;
    // (XDestroyImage frees it)
    image->data = static_cast<char*>(std::calloc(size_t(image->bytes_per_line) * height, format == XYPixmap ? size_t(attributes.depth) : 1));
    if (image->data && readLarger(*c, display, drawable, x, y, int(width), int(height), planes, format, *image, 0, 0))
        return image;
    XDestroyImage(image);
    return nullptr;
}

VKPOST_EXPORT XImage* XGetSubImage(Display* display, Drawable drawable, int x, int y, unsigned width, unsigned height, unsigned long planes, int format, XImage* into,
                                   int intoX, int intoY)
{
    Connection* c = connectionOf(display);
    if (!c || !into || fromDriver(__builtin_return_address(0)) || !isLargerPicture(*c, drawable))
        return VKPOST_CALL(XGetSubImage)(display, drawable, x, y, width, height, planes, format, into, intoX, intoY);
    Inside in;
    return readLarger(*c, display, drawable, x, y, int(width), int(height), planes, format, *into, intoX, intoY) ? into : nullptr;
}

VKPOST_EXPORT Bool XShmGetImage(Display* display, Drawable drawable, XImage* image, int x, int y, unsigned long planes)
{
    auto        real = as<Bool (*)(Display*, Drawable, XImage*, int, int, unsigned long)>(real_XShmGetImage.get());
    Connection* c    = connectionOf(display);
    if (!c || !image || fromDriver(__builtin_return_address(0)) || !isLargerPicture(*c, drawable))
        return real ? real(display, drawable, image, x, y, planes) : False;
    Inside in;
    return readLarger(*c, display, drawable, x, y, image->width, image->height, planes, image->format, *image, 0, 0);
}

// ---- libXrandr: the screen's modes --------------------------------------------------------------------------------------

VKPOST_EXPORT void* XRRGetScreenResources(Display* display, Window window)
{
    auto  real      = as<ScreenResources* (*) (Display*, Window)>(real_XRRGetScreenResources.get());
    auto* resources = real ? real(display, window) : nullptr;
    if (Connection* c = connectionOf(display))
        resourcesToLarger(*c, resources);
    return resources;
}

VKPOST_EXPORT void* XRRGetScreenResourcesCurrent(Display* display, Window window)
{
    auto  real      = as<ScreenResources* (*) (Display*, Window)>(real_XRRGetScreenResourcesCurrent.get());
    auto* resources = real ? real(display, window) : nullptr;
    if (Connection* c = connectionOf(display))
        resourcesToLarger(*c, resources);
    return resources;
}

// Only the modes of the size the monitor has now (with their refresh rates): in another one the monitor would show the game's
// picture with fewer pixels than it has
VKPOST_EXPORT void* XRRGetOutputInfo(Display* display, void* resources, XID output)
{
    auto  real = as<OutputInfo* (*) (Display*, void*, XID)>(real_XRRGetOutputInfo.get());
    auto* info = real ? real(display, resources, output) : nullptr;
    auto  crtc = as<CrtcInfo* (*) (Display*, void*, XID)>(real_XRRGetCrtcInfo.get());
    if (Connection* c = info && info->crtc && crtc ? connectionOf(display) : nullptr)
    {
        CrtcInfo* now = crtc(display, resources, info->crtc);
        if (!now)
            return info;
        const XID mode = now->mode;
        XFree(now);
        std::lock_guard<std::mutex> lock(c->mutex);
        const auto                  current = c->modes.find(mode);
        if (current == c->modes.end())
            return info;
        int count = 0, preferred = 0;
        for (int i = 0; i < info->nmode; i++)
        {
            const auto each = c->modes.find(info->modes[i]);
            if (each == c->modes.end() || each->second != current->second)
                continue;
            preferred += i < info->npreferred;
            info->modes[count++] = info->modes[i];
        }
        if (count)
        {
            info->nmode      = count;
            info->npreferred = preferred;
        }
    }
    return info;
}

VKPOST_EXPORT void* XRRGetCrtcInfo(Display* display, void* resources, XID crtc)
{
    auto  real = as<CrtcInfo* (*) (Display*, void*, XID)>(real_XRRGetCrtcInfo.get());
    auto* info = real ? real(display, resources, crtc) : nullptr;
    if (Connection* c = info ? connectionOf(display) : nullptr)
    {
        info->x      = c->screen.largerX(info->x);
        info->y      = c->screen.largerY(info->y);
        info->width  = unsigned(c->screen.largerX(int(info->width)));
        info->height = unsigned(c->screen.largerY(int(info->height)));
    }
    return info;
}

VKPOST_EXPORT Status XRRSetCrtcConfig(Display* display, void* resources, XID crtc, Time time, int x, int y, XID mode, unsigned short rotation, XID* outputs, int count)
{
    auto real = as<Status (*)(Display*, void*, XID, Time, int, int, XID, unsigned short, XID*, int)>(real_XRRSetCrtcConfig.get());
    if (Connection* c = connectionOf(display))
    {
        x = c->screen.realX(x);
        y = c->screen.realY(y);
    }
    return real ? real(display, resources, crtc, time, x, y, mode, rotation, outputs, count) : 3; // RRSetConfigFailed
}

VKPOST_EXPORT void XRRSetScreenSize(Display* display, Window window, int width, int height, int mmWidth, int mmHeight)
{
    if (Connection* c = connectionOf(display))
    {
        width  = c->screen.realWidth(width);
        height = c->screen.realHeight(height);
    }
    if (auto real = as<void (*)(Display*, Window, int, int, int, int)>(real_XRRSetScreenSize.get()))
        real(display, window, width, height, mmWidth, mmHeight);
}

VKPOST_EXPORT Status XRRGetScreenSizeRange(Display* display, Window window, int* minWidth, int* minHeight, int* maxWidth, int* maxHeight)
{
    auto         real   = as<Status (*)(Display*, Window, int*, int*, int*, int*)>(real_XRRGetScreenSizeRange.get());
    const Status result = real ? real(display, window, minWidth, minHeight, maxWidth, maxHeight) : 0;
    if (Connection* c = result ? connectionOf(display) : nullptr)
    {
        *minWidth  = c->screen.largerWidth(*minWidth);
        *minHeight = c->screen.largerHeight(*minHeight);
        *maxWidth  = c->screen.largerWidth(*maxWidth);
        *maxHeight = c->screen.largerHeight(*maxHeight);
    }
    return result;
}

VKPOST_EXPORT void* XRRGetMonitors(Display* display, Window window, Bool active, int* count)
{
    auto  real     = as<MonitorInfo* (*) (Display*, Window, Bool, int*)>(real_XRRGetMonitors.get());
    auto* monitors = real ? real(display, window, active, count) : nullptr;
    if (Connection* c = monitors ? connectionOf(display) : nullptr)
    {
        for (int i = 0; i < *count; i++)
        {
            monitors[i].x      = c->screen.largerX(monitors[i].x);
            monitors[i].y      = c->screen.largerY(monitors[i].y);
            monitors[i].width  = c->screen.largerWidth(monitors[i].width);
            monitors[i].height = c->screen.largerHeight(monitors[i].height);
        }
    }
    return monitors;
}

// RandR 1.0. The list belongs to a configuration that has no connection in it: the one with the larger screen is meant
VKPOST_EXPORT void* XRRConfigSizes(void* config, int* count)
{
    auto  real  = as<ScreenSize* (*) (void*, int*)>(real_XRRConfigSizes.get());
    auto* sizes = real ? real(config, count) : nullptr;
    if (!largerCount.load(std::memory_order_relaxed) || inside)
        return sizes;
    for (auto& slot : connections)
        if (Connection* c = slot.load(std::memory_order_acquire); c && c->display.load() && !c->off)
            return sizesToLarger(*c, config, sizes, count ? *count : 0, currentSize(config));
    return sizes;
}

VKPOST_EXPORT void* XRRSizes(Display* display, int screen, int* count)
{
    auto        real  = as<ScreenSize* (*) (Display*, int, int*)>(real_XRRSizes.get());
    auto*       sizes = real ? real(display, screen, count) : nullptr;
    Connection* c     = sizes && count ? connectionOf(display) : nullptr;
    if (!c)
        return sizes;
    // the current one: the one with the screen's size
    int current = 0;
    for (int i = 0; i < *count; i++)
        if (sizes[i].width == c->rootWidth && sizes[i].height == c->rootHeight)
            current = i;
    return sizesToLarger(*c, display, sizes, *count, current);
}

VKPOST_EXPORT Status XRRSetScreenConfig(Display* display, void* config, Drawable drawable, int size, unsigned short rotation, Time time)
{
    auto real = as<Status (*)(Display*, void*, Drawable, int, unsigned short, Time)>(real_XRRSetScreenConfig.get());
    return real ? real(display, config, drawable, connectionOf(display) ? currentSize(config) : size, rotation, time) : 3;
}

VKPOST_EXPORT Status XRRSetScreenConfigAndRate(Display* display, void* config, Drawable drawable, int size, unsigned short rotation, short rate, Time time)
{
    auto real = as<Status (*)(Display*, void*, Drawable, int, unsigned short, short, Time)>(real_XRRSetScreenConfigAndRate.get());
    return real ? real(display, config, drawable, connectionOf(display) ? currentSize(config) : size, rotation, rate, time) : 3;
}

// ---- the older libraries for it -----------------------------------------------------------------------------------------

VKPOST_EXPORT void* XineramaQueryScreens(Display* display, int* count)
{
    auto  real    = as<XineramaScreen* (*) (Display*, int*)>(real_XineramaQueryScreens.get());
    auto* screens = real ? real(display, count) : nullptr;
    if (Connection* c = screens ? connectionOf(display) : nullptr)
    {
        for (int i = 0; i < *count; i++)
        {
            screens[i].x_org  = short(c->screen.largerX(screens[i].x_org));
            screens[i].y_org  = short(c->screen.largerY(screens[i].y_org));
            screens[i].width  = short(c->screen.largerWidth(screens[i].width));
            screens[i].height = short(c->screen.largerHeight(screens[i].height));
        }
    }
    return screens;
}

namespace
{
    template<typename Mode>
    void vidModeToLarger(const LargerScreen& screen, Mode& mode)
    {
        unsigned width = mode.hdisplay, height = mode.vdisplay;
        screen.largerMode(width, height);
        mode.hdisplay = (unsigned short) width;
        mode.vdisplay = (unsigned short) height;
    }
} // namespace

VKPOST_EXPORT Bool XF86VidModeGetModeLine(Display* display, int screen, int* clock, void* line)
{
    auto       real   = as<Bool (*)(Display*, int, int*, void*)>(real_XF86VidModeGetModeLine.get());
    const Bool result = real ? real(display, screen, clock, line) : False;
    if (Connection* c = result ? connectionOf(display) : nullptr)
        vidModeToLarger(c->screen, *static_cast<VidModeLine*>(line));
    return result;
}

// as for XRRGetOutputInfo: only the modes of the size the monitor has now
VKPOST_EXPORT Bool XF86VidModeGetAllModeLines(Display* display, int screen, int* count, void*** list)
{
    auto       real   = as<Bool (*)(Display*, int, int*, void***)>(real_XF86VidModeGetAllModeLines.get());
    const Bool result = real ? real(display, screen, count, list) : False;
    auto       line   = as<Bool (*)(Display*, int, int*, void*)>(real_XF86VidModeGetModeLine.get());
    if (Connection* c = result && line ? connectionOf(display) : nullptr)
    {
        VidModeLine now   = {};
        int         clock = 0, kept = 0;
        if (!line(display, screen, &clock, &now))
            return result;
        for (int i = 0; i < *count; i++)
        {
            auto* mode = static_cast<VidModeInfo*>((*list)[i]);
            if (mode->hdisplay != now.hdisplay || mode->vdisplay != now.vdisplay)
                continue;
            vidModeToLarger(c->screen, *mode);
            (*list)[kept++] = mode;
        }
        *count = kept;
    }
    return result;
}

VKPOST_EXPORT Bool XF86VidModeSwitchToMode(Display* display, int screen, void* mode)
{
    auto        real = as<Bool (*)(Display*, int, void*)>(real_XF86VidModeSwitchToMode.get());
    Connection* c    = mode ? connectionOf(display) : nullptr;
    if (!real || !c)
        return real ? real(display, screen, mode) : False;
    // the mode's times are the monitor's, so the only one it can be is the one that was given out
    VidModeInfo own  = *static_cast<VidModeInfo*>(mode);
    auto        line = as<Bool (*)(Display*, int, int*, void*)>(real_XF86VidModeGetModeLine.get());
    VidModeLine now  = {};
    int         clock = 0;
    if (line && line(display, screen, &clock, &now))
    {
        own.hdisplay = now.hdisplay;
        own.vdisplay = now.vdisplay;
    }
    return real(display, screen, &own);
}

VKPOST_EXPORT Bool XF86VidModeGetViewPort(Display* display, int screen, int* x, int* y)
{
    auto       real   = as<Bool (*)(Display*, int, int*, int*)>(real_XF86VidModeGetViewPort.get());
    const Bool result = real ? real(display, screen, x, y) : False;
    if (Connection* c = result ? connectionOf(display) : nullptr)
    {
        *x = c->screen.largerX(*x);
        *y = c->screen.largerY(*y);
    }
    return result;
}

VKPOST_EXPORT Bool XF86VidModeSetViewPort(Display* display, int screen, int x, int y)
{
    auto real = as<Bool (*)(Display*, int, int, int)>(real_XF86VidModeSetViewPort.get());
    if (Connection* c = connectionOf(display))
    {
        x = c->screen.realX(x);
        y = c->screen.realY(y);
    }
    return real ? real(display, screen, x, y) : False;
}

// ---- libXi and libXfixes ------------------------------------------------------------------------------------------------

VKPOST_EXPORT Bool XIQueryPointer(Display* display, int device, Window window, Window* root, Window* child, double* rootX, double* rootY, double* x, double* y,
                                  void* buttons, void* modifiers, void* group)
{
    auto real = as<Bool (*)(Display*, int, Window, Window*, Window*, double*, double*, double*, double*, void*, void*, void*)>(real_XIQueryPointer.get());
    const Bool result = real ? real(display, device, window, root, child, rootX, rootY, x, y, buttons, modifiers, group) : False;
    if (Connection* c = real ? connectionOf(display) : nullptr)
    {
        std::lock_guard<std::mutex> lock(c->mutex);
        mouseToLarger(*c, *root, *rootX, *rootY);
        if (result)
            mouseToLarger(*c, window, *x, *y);
    }
    return result;
}

VKPOST_EXPORT Bool XIWarpPointer(Display* display, int device, Window from, Window to, double fromX, double fromY, unsigned fromWidth, unsigned fromHeight, double x,
                                 double y)
{
    auto real = as<Bool (*)(Display*, int, Window, Window, double, double, unsigned, unsigned, double, double)>(real_XIWarpPointer.get());
    if (Connection* c = connectionOf(display))
    {
        const LargerScreen& s = c->screen;
        if (from && largerWindow(*c, from))
        {
            fromX      = s.realX(fromX);
            fromY      = s.realY(fromY);
            fromWidth  = unsigned(s.realWidth(int(fromWidth)));
            fromHeight = unsigned(s.realHeight(int(fromHeight)));
        }
        std::lock_guard<std::mutex> lock(c->mutex);
        if (!to)
        {
            x = s.realX(x);
            y = s.realY(y);
        }
        else if (isLarger(*c, to))
        {
            int realX = 0, realY = 0;
            c->pointer.warp(s, c->roots.count(to) ? 0 : to, int(std::lround(x)), int(std::lround(y)), realX, realY, secondsNow());
            x = realX;
            y = realY;
        }
    }
    return real ? real(display, device, from, to, fromX, fromY, fromWidth, fromHeight, x, y) : 1;
}

VKPOST_EXPORT XID XFixesCreatePointerBarrier(Display* display, Window window, int x1, int y1, int x2, int y2, int directions, int count, int* devices)
{
    auto real = as<XID (*)(Display*, Window, int, int, int, int, int, int, int*)>(real_XFixesCreatePointerBarrier.get());
    if (Connection* c = connectionOf(display))
    {
        x1 = c->screen.realX(x1);
        y1 = c->screen.realY(y1);
        x2 = c->screen.realX(x2);
        y2 = c->screen.realY(y2);
    }
    return real ? real(display, window, x1, y1, x2, y2, directions, count, devices) : 0;
}

// A program that wants to talk to the X server itself: the windows of Rust's winit, for one. It asks for sizes and makes its
// windows without libX11, so its screen is what it is. (SDL and GLFW need this for Vulkan, where the screen is real, too.)
VKPOST_EXPORT void* XGetXCBConnection(Display* display)
{
    auto         real   = as<void* (*) (Display*)>(real_XGetXCBConnection.get());
    const void*  caller = __builtin_return_address(0);
    Connection*  c      = connectionOf(display);
    if (c && !fromDriver(caller) && !isToolkit(moduleOf(caller)))
    {
        reason = "the program talks to the X server without libX11 (XCB)";
        makeReal(*c, 0);
    }
    return real ? real(display) : nullptr;
}

namespace vkPost::gl::x11screen
{
    VKPOST_NO_SANITIZE void* hookFor(const char* name, void* real)
    {
#define VKPOST_X11_HOOK(name) {#name, reinterpret_cast<void*>(&name), &real_##name},
        static const Hook hooks[] = {
            VKPOST_X11(VKPOST_X11_HOOK) VKPOST_X11_HOOK(XSetEventQueueOwner) VKPOST_X11_HOOK(XShmPutImage) VKPOST_X11_HOOK(XShmGetImage)
            VKPOST_X11_HOOK(XdbeAllocateBackBufferName)
            VKPOST_X11_HOOK(XRRGetScreenResources) VKPOST_X11_HOOK(XRRGetScreenResourcesCurrent) VKPOST_X11_HOOK(XRRGetOutputInfo)
            VKPOST_X11_HOOK(XRRGetCrtcInfo) VKPOST_X11_HOOK(XRRSetCrtcConfig) VKPOST_X11_HOOK(XRRSetScreenSize) VKPOST_X11_HOOK(XRRGetScreenSizeRange)
            VKPOST_X11_HOOK(XRRGetMonitors) VKPOST_X11_HOOK(XRRConfigSizes) VKPOST_X11_HOOK(XRRSizes) VKPOST_X11_HOOK(XRRSetScreenConfig)
            VKPOST_X11_HOOK(XRRSetScreenConfigAndRate) VKPOST_X11_HOOK(XineramaQueryScreens) VKPOST_X11_HOOK(XF86VidModeGetModeLine)
            VKPOST_X11_HOOK(XF86VidModeGetAllModeLines) VKPOST_X11_HOOK(XF86VidModeSwitchToMode) VKPOST_X11_HOOK(XF86VidModeGetViewPort)
            VKPOST_X11_HOOK(XF86VidModeSetViewPort) VKPOST_X11_HOOK(XIQueryPointer) VKPOST_X11_HOOK(XIWarpPointer)
            VKPOST_X11_HOOK(XFixesCreatePointerBarrier) VKPOST_X11_HOOK(XGetXCBConnection)
        };
        for (const Hook& hook : hooks)
            if (std::strcmp(name, hook.name) == 0)
                return hookOf(hook, real);
        return nullptr;
    }
} // namespace vkPost::gl::x11screen
