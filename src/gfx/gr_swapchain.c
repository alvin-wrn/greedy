#include "gfx/gr_swapchain.h"
#include <string.h>

#define SWAP_FLAGS DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT

/* With the flip model, buffer 0 always stands for the buffer being drawn: Direct3D 11 rotates it */
static bool get_back(GrSwap* s) {
    return SUCCEEDED(s->sc->lpVtbl->GetBuffer(s->sc, 0, &IID_ID3D11Texture2D, (void**)&s->back));
}

bool gr_swap_create(GrSwap* s, GrDevice* d, HWND hwnd, int w, int h) {
    memset(s, 0, sizeof(*s));
    DXGI_SWAP_CHAIN_DESC1 sd;
    memset(&sd, 0, sizeof sd);
    sd.Width = (UINT)GR_MAX(w, 1);
    sd.Height = (UINT)GR_MAX(h, 1);
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.Scaling = DXGI_SCALING_NONE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;   /* the flip effect documented for dirty rectangles */
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    sd.Flags = SWAP_FLAGS;
    IDXGISwapChain1* sc1 = NULL;
    if (FAILED(d->factory->lpVtbl->CreateSwapChainForHwnd(d->factory, (IUnknown*)d->dev, hwnd, &sd, NULL, NULL, &sc1))) return false;
    HRESULT hr = sc1->lpVtbl->QueryInterface(sc1, &IID_IDXGISwapChain2, (void**)&s->sc);
    GR_RELEASE(sc1);
    if (FAILED(hr)) return false;
    s->sc->lpVtbl->SetMaximumFrameLatency(s->sc, 1);
    s->waitable = s->sc->lpVtbl->GetFrameLatencyWaitableObject(s->sc);
    d->factory->lpVtbl->MakeWindowAssociation(d->factory, hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    s->w = (int)sd.Width;
    s->h = (int)sd.Height;
    s->retry = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!s->retry || !get_back(s)) { gr_swap_destroy(s); return false; }
    return true;
}

bool gr_swap_resize(GrSwap* s, GrDevice* d, int w, int h) {
    if (!s->sc || w <= 0 || h <= 0) return false;
    if (w == s->w && h == s->h) return true;
    d->ctx->lpVtbl->OMSetRenderTargets(d->ctx, 0, NULL, NULL);
    d->ctx->lpVtbl->Flush(d->ctx);
    s->pending = false;                                   /* a frame of the old size: dropped */
    GR_RELEASE(s->back);
    if (FAILED(s->sc->lpVtbl->ResizeBuffers(s->sc, 0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, SWAP_FLAGS))) return false;
    s->w = w;
    s->h = h;
    return get_back(s);
}

static HRESULT present(GrSwap* s, GrDevice* d) {
    DXGI_PRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof pp);
    if (s->ndirty > 0) { pp.DirtyRectsCount = 1; pp.pDirtyRects = &s->dirty; }
    HRESULT hr = s->sc->lpVtbl->Present1(s->sc, 1, DXGI_PRESENT_DO_NOT_WAIT, &pp);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        /* Busy: told when it has done what it has (no fence: at once, the window tries again soon) */
        s->pending = true;
        if (!gr_device_signal_when_done(d, s->retry)) SetEvent(s->retry);
        return hr;
    }
    s->pending = false;
    s->occluded = hr == DXGI_STATUS_OCCLUDED;
    return hr;
}

HRESULT gr_swap_present(GrSwap* s, GrDevice* d, const RECT* dirty, int n) {
    s->ndirty = dirty && n > 0 ? 1 : 0;
    if (s->ndirty) s->dirty = *dirty;
    return present(s, d);
}

HRESULT gr_swap_retry(GrSwap* s, GrDevice* d) {
    if (!s->sc || !s->pending) return S_OK;
    return present(s, d);
}

void gr_swap_destroy(GrSwap* s) {
    GR_RELEASE(s->back);
    GR_RELEASE(s->sc);
    if (s->waitable) CloseHandle(s->waitable);
    if (s->retry) CloseHandle(s->retry);
    memset(s, 0, sizeof(*s));
}
