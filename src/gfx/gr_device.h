#ifndef GR_DEVICE_H
#define GR_DEVICE_H

/* A Direct3D 11 device on a chosen card (by LUID), with WARP as the last resort. */

#include "base/gr_base.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3d11_3.h>

typedef struct GrDevice {
    ID3D11Device*        dev;
    ID3D11DeviceContext* ctx;
    IDXGIFactory2*       factory;   /* the one of the device's adapter: swap chains must come from it */
    LUID                 luid;
    D3D_FEATURE_LEVEL    level;
    bool                 warp;
    ID3D11Fence*         fence;     /* NULL where the driver has none (Windows 10 1703+, WDDM 2.2) */
    ID3D11DeviceContext4* ctx4;
    UINT64               fence_value;
    /* Pacing the card for all windows together: frames whose work it has not finished yet */
    UINT64               submitted;      /* the fence value after the last frame sent */
    HANDLE               caught_up;      /* auto-reset, set when the card is back within reach */
    PTP_WAIT             caught_wait;
    bool                 waiting;
    HWND                 notify_hwnd;    /* told with notify_msg when the card has caught up */
    UINT                 notify_msg;
    wchar_t              name[128];
} GrDevice;

bool gr_device_create(GrDevice* d, const LUID* luid);    /* luid NULL: Windows' default card */
void gr_device_destroy(GrDevice* d);
bool gr_device_lost(const GrDevice* d);                  /* removed, reset or its driver was updated */
/* event is set when the card has finished everything sent until now. False: no fence (event not set). */
bool gr_device_signal_when_done(GrDevice* d, HANDLE event);

/* No window may send work while the card still has more than a couple of frames of it to do: past that
   the driver stops the sending thread inside Present until it catches up (with another program or the
   compositor loading the card, for tens of milliseconds per window). Instead the frame waits, without
   the thread waiting: gr_device_behind says so, and the window that owns notify_hwnd gets notify_msg
   when the card has caught up. Without a fence (old drivers) nothing is ever behind. */
void gr_device_set_notify(GrDevice* d, HWND hwnd, UINT msg);
void gr_device_frame_sent(GrDevice* d);        /* after each window's present */
bool gr_device_behind(GrDevice* d);            /* true: don't draw now (notify_msg will come) */

#endif
