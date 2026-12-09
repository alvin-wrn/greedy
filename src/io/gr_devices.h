#ifndef GR_DEVICES_H
#define GR_DEVICES_H

/* Everything Greedy can take a signal from or send one to, found and followed in real time, without any
   UI: what is found goes into the resource registry (base/gr_res), which views list.

   One thread of its own, woken only by the system, with no polling:
   - Audio inputs, outputs and their loopbacks: the endpoint notifications (IMMNotificationClient):
     plugged, unplugged, enabled, disabled, a new default, a renamed device.
   - What each application plays: the audio session notifications of every output (a session created)
     and the events of each session (it ended, it changed state).
   - ASIO drivers, every one installed and not only Greedy's: both registry views (64 and 32-bit) are
     watched, so installing or removing a driver shows at once.
   - Screens: WM_DISPLAYCHANGE. Windows that can be captured: window events (shown, hidden, destroyed,
     renamed, cloaked) from the whole desktop. Cameras: device interface arrival and removal.
     Drives: volume arrival and removal (for the Media Browser).
   Bursts (a dock with five devices, a browser retitling its window) are gathered for a few tens of
   milliseconds and read once. Each source is read inside its own fault guard: a driver that crashes
   while being asked its name stops that source, not the program. */

#include "base/gr_base.h"

enum {                                       /* GR_EV_DEVICES: a = what changed */
    GR_DEV_AUDIO    = 1 << 0,
    GR_DEV_APPS     = 1 << 1,
    GR_DEV_ASIO     = 1 << 2,
    GR_DEV_DISPLAYS = 1 << 3,
    GR_DEV_WINDOWS  = 1 << 4,
    GR_DEV_CAMERAS  = 1 << 5,
    GR_DEV_DRIVES   = 1 << 6,
    GR_DEV_ALL      = 0x7F,
};

enum {                                       /* GrResInfo.state of an ASIO driver */
    GR_ASIO_64      = 1 << 0,                /* registered for 64-bit programs */
    GR_ASIO_32      = 1 << 1,                /* ... and/or for 32-bit ones */
    GR_ASIO_GREEDY  = 1 << 2,                /* one of Greedy's own buses */
    GR_ASIO_MISSING = 1 << 3,                /* registered, but its DLL isn't there */
};

enum {                                       /* GrResInfo.state of an application's audio */
    GR_APP_PLAYING  = 1 << 0,                /* a session of it is active now */
    GR_APP_NO_CAPTURE = 1 << 1,              /* this Windows can't capture one application (before 20348) */
    GR_APP_BACKGROUND = 1 << 2,              /* no window of it on the taskbar: a tray app, a helper, a service */
};

typedef struct GrDevStats {
    uint32_t syncs[7];                       /* readings per source, in the order of the bits above */
    double   last_ms[7];                     /* how long the last one took */
    int64_t  last_at[7];                     /* gr_now() of the last one */
} GrDevStats;

bool gr_devices_start(void);
void gr_devices_stop(void);
void gr_devices_changed(void);               /* a hint from a window that saw WM_DEVICECHANGE */
void gr_devices_refresh(uint32_t what);      /* read these again now */
void gr_devices_stats(GrDevStats* out);

#endif
