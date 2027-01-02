#include "offscreen.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "logger.hpp"
#include "own_size.hpp"
#include "real_function.hpp"
#include "swap_interval.hpp"
#include "wine_scale.hpp"
#include "wine_wayland.hpp"
#include "x11_screen.hpp"

#include <X11/Xlib.h> // last: its macros (None, Success) are in everybody's way

using namespace vkPost;
using namespace vkPost::gl;

namespace
{
    // GLX and EGL types and numbers, without their headers
    using GLXDrawable = unsigned long;
    using GLXContext  = void*;
    using GLXFBConfig = void*;
    using EGLDisplay  = void*;
    using EGLSurface  = void*;
    using EGLContext  = void*;
    using EGLConfig   = void*;
    using EGLBoolean  = unsigned int;
    using EGLint      = int32_t;
    using EGLenum     = unsigned int;
    using EGLAttrib   = intptr_t;

    constexpr int GLX_DONT_CARE = -1, GLX_PBUFFER_BIT = 4, GLX_VISUAL_ID = 0x800B, GLX_SCREEN = 0x800C, GLX_DRAWABLE_TYPE = 0x8010, GLX_FBCONFIG_ID = 0x8013, GLX_PRESERVED_CONTENTS = 0x801B, GLX_WIDTH = 0x801D, GLX_HEIGHT = 0x801E, GLX_PBUFFER_HEIGHT = 0x8040,
                  GLX_PBUFFER_WIDTH = 0x8041;
    constexpr EGLint EGL_PBUFFER_BIT = 1, EGL_SURFACE_TYPE = 0x3033, EGL_NONE = 0x3038, EGL_HEIGHT = 0x3056, EGL_WIDTH = 0x3057, EGL_DRAW = 0x3059, EGL_READ = 0x305A,
                     EGL_GL_COLORSPACE = 0x309D;
    constexpr EGLenum EGL_PLATFORM_X11 = 0x31D5;

    constexpr unsigned GL_NEAREST = 0x2600, GL_LINEAR = 0x2601, GL_FRONT_LEFT = 0x0400, GL_FRONT = 0x0404, GL_BACK = 0x0405, GL_COLOR_BUFFER_BIT = 0x4000, GL_VIEWPORT = 0x0BA2, GL_SCISSOR_TEST = 0x0C11,
                       GL_DRAW_BUFFER = 0x0C01, GL_READ_BUFFER = 0x0C02, GL_VERSION = 0x1F02, GL_SAMPLE_BUFFERS = 0x80A8, GL_DRAW_FRAMEBUFFER_BINDING = 0x8CA6,
                       GL_READ_FRAMEBUFFER = 0x8CA8, GL_DRAW_FRAMEBUFFER = 0x8CA9, GL_READ_FRAMEBUFFER_BINDING = 0x8CAA, GL_COLOR_ATTACHMENT0 = 0x8CE0,
                       GL_RENDERBUFFER = 0x8D41, GL_RENDERBUFFER_BINDING = 0x8CA7, GL_RGBA8 = 0x8058, GL_FRAMEBUFFER_SRGB = 0x8DB9;

    template<typename T>
    T as(void* function)
    {
        return reinterpret_cast<T>(function);
    }

#define VKPOST_REAL(name, library) RealFunction real_##name{#name, library};
    VKPOST_REAL(glXMakeCurrent, GLX)
    VKPOST_REAL(glXMakeContextCurrent, GLX)
    VKPOST_REAL(glXMakeCurrentReadSGI, GLX)
    VKPOST_REAL(glXGetCurrentContext, GLX)
    VKPOST_REAL(glXGetCurrentDrawable, GLX)
    VKPOST_REAL(glXGetCurrentReadDrawable, GLX)
    VKPOST_REAL(glXCreateWindow, GLX)
    VKPOST_REAL(glXDestroyWindow, GLX)
    VKPOST_REAL(glXSwapIntervalEXT, GLX)
    VKPOST_REAL(glXSwapIntervalMESA, GLX)
    VKPOST_REAL(glXSwapIntervalSGI, GLX)
    VKPOST_REAL(glXGetSwapIntervalMESA, GLX)
    VKPOST_REAL(glXGetSyncValuesOML, GLX)
    VKPOST_REAL(glXGetMscRateOML, GLX)
    VKPOST_REAL(glXWaitForMscOML, GLX)
    VKPOST_REAL(glXWaitForSbcOML, GLX)
    VKPOST_REAL(glXQueryDrawable, GLX)
    VKPOST_REAL(glXGetProcAddressARB, GLX)
    VKPOST_REAL(glReadBuffer, GLX)
    VKPOST_REAL(eglGetProcAddress, EGL)
    VKPOST_REAL(eglMakeCurrent, EGL)
    VKPOST_REAL(eglCreateWindowSurface, EGL)
    VKPOST_REAL(eglCreatePlatformWindowSurface, EGL)
    VKPOST_REAL(eglCreatePlatformWindowSurfaceEXT, EGL)
    VKPOST_REAL(eglDestroySurface, EGL)
    VKPOST_REAL(eglGetCurrentContext, EGL)
    VKPOST_REAL(eglGetCurrentSurface, EGL)
    VKPOST_REAL(eglSwapInterval, EGL)
    VKPOST_REAL(eglQuerySurface, EGL)
    VKPOST_REAL(eglTerminate, EGL)

    // OpenGL's and the window system's own functions, for vkPost's use
    void* glxFunction(const char* name)
    {
        auto get = as<void* (*) (const unsigned char*)>(real_glXGetProcAddressARB.get());
        return get ? get(reinterpret_cast<const unsigned char*>(name)) : nullptr;
    }
    void* eglFunction(const char* name)
    {
        auto get = as<void* (*) (const char*)>(real_eglGetProcAddress.get());
        return get ? get(name) : nullptr;
    }

    // A window that the game draws larger than it is
    struct Target
    {
        void*         display = nullptr;
        bool          egl     = false;
        unsigned long game    = 0;       // as the game names it: an X window or a GLXWindow, an EGLSurface
        std::atomic<unsigned long> named{0}; // or both, one after the other: the name that it used last
        unsigned long window  = 0;       // the X window, or the wl_egl_window
        bool          wine    = false;   // that one, see wine_wayland.hpp
        unsigned long show    = 0;       // what is shown: a GLXWindow, the EGLSurface
        bool          own     = false;   // show is vkPost's
        void*         config  = nullptr; // EGL's
        EGLint        colors  = 0;       // EGL_GL_COLORSPACE, 0 if the game didn't say
        unsigned long picture = 0;       // the pbuffer
        int           width = 0, height = 0; // its size
        int           interval   = 1;    // the last one set by a function that means "the current window"
        void*         setInterval = nullptr; // not done yet
        bool          failed      = false;
        int           missed      = 0;       // frames that were drawn into the window itself, see adopt()
        OwnSizeWatch  watch;                 // a window that the game made smaller than it's told
    };

    // Never freed: games draw until the very end of the program
    struct Known
    {
        std::mutex                                       mutex;
        std::vector<std::shared_ptr<Target>>             targets;
        std::map<std::pair<void*, unsigned long>, Window> glxWindows;  // of glXCreateWindow: the X windows
        std::set<void*>                                  contexts;    // that were current with a picture
        std::set<void*>                                  x11Displays; // EGL's
        std::map<unsigned long, wineWayland::Hidden>     hidden;      // what the pictures are of on Wayland
        std::vector<wineWayland::Hidden>                 unused;      // of pictures that are gone, or about to be
    };
    Known& known()
    {
        static Known* const all = new Known();
        return *all;
    }

    bool active()
    {
        return x11screen::active() || wineWayland::any();
    }

