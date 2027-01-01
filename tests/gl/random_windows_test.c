// A game that does one thing after another with its window, by chance: resize it, move it, go to fullscreen and back, hide it, open
// it again with the size it had ... After every step an observer in a process of its own, without vkPost, looks at the screen: the
// window must be as large there as it should be, the whole picture in it, and the mouse where the game thinks it is.
//
// usage: vkpost-gl-random-windows-test <seed> <steps> <supersampling> [1: a window that can't be resized]     prints "ok" or what was wrong and the steps before it
#define _GNU_SOURCE
#define GL_GLEXT_PROTOTYPES
#include <SDL.h>
#include <SDL_opengl.h>
#include <SDL_syswm.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct Seen
{
    int x, y, w, h;
    int mouseX, mouseY;          // in the window
    int screenW, screenH;
    unsigned corner[4], middle;  // 0xRRGGBB
    int mapped;
};

static int quiet(Display* display, XErrorEvent* event)
{
    (void) display;
    (void) event;
    return 0;
}

static unsigned pixelAt(Display* display, int x, int y)
{
    XImage* image = XGetImage(display, DefaultRootWindow(display), x, y, 1, 1, AllPlanes, ZPixmap);
    if (!image)
        return 0xffffffff;
    const unsigned color = XGetPixel(image, 0, 0) & 0xffffff;
    XDestroyImage(image);
    return color;
}

static int observe(void)
{
    Display* display = XOpenDisplay(NULL);
    if (!display)
        return 2;
    XSetErrorHandler(quiet);
    unsigned long window;
    while (fread(&window, sizeof(window), 1, stdin) == 1)
    {
        struct Seen       seen = {0};
        XWindowAttributes attributes;
        Window            child, root;
        int               rootX, rootY;
        unsigned          mask;
        XSync(display, False);
        if (XGetWindowAttributes(display, window, &attributes))
        {
            seen.w      = attributes.width;
            seen.h      = attributes.height;
            seen.mapped = attributes.map_state == IsViewable;
            XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &seen.x, &seen.y, &child);
            XQueryPointer(display, window, &root, &child, &rootX, &rootY, &seen.mouseX, &seen.mouseY, &mask);
            seen.screenW = DisplayWidth(display, DefaultScreen(display));
            seen.screenH = DisplayHeight(display, DefaultScreen(display));
            const int at[4][2] = {{4, 4}, {seen.w - 5, 4}, {4, seen.h - 5}, {seen.w - 5, seen.h - 5}};
            for (int i = 0; i < 4; i++)
                seen.corner[i] = pixelAt(display, seen.x + at[i][0], seen.y + at[i][1]);
            seen.middle = pixelAt(display, seen.x + seen.w / 2, seen.y + seen.h / 2);
        }
        fwrite(&seen, sizeof(seen), 1, stdout);
        fflush(stdout);
    }
    return 0;
}

static int         askPipe[2], answerPipe[2];
static SDL_Window* window;
static SDL_GLContext context;
static char        history[20000];

static struct Seen look(void)
{
    struct Seen   seen = {0};
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    SDL_GetWindowWMInfo(window, &info);
    unsigned long id = info.info.x11.window;
    XSync(info.info.x11.display, False);
    if (write(askPipe[1], &id, sizeof(id)) != sizeof(id) || read(answerPipe[0], &seen, sizeof(seen)) != sizeof(seen))
    {
        puts("the observer ended");
        exit(3);
    }
    return seen;
}

static void box(int x, int y, int w, int h, float r, float g, float b)
{
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, w, h);
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

