// A small OpenGL program for testing vkPost's OpenGL version: draws a known picture, swaps a number of frames and
// reports what the window shows afterwards, and whether the OpenGL state it set before each swap survived it.
//
//   gl_test_app [options]
//     --api glx|egl          window system interface (default glx); egl uses the X11 platform
//     --profile core|compat|legacy|es   context (legacy: glXCreateContext, es: OpenGL ES 3 with EGL)
//     --load linked|dlsym    call glXSwapBuffers/eglSwapBuffers directly, or look them up with dlopen + dlsym like SDL
//     --frames N             frames to draw (default 30), --size WxH (default 320x240), --samples N (multisampling)
//     --fbo                  leave a framebuffer object of the program bound at the swaps
//     --depth window|fbo     depth 0.25 in the top half and 0.75 in the bottom half: in the window's depth buffer, or in a
//                            framebuffer object with a depth buffer that the picture is drawn into and copied to the window
//                            from, as games do. slanted: in the window's depth buffer, 0.5 left of a line from a quarter of
//                            the width at the top to three quarters at the bottom, 0.99 right of it
//     --weapon clear|buffer|corner|query   with --depth: draws 3000 vertices with that depth, clears the depth to 1.0
//                            (with glClear, glClearBufferfv, only in a corner, or glClear in a query) and draws 6, like a
//                            game its weapon
//     --picture FILE.ppm     draws this picture (binary PPM) instead, at its size: --size is what it should be
//     --interval F:WAY:N     before frame F: every frame is to wait for N refreshes of the screen (WAY: ext, mesa, sgi or
//                            egl; up to 4 times)
//     --moving N             the picture of --picture, which is wider, moves to the left by N pixels every frame
//     --resize-at N          make the window larger at frame N
//     --wait-ms N            wait after every frame (for screenshots and keys from outside)
//     --debug                a debug context: OpenGL errors that vkPost causes are printed as "GL DEBUG ERROR: ..."
//     VKPOST_TEST_FRAME_COUNT=FILE in the environment: writes how many frames there were into the file, after each
//     --partial              like a browser or compositor: draws nothing when the buffer age says the back buffer still
//                            has the picture (GLX_EXT_buffer_age, EGL_EXT_buffer_age); prints "buffer age N" (or
//                            "buffer age unsupported") and "frames not drawn N"
//
// The picture: the top half red (204, 51, 51), the bottom half blue (51, 51, 204), a white 16x16 square at the top
// left corner. Output lines: "pixel <name> r,g,b" for the top and bottom centers and the top left square, read from the
// front buffer after the last swap, and "state ok" or "state changed: ..." and "gl errors: N".

#define _GNU_SOURCE 1
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <dlfcn.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char* api     = "glx";
static const char* profile = "core";
static const char* load    = "linked";
static int         frames  = 30;
static int         width   = 320;
static int         height  = 240;
static int         samples = 0;
static int         useFbo  = 0;
static const char* depthMode = "";
static const char* weapon    = "";
static int         resizeAt = -1;
static int         waitMs  = 0;
static int         moving  = 0;
static const char* interval[4];
static int         intervals = 0;
static int         debug   = 0;
static int         partial = 0;
static const char* pictureFile = "";

typedef void (*SwapGlx)(Display*, GLXDrawable);
typedef EGLBoolean (*SwapEgl)(EGLDisplay, EGLSurface);
static SwapGlx swapGlx;
static SwapEgl swapEgl;

typedef void* (*GetProc)(const char*);
static GetProc getProc;

static void* glxProc(const char* name)
{
    return (void*) glXGetProcAddressARB((const GLubyte*) name);
}

static void* eglProc(const char* name)
{
    return (void*) eglGetProcAddress(name);
}

