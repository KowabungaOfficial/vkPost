// The same picture as gl_test_app (top half red, bottom half blue, a white square at the top left), drawn with SDL2,
// which loads OpenGL with dlopen and dlsym: the way most native Linux games do it. Works on X11 (GLX) and on Wayland
// (EGL, SDL_VIDEODRIVER=wayland).
//
//   gl_sdl_test [--frames N] [--wait-ms N] [--profile core|compat] [--stop-file PATH] [--input 1|2] [--again N] [--exit MILLISECONDS]
//               [--exit-later MILLISECONDS]
//
// With --stop-file it ends cleanly once that file exists (signals are no good for that: SDL turns SIGTERM into a quit
// event, but timeout(1) programs differ in the exit code they return after passing a signal on).
// --input 1 prints the keys, clicks and movements it gets, 2 also has the mouse for itself (SDL's relative mode, for the
// camera of a first-person game).

// --again: ends SDL's video, its connection to the compositor with it, and starts it again that many times, as games do
// that show a window with settings first (--stop-file goes to the next one then, and the file is removed).
// --exit: that long after its first frame begins, another thread ends the program with exit(), while this one draws.
// --exit-later: that long after its tenth frame, and with an exit() that no preloaded library sees, like the one of a program
// that returns from main().

#include <SDL2/SDL.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_SCISSOR_TEST 0x0C11

typedef void (*ClearColorFn)(float, float, float, float);
typedef void (*ClearFn)(unsigned int);
typedef void (*EnableFn)(unsigned int);
typedef void (*ScissorFn)(int, int, int, int);
typedef void (*ViewportFn)(int, int, int, int);

static int again;
static int run(int argc, char** argv);

static int          exitAfter, exitLater;
static SDL_atomic_t ending;
static int          exitThread(void* milliseconds)
{
    SDL_Delay((Uint32) (size_t) milliseconds);
    printf("exit\n");
    fflush(stdout);
    SDL_AtomicSet(&ending, 1);
    if (exitLater)
        ((void (*)(int)) dlsym(dlopen("libc.so.6", RTLD_NOW), "exit"))(0);
    exit(0);
    return 0;
}

int main(int argc, char** argv)
{
    int result = 0;
    for (int i = 1; i + 1 < argc; i += 2)
        if (!strcmp(argv[i], "--again"))
            again = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--exit"))
            exitAfter = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--exit-later"))
            exitLater = atoi(argv[i + 1]);
    for (int i = 0; i <= again && result == 0; i++)
        result = run(argc, argv);
    return result;
}