    bool larger(const Target& target, x11screen::Size& told, x11screen::Size& screen, x11screen::Size* own = nullptr)
    {
        return target.wine ? wineWayland::larger(target.window, told, screen) : x11screen::larger(target.egl ? nullptr : target.display, target.window, told, screen, own);
    }

    // vkPost itself makes the window current: these calls are for the driver
    thread_local bool switching = false;
    struct Switching
    {
        const bool before = switching;
        Switching()
        {
            switching = true;
        }
        ~Switching()
        {
            switching = before;
        }
    };

    std::shared_ptr<Target> targetOf(void* display, unsigned long game, bool egl)
    {
        Known&                      all = known();
        std::lock_guard<std::mutex> lock(all.mutex);
        for (const auto& target : all.targets)
            if (target->egl == egl && target->display == display && (target->game == game || (target->show == game && target->show)))
                return target;
        return nullptr;
    }
    std::shared_ptr<Target> targetOfPicture(unsigned long picture, bool egl)
    {
        if (!picture)
            return nullptr;
        Known&                      all = known();
        std::lock_guard<std::mutex> lock(all.mutex);
        for (const auto& target : all.targets)
            if (target->egl == egl && target->picture == picture)
                return target;
        return nullptr;
    }

    // GLX says no with an X error, which ends a program that doesn't expect one
    std::atomic<int> errorsSeen{0};
    struct Errors
    {
        Display*   display;
        XErrorHandler before;
        explicit Errors(Display* display) : display(display)
        {
            XSync(display, False);
            errorsSeen = 0;
            before     = XSetErrorHandler([](Display*, XErrorEvent*) {
                errorsSeen++;
                return 0;
            });
        }
        bool any()
        {
            XSync(display, False);
            return errorsSeen > 0;
        }
        ~Errors()
        {
            XSync(display, False);
            XSetErrorHandler(before);
        }
    };

    // The context's framebuffer configuration, if it can have a picture off the screen, or one like it that can
    GLXFBConfig configOf(Display* display, GLXContext context, Window window)
    {
        auto queryContext = as<int (*)(Display*, GLXContext, int, int*)>(glxFunction("glXQueryContext"));
        auto choose       = as<GLXFBConfig* (*) (Display*, int, const int*, int*)>(glxFunction("glXChooseFBConfig"));
        auto all          = as<GLXFBConfig* (*) (Display*, int, int*)>(glxFunction("glXGetFBConfigs"));
        auto attribute    = as<int (*)(Display*, GLXFBConfig, int, int*)>(glxFunction("glXGetFBConfigAttrib"));
        if (!queryContext || !choose || !all || !attribute)
            return nullptr;
        int id = 0, screen = DefaultScreen(display), count = 0;
        queryContext(display, context, GLX_SCREEN, &screen);
        const bool knows = queryContext(display, context, GLX_FBCONFIG_ID, &id) == 0 && id && id != GLX_DONT_CARE;
        // a context without one (glXCreateContext in Mesa, GLX_EXT_no_config_context) has the window's, by its visual
        XWindowAttributes attributes = {};
        if (!knows && !XGetWindowAttributes(display, window, &attributes))
            return nullptr;
        const int    wanted[] = {knows ? GLX_FBCONFIG_ID : GLX_VISUAL_ID, knows ? id : int(XVisualIDFromVisual(attributes.visual)), 0};
        GLXFBConfig* found    = knows ? choose(display, screen, wanted, &count) : all(display, screen, &count);
        GLXFBConfig  config   = nullptr;
        for (int i = 0; found && i < count && !config; i++)
        {
            int is = 0;
            attribute(display, found[i], wanted[0], &is);
            if (is == wanted[1])
                config = found[i];
        }
        if (found)
            XFree(found);
        if (!config)
            return nullptr;
        const auto value = [&](GLXFBConfig of, int name) {
            int result = 0;
            attribute(display, of, name, &result);
            return result;
        };
        // (the largest size that X servers name for them, 4096, is none: larger ones work)
        const auto can = [&](GLXFBConfig of) { return (value(of, GLX_DRAWABLE_TYPE) & GLX_PBUFFER_BIT) != 0; };
        if (can(config))
            return config;
        // render type, buffer size, double buffered, stereo, red ... alpha, depth, stencil, sRGB, sample buffers, samples
        const int    same[] = {0x8011, 2, 5, 6, 8, 9, 10, 11, 12, 13, 0x20B2, 100000, 100001};
        GLXFBConfig* list   = all(display, screen, &count);
        GLXFBConfig  other  = nullptr;
        for (int i = 0; list && i < count && !other; i++)
            if (can(list[i]) && std::all_of(std::begin(same), std::end(same), [&](int name) { return value(list[i], name) == value(config, name); }))
                other = list[i];
        if (list)
            XFree(list);
        return other;
    }

    // how large the picture of a window is: as the screen, so that the window can change its size without a new one
    void pictureSize(const x11screen::Size& told, const x11screen::Size& screen, int& width, int& height)
    {
        width  = told.width;
        height = told.height;
        if (told.width > 256 || told.height > 256) // (programs try out OpenGL with a tiny window)
        {
            width  = std::max(width, screen.width);
            height = std::max(height, screen.height);
        }
    }

    unsigned long createPicture(const Target& target, void* context, int width, int height, unsigned long& show, bool& own)
    {
        if (!target.egl)
        {
            auto*       display       = static_cast<Display*>(target.display);
            auto        createPbuffer = as<GLXDrawable (*)(Display*, GLXFBConfig, const int*)>(glxFunction("glXCreatePbuffer"));
            auto        createWindow  = as<GLXDrawable (*)(Display*, GLXFBConfig, Window, const int*)>(real_glXCreateWindow.get());
            GLXFBConfig config        = configOf(display, context, target.window);
            if (!config || !createPbuffer || !createWindow)
                return 0;
            Errors errors(display);
            if (!show)
            {
                // Mesa throws a window's buffers away when an X window isn't current anymore, a GLXWindow's not
                show = createWindow(display, config, target.window, nullptr);
                own  = show && !errors.any();
                if (!own)
                    show = target.window;
                errorsSeen = 0;
            }
            const int           attributes[] = {GLX_PBUFFER_WIDTH, width, GLX_PBUFFER_HEIGHT, height, GLX_PRESERVED_CONTENTS, True, 0};
            const unsigned long picture      = createPbuffer(display, config, attributes);
            return errors.any() ? 0 : picture;
        }
        if (target.wine)
        {
            auto create = as<EGLSurface (*)(EGLDisplay, EGLConfig, void*, const EGLint*)>(real_eglCreateWindowSurface.get());
            if (!create)
                return 0;
            const EGLint              attributes[] = {target.colors ? EGL_GL_COLORSPACE : EGL_NONE, target.colors, EGL_NONE};
            const wineWayland::Hidden hidden       = wineWayland::createHidden(width, height);
            const unsigned long       picture      = hidden.window ? (unsigned long) (uintptr_t) create(target.display, target.config, hidden.window, attributes) : 0;
            if (!picture)
            {
                wineWayland::destroyHidden(hidden);
                return 0;
            }
            std::lock_guard<std::mutex> lock(known().mutex);
            known().hidden[picture] = hidden;
            return picture;
        }
        auto   createPbuffer = as<EGLSurface (*)(EGLDisplay, EGLConfig, const EGLint*)>(eglFunction("eglCreatePbufferSurface"));
        auto   attribute     = as<EGLBoolean (*)(EGLDisplay, EGLConfig, EGLint, EGLint*)>(eglFunction("eglGetConfigAttrib"));
        EGLint types         = 0;
        if (!createPbuffer || !attribute || !attribute(target.display, target.config, EGL_SURFACE_TYPE, &types) || !(types & EGL_PBUFFER_BIT))
            return 0;
        const EGLint attributes[] = {EGL_WIDTH, width, EGL_HEIGHT, height, target.colors ? EGL_GL_COLORSPACE : EGL_NONE, target.colors, EGL_NONE};
        return (unsigned long) (uintptr_t) createPbuffer(target.display, target.config, attributes);
    }

