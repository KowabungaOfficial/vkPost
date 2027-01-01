// Asks the X server about everything that vkPost answers for it with supersampling, in every way that there is: the screen, its
// monitors and resolutions, windows, events, the mouse, pictures, and OpenGL's own questions. On a screen of 1280x720 with
// supersampling = 2 it must print the same as on one that has 2560x1440 (tests/run-gl-supersampling-tests.sh compares them).
#define _GNU_SOURCE
#define GL_GLEXT_PROTOTYPES
#define GLX_GLXEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <GL/glxext.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/Xrandr.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <unistd.h>

static Display* display;
static int      errors;

static int count(Display* d, XErrorEvent* event)
{
    (void) d;
    errors++;
    printf("X error %d of request %d.%d\n", event->error_code, event->request_code, event->minor_code);
    return 0;
}

static void geometry(const char* what, Window window)
{
    Window            root;
    int               x, y;
    unsigned          w, h, border, depth;
    XWindowAttributes a;
    XSync(display, False);
    XGetGeometry(display, window, &root, &x, &y, &w, &h, &border, &depth);
    printf("%s: geometry %d %d %u %u\n", what, x, y, w, h);
    XGetWindowAttributes(display, window, &a);
    printf("%s: attributes %d %d %d %d\n", what, a.x, a.y, a.width, a.height);
}

static void configured(const char* what, const XEvent* event)
{
    if (event->type == ConfigureNotify)
        printf("%s: ConfigureNotify %d %d %d %d\n", what, event->xconfigure.x, event->xconfigure.y, event->xconfigure.width, event->xconfigure.height);
    else
        printf("%s: event %d\n", what, event->type);
}

static Bool isConfigure(Display* d, XEvent* event, XPointer argument)
{
    (void) d;
    // (the game's function gets the game's numbers, too)
    if (event->type == ConfigureNotify)
        printf("the function sees %d %d\n", event->xconfigure.width, event->xconfigure.height);
    return event->type == ConfigureNotify && event->xconfigure.window == *(Window*) argument;
}

static void drain(void)
{
    XEvent event;
    XSync(display, False);
    while (XPending(display))
        XNextEvent(display, &event);
}

static void mouse(const char* what, Window window)
{
    Window   root, child;
    int      rootX, rootY, x, y;
    unsigned mask;
    XSync(display, False);
    XQueryPointer(display, window, &root, &child, &rootX, &rootY, &x, &y, &mask);
    printf("%s: pointer %d %d %d %d\n", what, rootX, rootY, x, y);
    double        rx, ry, wx, wy;
    XIButtonState buttons;
    XIModifierState modifiers;
    XIGroupState  group;
    int           device = 2;
    XIGetClientPointer(display, None, &device);
    if (XIQueryPointer(display, device, window, &root, &child, &rx, &ry, &wx, &wy, &buttons, &modifiers, &group))
        printf("%s: XInput pointer %.0f %.0f %.0f %.0f\n", what, rx, ry, wx, wy);
    free(buttons.mask);
}

static void sizeHints(const char* what, Window window)
{
    XSizeHints hints = {0};
    long       given = 0;
    XSync(display, False);
    if (XGetWMNormalHints(display, window, &hints, &given))
        printf("%s: hints %d %d %d %d %d %d\n", what, hints.min_width, hints.min_height, hints.max_width, hints.max_height, hints.base_width, hints.base_height);
}

static unsigned long color(XImage* image, int x, int y)
{
    return image ? XGetPixel(image, x, y) & 0xffffff : 0;
}