// OpenGL functions, loaded at run time so that the program works with every profile
#define FUNCTIONS(X)                                                                                          \
    X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                               \
    X(void, glClear, (GLbitfield))                                                                            \
    X(void, glEnable, (GLenum))                                                                               \
    X(void, glDisable, (GLenum))                                                                              \
    X(GLboolean, glIsEnabled, (GLenum))                                                                       \
    X(void, glScissor, (GLint, GLint, GLsizei, GLsizei))                                                      \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                                     \
    X(void, glGetIntegerv, (GLenum, GLint*))                                                                  \
    X(void, glGetFloatv, (GLenum, GLfloat*))                                                                  \
    X(void, glGetBooleanv, (GLenum, GLboolean*))                                                              \
    X(GLenum, glGetError, (void))                                                                             \
    X(void, glReadBuffer, (GLenum))                                                                           \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                            \
    X(void, glPixelStorei, (GLenum, GLint))                                                                   \
    X(void, glFinish, (void))                                                                                 \
    X(void, glBlendFunc, (GLenum, GLenum))                                                                    \
    X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                                        \
    X(void, glActiveTexture, (GLenum))                                                                        \
    X(void, glGenTextures, (GLsizei, GLuint*))                                                                \
    X(void, glBindTexture, (GLenum, GLuint))                                                                  \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))       \
    X(void, glGenFramebuffers, (GLsizei, GLuint*))                                                            \
    X(void, glBindFramebuffer, (GLenum, GLuint))                                                              \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                  \
    X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(GLuint, glCreateShader, (GLenum))                                                                       \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                            \
    X(void, glCompileShader, (GLuint))                                                                        \
    X(GLuint, glCreateProgram, (void))                                                                        \
    X(void, glAttachShader, (GLuint, GLuint))                                                                 \
    X(void, glLinkProgram, (GLuint))                                                                          \
    X(void, glUseProgram, (GLuint))                                                                           \
    X(void, glGenVertexArrays, (GLsizei, GLuint*))                                                            \
    X(void, glBindVertexArray, (GLuint))                                                                      \
    X(void, glGenBuffers, (GLsizei, GLuint*))                                                                 \
    X(void, glBindBuffer, (GLenum, GLuint))                                                                   \
    X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum))                                          \
    X(void, glBindBufferBase, (GLenum, GLuint, GLuint))                                                       \
    X(void, glGenSamplers, (GLsizei, GLuint*))                                                                \
    X(void, glBindSampler, (GLuint, GLuint))                                                                  \
    X(void, glDepthFunc, (GLenum))                                                                            \
    X(void, glStencilFunc, (GLenum, GLint, GLuint))                                                           \
    X(void, glCullFace, (GLenum))                                                                             \
    X(void, glDrawBuffer, (GLenum))

#define DECLARE(ret, name, params) static ret(*p_##name) params;
FUNCTIONS(DECLARE)
#undef DECLARE

