// An OpenGL game made for Linux, for supersampling (tests/run-supersampling-tests.sh): says what it sees of the screen, its
// window and the mouse, and draws a picture that shows how many pixels it had: black and white columns one pixel wide on the
// left (grey once they are scaled down), a red square in the upper right corner and a green one in the lower right corner.
//
// usage: vkpost-gl-larger-screen-test [options]
//   --window WxH          in a window (default: fullscreen with the desktop's resolution)
//   --mode WxH            fullscreen with a resolution of the list (the nearest one)
//   --resizable           the window can change its size
//   --frames N            ends after N frames (default 5), then prints what happened
//   --hold                goes on after that until SIGTERM or a click
//   --core | --es         a core profile context, or OpenGL ES 3.2 (default: compatibility profile)
//   --version X.Y         of the context
//   --samples N           multisampled window
//   --ignore-size         goes on drawing at its first size when the window changes
//   --upper-left          like --ignore-size, but from the upper left corner, like games do that draw with coordinates
//   --own-framebuffer     draws into a framebuffer object of the window's size and copies it
//   --message-box         shows an SDL message box first
//   --software            draws without OpenGL (SDL_GetWindowSurface)
//   --warp                puts the mouse into the middle again and again and reports what it finds there
//   --relative            relative mouse movements
//   --vsync N             swap interval
//   --toggle              from the window to fullscreen and back

#include <SDL2/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_GLEXT_PROTOTYPES
#include <SDL2/SDL_opengl.h>

static PFNGLGENFRAMEBUFFERSPROC          genFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC          bindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC     framebufferTexture2D;
static PFNGLBLITFRAMEBUFFERPROC          blitFramebuffer;
static GLuint                            framebuffer, texture;
static int                               textureWidth, textureHeight;

static int                               lift; // the lower edge of what is drawn

static void rectangle(int x, int y, int w, int h, float r, float g, float b)
{
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y + lift, w, h);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