static int run(int argc, char** argv)
{
    int         frames  = 100;
    int         waitMs  = 50;
    const char* profile = "core";
    const char* stopFile = NULL;
    int         input    = 0;
    for (int i = 1; i + 1 < argc; i += 2)
    {
        if (!strcmp(argv[i], "--frames"))
            frames = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--wait-ms"))
            waitMs = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--profile"))
            profile = argv[i + 1];
        else if (!strcmp(argv[i], "--stop-file"))
            stopFile = argv[i + 1];
        else if (!strcmp(argv[i], "--input"))
            input = atoi(argv[i + 1]);
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, strcmp(profile, "core") ? 3 : 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, strcmp(profile, "core") ? 0 : 5);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, strcmp(profile, "core") ? SDL_GL_CONTEXT_PROFILE_COMPATIBILITY : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    // resizable: a Wayland compositor like sway tiles it instead of floating it
    SDL_Window* window = SDL_CreateWindow("vkpost-gl-sdl-test", 0, 0, 320, 240, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!window)
    {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 2;
    }
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context)
    {
        fprintf(stderr, "SDL_GL_CreateContext: %s\n", SDL_GetError());
        return 2;
    }
    SDL_version linked;
    SDL_GetVersion(&linked);
    printf("video driver: %s, SDL %d.%d.%d\n", SDL_GetCurrentVideoDriver(), linked.major, linked.minor, linked.patch);
    fflush(stdout);

    ClearColorFn clearColor = (ClearColorFn) SDL_GL_GetProcAddress("glClearColor");
    ClearFn      clear      = (ClearFn) SDL_GL_GetProcAddress("glClear");
    EnableFn     enable     = (EnableFn) SDL_GL_GetProcAddress("glEnable");
    ScissorFn    scissor    = (ScissorFn) SDL_GL_GetProcAddress("glScissor");
    ViewportFn   viewport   = (ViewportFn) SDL_GL_GetProcAddress("glViewport");

    for (int frame = 0; frame < frames; frame++)
    {
        // (its own calls would crash too when the driver is gone)
        while (SDL_AtomicGet(&ending))
            pause();
        int w, h;
        SDL_GL_GetDrawableSize(window, &w, &h);
        viewport(0, 0, w, h);
        enable(GL_SCISSOR_TEST);
        scissor(0, h / 2, w, h - h / 2);
        clearColor(0.8f, 0.2f, 0.2f, 1.0f);
        clear(GL_COLOR_BUFFER_BIT);
        scissor(0, 0, w, h / 2);
        clearColor(0.2f, 0.2f, 0.8f, 1.0f);
        clear(GL_COLOR_BUFFER_BIT);
        scissor(0, h - 16, 16, 16);
        clearColor(1.0f, 1.0f, 1.0f, 1.0f);
        clear(GL_COLOR_BUFFER_BIT);
        if (frame == 0 && exitAfter)
        {
            // Games have compiled shaders long before. The driver registers what it does at exit() at the beginning of the first
            // time, and vkPost can only be told before that once the first time is over
            unsigned (*createShader)(unsigned) = (unsigned (*)(unsigned)) SDL_GL_GetProcAddress("glCreateShader");
            void (*shaderSource)(unsigned, int, const char* const*, const int*) =
                (void (*)(unsigned, int, const char* const*, const int*)) SDL_GL_GetProcAddress("glShaderSource");
            void (*compileShader)(unsigned) = (void (*)(unsigned)) SDL_GL_GetProcAddress("glCompileShader");
            const char*    source = "#version 150\nvoid main() { gl_Position = vec4(sin(float(gl_VertexID))); }\n";
            const unsigned shader = createShader(0x8B31 /* GL_VERTEX_SHADER */);
            shaderSource(shader, 1, &source, NULL);
            compileShader(shader);
            SDL_DetachThread(SDL_CreateThread(exitThread, "exit", (void*) (size_t) exitAfter));
        }
        if (frame == 9 && exitLater)
            SDL_DetachThread(SDL_CreateThread(exitThread, "exit", (void*) (size_t) exitLater));
        SDL_GL_SwapWindow(window);
        if (frame == 9)
        {
            printf("drawable %dx%d\n", w, h);
            // the test script waits for this before taking its screenshot, then ends the program with SIGTERM
            printf("10 frames drawn\n");
            if (input == 2 && SDL_SetRelativeMouseMode(SDL_TRUE) != 0)
                printf("no relative mode: %s\n", SDL_GetError());
            fflush(stdout);
        }

        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_QUIT)
                frame = frames;
            if (!input)
                continue;
            // (the key codes as Linux has them: SDL's, of USB keyboards, for the few that the tests press)
            if ((event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) && !event.key.repeat)
                printf("key %s %s\n", SDL_GetScancodeName(event.key.keysym.scancode), event.type == SDL_KEYDOWN ? "down" : "up");
            else if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP)
                printf("button %d %s\n", event.button.button, event.type == SDL_MOUSEBUTTONDOWN ? "down" : "up");
            else if (event.type == SDL_MOUSEMOTION)
                printf(input == 2 ? "relative %d %d\n" : "motion %d %d\n", input == 2 ? event.motion.xrel : event.motion.x,
                       input == 2 ? event.motion.yrel : event.motion.y);
            else if (event.type == SDL_MOUSEWHEEL)
                printf("wheel %d\n", event.wheel.y);
            fflush(stdout);
        }
        if (stopFile && access(stopFile, F_OK) == 0)
        {
            frame = frames;
            if (again)
                unlink(stopFile);
        }
        SDL_Delay(waitMs);
    }
    printf("frames done\n");
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
