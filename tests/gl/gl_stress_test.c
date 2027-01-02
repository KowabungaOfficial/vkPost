// Stress test of vkPost's OpenGL version: several threads, each with a window and an OpenGL (or OpenGL ES) context of
// its own (EGL on X11), draw and swap at the same time, and with the options
//   --churn            draw into a framebuffer object with a depth buffer that is made anew every 5 frames, with each
//                      depth format in turn (names get reused), and bind a square depth-only framebuffer object last in
//                      every frame (made and deleted again), like a shadow map: depth capture has to find the right one
//   --resize           resize the windows every 9 frames, down to 1x1
//   --context-churn    the first thread destroys its context and makes a new one every 30 frames
//   --threads N --frames N --profile core|es --debug
// The picture: the top half red (204, 51, 51) with depth 0.25, the bottom half blue with depth 0.75. Each thread reports
// "thread <i> frames <n> errors <n>" and, if the window didn't change size at the end, the pixels of its window:
// "thread <i> pixel top r,g,b" and "... bottom r,g,b". OpenGL errors after the swaps count, as do debug messages of type
// error (printed as "GL DEBUG ERROR: ...").
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int         threadCount  = 3;
static int         frames       = 120;
static const char* profile      = "core";
static int         churn        = 0;
static int         resize       = 0;
static int         contextChurn = 0;
static int         debug        = 0;

static atomic_int debugErrors;

#define FUNCTIONS(X)                                                                                                     \
    X(void, glClear, (GLbitfield))                                                                                       \
    X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                                          \
    X(void, glClearDepthf, (GLfloat))                                                                                    \
    X(void, glScissor, (GLint, GLint, GLsizei, GLsizei))                                                                 \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                                                \
    X(void, glEnable, (GLenum))                                                                                          \
    X(void, glDisable, (GLenum))                                                                                         \
    X(void, glDepthMask, (GLboolean))                                                                                    \
    X(GLenum, glGetError, (void))                                                                                        \
    X(void, glFinish, (void))                                                                                            \
    X(void, glGenFramebuffers, (GLsizei, GLuint*))                                                                       \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint*))                                                              \
    X(void, glBindFramebuffer, (GLenum, GLuint))                                                                         \
    X(void, glGenRenderbuffers, (GLsizei, GLuint*))                                                                      \
    X(void, glDeleteRenderbuffers, (GLsizei, const GLuint*))                                                             \
    X(void, glBindRenderbuffer, (GLenum, GLuint))                                                                        \
    X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                                                   \
    X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                                                 \
    X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))
#define DECLARE(ret, name, params) static ret(*p_##name) params;
FUNCTIONS(DECLARE)
#undef DECLARE
static void (*p_glDebugMessageCallback)(GLDEBUGPROC, const void*);

static int loadFunctions(void)
{
#define LOAD(ret, name, params)                                       \
    p_##name = (ret(*) params) eglGetProcAddress(#name);              \
    if (!p_##name)                                                    \
    {                                                                 \
        fprintf(stderr, "missing OpenGL function %s\n", #name);       \
        return 0;                                                     \
    }
    FUNCTIONS(LOAD)
#undef LOAD
    p_glDebugMessageCallback = (void (*)(GLDEBUGPROC, const void*)) eglGetProcAddress("glDebugMessageCallback");
    return 1;
}

static void GLAPIENTRY debugCallback(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar* message,
                                     const void* user)
{
    (void) source, (void) id, (void) severity, (void) length, (void) user;
    if (type == GL_DEBUG_TYPE_ERROR)
    {
        atomic_fetch_add(&debugErrors, 1);
        fprintf(stderr, "GL DEBUG ERROR: %s\n", message);
    }
}

static int isEs(void)
{
    return !strcmp(profile, "es");
}

// the depth formats a game can use, with the attachment point each needs
static const struct
{
    GLenum format, attachment;
} depthFormats[] = {
    {GL_DEPTH_COMPONENT16, GL_DEPTH_ATTACHMENT},          {GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT},
    {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT},   {GL_DEPTH_COMPONENT32F, GL_DEPTH_ATTACHMENT},
    {GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT},
};

struct Scene
{
    GLuint fbo, color, depth;
    int    width, height;
};

static void deleteScene(struct Scene* scene)
{
    if (scene->fbo)
    {
        p_glDeleteFramebuffers(1, &scene->fbo);
        p_glDeleteRenderbuffers(1, &scene->color);
        p_glDeleteRenderbuffers(1, &scene->depth);
    }
    memset(scene, 0, sizeof(*scene));
}

static void makeScene(struct Scene* scene, int w, int h, int formatIndex)
{
    struct Scene old = *scene;
    // the new one first, so that the names aren't simply the old ones again, then the old one goes
    p_glGenFramebuffers(1, &scene->fbo);
    p_glGenRenderbuffers(1, &scene->color);
    p_glGenRenderbuffers(1, &scene->depth);
    p_glBindRenderbuffer(GL_RENDERBUFFER, scene->color);
    p_glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    p_glBindRenderbuffer(GL_RENDERBUFFER, scene->depth);
    p_glRenderbufferStorage(GL_RENDERBUFFER, depthFormats[formatIndex].format, w, h);
    p_glBindFramebuffer(GL_FRAMEBUFFER, scene->fbo);
    p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, scene->color);
    p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, depthFormats[formatIndex].attachment, GL_RENDERBUFFER, scene->depth);
    scene->width  = w;
    scene->height = h;
    deleteScene(&old);
}