// --depth: optional functions (glClearDepthf in OpenGL ES, glClearDepth in desktop OpenGL)
static void (*p_glClearDepth)(GLdouble);
static void (*p_glClearDepthf)(GLfloat);
static void (*p_glDepthMask)(GLboolean);
static void (*p_glGenRenderbuffers)(GLsizei, GLuint*);
static void (*p_glBindRenderbuffer)(GLenum, GLuint);
static void (*p_glRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
static void (*p_glFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);

// --weapon
static void (*p_glDrawArrays)(GLenum, GLint, GLsizei);
static void (*p_glClearBufferfv)(GLenum, GLint, const GLfloat*);
static void (*p_glGenQueries)(GLsizei, GLuint*);
static void (*p_glBeginQuery)(GLenum, GLuint);
static void (*p_glEndQuery)(GLenum);

static void loadFunctions(void)
{
#define LOAD(ret, name, params)                                   \
    p_##name = (ret(*) params) getProc(#name);                    \
    if (!p_##name)                                                \
    {                                                             \
        fprintf(stderr, "missing OpenGL function %s\n", #name);   \
        exit(2);                                                  \
    }
    FUNCTIONS(LOAD)
#undef LOAD
    p_glClearDepth               = (void (*)(GLdouble)) getProc("glClearDepth");
    p_glClearDepthf              = (void (*)(GLfloat)) getProc("glClearDepthf");
    p_glDepthMask                = (void (*)(GLboolean)) getProc("glDepthMask");
    p_glGenRenderbuffers         = (void (*)(GLsizei, GLuint*)) getProc("glGenRenderbuffers");
    p_glBindRenderbuffer         = (void (*)(GLenum, GLuint)) getProc("glBindRenderbuffer");
    p_glRenderbufferStorage      = (void (*)(GLenum, GLenum, GLsizei, GLsizei)) getProc("glRenderbufferStorage");
    p_glFramebufferRenderbuffer  = (void (*)(GLenum, GLenum, GLenum, GLuint)) getProc("glFramebufferRenderbuffer");
    p_glDrawArrays               = (void (*)(GLenum, GLint, GLsizei)) getProc("glDrawArrays");
    p_glClearBufferfv            = (void (*)(GLenum, GLint, const GLfloat*)) getProc("glClearBufferfv");
    p_glGenQueries               = (void (*)(GLsizei, GLuint*)) getProc("glGenQueries");
    p_glBeginQuery               = (void (*)(GLenum, GLuint)) getProc("glBeginQuery");
    p_glEndQuery                 = (void (*)(GLenum)) getProc("glEndQuery");
    if (*depthMode && !((p_glClearDepth || p_glClearDepthf) && p_glDepthMask && p_glGenRenderbuffers && p_glBindRenderbuffer && p_glRenderbufferStorage
                        && p_glFramebufferRenderbuffer))
    {
        fprintf(stderr, "--depth needs framebuffer objects\n");
        exit(2);
    }
}

static int isEs(void)
{
    return strcmp(profile, "es") == 0;
}

// OpenGL ES has glClearDepthf only; Mesa hands out stubs for desktop names in ES contexts
static void clearDepth(float depth)
{
    if (isEs() || !p_glClearDepth)
        p_glClearDepthf(depth);
    else
        p_glClearDepth(depth);
}

static int modern(void)
{
    return strcmp(profile, "core") == 0 || strcmp(profile, "compat") == 0;
}

static GLuint fbo, fboTexture, program, vao, buffer, texture, sampler;

static GLuint sceneFbo, sceneColor, sceneDepth;
static int    sceneWidth, sceneHeight;

// the framebuffer object the picture is drawn into with --depth fbo, of the window's size
static void bindScene(int w, int h)
{
    if (!sceneFbo)
    {
        p_glGenFramebuffers(1, &sceneFbo);
        p_glGenTextures(1, &sceneColor);
        p_glGenRenderbuffers(1, &sceneDepth);
    }
    if (sceneWidth != w || sceneHeight != h)
    {
        p_glBindTexture(GL_TEXTURE_2D, sceneColor);
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        p_glBindRenderbuffer(GL_RENDERBUFFER, sceneDepth);
        p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
        p_glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
        p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneColor, 0);
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, sceneDepth);
        sceneWidth  = w;
        sceneHeight = h;
    }
    p_glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
}

// what draws nothing: triangles behind the camera
static void drawNothing(int vertices)
{
    static GLuint nothing, array, query;
    if (!nothing)
    {
        const char* vertex   = isEs() ? "#version 300 es\nvoid main() { gl_Position = vec4(0.0, 0.0, -2.0, 1.0); }"
                                      : "#version 130\nvoid main() { gl_Position = vec4(0.0, 0.0, -2.0, 1.0); }";
        const char* fragment = isEs() ? "#version 300 es\nprecision mediump float; out vec4 c; void main() { c = vec4(1.0); }"
                                      : "#version 130\nout vec4 c; void main() { c = vec4(1.0); }";
        const GLenum types[]   = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
        const char*  sources[] = {vertex, fragment};
        nothing                = p_glCreateProgram();
        for (int i = 0; i < 2; i++)
        {
            GLuint shader = p_glCreateShader(types[i]);
            p_glShaderSource(shader, 1, &sources[i], NULL);
            p_glCompileShader(shader);
            p_glAttachShader(nothing, shader);
        }
        p_glLinkProgram(nothing);
        p_glGenVertexArrays(1, &array);
        p_glGenQueries(1, &query);
    }
    p_glUseProgram(nothing);
    p_glBindVertexArray(array);
    for (int i = 0; i < vertices / 6; i++)
        p_glDrawArrays(GL_TRIANGLES, 0, 6);
    p_glUseProgram(0);
    p_glBindVertexArray(0);
}

// the picture of --picture into the framebuffer that is bound for drawing; its first row is the top one
static void drawPictureFile(int h)
{
    static GLuint pictureFbo, pictureTexture;
    static int    pictureWidth, pictureHeight;
    GLint         target = 0;
    p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    if (!pictureFbo)
    {
        FILE* file = fopen(pictureFile, "rb");
        if (!file || fscanf(file, "P6 %d %d 255", &pictureWidth, &pictureHeight) != 2 || pictureWidth < 1 || pictureHeight < 1
            || pictureWidth > 16384 || pictureHeight > 16384)
        {
            fprintf(stderr, "can't read the picture %s\n", pictureFile);
            exit(2);
        }
        fgetc(file);
        const size_t   pixels = (size_t) pictureWidth * (size_t) pictureHeight;
        unsigned char* rgb    = malloc(pixels * 3);
        unsigned char* rgba   = malloc(pixels * 4);
        if (!rgb || !rgba || fread(rgb, 3, pixels, file) != pixels)
        {
            fprintf(stderr, "the picture %s is too short\n", pictureFile);
            exit(2);
        }
        fclose(file);
        for (size_t i = 0; i < pixels; i++)
        {
            memcpy(rgba + i * 4, rgb + i * 3, 3);
            rgba[i * 4 + 3] = 255;
        }
        p_glGenTextures(1, &pictureTexture);
        p_glBindTexture(GL_TEXTURE_2D, pictureTexture);
        p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pictureWidth, pictureHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        p_glGenFramebuffers(1, &pictureFbo);
        p_glBindFramebuffer(GL_FRAMEBUFFER, pictureFbo);
        p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pictureTexture, 0);
        free(rgb);
        free(rgba);
    }
    p_glDisable(GL_SCISSOR_TEST);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, pictureFbo);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint) target);
    static int at = 0;
    p_glBlitFramebuffer(at, 0, pictureWidth, pictureHeight, 0, h, pictureWidth - at, h - pictureHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    at += moving;
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint) target);
    p_glEnable(GL_SCISSOR_TEST);
}

