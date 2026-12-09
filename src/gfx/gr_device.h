#ifndef GR_DEVICE_H
#define GR_DEVICE_H

/* A Direct3D 11 device on a chosen card (by LUID), with WARP as the last resort. */

#include "base/gr_base.h"
#include <d3d11.h>
#include <dxgi1_2.h>

typedef struct GrDevice {
    ID3D11Device*        dev;
    ID3D11DeviceContext* ctx;
    IDXGIFactory2*       factory;   /* the one of the device's adapter: swap chains must come from it */
    LUID                 luid;
    D3D_FEATURE_LEVEL    level;
    bool                 warp;
    wchar_t              name[128];
} GrDevice;

bool gr_device_create(GrDevice* d, const LUID* luid);    /* luid NULL: Windows' default card */
void gr_device_destroy(GrDevice* d);
bool gr_device_lost(const GrDevice* d);                  /* removed, reset or its driver was updated */

#endif