static void clearPicture(int w, int h)
{
    p_glViewport(0, 0, w, h);
    p_glEnable(GL_SCISSOR_TEST);
    p_glDepthMask(GL_TRUE);
    p_glScissor(0, h / 2, w, h - h / 2);
    p_glClearColor(0.8f, 0.2f, 0.2f, 1.0f);
    p_glClearDepthf(0.25f);
    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    p_glScissor(0, 0, w, h / 2);
    p_glClearColor(0.2f, 0.2f, 0.8f, 1.0f);
    p_glClearDepthf(0.75f);
    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    p_glDisable(GL_SCISSOR_TEST);
}

static EGLContext makeContext(EGLDisplay display, EGLConfig config)
{
    eglBindAPI(isEs() ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
    EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, isEs() ? 3 : 4, EGL_CONTEXT_MINOR_VERSION, isEs() ? 0 : 5,
                           isEs() ? EGL_NONE : EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                           EGL_CONTEXT_OPENGL_DEBUG, debug ? EGL_TRUE : EGL_FALSE, EGL_NONE};
    if (isEs())
    {
        attributes[4] = EGL_CONTEXT_OPENGL_DEBUG;
        attributes[5] = debug ? EGL_TRUE : EGL_FALSE;
        attributes[6] = EGL_NONE;
    }
    return eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
}

static void setUpDebug(void)
{
    if (debug && p_glDebugMessageCallback)
    {
        p_glEnable(GL_DEBUG_OUTPUT);
        p_glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        p_glDebugMessageCallback(debugCallback, NULL);
    }
}