static void drawPicture(int w, int h)
{
    const int toScene = !strcmp(depthMode, "fbo");
    if (toScene)
        bindScene(w, h);
    else
        p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    p_glViewport(0, 0, w, h);
    p_glEnable(GL_SCISSOR_TEST);
    if (!strcmp(depthMode, "slanted"))
    {
        p_glDepthMask(GL_TRUE);
        p_glDisable(GL_SCISSOR_TEST);
        clearDepth(0.99f);
        p_glClear(GL_DEPTH_BUFFER_BIT);
        p_glEnable(GL_SCISSOR_TEST);
        clearDepth(0.5f);
        for (int row = 0; row < h; row++) // (row 0 is the bottom one)
        {
            p_glScissor(0, row, w * 3 / 4 - w / 2 * row / h, 1);
            p_glClear(GL_DEPTH_BUFFER_BIT);
        }
    }
    else if (*depthMode)
    {
        // depth 0.25 at the top, 0.75 at the bottom
        p_glDepthMask(GL_TRUE);
        p_glScissor(0, h / 2, w, h - h / 2);
        clearDepth(0.25);
        p_glClear(GL_DEPTH_BUFFER_BIT);
        p_glScissor(0, 0, w, h / 2);
        clearDepth(0.75);
        p_glClear(GL_DEPTH_BUFFER_BIT);
    }
    if (*weapon)
    {
        static GLuint query;
        const int     inQuery = !strcmp(weapon, "query");
        if (inQuery && !query)
            p_glGenQueries(1, &query);
        if (inQuery)
            p_glBeginQuery(GL_ANY_SAMPLES_PASSED, query);
        drawNothing(3000);
        const GLfloat far = 1.0f;
        clearDepth(1.0f);
        if (!strcmp(weapon, "corner"))
            p_glScissor(0, 0, 32, 32);
        else
            p_glDisable(GL_SCISSOR_TEST);
        if (!strcmp(weapon, "buffer"))
            p_glClearBufferfv(GL_DEPTH, 0, &far);
        else
            p_glClear(GL_DEPTH_BUFFER_BIT);
        p_glEnable(GL_SCISSOR_TEST);
        drawNothing(6);
        if (inQuery)
            p_glEndQuery(GL_ANY_SAMPLES_PASSED);
    }
    if (*pictureFile)
    {
        drawPictureFile(h);
    }
    else
    {
        p_glScissor(0, h / 2, w, h - h / 2);
        p_glClearColor(0.8f, 0.2f, 0.2f, 1.0f);
        p_glClear(GL_COLOR_BUFFER_BIT);
        p_glScissor(0, 0, w, h / 2);
        p_glClearColor(0.2f, 0.2f, 0.8f, 1.0f);
        p_glClear(GL_COLOR_BUFFER_BIT);
        p_glScissor(0, h - 16, 16, 16);
        p_glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        p_glClear(GL_COLOR_BUFFER_BIT);
    }
    if (toScene)
    {
        // into the window, like a game's last pass
        p_glDisable(GL_SCISSOR_TEST);
        p_glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo);
        p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        p_glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
}

// state the program leaves set at every swap; vkPost must not change any of it
struct State
{
    GLint     viewport[4];
    GLint     scissor[4];
    GLboolean scissorTest, blend, depthTest, cullFace, framebufferSrgb, stencilTest;
    GLint     blendSrc, blendDst;
    GLboolean colorMask[4];
    GLint     activeTexture, texture2d, sampler, program, vao, arrayBuffer, uniformBuffer, readFbo, drawFbo;
    GLint     unpackAlignment, packAlignment, unpackRowLength;
    GLfloat   clearColor[4];
    GLint     depthFunc, stencilFunc, cullFaceMode;
};

static void setState(void)
{
    p_glViewport(3, 5, width / 2, height / 2);
    p_glScissor(7, 11, 13, 17);
    p_glEnable(GL_SCISSOR_TEST);
    p_glEnable(GL_BLEND);
    p_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    p_glEnable(GL_DEPTH_TEST);
    p_glDepthFunc(GL_GEQUAL);
    p_glEnable(GL_STENCIL_TEST);
    p_glStencilFunc(GL_NOTEQUAL, 3, 0x7F);
    p_glEnable(GL_CULL_FACE);
    p_glCullFace(GL_FRONT);
    if (!isEs())
        p_glEnable(GL_FRAMEBUFFER_SRGB);
    p_glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
    p_glActiveTexture(GL_TEXTURE3);
    p_glBindTexture(GL_TEXTURE_2D, texture);
    p_glBindSampler(3, sampler);
    p_glActiveTexture(GL_TEXTURE0 + 1);
    p_glBindTexture(GL_TEXTURE_2D, texture);
    if (modern())
    {
        p_glUseProgram(program);
        p_glBindVertexArray(vao);
    }
    p_glBindBuffer(GL_ARRAY_BUFFER, buffer);
    p_glBindBuffer(GL_UNIFORM_BUFFER, buffer);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    p_glPixelStorei(GL_PACK_ALIGNMENT, 8);
    p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 5);
    p_glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, useFbo ? fbo : 0);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, useFbo ? fbo : 0);
}

