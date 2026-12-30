// Ends SDL's video and starts it again, as games do that show a window with settings first, and gets OpenGL's libraries at
// another place in memory each time: SDL closes them, and what was there is taken before they come back. vkPost keeps the
// addresses of some of their functions.
//
// Prints "OpenGL was unloaded" when it was (without vkPost, or a part of it), and "round N" for each round with a picture.

#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

struct Part
{
    unsigned long begin, end;
    int           openGL;
};
static struct Part parts[8192];

// the parts of the libraries in this process
static int readParts(void)
{
    char  line[1024], name[512];
    int   count = 0;
    FILE* maps  = fopen("/proc/self/maps", "r");
    while (maps && count < 8192 && fgets(line, sizeof(line), maps))
        if (sscanf(line, "%lx-%lx %*s %*s %*s %*s %511s", &parts[count].begin, &parts[count].end, name) == 3 && name[0] == '/')
            parts[count++].openGL = strstr(name, "libGL") || strstr(name, "libEGL");
    if (maps)
        fclose(maps);
    return count;
}

static int fail(const char* what)
{
    printf("%s: %s\n", what, SDL_GetError());
    return 1;
}

int main(void)
{
    for (int round = 1; round <= 4; round++)
    {
        if (SDL_Init(SDL_INIT_VIDEO) != 0)
            return fail("SDL_Init");
        SDL_Window*   window  = SDL_CreateWindow("vkpost-gl-reload-test", 0, 0, 320, 240, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
        SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
        if (!context)
            return fail("no context");
        void (*clearColor)(float, float, float, float) = (void (*)(float, float, float, float)) SDL_GL_GetProcAddress("glClearColor");
        void (*clear)(unsigned)                        = (void (*)(unsigned)) SDL_GL_GetProcAddress("glClear");
        for (int frame = 0; frame < 20; frame++)
        {
            clearColor(0.8f, 0.2f, 0.2f, 1.0f);
            clear(0x4000);
            SDL_GL_SwapWindow(window);
            SDL_PumpEvents();
        }
        const int count = readParts();
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        int unloaded = 0;
        for (int i = 0; i < count; i++)
            if (mmap((void*) parts[i].begin, parts[i].end - parts[i].begin, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != MAP_FAILED)
                unloaded |= parts[i].openGL;
        if (unloaded)
            printf("OpenGL was unloaded\n");
        printf("round %d\n", round);
        fflush(stdout);
    }
    return 0;
}
