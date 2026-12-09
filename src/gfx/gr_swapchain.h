#ifndef GR_SWAPCHAIN_H
#define GR_SWAPCHAIN_H

/* A window's swap chain: flip model (the compositor takes the buffer as it is, no copy), one frame of
   latency with a waitable object, no stretching while the window is resized, and dirty rectangles so
   the compositor only recomposes what changed. */

#include "gfx/gr_device.h"
#include <dxgi1_3.h>

typedef struct GrSwap {
    IDXGISwapChain2*        sc;
    ID3D11Texture2D*        back;        /* the buffer the next frame goes into */
    HANDLE                  waitable;    /* signalled when a new frame can start without queueing */
    int                     w, h;
    bool                    occluded;    /* nothing of it can be seen */
} GrSwap;

bool    gr_swap_create(GrSwap* s, GrDevice* d, HWND hwnd, int w, int h);
bool    gr_swap_resize(GrSwap* s, GrDevice* d, int w, int h);
/* dirty: rectangles that changed since the last frame; NULL or n = 0: all of it */
HRESULT gr_swap_present(GrSwap* s, const RECT* dirty, int n);
void    gr_swap_destroy(GrSwap* s);

#endif