static void draw(int width, int height, int frame, int ownFramebuffer)
{
    if (ownFramebuffer)
    {
        if (!framebuffer)
            genFramebuffers(1, &framebuffer);
        bindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        if (textureWidth != width || textureHeight != height)
        {
            if (!texture)
                glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
            textureWidth  = width;
            textureHeight = height;
        }
    }
    glViewport(0, 0, width, height + lift);
    if (lift)
    {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glViewport(0, 0, width * 2, height + lift);
        rectangle(0, 0, width, height, 0.0f, 0.0f, 0.4f);
    }
    else
    {
        glClearColor(0.0f, 0.0f, 0.4f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
    for (int x = 0; x < width / 2; x += 2)
        rectangle(x, 0, 1, height, 1.0f, 1.0f, 1.0f);
    for (int x = 1; x < width / 2; x += 2)
        rectangle(x, 0, 1, height, 0.0f, 0.0f, 0.0f);
    rectangle(width - width / 8, height - height / 8, width / 8, height / 8, 1.0f, 0.0f, 0.0f);
    rectangle(width - width / 8, 0, width / 8, height / 8, 0.0f, 1.0f, 0.0f);
    // something that moves
    rectangle(width / 2 + (frame * 8) % (width / 4), height / 2, width / 32, height / 16, 1.0f, 1.0f, 0.0f);
    if (ownFramebuffer)
    {
        bindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        bindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        blitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        bindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

int main(int argc, char** argv)
{
    int windowWidth = 0, windowHeight = 0, modeWidth = 0, modeHeight = 0, resizable = 0, frames = 5, hold = 0, core = 0, es = 0, major = 0, minor = 0, samples = 0;
    int ignoreSize = 0, upperLeft = 0, own = 0, messageBox = 0, software = 0, warp = 0, relative = 0, vsync = -2, toggle = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (int i = 1; i < argc; i++)
    {
        const char* next = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(argv[i], "--window"))
            sscanf(next, "%dx%d", &windowWidth, &windowHeight), i++;
        else if (!strcmp(argv[i], "--mode"))
            sscanf(next, "%dx%d", &modeWidth, &modeHeight), i++;
        else if (!strcmp(argv[i], "--resizable"))
            resizable = 1;
        else if (!strcmp(argv[i], "--frames"))
            frames = atoi(next), i++;
        else if (!strcmp(argv[i], "--hold"))
            hold = 1;
        else if (!strcmp(argv[i], "--core"))
            core = 1;
        else if (!strcmp(argv[i], "--es"))
            es = 1;
        else if (!strcmp(argv[i], "--version"))
            sscanf(next, "%d.%d", &major, &minor), i++;
        else if (!strcmp(argv[i], "--samples"))
            samples = atoi(next), i++;
        else if (!strcmp(argv[i], "--ignore-size"))
            ignoreSize = 1;
        else if (!strcmp(argv[i], "--upper-left"))
            ignoreSize = upperLeft = 1;
        else if (!strcmp(argv[i], "--own-framebuffer"))
            own = 1;
        else if (!strcmp(argv[i], "--message-box"))
            messageBox = 1;
        else if (!strcmp(argv[i], "--software"))
            software = 1;
        else if (!strcmp(argv[i], "--warp"))
            warp = 1;
        else if (!strcmp(argv[i], "--relative"))
            relative = 1;
        else if (!strcmp(argv[i], "--vsync"))
            vsync = atoi(next), i++;
        else if (!strcmp(argv[i], "--toggle"))
            toggle = 1;
        else
        {
            fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (messageBox)
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "A message", "Something the game has to say", NULL);
    if (SDL_Init(SDL_INIT_VIDEO))
    {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_DisplayMode mode;
    SDL_Rect        bounds;
    SDL_GetDesktopDisplayMode(0, &mode);
    SDL_GetDisplayBounds(0, &bounds);
    printf("driver: %s\n", SDL_GetCurrentVideoDriver());
    printf("desktop: %dx%d\n", mode.w, mode.h);
    printf("bounds: %d,%d %dx%d\n", bounds.x, bounds.y, bounds.w, bounds.h);
    printf("modes:");
    for (int i = 0; i < SDL_GetNumDisplayModes(0); i++)
        if (!SDL_GetDisplayMode(0, i, &mode))
            printf(" %dx%d", mode.w, mode.h);
    printf("\n");

    Uint32 flags = software ? 0 : SDL_WINDOW_OPENGL;
    if (resizable)
        flags |= SDL_WINDOW_RESIZABLE;
    int width = windowWidth, height = windowHeight;
    if (!windowWidth)
    {
        SDL_GetDesktopDisplayMode(0, &mode);
        width  = modeWidth ? modeWidth : mode.w;
        height = modeHeight ? modeHeight : mode.h;
        flags |= modeWidth ? SDL_WINDOW_FULLSCREEN : SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    if (core || es)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    if (!major && (core || es))
        major = es ? 3 : 4, minor = es ? 2 : 3;
    if (major)
    {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
    }
    if (samples)
    {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, samples);
    }
    SDL_Window* window = SDL_CreateWindow("larger screen test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height, flags);
    if (!window)
    {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext context = software ? NULL : SDL_GL_CreateContext(window);
    if (!software && !context)
    {
        fprintf(stderr, "SDL_GL_CreateContext: %s\n", SDL_GetError());
        return 1;
    }
    int viewport[4] = {0};
    if (!software)
    {
        glGetIntegerv(GL_VIEWPORT, viewport);
        printf("first viewport: %d,%d %dx%d\n", viewport[0], viewport[1], viewport[2], viewport[3]);
        printf("version: %s\n", (const char*) glGetString(GL_VERSION));
        genFramebuffers      = (PFNGLGENFRAMEBUFFERSPROC) SDL_GL_GetProcAddress("glGenFramebuffers");
        bindFramebuffer      = (PFNGLBINDFRAMEBUFFERPROC) SDL_GL_GetProcAddress("glBindFramebuffer");
        framebufferTexture2D = (PFNGLFRAMEBUFFERTEXTURE2DPROC) SDL_GL_GetProcAddress("glFramebufferTexture2D");
        blitFramebuffer      = (PFNGLBLITFRAMEBUFFERPROC) SDL_GL_GetProcAddress("glBlitFramebuffer");
        if (vsync != -2)
            printf("vsync: set %d, is %d\n", SDL_GL_SetSwapInterval(vsync), SDL_GL_GetSwapInterval());
    }
    if (relative)
        SDL_SetRelativeMouseMode(SDL_TRUE);
    int    running = 1, frame = 0, drawWidth = width, drawHeight = height, wrong = 0, resizes = 0, reported = 0, warpedWrong = 0, warps = 0;
    GLenum error = 0;
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_QUIT)
                running = 0;
            else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
            {
                printf("size: %dx%d\n", event.window.data1, event.window.data2);
                resizes++;
            }
            else if (event.type == SDL_MOUSEBUTTONDOWN)
            {
                printf("click: %d,%d\n", event.button.x, event.button.y);
                if (event.button.button == SDL_BUTTON_RIGHT)
                    running = 0;
            }
            else if (event.type == SDL_MOUSEMOTION && (hold || relative))
                printf("mouse: %d,%d by %d,%d\n", event.motion.x, event.motion.y, event.motion.xrel, event.motion.yrel);
            else if (event.type == SDL_KEYDOWN)
                printf("key: %s\n", SDL_GetKeyName(event.key.keysym.sym));
        }
        if (toggle && (frame == frames / 3 || frame == frames * 2 / 3))
            SDL_SetWindowFullscreen(window, frame == frames / 3 ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        if (!ignoreSize && !software)
            SDL_GL_GetDrawableSize(window, &drawWidth, &drawHeight);
        if (upperLeft)
        {
            int w = 0, h = 0;
            SDL_GL_GetDrawableSize(window, &w, &h);
            lift = h - drawHeight;
        }
        if (software)
        {
            SDL_Surface* surface = SDL_GetWindowSurface(window);
            if (surface)
            {
                SDL_Rect corner = {surface->w - surface->w / 8, surface->h - surface->h / 8, surface->w / 8, surface->h / 8};
                SDL_FillRect(surface, NULL, SDL_MapRGB(surface->format, 0, 0, 102));
                SDL_FillRect(surface, &corner, SDL_MapRGB(surface->format, 0, 255, 0));
                SDL_UpdateWindowSurface(window);
            }
        }
        else
        {
            draw(drawWidth, drawHeight, hold ? 0 : frame, own);
            // the game reads its own picture as it drew it
            unsigned char pixel[2][4] = {{0}};
            if (!samples)
            {
                glReadPixels(0, drawHeight - 1 + lift, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel[0]);
                glReadPixels(drawWidth - 1, drawHeight - 1 + lift, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel[1]);
                if (pixel[0][0] != 255 || pixel[0][1] != 255 || pixel[1][0] != 255 || pixel[1][1] != 0)
                    wrong++;
            }
            error = error ? error : glGetError();
            SDL_GL_SwapWindow(window);
            error = error ? error : glGetError();
        }
        if (warp)
        {
            int x = 0, y = 0, w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            const int toX = w / 2 + frame % 3, toY = h / 2 - frame % 5;
            SDL_WarpMouseInWindow(window, toX, toY);
            SDL_Delay(20);
            SDL_PumpEvents();
            SDL_GetMouseState(&x, &y);
            warps++;
            if (x != toX || y != toY)
            {
                warpedWrong++;
                printf("warp: to %d,%d found %d,%d\n", toX, toY, x, y);
            }
        }
        if (SDL_GL_GetCurrentWindow() != window && !software)
            wrong++;
        frame++;
        if (frame == frames)
        {
            int w = 0, h = 0, dw = 0, dh = 0;
            SDL_GetWindowSize(window, &w, &h);
            if (!software)
            {
                SDL_GL_GetDrawableSize(window, &dw, &dh);
                glGetIntegerv(GL_VIEWPORT, viewport);
            }
            printf("window: %dx%d\n", w, h);
            printf("drawable: %dx%d\n", dw, dh);
            printf("viewport: %d,%d %dx%d\n", viewport[0], viewport[1], viewport[2], viewport[3]);
            printf("resizes: %d\n", resizes);
            printf("wrong: %d\n", wrong);
            printf("gl error: 0x%x\n", error);
            if (warp)
                printf("warps: %d of %d wrong\n", warpedWrong, warps);
            printf("ready\n");
            reported = 1;
            if (!hold)
                running = 0;
        }
        if (hold && reported)
            SDL_Delay(10);
    }
    if (context)
        SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("end\n");
    return 0;
}
