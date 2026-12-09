#include "gfx/gr_device.h"
#include <dxgi1_4.h>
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
        xd->lpVtbl->SetMaximumFrameLatency(xd, 1);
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
    return true;
}

void gr_device_destroy(GrDevice* d) {
    if (d->ctx) { d->ctx->lpVtbl->ClearState(d->ctx); d->ctx->lpVtbl->Flush(d->ctx); }
    GR_RELEASE(d->ctx);
    GR_RELEASE(d->dev);
    GR_RELEASE(d->factory);
}

bool gr_device_lost(const GrDevice* d) {
    return !d->dev || d->dev->lpVtbl->GetDeviceRemovedReason(d->dev) != S_OK;
}