    void destroyPicture(const Target& target, unsigned long picture)
    {
        if (!picture)
            return;
        if (target.egl)
        {
            if (auto destroy = as<EGLBoolean (*)(EGLDisplay, EGLSurface)>(real_eglDestroySurface.get()))
                destroy(target.display, (EGLSurface) picture);
            // (it may still be current: what it's made of goes later)
            std::lock_guard<std::mutex> lock(known().mutex);
            if (const auto found = known().hidden.find(picture); found != known().hidden.end())
            {
                known().unused.push_back(found->second);
                known().hidden.erase(found);
            }
        }
        else if (auto destroy = as<void (*)(Display*, GLXDrawable)>(glxFunction("glXDestroyPbuffer")))
        {
            destroy(static_cast<Display*>(target.display), picture);
        }
    }

    void fail(const std::shared_ptr<Target>& target, const char* why)
    {
        {
            std::lock_guard<std::mutex> lock(known().mutex);
            if (target->failed)
                return;
            target->failed = true;
        }
        Logger::err(x11screen::setting() + ": not in this window: " + why);
        if (target->wine)
            wineWayland::giveUp(target->window);
        else
            x11screen::giveUp(target->window);
    }

    // a window that vkPost doesn't know, although the game has a larger screen: the game gets to know what it is
    void foreignWindow(void* display, unsigned long drawable)
    {
        auto* connection = static_cast<Display*>(x11screen::askAbout(display, drawable));
        if (!connection)
            return;
        XWindowAttributes attributes = {};
        bool              window     = false;
        {
            Errors errors(connection);
            window = XGetWindowAttributes(connection, drawable, &attributes) != 0;
            window = !errors.any() && window;
        }
        x11screen::isWindow(connection, drawable, window);
    }

    // the game's contexts that have been current, with the viewport of their window. false: this one was there before
    bool newContext(void* context)
    {
        Known&                      all = known();
        std::lock_guard<std::mutex> lock(all.mutex);
        try
        {
            return all.contexts.insert(context).second;
        }
        catch (const std::bad_alloc&)
        {
            return true;
        }
    }

    unsigned long findPicture(void* display, unsigned long game, void* context, bool egl);
    // What to make current instead of this window, 0: the window itself. (also without the memory for it: an exception would go
    // through the game)
    unsigned long pictureFor(void* display, unsigned long game, void* context, bool egl)
    {
        try
        {
            return findPicture(display, game, context, egl);
        }
        catch (const std::bad_alloc&)
        {
            return 0;
        }
    }
    unsigned long findPicture(void* display, unsigned long game, void* context, bool egl)
    {
        if (!game || !active())
            return 0;
        Known&                  all    = known();
        std::shared_ptr<Target> target = targetOf(display, game, egl);
        if (!target)
        {
            if (egl)
                return 0; // eglCreateWindowSurface has made one, if it's for a window with a larger screen
            Window window = game, show = 0;
            {
                std::lock_guard<std::mutex> lock(all.mutex);
                auto                        found = all.glxWindows.find({display, game});
                if (found != all.glxWindows.end())
                {
                    window = found->second;
                    show   = game;
                }
            }
            x11screen::Size told, screen;
            if (!x11screen::larger(display, window, told, screen))
            {
                foreignWindow(display, window);
                return 0;
            }
            target          = std::make_shared<Target>();
            target->display = display;
            target->game    = game;
            target->window  = window;
            target->show    = show;
            std::lock_guard<std::mutex> lock(all.mutex);
            all.targets.push_back(target);
        }
        x11screen::Size told, screen;
        if (target->failed || !larger(*target, told, screen))
            return 0;
        int width = 0, height = 0;
        pictureSize(told, screen, width, height);
        if (target->picture && target->width >= width && target->height >= height)
            return target->picture;
        width                       = std::max(width, target->width);
        height                      = std::max(height, target->height);
        unsigned long       show    = target->show;
        bool                own     = target->own;
        const unsigned long picture = createPicture(*target, context, width, height, show, own);
        if (!picture)
        {
            fail(target, "the graphics driver has no picture off the screen for it");
            return 0;
        }
        unsigned long old;
        {
            std::lock_guard<std::mutex> lock(all.mutex);
            old             = target->picture;
            target->picture = picture;
            target->width   = width;
            target->height  = height;
            target->show    = show;
            target->own     = own;
        }
        destroyPicture(*target, old); // (goes when no thread has it current anymore)
        Logger::debug(x11screen::setting() + ": the game draws into " + std::to_string(told.width) + "x" + std::to_string(told.height) + " of a picture of " + std::to_string(width)
                      + "x" + std::to_string(height));
        return picture;
    }

    // whether the picture can be scaled at all, also when vkPost turned itself off (every driver of the last 15 years can)
    bool canScale(offscreen::GetProcAddress get)
    {
        auto        getString = as<const char* (*) (unsigned)>(get("glGetString"));
        const char* version   = getString ? getString(GL_VERSION) : nullptr;
        if (!version)
            return false;
        const char* es     = std::strstr(version, "OpenGL ES");
        const char* number = std::strpbrk(es ? es : version, "0123456789");
        return number && std::atoi(number) >= (es ? 3 : 2) && get("glBlitFramebuffer") && get("glBindFramebuffer");
    }

    // A context that is current for the first time has a viewport and a scissor box as large as its window, which is the
    // picture here: the game's window is smaller, if it isn't as large as the screen
    void setUpContext(const std::shared_ptr<Target>& target, void* context, offscreen::GetProcAddress get)
    {
        if (!newContext(context))
            return;
        x11screen::Size told, screen;
        if (!larger(*target, told, screen))
            return;
        if (auto viewport = as<void (*)(int, int, int, int)>(get("glViewport")))
            viewport(0, 0, told.width, told.height);
        if (auto scissor = as<void (*)(int, int, int, int)>(get("glScissor")))
            scissor(0, 0, told.width, told.height);
    }

    bool makeGlxCurrent(Display* display, GLXDrawable draw, GLXDrawable read, GLXContext context)
    {
        if (draw == read)
        {
            auto real = as<int (*)(Display*, GLXDrawable, GLXContext)>(real_glXMakeCurrent.get());
            return real && real(display, draw, context);
        }
        auto real = as<int (*)(Display*, GLXDrawable, GLXDrawable, GLXContext)>(real_glXMakeContextCurrent.get());
        if (!real)
            real = as<int (*)(Display*, GLXDrawable, GLXDrawable, GLXContext)>(glxFunction("glXMakeContextCurrent"));
        return real && real(display, draw, read, context);
    }

    // The game makes a context current with a window
    int gameMakesGlxCurrent(Display* display, GLXDrawable draw, GLXDrawable read, GLXContext context)
    {
        const unsigned long picture = context ? pictureFor(display, draw, context, false) : 0;
        const unsigned long source  = !context ? 0 : read == draw ? picture : pictureFor(display, read, context, false);
        if (!picture && !source)
        {
            if (context && draw)
                newContext(context); // it has its viewport now
            return makeGlxCurrent(display, draw, read, context);
        }
        const int  result = makeGlxCurrent(display, picture ? picture : draw, source ? source : read, context);
        const auto target = targetOfPicture(picture, false);
        if (target)
            target->named = draw;
        if (!result || !target)
            return result;
        if (!canScale(glxFunction))
        {
            fail(target, "this OpenGL is too old");
            return makeGlxCurrent(display, draw, read, context);
        }
        setUpContext(target, context, glxFunction);
        return result;
    }

