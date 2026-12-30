#pragma once

// The structures of the X11 extension libraries that games ask for their screens and the mouse (libXrandr, libXinerama,
// libXxf86vm, libXi), as they have been since these libraries exist: building vkPost doesn't need their headers.
// tests/x11_types_test.cpp compares them with the real ones, where those are installed.

#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace vkPost::gl::x11types
{
    // <X11/extensions/Xrandr.h>
    struct ModeInfo
    {
        XID           id;
        unsigned int  width, height;
        unsigned long dotClock;
        unsigned int  hSyncStart, hSyncEnd, hTotal, hSkew, vSyncStart, vSyncEnd, vTotal;
        char*         name;
        unsigned int  nameLength;
        unsigned long modeFlags;
    };
    struct ScreenResources
    {
        Time      timestamp, configTimestamp;
        int       ncrtc;
        XID*      crtcs;
        int       noutput;
        XID*      outputs;
        int       nmode;
        ModeInfo* modes;
    };
    struct OutputInfo
    {
        Time           timestamp;
        XID            crtc;
        char*          name;
        int            nameLen;
        unsigned long  mm_width, mm_height;
        unsigned short connection, subpixel_order;
        int            ncrtc;
        XID*           crtcs;
        int            nclone;
        XID*           clones;
        int            nmode, npreferred;
        XID*           modes;
    };
    struct CrtcInfo
    {
        Time           timestamp;
        int            x, y;
        unsigned int   width, height;
        XID            mode;
        unsigned short rotation;
        int            noutput;
        XID*           outputs;
        unsigned short rotations;
        int            npossible;
        XID*           possible;
    };
    struct MonitorInfo
    {
        Atom name;
        Bool primary, automatic;
        int  noutput;
        int  x, y, width, height, mwidth, mheight;
        XID* outputs;
    };
    struct ScreenSize
    {
        int width, height, mwidth, mheight;
    };
    struct ScreenChangeEvent
    {
        int            type;
        unsigned long  serial;
        Bool           send_event;
        Display*       display;
        Window         window, root;
        Time           timestamp, config_timestamp;
        unsigned short size_index, subpixel_order, rotation;
        int            width, height, mwidth, mheight;
    };
    struct CrtcChangeEvent
    {
        int            type;
        unsigned long  serial;
        Bool           send_event;
        Display*       display;
        Window         window;
        int            subtype;
        XID            crtc, mode;
        unsigned short rotation;
        int            x, y;
        unsigned int   width, height;
    };

    // <X11/extensions/Xinerama.h>
    struct XineramaScreen
    {
        int   screen_number;
        short x_org, y_org, width, height;
    };

    // <X11/extensions/xf86vmode.h>
    struct VidModeInfo
    {
        unsigned int   dotclock;
        unsigned short hdisplay, hsyncstart, hsyncend, htotal, hskew, vdisplay, vsyncstart, vsyncend, vtotal;
        unsigned int   flags;
        int            privsize;
        int*           privateData;
    };
    struct VidModeLine
    {
        unsigned short hdisplay, hsyncstart, hsyncend, htotal, hskew, vdisplay, vsyncstart, vsyncend, vtotal;
        unsigned int   flags;
        int            privsize;
        int*           privateData;
    };

    // <X11/extensions/XInput2.h>: the beginning of the events of keys, buttons, movements and touches, and of the ones of the
    // mouse that comes into a window or leaves it, which is the same
    struct DeviceEvent
    {
        int           type;
        unsigned long serial;
        Bool          send_event;
        Display*      display;
        int           extension, evtype;
        Time          time;
        int           deviceid, sourceid, detail;
        Window        root, event, child;
        double        root_x, root_y, event_x, event_y;
    };
    struct BarrierEvent
    {
        int           type;
        unsigned long serial;
        Bool          send_event;
        Display*      display;
        int           extension, evtype;
        Time          time;
        int           deviceid, sourceid;
        Window        event, root;
        double        root_x, root_y, dx, dy;
    };
    constexpr int xiKeyPress = 2, xiLeave = 8, xiTouchBegin = 18, xiTouchEnd = 20, xiBarrierHit = 25, xiBarrierLeave = 26;
} // namespace vkPost::gl::x11types