int main(void)
{
    display = XOpenDisplay(NULL);
    if (!display)
        return 2;
    XSetErrorHandler(count);
    const int    screen = DefaultScreen(display);
    const Window root   = RootWindow(display, screen);
    const int    W = DisplayWidth(display, screen), H = DisplayHeight(display, screen);
    printf("screen %d %d, %d %d, %d %d\n", W, H, XDisplayWidth(display, screen), XDisplayHeight(display, screen), XWidthOfScreen(DefaultScreenOfDisplay(display)),
           XHeightOfScreen(DefaultScreenOfDisplay(display)));
    geometry("root", root);

    // ---- RandR: today's and the one of 2001
    for (int current = 0; current < 2; current++)
    {
        XRRScreenResources* r = current ? XRRGetScreenResourcesCurrent(display, root) : XRRGetScreenResources(display, root);
        for (int i = 0; i < r->ncrtc; i++)
        {
            XRRCrtcInfo* crtc = XRRGetCrtcInfo(display, r, r->crtcs[i]);
            if (crtc->mode != None)
            {
                printf("crtc: %d %d %u %u\n", crtc->x, crtc->y, crtc->width, crtc->height);
                for (int m = 0; m < r->nmode; m++)
                    if (r->modes[m].id == crtc->mode)
                        printf("its mode: %u %u %s\n", r->modes[m].width, r->modes[m].height, r->modes[m].name);
            }
            XRRFreeCrtcInfo(crtc);
        }
        for (int i = 0; i < r->noutput; i++)
        {
            XRROutputInfo* output = XRRGetOutputInfo(display, r, r->outputs[i]);
            printf("output %s: connected %d\n", output->name, output->connection == RR_Connected);
            XRRFreeOutputInfo(output);
        }
        XRRFreeScreenResources(r);
    }
    int             n        = 0;
    XRRMonitorInfo* monitors = XRRGetMonitors(display, root, True, &n);
    for (int i = 0; i < n; i++)
        printf("monitor: %d %d %d %d\n", monitors[i].x, monitors[i].y, monitors[i].width, monitors[i].height);
    XRRFreeMonitors(monitors);
    int minW, minH, maxW, maxH;
    XRRGetScreenSizeRange(display, root, &minW, &minH, &maxW, &maxH);
    printf("the screen can have its size: %d\n", minW <= W && W <= maxW && minH <= H && H <= maxH);
    Rotation                rotation;
    XRRScreenConfiguration* old   = XRRGetScreenInfo(display, root);
    const int               is    = XRRConfigCurrentConfiguration(old, &rotation);
    XRRScreenSize*          sizes = XRRConfigSizes(old, &n);
    printf("RandR 1.0: size %d %d\n", is < n ? sizes[is].width : 0, is < n ? sizes[is].height : 0);
    printf("set to itself: %d\n", XRRSetScreenConfig(display, old, root, is, rotation, CurrentTime));
    XRRFreeScreenConfigInfo(old);
    sizes = XRRSizes(display, screen, &n);
    printf("XRRSizes: %d %d\n", is < n ? sizes[is].width : 0, is < n ? sizes[is].height : 0);
    XineramaScreenInfo* heads = XineramaQueryScreens(display, &n);
    for (int i = 0; i < n; i++)
        printf("Xinerama: %d %d %d %d\n", heads[i].x_org, heads[i].y_org, heads[i].width, heads[i].height);
    if (heads)
        XFree(heads);

    // ---- a window over the whole screen and one in it
    int                  wanted[] = {GLX_RENDER_TYPE, GLX_RGBA_BIT, GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT | GLX_PBUFFER_BIT, GLX_DOUBLEBUFFER, True, GLX_RED_SIZE, 8, GLX_DEPTH_SIZE, 1, None};
    GLXFBConfig*         configs  = glXChooseFBConfig(display, screen, wanted, &n);
    XVisualInfo*         visual   = glXGetVisualFromFBConfig(display, configs[0]);
    XSetWindowAttributes set      = {0};
    set.colormap                  = XCreateColormap(display, root, visual->visual, AllocNone);
    set.event_mask                = StructureNotifyMask | PointerMotionMask | ButtonPressMask | SubstructureNotifyMask;
    const Window window = XCreateWindow(display, root, 0, 0, W, H, 0, visual->depth, InputOutput, visual->visual, CWColormap | CWEventMask, &set);
    XMapWindow(display, window);
    GLXContext context = glXCreateNewContext(display, configs[0], GLX_RGBA_TYPE, NULL, True);
    glXMakeCurrent(display, window, context);
    int viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    printf("viewport %d %d %d %d\n", viewport[0], viewport[1], viewport[2], viewport[3]);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glXSwapBuffers(display, window);
    geometry("window", window);

    const Window child = XCreateSimpleWindow(display, window, 400, 300, 640, 480, 0, 0, 0x00ff00);
    const Window other = XCreateSimpleWindow(display, window, 1600, 200, 800, 1000, 0, 0, 0x0000ff);
    XSelectInput(display, child, StructureNotifyMask | PointerMotionMask);
    XMapWindow(display, child);
    XMapWindow(display, other);
    geometry("child", child);
    int    x, y;
    Window in;
    XTranslateCoordinates(display, child, root, 10, 20, &x, &y, &in);
    printf("10 20 of the child is %d %d of the screen\n", x, y);
    XTranslateCoordinates(display, root, child, 1000, 800, &x, &y, &in);
    printf("1000 800 of the screen is %d %d of the child\n", x, y);
    drain();

    // ---- every way to change it, and every way to hear of it
    XEvent event;
    XMoveWindow(display, child, 200, 100);
    geometry("moved", child);
    XNextEvent(display, &event);
    configured("XNextEvent", &event);
    drain();
    XResizeWindow(display, child, 800, 600);
    geometry("resized", child);
    XPeekEvent(display, &event);
    configured("XPeekEvent", &event);
    XWindowEvent(display, child, StructureNotifyMask, &event);
    configured("XWindowEvent", &event);
    drain();
    XMoveResizeWindow(display, child, 100, 80, 640, 400);
    geometry("moved and resized", child);
    XMaskEvent(display, StructureNotifyMask, &event);
    configured("XMaskEvent", &event);
    drain();
    XWindowChanges changes = {0};
    changes.x              = 60;
    changes.width          = 720;
    changes.height         = 360;
    XConfigureWindow(display, child, CWX | CWWidth | CWHeight, &changes);
    geometry("configured", child);
    printf("XCheckTypedWindowEvent: %d\n", XCheckTypedWindowEvent(display, child, ConfigureNotify, &event));
    configured("XCheckTypedWindowEvent", &event);
    XPutBackEvent(display, &event);
    printf("XCheckTypedEvent: %d\n", XCheckTypedEvent(display, ConfigureNotify, &event));
    configured("XCheckTypedEvent after XPutBackEvent", &event);
    drain();
    changes.width  = 400;
    changes.height = 200;
    XReconfigureWMWindow(display, child, screen, CWWidth | CWHeight, &changes);
    geometry("reconfigured", child);
    printf("XCheckWindowEvent: %d\n", XCheckWindowEvent(display, child, StructureNotifyMask, &event));
    configured("XCheckWindowEvent", &event);
    drain();
    XResizeWindow(display, child, 640, 480);
    XSync(display, False);
    Window argument = child;
    XPeekIfEvent(display, &event, isConfigure, (XPointer) &argument);
    configured("XPeekIfEvent", &event);
    XIfEvent(display, &event, isConfigure, (XPointer) &argument);
    configured("XIfEvent", &event);
    XResizeWindow(display, child, 600, 480);
    XSync(display, False);
    printf("XCheckIfEvent: %d\n", XCheckIfEvent(display, &event, isConfigure, (XPointer) &argument));
    configured("XCheckIfEvent", &event);
    XReparentWindow(display, child, other, 50, 60);
    geometry("in another window", child);
    XTranslateCoordinates(display, child, root, 0, 0, &x, &y, &in);
    printf("it's at %d %d of the screen\n", x, y);
    XReparentWindow(display, child, window, 400, 300);
    drain();

    // ---- an event that the game sends
    XEvent sent         = {0};
    sent.type           = ButtonPress;
    sent.xbutton.window = window;
    sent.xbutton.root   = root;
    sent.xbutton.x = sent.xbutton.x_root = 1234;
    sent.xbutton.y = sent.xbutton.y_root = 678;
    sent.xbutton.button                  = 1;
    XSendEvent(display, window, False, ButtonPressMask, &sent);
    XSync(display, False);
    if (XCheckMaskEvent(display, ButtonPressMask, &event))
        printf("sent and back: %d %d %d %d\n", event.xbutton.x, event.xbutton.y, event.xbutton.x_root, event.xbutton.y_root);
    drain();

    // ---- the mouse
    int           opcode = 0, firstEvent, firstError, major = 2, minor = 2;
    const int     xinput = XQueryExtension(display, "XInputExtension", &opcode, &firstEvent, &firstError) && XIQueryVersion(display, &major, &minor) == Success;
    XWarpPointer(display, None, root, 0, 0, 0, 0, 1000, 700);
    mouse("warped over the screen", root);
    mouse("warped over the screen", window);
    mouse("warped over the screen", child);
    drain();
    XWarpPointer(display, None, window, 0, 0, 0, 0, 1500, 1200);
    mouse("warped in the window", window);
    if (XCheckMaskEvent(display, PointerMotionMask, &event))
        printf("MotionNotify: %d %d %d %d\n", event.xmotion.x, event.xmotion.y, event.xmotion.x_root, event.xmotion.y_root);
    drain();
    XWarpPointer(display, None, None, 0, 0, 0, 0, -100, 40);
    mouse("moved by it", window);
    XWarpPointer(display, window, window, 1300, 1100, 300, 300, 800, 600);
    mouse("from there", window);
    XWarpPointer(display, window, window, 0, 0, 20, 20, 10, 10);
    mouse("not from there", window);
    drain();
    if (xinput)
    {
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
        XIEventMask   mask                          = {XIAllMasterDevices, sizeof(bits), bits};
        XISetMask(bits, XI_Motion);
        XISelectEvents(display, window, &mask, 1);
        int device = 2;
        XIGetClientPointer(display, None, &device);
        XIWarpPointer(display, device, None, window, 0, 0, 0, 0, 2000, 1000);
        XSync(display, False);
        for (int i = 0; i < 50 && XPending(display); i++)
        {
            XNextEvent(display, &event);
            if (event.type == GenericEvent && event.xcookie.extension == opcode && XGetEventData(display, &event.xcookie))
            {
                const XIDeviceEvent* motion = event.xcookie.data;
                if (event.xcookie.evtype == XI_Motion)
                    printf("XI_Motion: %.0f %.0f %.0f %.0f\n", motion->event_x, motion->event_y, motion->root_x, motion->root_y);
                XFreeEventData(display, &event.xcookie);
            }
        }
        mouse("XIWarpPointer", window);
    }
    const PointerBarrier barrier = XFixesCreatePointerBarrier(display, root, 300, 0, 300, 400, 0, 0, NULL);
    XSync(display, False);
    printf("a barrier: %d\n", barrier != None);
    XFixesDestroyPointerBarrier(display, barrier);

    // ---- the sizes that a window can have
    XSizeHints hints = {0};
    hints.flags      = PMinSize | PMaxSize | PBaseSize;
    hints.min_width  = 320;
    hints.min_height = 200;
    hints.max_width  = W;
    hints.max_height = H;
    hints.base_width = hints.base_height = 100;
    XSetWMNormalHints(display, window, &hints);
    sizeHints("XSetWMNormalHints", window);
    hints.min_width = 400;
    XSetWMSizeHints(display, window, &hints, XA_WM_NORMAL_HINTS);
    sizeHints("XSetWMSizeHints", window);
    hints.min_width = 420;
    XSetNormalHints(display, window, &hints);
    sizeHints("XSetNormalHints", window);
    hints.min_width = 440;
    XSetWMProperties(display, window, NULL, NULL, NULL, 0, &hints, NULL, NULL);
    sizeHints("XSetWMProperties", window);
    hints.min_width = 460;
    Xutf8SetWMProperties(display, window, "name", "icon", NULL, 0, &hints, NULL, NULL);
    sizeHints("Xutf8SetWMProperties", window);
    hints.min_width = 480;
    XmbSetWMProperties(display, window, "name", "icon", NULL, 0, &hints, NULL, NULL);
    sizeHints("XmbSetWMProperties", window);
    hints.min_width = 500;
    XSetStandardProperties(display, window, "name", "icon", None, NULL, 0, &hints);
    sizeHints("XSetStandardProperties", window);
    printf("the game's own hints: %d %d %d %d\n", hints.min_width, hints.min_height, hints.max_width, hints.max_height); // (not changed)

    // ---- pictures
    XUnmapWindow(display, child);
    XUnmapWindow(display, other);
    XSync(display, False);
    glEnable(GL_SCISSOR_TEST);
    for (int i = 0; i < 2; i++)
    {
        glScissor(0, 0, W, H);
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glScissor(W / 2, 0, W / 2, H); // the right half is blue
        glClearColor(0, 0, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glXSwapBuffers(display, window);
    }
    glFinish();
    XSync(display, False);
    XImage* image = XGetImage(display, window, W / 2 - 100, 100, 200, 100, AllPlanes, ZPixmap);
    printf("XGetImage: %d %d, %06lx %06lx\n", image ? image->width : 0, image ? image->height : 0, color(image, 50, 50), color(image, 150, 50));
    if (image)
    {
        XGetSubImage(display, window, W / 2, 100, 100, 100, AllPlanes, ZPixmap, image, 0, 0);
        printf("XGetSubImage: %06lx %06lx\n", color(image, 50, 50), color(image, 150, 50));
        XDestroyImage(image);
    }
    if (XShmQueryExtension(display))
    {
        XShmSegmentInfo segment = {0};
        XImage*         shared  = XShmCreateImage(display, visual->visual, visual->depth, ZPixmap, NULL, &segment, 200, 100);
        segment.shmid           = shmget(IPC_PRIVATE, (size_t) shared->bytes_per_line * shared->height, IPC_CREAT | 0600);
        segment.shmaddr = shared->data = shmat(segment.shmid, NULL, 0);
        XShmAttach(display, &segment);
        XSync(display, False);
        shmctl(segment.shmid, IPC_RMID, NULL);
        printf("XShmGetImage: %d", XShmGetImage(display, window, shared, W / 2 - 100, 300, AllPlanes));
        printf(" %06lx %06lx\n", color(shared, 50, 50), color(shared, 150, 50));
        XShmDetach(display, &segment);
        shared->data = NULL;
        XDestroyImage(shared);
        shmdt(segment.shmaddr);
    }

    // ---- OpenGL with a GLXWindow, and its other functions
    const GLXWindow glxWindow = glXCreateWindow(display, configs[0], window, NULL);
    printf("glXMakeContextCurrent: %d\n", glXMakeContextCurrent(display, glxWindow, glxWindow, context));
    printf("current: %d, to read: %d\n", glXGetCurrentDrawable() == glxWindow, glXGetCurrentReadDrawable() == glxWindow);
    unsigned w = 0, h = 0;
    glXQueryDrawable(display, glxWindow, GLX_WIDTH, &w);
    glXQueryDrawable(display, glxWindow, GLX_HEIGHT, &h);
    printf("glXQueryDrawable: %u %u\n", w, h);
#define GLX_FUNCTION(type, name) type name##_ = (type) glXGetProcAddress((const GLubyte*) #name)
    GLX_FUNCTION(PFNGLXSWAPINTERVALMESAPROC, glXSwapIntervalMESA);
    GLX_FUNCTION(PFNGLXGETSWAPINTERVALMESAPROC, glXGetSwapIntervalMESA);
    GLX_FUNCTION(PFNGLXSWAPINTERVALEXTPROC, glXSwapIntervalEXT);
    GLX_FUNCTION(PFNGLXSWAPINTERVALSGIPROC, glXSwapIntervalSGI);
    const char* extensions = glXQueryExtensionsString(display, screen);
    if (strstr(extensions, "GLX_MESA_swap_control"))
    {
        printf("glXSwapIntervalMESA: %d", glXSwapIntervalMESA_(2));
        printf(", then %d\n", glXGetSwapIntervalMESA_());
        glXSwapIntervalMESA_(0);
    }
    if (strstr(extensions, "GLX_EXT_swap_control"))
    {
        unsigned interval = 99;
        glXSwapIntervalEXT_(display, glxWindow, 1);
        glXQueryDrawable(display, glxWindow, GLX_SWAP_INTERVAL_EXT, &interval);
        printf("glXSwapIntervalEXT: %u\n", interval);
        glXSwapIntervalEXT_(display, glxWindow, 0);
    }
    if (strstr(extensions, "GLX_SGI_swap_control"))
        printf("glXSwapIntervalSGI: %d\n", glXSwapIntervalSGI_(1));
    if (strstr(extensions, "GLX_OML_sync_control"))
    {
        GLX_FUNCTION(PFNGLXGETSYNCVALUESOMLPROC, glXGetSyncValuesOML);
        GLX_FUNCTION(PFNGLXSWAPBUFFERSMSCOMLPROC, glXSwapBuffersMscOML);
        GLX_FUNCTION(PFNGLXWAITFORSBCOMLPROC, glXWaitForSbcOML);
        GLX_FUNCTION(PFNGLXGETMSCRATEOMLPROC, glXGetMscRateOML);
        int64_t ust = 0, msc = 0, sbc = 0;
        int32_t over = 0, under = 0;
        printf("glXGetSyncValuesOML: %d\n", glXGetSyncValuesOML_(display, glxWindow, &ust, &msc, &sbc));
        printf("glXSwapBuffersMscOML: %d\n", glXSwapBuffersMscOML_(display, glxWindow, 0, 0, 0) >= 0);
        printf("glXWaitForSbcOML: %d\n", glXWaitForSbcOML_(display, glxWindow, 0, &ust, &msc, &sbc));
        glXGetMscRateOML_(display, glxWindow, &over, &under);
    }
    // what was drawn is what's read, from the back buffer and, after the swap, from the front one
    glViewport(0, 0, W, H);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(W - 10, H - 10, 10, 10);
    glClearColor(1, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    unsigned char pixel[4];
    for (int i = 0; i < 2; i++)
    {
        glReadBuffer(i ? GL_FRONT : GL_BACK);
        glReadPixels(W - 5, H - 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        if (!i) // (not every driver has the front buffer)
            printf("back: %d %d %d", pixel[0], pixel[1], pixel[2]);
        glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        if (!i)
            printf(", %d %d %d\n", pixel[0], pixel[1], pixel[2]);
        glReadBuffer(GL_BACK);
        if (!i)
            glXSwapBuffers(display, glxWindow);
    }
    printf("OpenGL error: %x\n", glGetError());
    glXMakeContextCurrent(display, None, None, NULL);
    glXDestroyWindow(display, glxWindow);
    printf("the window again: %d\n", glXMakeCurrent(display, window, context));
    glClear(GL_COLOR_BUFFER_BIT);
    glXSwapBuffers(display, window);
    printf("OpenGL error: %x\n", glGetError());

    glXMakeCurrent(display, None, NULL);
    glXDestroyContext(display, context);
    XDestroyWindow(display, window);
    XSync(display, False);
    printf("X errors: %d\n", errors);
    XCloseDisplay(display);
    return 0;
}