    EGLBoolean makeEglCurrent(EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext context)
    {
        auto real = as<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext)>(real_eglMakeCurrent.get());
        return real ? real(display, draw, read, context) : 0;
    }

    // an interval that was set for "the current window", which was the picture
    void setInterval(Target& target)
    {
        void* function     = target.setInterval;
        target.setInterval = nullptr;
        if (!function)
            return;
        if (target.egl)
            as<EGLBoolean (*)(EGLDisplay, EGLint)>(function)(target.display, target.interval);
        else
            as<int (*)(int)>(function)(target.interval);
    }

    // the EGL surface of an X window
    void surfaceCreated(EGLDisplay display, EGLConfig config, Window window, EGLSurface surface, EGLint colors)
    {
        x11screen::Size told, screen;
        if (!surface || !window)
            return;
        const bool wine = wineWayland::any() && wineWayland::isWindow(window);
        if (!wine && !x11screen::larger(nullptr, window, told, screen))
        {
            bool x11 = false;
            {
                std::lock_guard<std::mutex> lock(known().mutex);
                x11 = known().x11Displays.count(display) != 0; // (else it isn't an X window's number)
            }
            if (x11)
                foreignWindow(nullptr, window);
            return;
        }
        auto target     = std::make_shared<Target>();
        target->display = display;
        target->egl     = true;
        target->game    = (unsigned long) (uintptr_t) surface;
        target->window  = window;
        target->wine    = wine;
        target->show    = target->game;
        target->config  = config;
        target->colors  = colors;
        std::lock_guard<std::mutex> lock(known().mutex);
        known().targets.push_back(std::move(target));
    }

    template<typename Value>
    EGLint colorsOf(const Value* attributes)
    {
        for (; attributes && attributes[0] != EGL_NONE; attributes += 2)
            if (attributes[0] == EGL_GL_COLORSPACE)
                return EGLint(attributes[1]);
        return 0;
    }

    // the X window that a native window of eglCreatePlatformWindowSurface points to, 0 if it's something else
    Window platformWindow(EGLDisplay display, const void* native)
    {
        if (wineWayland::any() && wineWayland::isWindow((unsigned long) (uintptr_t) native))
            return (unsigned long) (uintptr_t) native;
        std::lock_guard<std::mutex> lock(known().mutex);
        return native && known().x11Displays.count(display) ? *static_cast<const Window*>(native) : 0;
    }

    void forget(bool egl, void* display, unsigned long game, bool destroy)
    {
        std::vector<std::shared_ptr<Target>> gone;
        {
            Known&                      all = known();
            std::lock_guard<std::mutex> lock(all.mutex);
            for (size_t i = all.targets.size(); i-- > 0;)
            {
                const auto& target = all.targets[i];
                if (target->egl != egl || target->display != display || (game && target->game != game))
                    continue;
                gone.push_back(target);
                all.targets.erase(all.targets.begin() + long(i));
            }
        }
        for (const auto& target : destroy ? gone : std::vector<std::shared_ptr<Target>>())
        {
            destroyPicture(*target, target->picture);
            if (!target->own)
                continue;
            if (auto destroyWindow = as<void (*)(Display*, GLXDrawable)>(real_glXDestroyWindow.get()))
                destroyWindow(static_cast<Display*>(target->display), target->show);
        }
    }

    // A game that was told that its window is larger than it made it (smaller, with upscaling): whether it draws a larger picture.
    // Its picture is current. True: this frame is as large as the game made the window
    bool drawnAtOwnSize(Target& target, const x11screen::Size& told, const x11screen::Size& own, offscreen::GetProcAddress get)
    {
        target.watch.begin(told.width, told.height);
        if (target.watch.answer() == OwnSizeWatch::Answer::Follows)
            return false;
        const bool            smaller = told.width < own.width || told.height < own.height;
        const x11screen::Size all     = smaller ? own : told; // where there may be something
#define VKPOST_GL(result, name, parameters) auto name = as<result(*) parameters>(get(#name))
        VKPOST_GL(void, glGetIntegerv, (unsigned, int*));
        VKPOST_GL(const char*, glGetString, (unsigned));
        VKPOST_GL(void, glReadPixels, (int, int, int, int, unsigned, unsigned, void*));
        VKPOST_GL(void, glPixelStorei, (unsigned, int));
        VKPOST_GL(void, glReadBuffer, (unsigned));
        VKPOST_GL(void, glBindFramebuffer, (unsigned, unsigned));
        VKPOST_GL(void, glBindBuffer, (unsigned, unsigned));
        VKPOST_GL(unsigned char, glIsEnabled, (unsigned));
        VKPOST_GL(void, glEnable, (unsigned));
        VKPOST_GL(void, glDisable, (unsigned));
        VKPOST_GL(void, glScissor, (int, int, int, int));
        VKPOST_GL(void, glGetBooleanv, (unsigned, unsigned char*));
        VKPOST_GL(void, glGetFloatv, (unsigned, float*));
        VKPOST_GL(void, glColorMask, (unsigned char, unsigned char, unsigned char, unsigned char));
        VKPOST_GL(void, glClearColor, (float, float, float, float));
        VKPOST_GL(void, glClear, (unsigned));
#undef VKPOST_GL
        if (!glGetIntegerv || !glGetString || !glReadPixels || !glPixelStorei || !glReadBuffer || !glBindFramebuffer || !glBindBuffer)
            return false;
        if (smaller && (!glIsEnabled || !glEnable || !glDisable || !glScissor || !glGetBooleanv || !glGetFloatv || !glColorMask || !glClearColor || !glClear))
            return false;
        int viewport[4] = {};
        glGetIntegerv(GL_VIEWPORT, viewport);
        const bool ownViewport = viewport[0] == 0 && viewport[1] == 0 && viewport[2] == own.width && viewport[3] == own.height;
        if (target.watch.due())
        {
            constexpr int        count = 16;
            std::vector<int>     heights(count);
            std::vector<uint8_t> lines(size_t(count) * size_t(all.width) * 4);

            const char* version     = glGetString(GL_VERSION);
            const bool  es          = version && std::strstr(version, "OpenGL ES");
            int         framebuffer = 0, buffer = 0, readBuffer = int(GL_BACK);
            // (row length, rows and pixels to skip, alignment, and the two that only OpenGL has)
            constexpr unsigned stores[]     = {0x0D02, 0x0D03, 0x0D04, 0x0D05, 0x0D00, 0x0D01};
            int                kept[6]      = {};
            const int          storeCount   = es ? 4 : 6;
            constexpr unsigned packBuffer   = 0x88EB, packBinding = 0x88ED;
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &framebuffer);
            glGetIntegerv(packBinding, &buffer);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glGetIntegerv(GL_READ_BUFFER, &readBuffer);
            glReadBuffer(GL_BACK);
            if (buffer)
                glBindBuffer(packBuffer, 0);
            for (int i = 0; i < storeCount; i++)
            {
                glGetIntegerv(stores[i], &kept[i]);
                glPixelStorei(stores[i], i == 3 ? 4 : 0);
            }
            for (int i = 0; i < count; i++)
            {
                heights[size_t(i)] = (2 * i + 1) * all.height / (2 * count);
                glReadPixels(0, heights[size_t(i)], all.width, 1, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, &lines[size_t(i) * size_t(all.width) * 4]);
            }
            for (int i = 0; i < storeCount; i++)
                glPixelStorei(stores[i], kept[i]);
            if (buffer)
                glBindBuffer(packBuffer, unsigned(buffer));
            glReadBuffer(es && readBuffer ? GL_BACK : unsigned(readBuffer));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, unsigned(framebuffer));

            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            const auto answer = smaller ? target.watch.seeSmaller(whereDrawn(lines, heights, own.width, own.height, told.width, told.height))
                                        : target.watch.see(whereDrawn(lines, heights, told.width, told.height, own.width, own.height), ownViewport, now);
            if (answer == OwnSizeWatch::Answer::OwnSize)
            {
                x11screen::drawsAtItsOwnSize(target.window);
                return true;
            }
        }
        if (!smaller)
            return ownViewport && target.watch.likely();
        if (target.watch.likely())
            return true;
        // What is outside of what the game was told can be from before, when it didn't know yet. Empty now: what is there with
        // the next frame is of that one
        int           framebuffer = 0, box[4] = {};
        unsigned char mask[4]  = {};
        float         color[4] = {};
        constexpr unsigned scissorBox = 0x0C10, colorMask = 0x0C23, clearColor = 0x0C22;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
        glGetIntegerv(scissorBox, box);
        glGetBooleanv(colorMask, mask);
        glGetFloatv(clearColor, color);
        const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glEnable(GL_SCISSOR_TEST);
        glColorMask(1, 1, 1, 1);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glScissor(told.width, 0, target.width, target.height);
        glClear(GL_COLOR_BUFFER_BIT);
        glScissor(0, told.height, target.width, target.height);
        glClear(GL_COLOR_BUFFER_BIT);
        glClearColor(color[0], color[1], color[2], color[3]);
        glColorMask(mask[0], mask[1], mask[2], mask[3]);
        glScissor(box[0], box[1], box[2], box[3]);
        if (!scissor)
            glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, unsigned(framebuffer));
        return false;
    }
    bool watchOwnSize(Target& target, const x11screen::Size& told, const x11screen::Size& own, offscreen::GetProcAddress get)
    {
        try
        {
            return drawnAtOwnSize(target, told, own, get);
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
    }

    // what is really shown for a window that the game names
    GLXDrawable shownFor(Display* display, GLXDrawable drawable)
    {
        const auto target = active() ? targetOf(display, drawable, false) : nullptr;
        return target && target->show && !target->failed ? target->show : drawable;
    }
} // namespace