static void frame(void)
{
    SDL_Event event;
    while (SDL_PollEvent(&event))
        ;
    int w, h;
    SDL_GL_GetDrawableSize(window, &w, &h);
    glViewport(0, 0, w, h);
    glClearColor(0.5f, 0.5f, 0.5f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    const int s = h / 5;
    box(0, h - s, s, s, 1, 0, 0);     // top left: red
    box(w - s, h - s, s, s, 0, 1, 0); // top right: green
    box(0, 0, s, s, 0, 0, 1);         // bottom left: blue
    box(w - s, 0, s, s, 1, 1, 0);     // bottom right: yellow
    SDL_GL_SwapWindow(window);
}

// the size that OpenGL gives for the window
static void sizeOfOpenGL(int* w, int* h)
{
    typedef void (*Query)(Display*, unsigned long, int, unsigned*);
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    SDL_GetWindowWMInfo(window, &info);
    const Query query = (Query) SDL_GL_GetProcAddress("glXQueryDrawable");
    unsigned    width = 0, height = 0;
    if (query)
    {
        query(info.info.x11.display, info.info.x11.window, 0x801D, &width);
        query(info.info.x11.display, info.info.x11.window, 0x801E, &height);
    }
    *w = (int) width;
    *h = (int) height;
}

static int openWindow(int w, int h, Uint32 flags)
{
    window  = SDL_CreateWindow("random windows", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, w, h, SDL_WINDOW_OPENGL | flags);
    context = window ? SDL_GL_CreateContext(window) : NULL;
    if (!context)
    {
        printf("no window: %s\n", SDL_GetError());
        return 0;
    }
    SDL_GL_SetSwapInterval(0);
    int sw, sh, glW, glH;
    SDL_GetWindowSize(window, &sw, &sh);
    sizeOfOpenGL(&glW, &glH);
    if (glW != sw || glH != sh) // (a game may insist on it, before its first frame)
    {
        printf("a new window is %dx%d, for OpenGL it's %dx%d\n", sw, sh, glW, glH);
        return 0;
    }
    return 1;
}

static int close_(unsigned color, unsigned wanted)
{
    for (int shift = 0; shift < 24; shift += 8)
        if (abs((int) (color >> shift & 255) - (int) (wanted >> shift & 255)) > 24)
            return 0;
    return 1;
}

int main(int argc, char** argv)
{
    if (argc > 1 && strcmp(argv[1], "--observe") == 0)
        return observe();
    const unsigned seed   = argc > 1 ? strtoul(argv[1], NULL, 10) : 1;
    const int      steps  = argc > 2 ? atoi(argv[2]) : 40;
    const double   factor = argc > 3 ? atof(argv[3]) : 2;
    const int      fixed  = argc > 4 ? atoi(argv[4]) : 0; // windows that can't be resized by the user
    if (pipe(askPipe) || pipe(answerPipe))
        return 2;
    if (fork() == 0)
    {
        unsetenv("LD_PRELOAD");
        dup2(askPipe[0], 0);
        dup2(answerPipe[1], 1);
        close(askPipe[1]);
        close(answerPipe[0]);
        execl("/proc/self/exe", argv[0], "--observe", (char*) NULL);
        _exit(127);
    }
    close(askPipe[0]);
    close(answerPipe[1]);
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        return 2;
    XSetErrorHandler(quiet); // (SDL asks about the window manager's frame around its window, which may be gone already)
    srand(seed);
    const Uint32 resizable = fixed ? 0 : SDL_WINDOW_RESIZABLE;
    int          askedW = 640, askedH = 400, fullscreen = 0, maximized = 0;
    if (!openWindow(askedW, askedH, resizable))
        return 2;
    for (int i = 0; i < 5; i++)
        frame();
    int problems = 0;
    for (int step = 0; step < steps && !problems; step++)
    {
        char what[200] = "";
        const int action = rand() % 12;
        const int sizes[][2] = {{320, 200}, {640, 480}, {800, 600}, {500, 300}, {641, 361}, {1000, 650}, {333, 555}, {960, 540}};
        // (without a window manager SDL has no fullscreen, and a window that can't be resized doesn't always get its size back)
        const int manager = getenv("WITH_MANAGER") && *getenv("WITH_MANAGER") && !fixed;
        if (action <= 2 && !fullscreen)
        {
            const int i = rand() % 8;
            askedW      = sizes[i][0];
            askedH      = sizes[i][1];
            if (maximized)
                SDL_RestoreWindow(window);
            maximized = 0;
            snprintf(what, sizeof(what), "size %dx%d", askedW, askedH);
            SDL_SetWindowSize(window, askedW, askedH);
        }
        else if (action == 3)
        {
            int w, h;
            SDL_GetWindowSize(window, &w, &h);
            snprintf(what, sizeof(what), "sets the size it has, %dx%d", w, h);
            SDL_SetWindowSize(window, w, h);
        }
        else if (action == 4 && manager)
        {
            fullscreen = !fullscreen;
            snprintf(what, sizeof(what), fullscreen ? "borderless fullscreen" : "back from fullscreen");
            SDL_SetWindowFullscreen(window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        }
        else if (action == 5 && manager)
        {
            fullscreen = !fullscreen;
            SDL_DisplayMode mode;
            SDL_GetDesktopDisplayMode(0, &mode);
            if (fullscreen)
                SDL_SetWindowDisplayMode(window, &mode);
            snprintf(what, sizeof(what), fullscreen ? "fullscreen %dx%d" : "back from fullscreen", mode.w, mode.h);
            SDL_SetWindowFullscreen(window, fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
        }
        else if (action == 6 && !fullscreen && !maximized)
        {
            int w, h;
            SDL_GetWindowSize(window, &w, &h);
            snprintf(what, sizeof(what), "opens the window again with the size it has, %dx%d", w, h);
            SDL_GL_DeleteContext(context);
            SDL_DestroyWindow(window);
            if (!openWindow(w, h, resizable))
                return 2;
        }
        else if (action == 7 && !fullscreen)
        {
            const int x = rand() % 300, y = rand() % 200;
            snprintf(what, sizeof(what), "moves to %d,%d", x, y);
            SDL_SetWindowPosition(window, x, y);
        }
        else if (action == 8)
        {
            snprintf(what, sizeof(what), "hides and shows the window");
            SDL_HideWindow(window);
            for (int i = 0; i < 3; i++)
                frame();
            SDL_ShowWindow(window);
        }
        else if (action == 9 && !fullscreen)
        {
            static int border = 1;
            border            = !border;
            snprintf(what, sizeof(what), "border %s", border ? "on" : "off");
            SDL_SetWindowBordered(window, border ? SDL_TRUE : SDL_FALSE);
        }
        else if (action == 10 && !fullscreen && manager)
        {
            maximized = !maximized;
            snprintf(what, sizeof(what), maximized ? "maximizes" : "restores");
            maximized ? SDL_MaximizeWindow(window) : SDL_RestoreWindow(window);
        }
        else
        {
            snprintf(what, sizeof(what), "a new context");
            SDL_GL_DeleteContext(context);
            context = SDL_GL_CreateContext(window);
            SDL_GL_SetSwapInterval(0);
        }
        snprintf(history + strlen(history), sizeof(history) - strlen(history), "  %d: %s\n", step + 1, what);

        // until it's all right, at most two seconds
        char wrong[400] = "";
        for (int tries = 0; tries < 40; tries++)
        {
            for (int i = 0; i < 3; i++)
                frame();
            glFinish();
            SDL_Delay(tries < 3 ? 5 : 50);
            wrong[0] = 0;
            int w, h, dw, dh;
            SDL_GetWindowSize(window, &w, &h);
            SDL_GL_GetDrawableSize(window, &dw, &dh);
            int glW, glH;
            sizeOfOpenGL(&glW, &glH);
            const struct Seen seen = look();
            const int wantedW = fullscreen ? seen.screenW : askedW, wantedH = fullscreen ? seen.screenH : askedH;
#define WRONG(...) snprintf(wrong + strlen(wrong), sizeof(wrong) - strlen(wrong), __VA_ARGS__)
            if (!seen.mapped)
                WRONG("not on the screen; ");
            if (dw != w || dh != h)
                WRONG("the window is %dx%d, its picture %dx%d; ", w, h, dw, dh);
            if (glW != w || glH != h)
                WRONG("the window is %dx%d, for OpenGL it's %dx%d; ", w, h, glW, glH);
            if (!maximized && (seen.w != wantedW || seen.h != wantedH))
                WRONG("%dx%d on the screen instead of %dx%d; ", seen.w, seen.h, wantedW, wantedH);
            if (fabs(w - seen.w * factor) > factor || fabs(h - seen.h * factor) > factor)
                WRONG("the game sees %dx%d, on the screen it's %dx%d; ", w, h, seen.w, seen.h);
            const unsigned wantedColors[4] = {0xff0000, 0x00ff00, 0x0000ff, 0xffff00};
            const int      xs[4] = {4, seen.w - 5, 4, seen.w - 5}, ys[4] = {4, 4, seen.h - 5, seen.h - 5};
            for (int i = 0; i < 4; i++)
                if (seen.x + xs[i] >= 0 && seen.y + ys[i] >= 0 && seen.x + xs[i] < seen.screenW && seen.y + ys[i] < seen.screenH
                    && !close_(seen.corner[i], wantedColors[i]))
                    WRONG("corner %d is %06x; ", i, seen.corner[i]);
            // the mouse: where the game puts it is where it is
            if (!wrong[0])
            {
                const int mx = w / 4, my = h / 3;
                int       gx = -1, gy = -1;
                SDL_WarpMouseInWindow(window, mx, my);
                for (int i = 0; i < 10 && (abs(gx - mx) > factor || abs(gy - my) > factor); i++)
                {
                    SDL_Delay(2);
                    SDL_PumpEvents();
                    SDL_GetMouseState(&gx, &gy);
                }
                const struct Seen at = look();
                if (at.x + seen.w / 4 < seen.screenW && at.y + seen.h / 3 < seen.screenH)
                {
                    if (abs(gx - mx) > factor || abs(gy - my) > factor)
                        WRONG("the mouse was put at %d,%d and the game sees it at %d,%d; ", mx, my, gx, gy);
                    if (fabs(at.mouseX - mx / factor) > 1.5 || fabs(at.mouseY - my / factor) > 1.5)
                        WRONG("the mouse was put at %d,%d and is at %d,%d of the window; ", mx, my, at.mouseX, at.mouseY);
                }
            }
            if (!wrong[0])
                break;
        }
        if (wrong[0])
        {
            printf("seed %u, step %d (%s): %s\n%s", seed, step + 1, what, wrong, history);
            problems++;
        }
    }
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (!problems)
        puts("ok");
    return problems ? 1 : 0;
}
