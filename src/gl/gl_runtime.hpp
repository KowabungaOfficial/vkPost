#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "texture_settings.hpp"
#include "gl_api.hpp"

struct wl_display;

namespace vkPost::gl
{
    // Applies the effects to the back buffer of the current context's drawable, right before the application's
    // swap. The context must be current; nothing happens if it can't be used (OpenGL ES, older than 4.3).
    // getProcAddress loads the context's functions (the application's glXGetProcAddress or eglGetProcAddress).
    // Supersampling: gameWidth and gameHeight are the size of the game's picture. It's read from the drawable that is current
    // for reading, scaled to the window's size and drawn into the one for drawing (offscreen.hpp). False if that wasn't done.
    // How the frame that was just drawn is shown: with frames of vkPost's own before or after it (presentation.hpp)
    struct ExtraFrames
    {
        int      count     = 0;     // besides the one that beforeSwap() drew
        bool     everyOne  = false; // each refresh of the screen shows one of them (black frames, the CRT beam): with vsync
        bool     black     = false; // the others are black
        uint64_t spacingNs = 0;     // the time between them without vsync
    };
    ExtraFrames extraFrames(void* context);
    // draws the next one into the window, false: there is none
    bool nextFrame(void* context);
    // how long it took to show all of them, for the adaptive mode
    void framesShown(void* context, uint64_t ns);

    bool beforeSwap(void* context, uint32_t width, uint32_t height, Functions::GetProcAddress getProcAddress, uint32_t gameWidth = 0, uint32_t gameHeight = 0);

    // Supersampling and upscaling in OpenGL games for Windows, whose picture Wine scales to the window: vkPost does it. The picture is
    // in a framebuffer object of Wine's and goes into the window's back buffer, or it's a texture, and the result is one. 0 if
    // that couldn't be done and nothing has changed, else the texture or 1
    struct WinePicture
    {
        uint32_t framebuffer = 0, texture = 0;
        uint32_t gameWidth = 0, gameHeight = 0;
        uint32_t width = 0, height = 0;
    };
    uint32_t scaleForWine(void* context, Functions::GetProcAddress getProcAddress, const WinePicture& what);

    // anisotropicFiltering and textureLodBias as they were when the game started, none if vkPost isn't to do anything in it
    TextureSettings textureSettingsAtStart();

    // a message on the screen, with the next frame
    void notify(const std::string& message);

    // fpsLimit: called right before the real swap (afterSwap = false) and right after it (true); waits there as the limit
    // and fpsLimitMethod say, for the drawable (GLX) or surface (EGL) that is swapped. x11Drawable: GLX's again, else 0
    void limitFrame(bool afterSwap, uint64_t window, uint32_t x11Drawable);

    // forgets a context the application destroyed (its objects went with it)
    void contextDestroyed(void* context);

    // the application bound a framebuffer object for drawing (glBindFramebuffer): candidates for the depth buffer of the
    // frame, see depthCapture; per thread, the thread that also swaps
    void framebufferBound(uint32_t framebuffer);

    // depthBeforeClear: whether the application's draws and depth clears are to be followed (depthCapture is on when it
    // asks for the functions)
    bool followsDepth();
    // The vertices this thread drew, for the framebuffer it draws into. Counted always, it costs next to nothing.
    extern thread_local constinit uint64_t drawnVertices;
    // the application binds this framebuffer for drawing (0: the window)
    void drawFramebufferChanges(uint32_t framebuffer);
    // the application is about to clear the depth buffer it draws into: its depth is copied before if it's the picture's
    // and the application draws something else after it, see EarlyClear
    bool wantsDepthClears(); // on this thread; if not, there's no need to ask for the context
    void beforeDepthClear(void* context);

    // the Wayland display of an EGL application, for the keys
    void useWaylandDisplay(wl_display* display);
    // the application is about to close a connection to the compositor: this one, or another
    void waylandDisplayCloses(wl_display* display);

    // the program ends (program_end.hpp)
    void finish(std::chrono::milliseconds longest);

    // false when vkPost is bypassed for this application (bypass, bypassApps): the hooks then only pass calls on
    bool enabled();

    // Called by vkPost's Vulkan layer when Mesa's Zink (OpenGL on Vulkan) creates a Vulkan instance in this process with
    // the layer enabled, as the vkpost launcher does for every game: the layer then applies the effects to Zink's
    // swapchains, and OpenGL contexts that run on Zink are left alone, so that the effects are applied only once.
    void vulkanLayerHandlesZink();
    bool zinkHandledByVulkanLayer();
} // namespace vkPost::gl