namespace vkPost::gl::offscreen
{
    bool active()
    {
        return ::active();
    }

    bool beginFrame(void* display, unsigned long drawable, bool egl, Frame& frame)
    {
        if (!active())
            return false;
        const auto target = targetOf(display, drawable, egl);
        if (!target || target->failed || !target->picture)
            return false;
        frame.display = display;
        frame.window  = target->show;
        frame.picture = target->picture;
        frame.egl     = egl;
        const Switching now;
        x11screen::Size told, screen, own;
        const bool      isLarger = larger(*target, told, screen, &own);
        const auto      lookAt   = [&]() {
            if (isLarger && own.width && own.height && std::max(told.width, own.width) <= target->width && std::max(told.height, own.height) <= target->height
                && watchOwnSize(*target, told, own, egl ? eglFunction : glxFunction))
                told = own;
        };
        if (egl)
        {
            auto context = as<EGLContext (*)()>(real_eglGetCurrentContext.get());
            auto surface = as<EGLSurface (*)(EGLint)>(real_eglGetCurrentSurface.get());
            auto query   = as<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint*)>(real_eglQuerySurface.get());
            if (!context || !surface || !query || !(frame.context = context()) || (unsigned long) (uintptr_t) surface(EGL_DRAW) != frame.picture)
                return false;
            frame.read   = (unsigned long) (uintptr_t) surface(EGL_READ);
            lookAt();
            EGLint width = 0, height = 0;
            query(display, (EGLSurface) frame.window, EGL_WIDTH, &width);
            query(display, (EGLSurface) frame.window, EGL_HEIGHT, &height);
            frame.width  = uint32_t(std::max(width, 0));
            frame.height = uint32_t(std::max(height, 0));
            if (!makeEglCurrent(display, (EGLSurface) frame.window, (EGLSurface) frame.picture, frame.context))
            {
                makeEglCurrent(display, (EGLSurface) frame.picture, (EGLSurface) frame.read, frame.context);
                fail(target, "the window and the picture can't be used together (EGL)");
                return false;
            }
        }
        else
        {
            auto* x        = static_cast<Display*>(display);
            auto  context  = as<GLXContext (*)()>(real_glXGetCurrentContext.get());
            auto  current  = as<GLXDrawable (*)()>(real_glXGetCurrentDrawable.get());
            auto  readFrom = as<GLXDrawable (*)()>(real_glXGetCurrentReadDrawable.get());
            auto  query    = as<int (*)(Display*, GLXDrawable, int, unsigned*)>(real_glXQueryDrawable.get());
            if (!context || !current || !query || !(frame.context = context()) || current() != frame.picture)
                return false;
            frame.read = readFrom ? readFrom() : frame.picture;
            lookAt();
            query(x, frame.window, GLX_WIDTH, &frame.width);
            query(x, frame.window, GLX_HEIGHT, &frame.height);
            if (!makeGlxCurrent(x, frame.window, frame.picture, frame.context))
            {
                makeGlxCurrent(x, frame.picture, frame.read, frame.context);
                fail(target, "the window and the picture can't be used together (GLX)");
                return false;
            }
        }
        target->missed = 0;
        if (target->wine)
        {
            std::vector<wineWayland::Hidden> unused;
            {
                std::lock_guard<std::mutex> lock(known().mutex);
                unused.swap(known().unused);
            }
            for (const auto& hidden : unused)
                wineWayland::destroyHidden(hidden);
            if (isLarger)
                wineScale::frame(unsigned(told.width), unsigned(told.height));
        }
        if (isLarger)
        {
            frame.gameWidth  = uint32_t(std::min(told.width, target->width));
            frame.gameHeight = uint32_t(std::min(told.height, target->height));
        }
        else // it was given up just now
        {
            frame.gameWidth  = uint32_t(target->width);
            frame.gameHeight = uint32_t(target->height);
        }
        setInterval(*target);
        return true;
    }

    void endFrame(Frame& frame)
    {
        const Switching now;
        const auto      target = targetOfPicture(frame.picture, frame.egl);
        // a window that has grown over the screen's edges gets a larger picture; one that was given up is itself again
        unsigned long next = frame.picture;
        if (target && target->failed)
            next = target->show;
        else if (target)
            next = pictureFor(frame.display, target->game, frame.context, frame.egl);
        if (!next)
            next = frame.window;
        const unsigned long read = frame.read == frame.picture ? next : frame.read;
        if (frame.egl)
            makeEglCurrent(frame.display, (EGLSurface) next, (EGLSurface) read, frame.context);
        else
            makeGlxCurrent(static_cast<Display*>(frame.display), next, read, frame.context);
        auto viewport = as<void (*)(int, int, int, int)>((frame.egl ? eglFunction : glxFunction)("glViewport"));
        if (viewport && frame.viewportKept)
            viewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    }

    void adopt(void* display, unsigned long drawable, bool egl)
    {
        if (!active())
            return;
        void*         context = nullptr;
        unsigned long current = 0, read = 0;
        if (egl)
        {
            auto getContext = as<EGLContext (*)()>(real_eglGetCurrentContext.get());
            auto surface    = as<EGLSurface (*)(EGLint)>(real_eglGetCurrentSurface.get());
            context         = getContext ? getContext() : nullptr;
            current         = surface ? (unsigned long) (uintptr_t) surface(EGL_DRAW) : 0;
            read            = surface ? (unsigned long) (uintptr_t) surface(EGL_READ) : 0;
        }
        else
        {
            auto getContext = as<GLXContext (*)()>(real_glXGetCurrentContext.get());
            auto getCurrent = as<GLXDrawable (*)()>(real_glXGetCurrentDrawable.get());
            auto getRead    = as<GLXDrawable (*)()>(real_glXGetCurrentReadDrawable.get());
            context         = getContext ? getContext() : nullptr;
            current         = getCurrent ? getCurrent() : 0;
            read            = getRead ? getRead() : current;
        }
        if (!context || current != drawable)
            return;
        const Switching     now;
        const unsigned long picture = pictureFor(display, drawable, context, egl);
        const auto          target  = picture ? targetOfPicture(picture, egl) : nullptr;
        if (!target)
            return;
        if (++target->missed > 3)
        {
            fail(target, "another library, loaded before vkPost's, shows the game's frames");
            return;
        }
        const unsigned long source = read == drawable ? picture : read;
        if (egl ? makeEglCurrent(display, (EGLSurface) picture, (EGLSurface) source, context) != 0 : makeGlxCurrent(static_cast<Display*>(display), picture, source, context))
            Logger::debug(x11screen::setting() + ": the window was current itself, the game draws into the picture now");
        else
            fail(target, "the picture can't be made current");
    }

    void beforeShow(Frame& frame, bool overlay)
    {
        if (!overlay)
            return;
        {
            const Switching now;
            if (frame.egl)
                makeEglCurrent(frame.display, (EGLSurface) frame.window, (EGLSurface) frame.window, frame.context);
            else
                makeGlxCurrent(static_cast<Display*>(frame.display), frame.window, frame.window, frame.context);
        }
        const auto get         = frame.egl ? eglFunction : glxFunction;
        auto       getIntegerv = as<void (*)(unsigned, int*)>(get("glGetIntegerv"));
        auto       viewport    = as<void (*)(int, int, int, int)>(get("glViewport"));
        if (!getIntegerv || !viewport)
            return;
        getIntegerv(GL_VIEWPORT, frame.viewport);
        frame.viewportKept = true;
        viewport(0, 0, int(frame.width), int(frame.height));
    }

    void scaleSimply(const Frame& frame)
    {
        const auto get = frame.egl ? eglFunction : glxFunction;
#define VKPOST_GL(result, name, parameters) auto name = as<result(*) parameters>(get(#name))
        VKPOST_GL(void, glGetIntegerv, (unsigned, int*));
        VKPOST_GL(const char*, glGetString, (unsigned));
        VKPOST_GL(unsigned char, glIsEnabled, (unsigned));
        VKPOST_GL(void, glEnable, (unsigned));
        VKPOST_GL(void, glDisable, (unsigned));
        VKPOST_GL(void, glReadBuffer, (unsigned));
        VKPOST_GL(void, glDrawBuffer, (unsigned));
        VKPOST_GL(void, glDrawBuffers, (int, const unsigned*));
        VKPOST_GL(void, glBindFramebuffer, (unsigned, unsigned));
        VKPOST_GL(void, glBlitFramebuffer, (int, int, int, int, int, int, int, int, unsigned, unsigned));
        VKPOST_GL(void, glGenFramebuffers, (int, unsigned*));
        VKPOST_GL(void, glDeleteFramebuffers, (int, const unsigned*));
        VKPOST_GL(void, glGenRenderbuffers, (int, unsigned*));
        VKPOST_GL(void, glDeleteRenderbuffers, (int, const unsigned*));
        VKPOST_GL(void, glBindRenderbuffer, (unsigned, unsigned));
        VKPOST_GL(void, glRenderbufferStorage, (unsigned, unsigned, int, int));
        VKPOST_GL(void, glFramebufferRenderbuffer, (unsigned, unsigned, unsigned, unsigned));
#undef VKPOST_GL
        if (!glGetIntegerv || !glGetString || !glIsEnabled || !glEnable || !glDisable || !glReadBuffer || !glBindFramebuffer || !glBlitFramebuffer || !glGenFramebuffers
            || !glDeleteFramebuffers || !glGenRenderbuffers || !glDeleteRenderbuffers || !glBindRenderbuffer || !glRenderbufferStorage || !glFramebufferRenderbuffer)
            return;
        const char* version = glGetString(GL_VERSION);
        const bool  es      = version && std::strstr(version, "OpenGL ES");
        if (es ? !glDrawBuffers : !glDrawBuffer)
            return;
        const auto drawInto = [&](unsigned buffer) {
            if (es)
                glDrawBuffers(1, &buffer);
            else
                glDrawBuffer(buffer);
        };
        const int fromWidth = int(frame.gameWidth), fromHeight = int(frame.gameHeight), toWidth = int(frame.width), toHeight = int(frame.height);

        int drawFramebuffer = 0, readFramebuffer = 0, renderbuffer = 0, drawBuffer = int(GL_BACK), readBuffer = int(GL_BACK), samples = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glGetIntegerv(es ? 0x8825 /* GL_DRAW_BUFFER0 */ : GL_DRAW_BUFFER, &drawBuffer);
        glGetIntegerv(GL_READ_BUFFER, &readBuffer);
        glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
        const bool scissor = glIsEnabled(GL_SCISSOR_TEST), srgb = !es && glIsEnabled(GL_FRAMEBUFFER_SRGB);
        if (scissor)
            glDisable(GL_SCISSOR_TEST);
        if (srgb)
            glDisable(GL_FRAMEBUFFER_SRGB);
        drawInto(GL_BACK);
        glReadBuffer(GL_BACK);
        if (samples <= 0)
        {
            glBlitFramebuffer(0, 0, fromWidth, fromHeight, 0, 0, toWidth, toHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
        else
        {
            // multisampled pictures can only be copied as they are: first into one that isn't, then scaled, then into the window
            unsigned framebuffers[2] = {}, buffers[2] = {};
            glGenFramebuffers(2, framebuffers);
            glGenRenderbuffers(2, buffers);
            for (int i = 0; i < 2; i++)
            {
                glBindRenderbuffer(GL_RENDERBUFFER, buffers[i]);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, i ? toWidth : fromWidth, i ? toHeight : fromHeight);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[i]);
                glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, buffers[i]);
            }
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[0]);
            glBlitFramebuffer(0, 0, fromWidth, fromHeight, 0, 0, fromWidth, fromHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[0]);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[1]);
            glBlitFramebuffer(0, 0, fromWidth, fromHeight, 0, 0, toWidth, toHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[1]);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, toWidth, toHeight, 0, 0, toWidth, toHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glDeleteFramebuffers(2, framebuffers);
            glDeleteRenderbuffers(2, buffers);
        }
        if (scissor)
            glEnable(GL_SCISSOR_TEST);
        if (srgb)
            glEnable(GL_FRAMEBUFFER_SRGB);
        // (in OpenGL ES only the back buffer has a name, also where the driver answers something else)
        drawInto(es && drawBuffer ? GL_BACK : unsigned(drawBuffer));
        glReadBuffer(es && readBuffer ? GL_BACK : unsigned(readBuffer));
        glBindRenderbuffer(GL_RENDERBUFFER, unsigned(renderbuffer));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, unsigned(drawFramebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, unsigned(readFramebuffer));
    }

    void displayCloses(void* display)
    {
        // (the X server frees what's left)
        forget(false, display, 0, false);
        Known&                      all = known();
        std::lock_guard<std::mutex> lock(all.mutex);
        for (auto it = all.glxWindows.begin(); it != all.glxWindows.end();)
            it = it->first.first == display ? all.glxWindows.erase(it) : std::next(it);
    }

    void windowGoes(unsigned long window)
    try
    {
        std::vector<std::shared_ptr<Target>> gone;
        {
            std::lock_guard<std::mutex> lock(known().mutex);
            for (const auto& target : known().targets)
                if (!target->egl && target->window == window)
                    gone.push_back(target);
        }
        for (const auto& target : gone)
            forget(false, target->display, target->game, true);
    }
    catch (const std::bad_alloc&)
    {
        // (then its picture stays until the program ends)
    }
} // namespace vkPost::gl::offscreen

