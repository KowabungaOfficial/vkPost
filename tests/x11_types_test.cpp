// src/gl/x11_types.hpp has copies of the structures of X11's extension libraries: compared with the real ones here, where the
// headers of these libraries are installed. It only has to compile.

#include "../src/gl/x11_types.hpp"

#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/xf86vmode.h>

#include <cstddef>

using namespace vkPost::gl::x11types;

#define SAME(own, real, member) \
    static_assert(offsetof(own, member) == offsetof(real, member) && sizeof(own::member) == sizeof(real::member), #own "." #member)

SAME(ModeInfo, XRRModeInfo, id);
SAME(ModeInfo, XRRModeInfo, width);
SAME(ModeInfo, XRRModeInfo, height);
SAME(ModeInfo, XRRModeInfo, name);
SAME(ModeInfo, XRRModeInfo, nameLength);
static_assert(sizeof(ModeInfo) == sizeof(XRRModeInfo), "ModeInfo");
SAME(ScreenResources, XRRScreenResources, nmode);
SAME(ScreenResources, XRRScreenResources, modes);
SAME(OutputInfo, XRROutputInfo, crtc);
SAME(OutputInfo, XRROutputInfo, nmode);
SAME(OutputInfo, XRROutputInfo, npreferred);
SAME(OutputInfo, XRROutputInfo, modes);
SAME(CrtcInfo, XRRCrtcInfo, x);
SAME(CrtcInfo, XRRCrtcInfo, y);
SAME(CrtcInfo, XRRCrtcInfo, width);
SAME(CrtcInfo, XRRCrtcInfo, height);
SAME(CrtcInfo, XRRCrtcInfo, mode);
SAME(MonitorInfo, XRRMonitorInfo, x);
SAME(MonitorInfo, XRRMonitorInfo, y);
SAME(MonitorInfo, XRRMonitorInfo, width);
SAME(MonitorInfo, XRRMonitorInfo, height);
static_assert(sizeof(MonitorInfo) == sizeof(XRRMonitorInfo), "MonitorInfo");
SAME(ScreenSize, XRRScreenSize, width);
SAME(ScreenSize, XRRScreenSize, height);
static_assert(sizeof(ScreenSize) == sizeof(XRRScreenSize), "ScreenSize");
SAME(ScreenChangeEvent, XRRScreenChangeNotifyEvent, width);
SAME(ScreenChangeEvent, XRRScreenChangeNotifyEvent, height);
SAME(CrtcChangeEvent, XRRCrtcChangeNotifyEvent, subtype);
SAME(CrtcChangeEvent, XRRCrtcChangeNotifyEvent, x);
SAME(CrtcChangeEvent, XRRCrtcChangeNotifyEvent, y);
SAME(CrtcChangeEvent, XRRCrtcChangeNotifyEvent, width);
SAME(CrtcChangeEvent, XRRCrtcChangeNotifyEvent, height);

SAME(XineramaScreen, XineramaScreenInfo, x_org);
SAME(XineramaScreen, XineramaScreenInfo, y_org);
SAME(XineramaScreen, XineramaScreenInfo, width);
SAME(XineramaScreen, XineramaScreenInfo, height);
static_assert(sizeof(XineramaScreen) == sizeof(XineramaScreenInfo), "XineramaScreen");

SAME(VidModeInfo, XF86VidModeModeInfo, hdisplay);
SAME(VidModeInfo, XF86VidModeModeInfo, vdisplay);
static_assert(sizeof(VidModeInfo) == sizeof(XF86VidModeModeInfo), "VidModeInfo");
SAME(VidModeLine, XF86VidModeModeLine, hdisplay);
SAME(VidModeLine, XF86VidModeModeLine, vdisplay);
static_assert(sizeof(VidModeLine) == sizeof(XF86VidModeModeLine), "VidModeLine");

SAME(DeviceEvent, XIDeviceEvent, event);
SAME(DeviceEvent, XIDeviceEvent, root);
SAME(DeviceEvent, XIDeviceEvent, root_x);
SAME(DeviceEvent, XIDeviceEvent, root_y);
SAME(DeviceEvent, XIDeviceEvent, event_x);
SAME(DeviceEvent, XIDeviceEvent, event_y);
SAME(DeviceEvent, XIEnterEvent, event);
SAME(DeviceEvent, XIEnterEvent, root_x);
SAME(DeviceEvent, XIEnterEvent, event_y);
SAME(BarrierEvent, XIBarrierEvent, root);
SAME(BarrierEvent, XIBarrierEvent, root_x);
SAME(BarrierEvent, XIBarrierEvent, root_y);
static_assert(xiKeyPress == XI_KeyPress && xiLeave == XI_Leave && xiLeave + 2 == XI_FocusOut && xiTouchBegin == XI_TouchBegin && xiTouchEnd == XI_TouchEnd
                  && xiBarrierHit == XI_BarrierHit && xiBarrierLeave == XI_BarrierLeave,
              "XInput 2's event numbers");

int main()
{
    return 0;
}
