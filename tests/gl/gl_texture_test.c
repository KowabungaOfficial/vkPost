// What the game's textures look like with anisotropicFiltering and textureLodBias (src/gl/texture_hooks.cpp): a texture whose
// mipmaps have a gray of their own each, drawn smaller. Prints which level is seen of a picture that is four times as small
// (2 without the settings), and of one that is eight times as small in one direction only, as the ground far away (3, or 0
// with anisotropic filtering), for each way a game can set its filters:
//
//   texture 2.0 3.0
//
// usage: vkpost-gl-texture-test [own bias] [own anisotropy]      (what the game sets itself)
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    size = 256,
    shown = 32
};

static float ownBias, ownAnisotropy;
static void* (*proc)(const GLubyte*);
#define LOAD(type, name) static type name##_; if (!name##_) name##_ = (type) proc((const GLubyte*) #name)

static GLuint makeTexture(void)
{
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    unsigned char* pixels = malloc(size * size * 4);
    for (int level = 0, width = size; width > 0; level++, width /= 2)
    {
        memset(pixels, level * 25, (size_t) width * width * 4);
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, width, width, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
    free(pixels);
    return texture;
}

// the level that is seen where texels x texels of the texture are behind each pixel
static float level(float across, float down)
{
    glViewport(0, 0, shown, shown);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glColor4f(1, 1, 1, 1);
    const float u = across * shown / size, v = down * shown / size;
    glBegin(GL_TRIANGLE_STRIP);
    glTexCoord2f(0, 0), glVertex2f(-1, -1);
    glTexCoord2f(u, 0), glVertex2f(1, -1);
    glTexCoord2f(0, v), glVertex2f(-1, 1);
    glTexCoord2f(u, v), glVertex2f(1, 1);
    glEnd();
    unsigned char pixels[shown * shown * 4];
    glReadPixels(0, 0, shown, shown, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    float sum = 0;
    for (int i = 0; i < shown * shown; i++)
        sum += pixels[4 * i + 1];
    return sum / (shown * shown) / 25.0f;
}

static void report(const char* way)
{
    printf("%s %.1f %.1f%s\n", way, level(4, 4), level(1, 8), glGetError() ? " an OpenGL error" : "");
}

int main(int argc, char** argv)
{
    ownBias       = argc > 1 ? strtof(argv[1], NULL) : 0.0f;
    ownAnisotropy = argc > 2 ? strtof(argv[2], NULL) : 0.0f;
    Display* display = XOpenDisplay(NULL);
    int      want[]  = {GLX_RGBA, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_DOUBLEBUFFER, None};
    XVisualInfo* visual = display ? glXChooseVisual(display, DefaultScreen(display), want) : NULL;
    if (!visual)
        return 2;
    Window               root       = DefaultRootWindow(display);
    XSetWindowAttributes attributes = {0};
    attributes.colormap             = XCreateColormap(display, root, visual->visual, AllocNone);
    Window window = XCreateWindow(display, root, 0, 0, 64, 64, 0, visual->depth, InputOutput, visual->visual, CWColormap, &attributes);
    XMapWindow(display, window);
    glXMakeCurrent(display, window, glXCreateContext(display, visual, NULL, True));
    proc = (void* (*) (const GLubyte*) ) glXGetProcAddressARB;
    glDrawBuffer(GL_BACK), glReadBuffer(GL_BACK);

    // one number, whole or not, or a list of one
    for (int kind = 0; kind < 4; kind++)
    {
        makeTexture();
        const int filter = GL_LINEAR_MIPMAP_LINEAR;
        const float filterF = filter;
        if (ownBias != 0)
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, ownBias);
        if (kind == 0)
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        else if (kind == 1)
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filterF);
        else if (kind == 2)
            glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &filter);
        else
            glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &filterF);
        if (ownAnisotropy != 0)
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, ownAnisotropy);
        const char* names[] = {"texture", "texturef", "textureiv", "texturefv"};
        report(names[kind]);
    }
    // pixel art, and a texture without its mipmaps: as they are
    makeTexture();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    report("nearest");
    makeTexture();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    report("plain");

    // a sampler object, which goes before the texture's own
    makeTexture();
    LOAD(PFNGLGENSAMPLERSPROC, glGenSamplers);
    LOAD(PFNGLBINDSAMPLERPROC, glBindSampler);
    LOAD(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri);
    LOAD(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf);
    if (glGenSamplers_ && glBindSampler_ && glSamplerParameteri_ && glSamplerParameterf_)
    {
        GLuint sampler;
        glGenSamplers_(1, &sampler);
        glSamplerParameteri_(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        if (ownBias != 0)
            glSamplerParameterf_(sampler, GL_TEXTURE_LOD_BIAS, ownBias);
        if (ownAnisotropy != 0)
            glSamplerParameterf_(sampler, GL_TEXTURE_MAX_ANISOTROPY, ownAnisotropy);
        glBindSampler_(0, sampler);
        report("sampler");
        glBindSampler_(0, 0);
    }
    // without binding it
    LOAD(PFNGLTEXTUREPARAMETERIPROC, glTextureParameteri);
    if (glTextureParameteri_)
    {
        GLuint texture = makeTexture();
        glTextureParameteri_(texture, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        report("direct");
    }
    LOAD(PFNGLTEXTUREPARAMETERIEXTPROC, glTextureParameteriEXT);
    if (glTextureParameteriEXT_ && strstr((const char*) glGetString(GL_EXTENSIONS), "GL_EXT_direct_state_access"))
    {
        GLuint texture = makeTexture();
        glTextureParameteriEXT_(texture, GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        report("directext");
    }
    return 0;
}