// ---- GLX ---------------------------------------------------------------------------------------------------------------

VKPOST_EXPORT int glXMakeCurrent(Display* display, GLXDrawable drawable, GLXContext context)
{
    if (switching || !active())
    {
        auto real = as<int (*)(Display*, GLXDrawable, GLXContext)>(real_glXMakeCurrent.get());
        return real ? real(display, drawable, context) : 0;
    }
    return gameMakesGlxCurrent(display, drawable, drawable, context);
}

VKPOST_EXPORT int glXMakeContextCurrent(Display* display, GLXDrawable draw, GLXDrawable read, GLXContext context)
{
    if (switching || !active())
    {
        auto real = as<int (*)(Display*, GLXDrawable, GLXDrawable, GLXContext)>(real_glXMakeContextCurrent.get());
        return real ? real(display, draw, read, context) : 0;
    }
    return gameMakesGlxCurrent(display, draw, read, context);
}

VKPOST_EXPORT int glXMakeCurrentReadSGI(Display* display, GLXDrawable draw, GLXDrawable read, GLXContext context)
{
    if (switching || !active())
    {
        auto real = as<int (*)(Display*, GLXDrawable, GLXDrawable, GLXContext)>(real_glXMakeCurrentReadSGI.get());
        return real ? real(display, draw, read, context) : 0;
    }
    return gameMakesGlxCurrent(display, draw, read, context);
}

