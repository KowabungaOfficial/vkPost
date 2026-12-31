// OpenGL programs made for Linux that use X11 in other ways than SDL and GLFW, for supersampling
// (tests/run-gl-supersampling-tests.sh). A window as large as the screen with the picture of larger_screen_test.c.
//
// usage: vkpost-gl-x11-ways-test <way>
//   plain            one connection for everything
//   two-connections  one connection for the window, another one for OpenGL (Allegro 5)
//   screen           connects to screen -1 first, to count the screens (OpenSceneGraph)
//   xrandr           asks the program xrandr for the size of the screen (LWJGL 2: Minecraft up to 1.12), with a shell
//   xcb              gets the XCB connection of its connection, to talk to the X server itself (Rust's winit)
//   foreign          draws into a window that a connection of XCB's made, which libX11 knows nothing about
//   steer            puts the mouse back to the middle in every frame, and adds up how far it was from it: "turned N"
// Says what it sees ("screen WxH", "window WxH"), draws until it is ended (SIGTERM), "ready" after the first frames.

#define _GNU_SOURCE
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

static void rectangle(int x, int y, int w, int h, float r, float g, float b)
{
    glScissor(x, y, w, h);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

static void draw(int width, int height)
{
    glViewport(0, 0, width, height);
    glEnable(GL_SCISSOR_TEST);
    rectangle(0, 0, width, height, 0.0f, 0.0f, 0.4f);
    rectangle(0, 0, width / 2, height, 0.0f, 0.0f, 0.0f);
    rectangle(width - width / 8, height - height / 8, width / 8, height / 8, 1.0f, 0.0f, 0.0f);
    rectangle(width - width / 8, 0, width / 8, height / 8, 0.0f, 1.0f, 0.0f);
    glDisable(GL_SCISSOR_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, width, 0, height, -1, 1);
    glColor3f(1.0f, 1.0f, 1.0f);
    glBegin(GL_LINES);
    for (int x = 0; x < width / 2; x += 2)
    {
        glVertex2f(x + 0.5f, 0.0f);
        glVertex2f(x + 0.5f, (float) height);
    }
    glEnd();
}

static Window foreignWindow(int width, int height, VisualID visual, Colormap colors)
{
    int                 number     = 0;
    xcb_connection_t*   connection = xcb_connect(NULL, &number);
    const xcb_screen_t* screen     = xcb_setup_roots_iterator(xcb_get_setup(connection)).data;
    const xcb_window_t  window     = xcb_generate_id(connection);
    const uint32_t      values[]   = {0, 1, (uint32_t) colors};
    xcb_create_window(connection, screen->root_depth, window, screen->root, 0, 0, (uint16_t) width, (uint16_t) height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      (xcb_visualid_t) visual, XCB_CW_BORDER_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_COLORMAP, values);
    xcb_map_window(connection, window);
    free(xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), NULL)); // done
    return window;
}

int main(int argc, char** argv)
{
    const char* way = argc > 1 ? argv[1] : "plain";
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!strcmp(way, "screen"))
    {
        char name[256];
        snprintf(name, sizeof(name), "%s.-1", getenv("DISPLAY"));
        Display* counts = XOpenDisplay(name);
        printf("screens: %d\n", counts ? ScreenCount(counts) : -1);
        if (counts)
            XCloseDisplay(counts);
    }
    Display* display = XOpenDisplay(NULL);
    if (!display)
        return 2;
    if (!strcmp(way, "xcb"))
    {
        void* library = dlopen("libX11-xcb.so.1", RTLD_NOW);
        void* (*get)(Display*) = library ? (void* (*) (Display*) ) dlsym(library, "XGetXCBConnection") : NULL;
        if (!get || !get(display))
            return 3;
    }
    int width = DisplayWidth(display, DefaultScreen(display)), height = DisplayHeight(display, DefaultScreen(display));
    if (!strcmp(way, "xrandr"))
    {
        FILE* says = popen("xrandr -q 2>/dev/null | grep '\\*'", "r");
        if (!says || fscanf(says, " %dx%d", &width, &height) != 2)
            return 77;
        pclose(says);
    }
    printf("screen: %dx%d\n", width, height);

    Display*             drawing      = !strcmp(way, "two-connections") ? XOpenDisplay(NULL) : display;
    int                  attributes[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None};
    XVisualInfo*         visual       = glXChooseVisual(drawing, DefaultScreen(drawing), attributes);
    XSetWindowAttributes values       = {0};
    values.colormap                   = XCreateColormap(display, DefaultRootWindow(display), visual->visual, AllocNone);
    values.override_redirect          = True;
    XSync(display, False);
    Window window;
    if (!strcmp(way, "foreign"))
    {
        // it knows the real size of the screen from there, too
        xcb_connection_t* own = xcb_connect(NULL, NULL);
        width                 = xcb_setup_roots_iterator(xcb_get_setup(own)).data->width_in_pixels;
        height                = xcb_setup_roots_iterator(xcb_get_setup(own)).data->height_in_pixels;
        xcb_disconnect(own);
        window = foreignWindow(width, height, visual->visualid, values.colormap);
        XSelectInput(display, window, StructureNotifyMask);
    }
    else
    {
        window = XCreateWindow(display, DefaultRootWindow(display), 0, 0, (unsigned) width, (unsigned) height, 0, visual->depth, InputOutput, visual->visual,
                               CWColormap | CWOverrideRedirect | CWBorderPixel, &values);
        XMapWindow(display, window);
    }
    XSync(display, False);
    GLXContext context = glXCreateContext(drawing, visual, NULL, True);
    if (!context || !glXMakeCurrent(drawing, window, context))
        return 4;
    const int steer = !strcmp(way, "steer");
    int       turned = 0;
    for (int frame = 0;; frame++)
    {
        while (XPending(display))
        {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == ConfigureNotify && event.xconfigure.window == window)
                printf("resized: %dx%d\n", event.xconfigure.width, event.xconfigure.height);
        }
        if (steer)
        {
            Window       root, child;
            int          rootX, rootY, x = width / 2, y = height / 2;
            unsigned int mask;
            if (frame)
                XQueryPointer(display, window, &root, &child, &rootX, &rootY, &x, &y, &mask);
            if (x != width / 2 || y != height / 2)
                printf("turned: %d\n", turned += x - width / 2);
            if (!frame || x != width / 2 || y != height / 2)
                XWarpPointer(display, None, window, 0, 0, 0, 0, width / 2, height / 2);
        }
        draw(width, height);
        glXSwapBuffers(drawing, window);
        if (frame == 12)
        {
            XWindowAttributes is = {0};
            XGetWindowAttributes(display, window, &is);
            printf("window: %dx%d\ngl error: 0x%x\nready\n", is.width, is.height, glGetError());
        }
        usleep(5000);
    }
}