static void getState(struct State* s)
{
    memset(s, 0, sizeof(*s));
    p_glGetIntegerv(GL_VIEWPORT, s->viewport);
    p_glGetIntegerv(GL_SCISSOR_BOX, s->scissor);
    s->scissorTest = p_glIsEnabled(GL_SCISSOR_TEST);
    s->blend       = p_glIsEnabled(GL_BLEND);
    s->depthTest   = p_glIsEnabled(GL_DEPTH_TEST);
    s->cullFace    = p_glIsEnabled(GL_CULL_FACE);
    s->stencilTest = p_glIsEnabled(GL_STENCIL_TEST);
    if (!isEs())
        s->framebufferSrgb = p_glIsEnabled(GL_FRAMEBUFFER_SRGB);
    p_glGetIntegerv(GL_BLEND_SRC_RGB, &s->blendSrc);
    p_glGetIntegerv(GL_BLEND_DST_RGB, &s->blendDst);
    p_glGetBooleanv(GL_COLOR_WRITEMASK, s->colorMask);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &s->activeTexture);
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->texture2d);
    p_glActiveTexture(GL_TEXTURE3);
    p_glGetIntegerv(GL_SAMPLER_BINDING, &s->sampler);
    p_glActiveTexture(s->activeTexture);
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
    if (modern())
        p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s->vao);
    p_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s->arrayBuffer);
    p_glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &s->uniformBuffer);
    p_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s->readFbo);
    p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->drawFbo);
    p_glGetIntegerv(GL_UNPACK_ALIGNMENT, &s->unpackAlignment);
    p_glGetIntegerv(GL_PACK_ALIGNMENT, &s->packAlignment);
    p_glGetIntegerv(GL_UNPACK_ROW_LENGTH, &s->unpackRowLength);
    p_glGetFloatv(GL_COLOR_CLEAR_VALUE, s->clearColor);
    p_glGetIntegerv(GL_DEPTH_FUNC, &s->depthFunc);
    p_glGetIntegerv(GL_STENCIL_FUNC, &s->stencilFunc);
    p_glGetIntegerv(GL_CULL_FACE_MODE, &s->cullFaceMode);
}

static void setupObjects(void)
{
    p_glGenTextures(1, &texture);
    p_glBindTexture(GL_TEXTURE_2D, texture);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glGenSamplers(1, &sampler);
    p_glGenBuffers(1, &buffer);
    p_glBindBuffer(GL_ARRAY_BUFFER, buffer);
    p_glBufferData(GL_ARRAY_BUFFER, 64, NULL, GL_STATIC_DRAW);
    p_glGenFramebuffers(1, &fbo);
    p_glGenTextures(1, &fboTexture);
    p_glBindTexture(GL_TEXTURE_2D, fboTexture);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboTexture, 0);
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (modern())
    {
        const char* vs = "#version 330 core\nvoid main() { gl_Position = vec4(0.0); }\n";
        const char* fs = "#version 330 core\nout vec4 c;\nvoid main() { c = vec4(1.0); }\n";
        GLuint      v  = p_glCreateShader(GL_VERTEX_SHADER);
        GLuint      f  = p_glCreateShader(GL_FRAGMENT_SHADER);
        p_glShaderSource(v, 1, &vs, NULL);
        p_glShaderSource(f, 1, &fs, NULL);
        p_glCompileShader(v);
        p_glCompileShader(f);
        program = p_glCreateProgram();
        p_glAttachShader(program, v);
        p_glAttachShader(program, f);
        p_glLinkProgram(program);
        p_glGenVertexArrays(1, &vao);
    }
}

// what the window shows: read from the X server like a screenshot
static void reportPixels(Display* display, Window window, int w, int h)
{
    struct
    {
        const char* name;
        int         x, y; // from the top left
    } points[] = {{"top", w / 2, h / 4}, {"bottom", w / 2, h * 3 / 4}, {"corner", 8, 8}};

    p_glFinish();
    XSync(display, False);
    for (unsigned i = 0; i < sizeof(points) / sizeof(points[0]); i++)
    {
        XImage* image = XGetImage(display, window, points[i].x, points[i].y, 1, 1, AllPlanes, ZPixmap);
        if (!image)
        {
            printf("pixel %s unreadable\n", points[i].name);
            continue;
        }
        unsigned long pixel = XGetPixel(image, 0, 0);
        int           r     = (pixel & image->red_mask) >> __builtin_ctzl(image->red_mask);
        int           g     = (pixel & image->green_mask) >> __builtin_ctzl(image->green_mask);
        int           b     = (pixel & image->blue_mask) >> __builtin_ctzl(image->blue_mask);
        printf("pixel %s %d,%d,%d\n", points[i].name, r, g, b);
        XDestroyImage(image);
    }
}

#ifndef GL_DEBUG_SOURCE_SHADER_COMPILER
#define GL_DEBUG_SOURCE_SHADER_COMPILER 0x8248
#endif