VKPOST_EXPORT GLXDrawable glXGetCurrentDrawable()
{
    auto              real     = as<GLXDrawable (*)()>(real_glXGetCurrentDrawable.get());
    const GLXDrawable drawable = real ? real() : 0;
    const auto        target   = drawable && !switching && active() ? targetOfPicture(drawable, false) : nullptr;
    return !target ? drawable : target->named ? target->named.load() : target->game;
}

VKPOST_EXPORT GLXDrawable glXGetCurrentReadDrawable()
{
    auto              real     = as<GLXDrawable (*)()>(real_glXGetCurrentReadDrawable.get());
    const GLXDrawable drawable = real ? real() : 0;
    const auto        target   = drawable && !switching && active() ? targetOfPicture(drawable, false) : nullptr;
    return !target ? drawable : target->named ? target->named.load() : target->game;
}

VKPOST_EXPORT GLXDrawable glXCreateWindow(Display* display, GLXFBConfig config, Window window, const int* attributes)
{
    auto real = as<GLXDrawable (*)(Display*, GLXFBConfig, Window, const int*)>(real_glXCreateWindow.get());
    if (!real)
        return 0;
    if (!active())
        return real(display, config, window, attributes);
    // only one can be made of a window, and vkPost may have done it already
    const auto        target   = targetOf(display, window, false);
    const GLXDrawable drawable = target && target->own ? target->show : real(display, config, window, attributes);
    if (drawable)
    {
        std::lock_guard<std::mutex> lock(known().mutex);
        known().glxWindows[{display, drawable}] = window;
    }
    return drawable;
}

VKPOST_EXPORT void glXDestroyWindow(Display* display, GLXDrawable window)
{
    if (active())
    {
        const auto target = targetOf(display, window, false);
        {
            std::lock_guard<std::mutex> lock(known().mutex);
            known().glxWindows.erase({display, window});
        }
        if (target && target->own) // vkPost's, for the X window
            return;
        forget(false, display, window, true);
    }
    if (auto real = as<void (*)(Display*, GLXDrawable)>(real_glXDestroyWindow.get()))
        real(display, window);
}

VKPOST_EXPORT void glXSwapIntervalEXT(Display* display, GLXDrawable drawable, int interval)
{
    if (swapInterval::asked(interval))
        return;
    if (auto real = as<void (*)(Display*, GLXDrawable, int)>(real_glXSwapIntervalEXT.get()))
        real(display, shownFor(display, drawable), interval);
}

namespace
{
    // for the window that is current, which isn't the window here: with the next frame
    bool intervalLater(int interval, void* function, bool egl)
    {
        if (switching || !active())
            return false;
        std::shared_ptr<Target> target;
        if (egl)
        {
            auto current = as<EGLSurface (*)(EGLint)>(real_eglGetCurrentSurface.get());
            target       = current ? targetOfPicture((unsigned long) (uintptr_t) current(EGL_DRAW), true) : nullptr;
        }
        else
        {
            auto current = as<GLXDrawable (*)()>(real_glXGetCurrentDrawable.get());
            target       = current ? targetOfPicture(current(), false) : nullptr;
        }
        if (!target)
            return false;
        target->interval    = interval;
        target->setInterval = function;
        return true;
    }
} // namespace

VKPOST_EXPORT int glXSwapIntervalMESA(unsigned interval)
{
    if (swapInterval::asked(int(interval)))
        return 0;
    auto real = as<int (*)(unsigned)>(real_glXSwapIntervalMESA.get());
    if (real && intervalLater(int(interval), real_glXSwapIntervalMESA.get(), false))
        return 0;
    return real ? real(interval) : 0;
}

VKPOST_EXPORT int glXSwapIntervalSGI(int interval)
{
    if (interval > 0 && swapInterval::asked(interval))
        return 0;
    auto real = as<int (*)(int)>(real_glXSwapIntervalSGI.get());
    if (real && interval > 0 && intervalLater(interval, real_glXSwapIntervalSGI.get(), false))
        return 0;
    return real ? real(interval) : 0;
}

VKPOST_EXPORT int glXGetSwapIntervalMESA()
{
    if (int interval = 0; swapInterval::games(interval))
        return interval;
    auto current = as<GLXDrawable (*)()>(real_glXGetCurrentDrawable.get());
    if (const auto target = current && active() ? targetOfPicture(current(), false) : nullptr)
        return target->interval;
    auto real = as<int (*)()>(real_glXGetSwapIntervalMESA.get());
    return real ? real() : 0;
}

VKPOST_EXPORT int glXGetSyncValuesOML(Display* display, GLXDrawable drawable, int64_t* ust, int64_t* msc, int64_t* sbc)
{
    auto real = as<int (*)(Display*, GLXDrawable, int64_t*, int64_t*, int64_t*)>(real_glXGetSyncValuesOML.get());
    return real ? real(display, shownFor(display, drawable), ust, msc, sbc) : 0;
}

VKPOST_EXPORT int glXGetMscRateOML(Display* display, GLXDrawable drawable, int32_t* numerator, int32_t* denominator)
{
    auto real = as<int (*)(Display*, GLXDrawable, int32_t*, int32_t*)>(real_glXGetMscRateOML.get());
    return real ? real(display, shownFor(display, drawable), numerator, denominator) : 0;
}

VKPOST_EXPORT int glXWaitForMscOML(Display* display, GLXDrawable drawable, int64_t target, int64_t divisor, int64_t remainder, int64_t* ust, int64_t* msc, int64_t* sbc)
{
    auto real = as<int (*)(Display*, GLXDrawable, int64_t, int64_t, int64_t, int64_t*, int64_t*, int64_t*)>(real_glXWaitForMscOML.get());
    return real ? real(display, shownFor(display, drawable), target, divisor, remainder, ust, msc, sbc) : 0;
}

VKPOST_EXPORT int glXWaitForSbcOML(Display* display, GLXDrawable drawable, int64_t target, int64_t* ust, int64_t* msc, int64_t* sbc)
{
    auto real = as<int (*)(Display*, GLXDrawable, int64_t, int64_t*, int64_t*, int64_t*)>(real_glXWaitForSbcOML.get());
    return real ? real(display, shownFor(display, drawable), target, ust, msc, sbc) : 0;
}