static void* run(void* argument)
{
    const int index = (int) (intptr_t) argument;
    Display*  x     = XOpenDisplay(NULL);
    if (!x)
    {
        fprintf(stderr, "thread %d: no X display\n", index);
        return (void*) 1;
    }
    int    width = 200 + 20 * index, height = 150;
    Window root  = DefaultRootWindow(x);

    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_X11_KHR, x, NULL);
    if (!eglInitialize(display, NULL, NULL))
    {
        fprintf(stderr, "thread %d: no EGL\n", index);
        return (void*) 1;
    }
    EGLint    attributes[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                              EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
                              EGL_RENDERABLE_TYPE, isEs() ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint    count = 0;
    if (!eglChooseConfig(display, attributes, &config, 1, &count) || !count)
    {
        fprintf(stderr, "thread %d: no EGL config\n", index);
        return (void*) 1;
    }
    EGLint visualId = 0;
    eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &visualId);
    XVisualInfo          template = {0};
    int                  n        = 0;
    template.visualid             = visualId;
    XVisualInfo*         visual   = XGetVisualInfo(x, VisualIDMask, &template, &n);
    XSetWindowAttributes swa      = {0};
    swa.colormap                  = XCreateColormap(x, root, visual->visual, AllocNone);
    // side by side, 3 to a row, so that no window covers another one (what the X server gives back for a covered part
    // of a window is what covers it)
    Window window = XCreateWindow(x, root, 340 * (index % 3), 330 * (index / 3), width, height, 0, visual->depth, InputOutput,
                                  visual->visual, CWColormap, &swa);
    XStoreName(x, window, "vkpost-gl-stress");
    XMapWindow(x, window);
    XSync(x, False);

    EGLContext context = makeContext(display, config);
    EGLSurface surface = eglCreateWindowSurface(display, config, (EGLNativeWindowType) window, NULL);
    if (context == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE || !eglMakeCurrent(display, surface, surface, context))
    {
        fprintf(stderr, "thread %d: no EGL context\n", index);
        return (void*) 1;
    }
    setUpDebug();

    static const int sizes[][2] = {{1, 1}, {300, 200}, {2, 3}, {64, 48}, {17, 9}, {320, 180}, {7, 300}, {256, 144}}; // within 330x320
    struct Scene     scene      = {0};
    int              errors     = 0;
    int              lastResize = -100;
    for (int frame = 0; frame < frames; frame++)
    {
        if (contextChurn && index == 0 && frame % 30 == 29)
        {
            // what vkPost knows of the old context has to go with it
            deleteScene(&scene);
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(display, context);
            context = makeContext(display, config);
            if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, surface, surface, context))
            {
                fprintf(stderr, "thread %d: no new context\n", index);
                return (void*) 1;
            }
            setUpDebug();
        }
        if (resize && frame % 9 == 8)
        {
            const int* size = sizes[(frame / 9 + index) % (sizeof(sizes) / sizeof(sizes[0]))];
            XResizeWindow(x, window, size[0], size[1]);
            XSync(x, False);
            lastResize = frame;
        }
        EGLint w = width, h = height;
        eglQuerySurface(display, surface, EGL_WIDTH, &w);
        eglQuerySurface(display, surface, EGL_HEIGHT, &h);
        width  = w;
        height = h;

        if (churn)
        {
            if (frame % 5 == 0 || scene.width != w || scene.height != h)
                makeScene(&scene, w, h, (frame / 5 + index) % (int) (sizeof(depthFormats) / sizeof(depthFormats[0])));
            p_glBindFramebuffer(GL_FRAMEBUFFER, scene.fbo);
            clearPicture(w, h);
            // a square depth-only framebuffer object, bound last, then deleted: not the frame's depth
            GLuint shadow = 0, shadowDepth = 0;
            p_glGenFramebuffers(1, &shadow);
            p_glGenRenderbuffers(1, &shadowDepth);
            p_glBindRenderbuffer(GL_RENDERBUFFER, shadowDepth);
            p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 64, 64);
            p_glBindFramebuffer(GL_FRAMEBUFFER, shadow);
            p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, shadowDepth);
            p_glViewport(0, 0, 64, 64);
            p_glClearDepthf(1.0f);
            p_glClear(GL_DEPTH_BUFFER_BIT);
            // the picture into the window, like a game's last pass
            p_glBindFramebuffer(GL_READ_FRAMEBUFFER, scene.fbo);
            p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            p_glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            p_glDeleteFramebuffers(1, &shadow);
            p_glDeleteRenderbuffers(1, &shadowDepth);
            // the scene's depth stays drawn into its framebuffer object until the swap
            p_glBindFramebuffer(GL_FRAMEBUFFER, scene.fbo);
            p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        }
        else
        {
            p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
            clearPicture(w, h);
        }
        while (p_glGetError() != GL_NO_ERROR)
        {
        }
        eglSwapBuffers(display, surface);
        GLenum error;
        while ((error = p_glGetError()) != GL_NO_ERROR)
        {
            errors++;
            fprintf(stderr, "thread %d: OpenGL error 0x%x after the swap of frame %d\n", index, error, frame);
        }
        while (XPending(x))
        {
            XEvent event;
            XNextEvent(x, &event);
        }
    }

    printf("thread %d frames %d errors %d\n", index, frames, errors);
    if (frames - lastResize > 3)
    {
        // what the window shows, read from the X server
        p_glFinish();
        XSync(x, False);
        const int points[2][2] = {{width / 2, height / 4}, {width / 2, height * 3 / 4}};
        // (a window that isn't on the screen has no picture to read)
        const int onScreen = 340 * (index % 3) + width <= DisplayWidth(x, DefaultScreen(x)) && 330 * (index / 3) + height <= DisplayHeight(x, DefaultScreen(x));
        for (int p = 0; p < 2 && onScreen; p++)
        {
            XImage* image = XGetImage(x, window, points[p][0], points[p][1], 1, 1, AllPlanes, ZPixmap);
            if (!image)
                continue;
            unsigned long pixel = XGetPixel(image, 0, 0);
            printf("thread %d pixel %s %lu,%lu,%lu\n", index, p == 0 ? "top" : "bottom", (pixel & image->red_mask) >> __builtin_ctzl(image->red_mask),
                   (pixel & image->green_mask) >> __builtin_ctzl(image->green_mask), (pixel & image->blue_mask) >> __builtin_ctzl(image->blue_mask));
            XDestroyImage(image);
        }
    }
    fflush(stdout);
    deleteScene(&scene);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display, surface);
    eglDestroyContext(display, context);
    eglTerminate(display);
    XDestroyWindow(x, window);
    XCloseDisplay(x);
    return (void*) (intptr_t) (errors != 0);
}

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--threads") && i + 1 < argc)
            threadCount = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--profile") && i + 1 < argc)
            profile = argv[++i];
        else if (!strcmp(argv[i], "--churn"))
            churn = 1;
        else if (!strcmp(argv[i], "--resize"))
            resize = 1;
        else if (!strcmp(argv[i], "--context-churn"))
            contextChurn = 1;
        else if (!strcmp(argv[i], "--debug"))
            debug = 1;
        else
        {
            fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (!XInitThreads() || !loadFunctions())
        return 2;
    pthread_t threads[9];
    threadCount = threadCount < 1 ? 1 : threadCount > 9 ? 9 : threadCount; // 9 windows fit on a 1280x1024 screen
    for (int i = 0; i < threadCount; i++)
        pthread_create(&threads[i], NULL, run, (void*) (intptr_t) i);
    int failed = 0;
    for (int i = 0; i < threadCount; i++)
    {
        void* result = NULL;
        pthread_join(threads[i], &result);
        failed |= result != NULL;
    }
    printf("debug errors %d\n%s\n", atomic_load(&debugErrors), failed || atomic_load(&debugErrors) ? "FAILED" : "done");
    return failed || atomic_load(&debugErrors) ? 1 : 0;
}