static void GLAPIENTRY debugCallback(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar* message, const void* user)
{
    (void) id, (void) length, (void) user;
    if (source == GL_DEBUG_SOURCE_SHADER_COMPILER)
    {
        // a shader that doesn't compile (expected for some ReShade shaders) is reported by vkPost as its own error,
        // some drivers also send the compiler's message here
        fprintf(stderr, "GL DEBUG shader compiler: %s\n", message);
    }
    else if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR || type == GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR
        || (type != GL_DEBUG_TYPE_PERFORMANCE && type != GL_DEBUG_TYPE_OTHER && severity == GL_DEBUG_SEVERITY_HIGH))
    {
        fprintf(stderr, "GL DEBUG ERROR: %s\n", message);
    }
}

static void sleepMs(int ms)
{
    struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
}

int main(int argc, char** argv)
{
    // a language with other numbers and letters, as games set the system's
    const char* language = getenv("VKPOST_TEST_LOCALE");
    if (language && !setlocale(LC_ALL, language))
    {
        fprintf(stderr, "no language %s\n", language);
        return 2;
    }
    for (int i = 1; i < argc; i++)
    {
        const char* next = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(argv[i], "--api"))
            api = next, i++;
        else if (!strcmp(argv[i], "--profile"))
            profile = next, i++;
        else if (!strcmp(argv[i], "--load"))
            load = next, i++;
        else if (!strcmp(argv[i], "--frames"))
            frames = atoi(next), i++;
        else if (!strcmp(argv[i], "--size"))
            sscanf(next, "%dx%d", &width, &height), i++;
        else if (!strcmp(argv[i], "--samples"))
            samples = atoi(next), i++;
        else if (!strcmp(argv[i], "--fbo"))
            useFbo = 1;
        else if (!strcmp(argv[i], "--depth"))
            depthMode = next, i++;
        else if (!strcmp(argv[i], "--weapon"))
            weapon = next, i++;
        else if (!strcmp(argv[i], "--resize-at"))
            resizeAt = atoi(next), i++;
        else if (!strcmp(argv[i], "--wait-ms"))
            waitMs = atoi(next), i++;
        else if (!strcmp(argv[i], "--interval") && intervals < 4) // FRAME:ext|mesa|sgi|egl:N, before that frame
            interval[intervals++] = next, i++;
        else if (!strcmp(argv[i], "--moving"))
            moving = atoi(next), i++;
        else if (!strcmp(argv[i], "--debug"))
            debug = 1;
        else if (!strcmp(argv[i], "--partial"))
            partial = 1;
        else if (!strcmp(argv[i], "--picture"))
            pictureFile = next, i++;
    }

    Display* display = XOpenDisplay(NULL);
    if (!display)
    {
        fprintf(stderr, "no X display\n");
        return 2;
    }

    void* glHandle = NULL;
    if (!strcmp(load, "dlsym"))
    {
        // like SDL: the library is opened privately, the swap function looked up in it
        glHandle = dlopen(!strcmp(api, "egl") ? "libEGL.so.1" : "libGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!glHandle)
        {
            fprintf(stderr, "dlopen failed\n");
            return 2;
        }
    }

    Window      window;
    GLXDrawable glxDrawable = 0;
    EGLDisplay  eglDisplay  = EGL_NO_DISPLAY;
    EGLSurface  eglSurface  = EGL_NO_SURFACE;
    Window      root        = DefaultRootWindow(display);

    if (!strcmp(api, "glx"))
    {
        int attributes[] = {GLX_X_RENDERABLE, True, GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT, GLX_RENDER_TYPE, GLX_RGBA_BIT, GLX_RED_SIZE, 8,
                            GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_DEPTH_SIZE, 24, GLX_STENCIL_SIZE, 8, GLX_DOUBLEBUFFER, True,
                            GLX_SAMPLE_BUFFERS, samples > 0, GLX_SAMPLES, samples, None};
        int          count    = 0;
        GLXFBConfig* configs  = glXChooseFBConfig(display, DefaultScreen(display), attributes, &count);
        if (!configs || !count)
        {
            fprintf(stderr, "no GLX config\n");
            return 2;
        }
        XVisualInfo*         visual = glXGetVisualFromFBConfig(display, configs[0]);
        XSetWindowAttributes swa    = {0};
        swa.colormap                = XCreateColormap(display, root, visual->visual, AllocNone);
        window = XCreateWindow(display, root, 0, 0, width, height, 0, visual->depth, InputOutput, visual->visual, CWColormap, &swa);
        XStoreName(display, window, "vkpost-gl-test");
        XMapWindow(display, window);
        XSync(display, False);

        GLXContext context;
        if (!strcmp(profile, "legacy"))
        {
            context = glXCreateContext(display, visual, NULL, True);
        }
        else
        {
            typedef GLXContext (*CreateContextAttribs)(Display*, GLXFBConfig, GLXContext, Bool, const int*);
            CreateContextAttribs create =
                (CreateContextAttribs) glXGetProcAddressARB((const GLubyte*) "glXCreateContextAttribsARB");
            int contextAttributes[] = {GLX_CONTEXT_MAJOR_VERSION_ARB, !strcmp(profile, "core") ? 4 : 3,
                                       GLX_CONTEXT_MINOR_VERSION_ARB, !strcmp(profile, "core") ? 5 : 0,
                                       GLX_CONTEXT_PROFILE_MASK_ARB,
                                       !strcmp(profile, "core") ? GLX_CONTEXT_CORE_PROFILE_BIT_ARB : GLX_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB,
                                       GLX_CONTEXT_FLAGS_ARB, debug ? GLX_CONTEXT_DEBUG_BIT_ARB : 0,
                                       None};
            context = create(display, configs[0], NULL, True, contextAttributes);
        }
        if (!context || !glXMakeCurrent(display, window, context))
        {
            fprintf(stderr, "no GLX context\n");
            return 2;
        }
        glxDrawable = window;
        getProc     = glxProc;
        swapGlx     = glHandle ? (SwapGlx) dlsym(glHandle, "glXSwapBuffers") : glXSwapBuffers;
    }
    else
    {
        eglDisplay = eglGetPlatformDisplay(EGL_PLATFORM_X11_KHR, display, NULL);
        if (!eglInitialize(eglDisplay, NULL, NULL))
        {
            fprintf(stderr, "no EGL\n");
            return 2;
        }
        EGLint attributes[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                               EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
                               EGL_RENDERABLE_TYPE, isEs() ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_BIT, EGL_SAMPLES, samples, EGL_NONE};
        EGLConfig config;
        EGLint    count = 0;
        if (!eglChooseConfig(eglDisplay, attributes, &config, 1, &count) || !count)
        {
            fprintf(stderr, "no EGL config\n");
            return 2;
        }
        EGLint visualId = 0;
        eglGetConfigAttrib(eglDisplay, config, EGL_NATIVE_VISUAL_ID, &visualId);
        XVisualInfo template = {0};
        template.visualid    = visualId;
        int          n       = 0;
        XVisualInfo* visual  = XGetVisualInfo(display, VisualIDMask, &template, &n);
        XSetWindowAttributes swa = {0};
        swa.colormap             = XCreateColormap(display, root, visual->visual, AllocNone);
        window = XCreateWindow(display, root, 0, 0, width, height, 0, visual->depth, InputOutput, visual->visual, CWColormap, &swa);
        XStoreName(display, window, "vkpost-gl-test");
        XMapWindow(display, window);
        XSync(display, False);

        eglBindAPI(isEs() ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
        EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, isEs() ? 3 : (!strcmp(profile, "core") ? 4 : 3),
                                      EGL_CONTEXT_MINOR_VERSION, isEs() ? 0 : (!strcmp(profile, "core") ? 5 : 0),
                                      isEs() ? EGL_NONE : EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                      !strcmp(profile, "core") ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT,
                                      EGL_CONTEXT_OPENGL_DEBUG, debug ? EGL_TRUE : EGL_FALSE,
                                      EGL_NONE};
        EGLContext context = eglCreateContext(eglDisplay, config, EGL_NO_CONTEXT, contextAttributes);
        eglSurface         = eglCreateWindowSurface(eglDisplay, config, (EGLNativeWindowType) window, NULL);
        if (context == EGL_NO_CONTEXT || eglSurface == EGL_NO_SURFACE || !eglMakeCurrent(eglDisplay, eglSurface, eglSurface, context))
        {
            fprintf(stderr, "no EGL context\n");
            return 2;
        }
        getProc = eglProc;
        swapEgl = glHandle ? (SwapEgl) dlsym(glHandle, "eglSwapBuffers") : eglSwapBuffers;
    }

    loadFunctions();
    if (debug)
    {
        // OpenGL ES 3.2 has debug output too
        typedef void (*DebugMessageCallback)(GLDEBUGPROC, const void*);
        DebugMessageCallback callback = (DebugMessageCallback) getProc("glDebugMessageCallback");
        if (callback)
        {
            p_glEnable(GL_DEBUG_OUTPUT);
            p_glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            callback(debugCallback, NULL);
        }
    }
    setupObjects();
    {
        GLint sampleBuffers = 0, sampleCount = 0;
        p_glGetIntegerv(GL_SAMPLE_BUFFERS, &sampleBuffers);
        p_glGetIntegerv(GL_SAMPLES, &sampleCount);
        printf("samples %d\n", sampleBuffers ? sampleCount : 0);
    }

    int hasBufferAge = 0;
    if (partial)
    {
        const char* extensions = swapGlx ? glXQueryExtensionsString(display, DefaultScreen(display)) : eglQueryString(eglDisplay, EGL_EXTENSIONS);
        hasBufferAge           = extensions && strstr(extensions, swapGlx ? "GLX_EXT_buffer_age" : "EGL_EXT_buffer_age");
        if (!hasBufferAge)
            printf("buffer age unsupported\n");
    }
    int              notDrawn = 0, lastAge = -1;
    int              errors  = 0;
    int              changed = 0;
    char             changes[1024] = "";
    FILE* countFile = getenv("VKPOST_TEST_FRAME_COUNT") ? fopen(getenv("VKPOST_TEST_FRAME_COUNT"), "w") : NULL;
    for (int frame = 0; frame < frames; frame++)
    {
        for (int i = 0; i < intervals; i++)
        {
            int  at = 0, n = 0;
            char way[8] = "";
            if (sscanf(interval[i], "%d:%7[a-z]:%d", &at, way, &n) != 3 || at != frame)
                continue;
            printf("game %d\n", n);
            if (!strcmp(way, "ext"))
                ((void (*)(Display*, GLXDrawable, int)) getProc("glXSwapIntervalEXT"))(display, glXGetCurrentDrawable(), n);
            else if (!strcmp(way, "mesa"))
                ((int (*)(unsigned)) getProc("glXSwapIntervalMESA"))((unsigned) n);
            else if (!strcmp(way, "sgi"))
                ((int (*)(int)) getProc("glXSwapIntervalSGI"))(n);
            else
                eglSwapInterval(eglGetCurrentDisplay(), n);
            if (!strcmp(way, "mesa"))
                printf("it has %d\n", ((int (*)(void)) getProc("glXGetSwapIntervalMESA"))());
        }
        int age = 0;
        if (countFile)
        {
            rewind(countFile);
            fprintf(countFile, "%d\n", frame);
            fflush(countFile);
        }
        if (hasBufferAge)
        {
            if (swapGlx)
            {
                unsigned int value = 0;
                glXQueryDrawable(display, glxDrawable, GLX_BACK_BUFFER_AGE_EXT, &value);
                age = (int) value;
            }
            else
            {
                EGLint value = 0;
                if (eglQuerySurface(eglDisplay, eglSurface, EGL_BUFFER_AGE_EXT, &value))
                    age = value;
            }
            lastAge = age;
        }
        if (frame == resizeAt)
        {
            width  = width * 3 / 2;
            height = height * 3 / 2;
            XResizeWindow(display, window, width, height);
            XSync(display, False);
            sleepMs(100);
        }
        // a back buffer of age 1 or more has the picture of that frame, which is the same picture (not after a resize)
        if (age > 0 && frame != resizeAt)
            notDrawn++;
        else
            drawPicture(width, height);
        setState();
        while (p_glGetError() != GL_NO_ERROR)
            errors += 0; // the program's own errors don't count
        struct State before, after;
        getState(&before);

        if (swapGlx)
            swapGlx(display, glxDrawable);
        else
            swapEgl(eglDisplay, eglSurface);

        getState(&after);
        GLenum error;
        while ((error = p_glGetError()) != GL_NO_ERROR)
        {
            errors++;
            fprintf(stderr, "OpenGL error 0x%x after the swap of frame %d\n", error, frame);
        }
        if (memcmp(&before, &after, sizeof(before)) != 0 && !changed)
        {
            changed = 1;
#define CHECK(field)                                                    \
    if (memcmp(&before.field, &after.field, sizeof(before.field)) != 0) \
        strcat(changes, #field " ");
            CHECK(viewport) CHECK(scissor) CHECK(scissorTest) CHECK(blend) CHECK(depthTest) CHECK(cullFace) CHECK(framebufferSrgb)
            CHECK(stencilTest) CHECK(blendSrc) CHECK(blendDst) CHECK(colorMask) CHECK(activeTexture) CHECK(texture2d) CHECK(sampler)
            CHECK(program) CHECK(vao) CHECK(arrayBuffer) CHECK(uniformBuffer) CHECK(readFbo) CHECK(drawFbo) CHECK(unpackAlignment)
            CHECK(packAlignment) CHECK(unpackRowLength) CHECK(clearColor) CHECK(depthFunc) CHECK(stencilFunc) CHECK(cullFaceMode)
#undef CHECK
        }
        // back to a neutral state for drawing the picture
        p_glDisable(GL_BLEND);
        p_glDisable(GL_DEPTH_TEST);
        p_glDisable(GL_STENCIL_TEST);
        p_glDisable(GL_CULL_FACE);
        if (!isEs())
            p_glDisable(GL_FRAMEBUFFER_SRGB);
        p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        if (waitMs)
            sleepMs(waitMs);
        // keep the X connection alive (and the window responsive) for screenshots from outside
        while (XPending(display))
        {
            XEvent event;
            XNextEvent(display, &event);
        }
    }

    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    reportPixels(display, window, width, height);
    printf(changed ? "state changed: %s\n" : "state ok\n", changes);
    printf("gl errors: %d\n", errors);
    if (hasBufferAge)
        printf("buffer age %d\nframes not drawn %d\n", lastAge, notDrawn);
    fflush(stdout);
    return 0;
}