// A game that reads what the window shows (a screenshot after the frame was shown): the picture still has it, in the buffer
// that the game draws into. The picture's own front buffer never gets anything
VKPOST_EXPORT void glReadBuffer(unsigned buffer)
{
    auto real = as<void (*)(unsigned)>(real_glReadBuffer.get());
    if ((buffer == GL_FRONT || buffer == GL_FRONT_LEFT) && !switching && active())
    {
        // (a pbuffer of EGL has only one buffer, which Mesa calls the front buffer: a game that reads this state and sets it
        // again gets here, and in OpenGL ES that name is an error)
        auto glx = as<GLXDrawable (*)()>(real_glXGetCurrentDrawable.get());
        auto egl = as<EGLSurface (*)(EGLint)>(real_eglGetCurrentSurface.get());
        if ((glx && targetOfPicture(glx(), false)) || (egl && targetOfPicture((unsigned long) (uintptr_t) egl(EGL_DRAW), true)))
            buffer = GL_BACK;
    }
    if (real)
        real(buffer);
}

// ---- EGL ---------------------------------------------------------------------------------------------------------------

VKPOST_EXPORT EGLSurface eglCreateWindowSurface(EGLDisplay display, EGLConfig config, unsigned long window, const EGLint* attributes)
{
    auto       real    = as<EGLSurface (*)(EGLDisplay, EGLConfig, unsigned long, const EGLint*)>(real_eglCreateWindowSurface.get());
    EGLSurface surface = real ? real(display, config, window, attributes) : nullptr;
    if (active())
        surfaceCreated(display, config, window, surface, colorsOf(attributes));
    return surface;
}

VKPOST_EXPORT EGLSurface eglCreatePlatformWindowSurface(EGLDisplay display, EGLConfig config, void* window, const EGLAttrib* attributes)
{
    auto       real    = as<EGLSurface (*)(EGLDisplay, EGLConfig, void*, const EGLAttrib*)>(real_eglCreatePlatformWindowSurface.get());
    EGLSurface surface = real ? real(display, config, window, attributes) : nullptr;
    if (active())
        surfaceCreated(display, config, platformWindow(display, window), surface, colorsOf(attributes));
    return surface;
}

VKPOST_EXPORT EGLSurface eglCreatePlatformWindowSurfaceEXT(EGLDisplay display, EGLConfig config, void* window, const EGLint* attributes)
{
    auto       real    = as<EGLSurface (*)(EGLDisplay, EGLConfig, void*, const EGLint*)>(real_eglCreatePlatformWindowSurfaceEXT.get());
    EGLSurface surface = real ? real(display, config, window, attributes) : nullptr;
    if (active())
        surfaceCreated(display, config, platformWindow(display, window), surface, colorsOf(attributes));
    return surface;
}

VKPOST_EXPORT EGLBoolean eglDestroySurface(EGLDisplay display, EGLSurface surface)
{
    if (active() && !switching)
        forget(true, display, (unsigned long) (uintptr_t) surface, true);
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLSurface)>(real_eglDestroySurface.get());
    return real ? real(display, surface) : 0;
}

VKPOST_EXPORT EGLBoolean eglTerminate(EGLDisplay display)
{
    if (active())
        forget(true, display, 0, false);
    auto real = as<EGLBoolean (*)(EGLDisplay)>(real_eglTerminate.get());
    return real ? real(display) : 0;
}

VKPOST_EXPORT EGLBoolean eglMakeCurrent(EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext context)
{
    if (switching || !context || !active())
        return makeEglCurrent(display, draw, read, context);
    const unsigned long picture = pictureFor(display, (unsigned long) (uintptr_t) draw, context, true);
    const unsigned long source  = read == draw ? picture : pictureFor(display, (unsigned long) (uintptr_t) read, context, true);
    if (!picture && !source)
    {
        if (draw)
            newContext(context); // it has its viewport now
        return makeEglCurrent(display, draw, read, context);
    }
    const EGLBoolean result = makeEglCurrent(display, picture ? (EGLSurface) picture : draw, source ? (EGLSurface) source : read, context);
    const auto       target = targetOfPicture(picture, true);
    if (!target)
        return result;
    if (!result || !canScale(eglFunction))
    {
        fail(target, result ? "this OpenGL is too old" : "the picture can't be used (EGL)");
        return makeEglCurrent(display, draw, read, context);
    }
    setUpContext(target, context, eglFunction);
    return result;
}

VKPOST_EXPORT EGLSurface eglGetCurrentSurface(EGLint which)
{
    auto       real    = as<EGLSurface (*)(EGLint)>(real_eglGetCurrentSurface.get());
    EGLSurface surface = real ? real(which) : nullptr;
    const auto target  = surface && !switching && active() ? targetOfPicture((unsigned long) (uintptr_t) surface, true) : nullptr;
    return target ? (EGLSurface) target->game : surface;
}

VKPOST_EXPORT EGLBoolean eglSwapInterval(EGLDisplay display, EGLint interval)
{
    if (swapInterval::asked(interval))
        return 1;
    auto real = as<EGLBoolean (*)(EGLDisplay, EGLint)>(real_eglSwapInterval.get());
    if (real && intervalLater(interval, real_eglSwapInterval.get(), true))
        return 1;
    return real ? real(display, interval) : 0;
}

namespace vkPost::gl::offscreen
{
    void contextDestroyed(void* context)
    {
        std::lock_guard<std::mutex> lock(known().mutex);
        known().contexts.erase(context);
    }

    void eglDisplayIsX11(void* display)
    {
        std::lock_guard<std::mutex> lock(known().mutex);
        known().x11Displays.insert(display);
    }

    bool tellSize(void* display, unsigned long drawable, bool egl, int& width, int& height)
    {
        if (switching || !active())
            return false;
        const auto    target = targetOf(display, drawable, egl);
        unsigned long window = target ? target->window : egl ? 0 : drawable;
        if (!target && !egl)
        {
            std::lock_guard<std::mutex> lock(known().mutex);
            const auto                  found = known().glxWindows.find({display, drawable});
            if (found != known().glxWindows.end())
                window = found->second;
        }
        if (!window)
            return false;
        x11screen::Size told, screen;
        if (!target || !target->wine)
            x11screen::tellSize(window, width, height);
        else if (larger(*target, told, screen))
            width = told.width, height = told.height;
        return true;
    }

    unsigned long shown(void* display, unsigned long drawable)
    {
        return switching ? drawable : shownFor(static_cast<Display*>(display), drawable);
    }

    VKPOST_NO_SANITIZE void* hookFor(const char* name, void* real)
    {
#define VKPOST_HOOK(name) {#name, reinterpret_cast<void*>(&name), &real_##name},
        static const Hook hooks[] = {
            VKPOST_HOOK(glXMakeCurrent) VKPOST_HOOK(glXMakeContextCurrent) VKPOST_HOOK(glXMakeCurrentReadSGI) VKPOST_HOOK(glXGetCurrentDrawable)
            VKPOST_HOOK(glXGetCurrentReadDrawable) VKPOST_HOOK(glXCreateWindow) VKPOST_HOOK(glXDestroyWindow) VKPOST_HOOK(glXSwapIntervalEXT)
            VKPOST_HOOK(glXSwapIntervalMESA) VKPOST_HOOK(glXSwapIntervalSGI) VKPOST_HOOK(glXGetSwapIntervalMESA) VKPOST_HOOK(glXGetSyncValuesOML)
            VKPOST_HOOK(glXGetMscRateOML) VKPOST_HOOK(glXWaitForMscOML) VKPOST_HOOK(glXWaitForSbcOML) VKPOST_HOOK(glReadBuffer) VKPOST_HOOK(eglCreateWindowSurface)
            VKPOST_HOOK(eglCreatePlatformWindowSurface) VKPOST_HOOK(eglCreatePlatformWindowSurfaceEXT) VKPOST_HOOK(eglDestroySurface)
            VKPOST_HOOK(eglTerminate) VKPOST_HOOK(eglMakeCurrent) VKPOST_HOOK(eglGetCurrentSurface) VKPOST_HOOK(eglSwapInterval)
        };
        for (const Hook& hook : hooks)
            if (std::strcmp(name, hook.name) == 0)
                return hookOf(hook, real);
        return nullptr;
    }
} // namespace vkPost::gl::offscreen
