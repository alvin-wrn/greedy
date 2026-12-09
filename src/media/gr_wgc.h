#ifndef GR_WGC_H
#define GR_WGC_H

/* One window captured with Windows.Graphics.Capture: what the window draws, even covered by others or
   partly off screen, delivered on the card as it changes. Used from one thread; frames are announced on
   an event (no polling). Windows 10 1903 or later. */

#include "base/gr_base.h"
#include <d3d11.h>

typedef struct GrWgc GrWgc;

/* dev: the device frames arrive on. Returns NULL with a reason when the window can't be captured. */
GrWgc* gr_wgc_open(ID3D11Device* dev, HWND hwnd, HANDLE frame_event, const wchar_t** why);
/* The newest frame, or NULL: its texture (BGRA) and the part of it the window fills. Release it with
   gr_wgc_done before the next call. */
ID3D11Texture2D* gr_wgc_frame(GrWgc* w, int* cw, int* ch);
void   gr_wgc_done(GrWgc* w);
void   gr_wgc_close(GrWgc* w);

#endif
