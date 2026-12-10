#include "gfx/gr_device.h"
#include <dxgi1_4.h>
#include <d3d11_4.h>
#include <string.h>
#include <wchar.h>

static const D3D_FEATURE_LEVEL kLevels[] = { D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1,
                                             D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };

static IDXGIAdapter1* adapter_by_luid(const LUID* luid) {
    IDXGIFactory4* f = NULL;
    IDXGIAdapter1* a = NULL;
    if (luid && SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory4, (void**)&f)))
        f->lpVtbl->EnumAdapterByLuid(f, *luid, &IID_IDXGIAdapter1, (void**)&a);
    GR_RELEASE(f);
    return a;
}

bool gr_device_create(GrDevice* d, const LUID* luid) {
    memset(d, 0, sizeof(*d));
    IDXGIAdapter1* a = adapter_by_luid(luid);
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter*)a, a ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
                                   kLevels, (UINT)GR_COUNT(kLevels), D3D11_SDK_VERSION, &d->dev, &d->level, &d->ctx);
    GR_RELEASE(a);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, flags, kLevels, (UINT)GR_COUNT(kLevels),
                               D3D11_SDK_VERSION, &d->dev, &d->level, &d->ctx);
        d->warp = true;
    }
    if (FAILED(hr)) { gr_device_destroy(d); return false; }

    /* The factory and the name come from the adapter the device really is on */
    IDXGIDevice1* xd = NULL;
    IDXGIAdapter* ad = NULL;
    if (SUCCEEDED(d->dev->lpVtbl->QueryInterface(d->dev, &IID_IDXGIDevice1, (void**)&xd))) {
        /* Each window's swap chain paces itself (its own waitable, latency 1). A limit for the whole device
           would count every window's presents together: with many windows open each present would wait
           for the others' frames to finish on the card. */
        xd->lpVtbl->SetMaximumFrameLatency(xd, 16);
        if (SUCCEEDED(xd->lpVtbl->GetAdapter(xd, &ad))) {
            DXGI_ADAPTER_DESC desc;
            if (SUCCEEDED(ad->lpVtbl->GetDesc(ad, &desc))) {
                d->luid = desc.AdapterLuid;
                wcsncpy(d->name, desc.Description, GR_COUNT(d->name) - 1u);
            }
            ad->lpVtbl->GetParent(ad, &IID_IDXGIFactory2, (void**)&d->factory);
        }
    }
    GR_RELEASE(ad);
    GR_RELEASE(xd);
    if (!d->factory) { gr_device_destroy(d); return false; }
    /* A fence, to know without waiting when the card has caught up (a present it refused is tried again then) */
    ID3D11Device5* d5 = NULL;
    if (SUCCEEDED(d->dev->lpVtbl->QueryInterface(d->dev, &IID_ID3D11Device5, (void**)&d5)) &&
        SUCCEEDED(d->ctx->lpVtbl->QueryInterface(d->ctx, &IID_ID3D11DeviceContext4, (void**)&d->ctx4)) &&
        SUCCEEDED(d5->lpVtbl->CreateFence(d5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void**)&d->fence))) {
        d->fence_value = 0;
    } else {
        GR_RELEASE(d->ctx4);
        GR_RELEASE(d->fence);
    }
    GR_RELEASE(d5);
    return true;
}

#define FRAMES_AHEAD 2                         /* frames of work the card may have queued */

static VOID CALLBACK caught_up(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WAIT wait, TP_WAIT_RESULT result) {
    (void)inst; (void)wait;
    GrDevice* d = (GrDevice*)ctx;
    if (result != WAIT_OBJECT_0 || !d->notify_hwnd) return;
    /* A full queue may refuse it: never waited out here (destroying the device waits for this callback);
       gr_device_behind finds the card caught up anyway, and the windows' watchdog kicks them */
    PostMessageW(d->notify_hwnd, d->notify_msg, 0, 0);
}

void gr_device_set_notify(GrDevice* d, HWND hwnd, UINT msg) {
    d->notify_hwnd = hwnd;
    d->notify_msg = msg;
    if (!d->fence || d->caught_wait) return;
    d->caught_up = CreateEventW(NULL, FALSE, FALSE, NULL);
    d->caught_wait = d->caught_up ? CreateThreadpoolWait(caught_up, d, NULL) : NULL;
}

void gr_device_frame_sent(GrDevice* d) {
    if (!d->fence || !d->ctx4) return;
    const UINT64 v = ++d->fence_value;
    if (FAILED(d->ctx4->lpVtbl->Signal(d->ctx4, d->fence, v))) return;
    d->ctx->lpVtbl->Flush(d->ctx);                        /* so that it completes even if nothing follows */
    d->submitted = v;
}

bool gr_device_behind(GrDevice* d) {
    if (!d->fence || !d->caught_wait || d->submitted <= FRAMES_AHEAD) return false;
    const UINT64 need = d->submitted - FRAMES_AHEAD;
    if (d->fence->lpVtbl->GetCompletedValue(d->fence) >= need) { d->waiting = false; return false; }
    if (!d->waiting) {
        /* One wait for every window held back; the message comes once it is within reach again */
        d->waiting = true;
        SetThreadpoolWait(d->caught_wait, d->caught_up, NULL);
        if (FAILED(d->fence->lpVtbl->SetEventOnCompletion(d->fence, need, d->caught_up))) SetEvent(d->caught_up);
    }
    return true;
}

bool gr_device_signal_when_done(GrDevice* d, HANDLE event) {
    if (!d->fence || !d->ctx4 || !event) return false;
    const UINT64 v = ++d->fence_value;
    if (FAILED(d->ctx4->lpVtbl->Signal(d->ctx4, d->fence, v))) return false;
    d->ctx->lpVtbl->Flush(d->ctx);
    return SUCCEEDED(d->fence->lpVtbl->SetEventOnCompletion(d->fence, v, event));
}

void gr_device_destroy(GrDevice* d) {
    if (d->caught_wait) {
        SetThreadpoolWait(d->caught_wait, NULL, NULL);
        WaitForThreadpoolWaitCallbacks(d->caught_wait, TRUE);
        CloseThreadpoolWait(d->caught_wait);
        d->caught_wait = NULL;
    }
    if (d->caught_up) { CloseHandle(d->caught_up); d->caught_up = NULL; }
    d->waiting = false;
    if (d->ctx) { d->ctx->lpVtbl->ClearState(d->ctx); d->ctx->lpVtbl->Flush(d->ctx); }
    GR_RELEASE(d->fence);
    GR_RELEASE(d->ctx4);
    GR_RELEASE(d->ctx);
    GR_RELEASE(d->dev);
    GR_RELEASE(d->factory);
}

bool gr_device_lost(const GrDevice* d) {
    return !d->dev || d->dev->lpVtbl->GetDeviceRemovedReason(d->dev) != S_OK;
}
