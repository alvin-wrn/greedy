#include "hw/gr_gpu.h"
#include "base/gr_vec.h"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <string.h>
#include <wchar.h>

static HRESULT adapter_at(IDXGIFactory1* f1, IDXGIFactory6* f6, UINT i, DXGI_GPU_PREFERENCE pref, IDXGIAdapter1** out) {
    if (f6) return f6->lpVtbl->EnumAdapterByGpuPreference(f6, i, pref, &IID_IDXGIAdapter1, (void**)out);
    return f1->lpVtbl->EnumAdapters1(f1, i, out);
}

void gr_gpu_detect(GrGpuList* L) {
    gr_gpu_free(L);
    GR_VEC(GrGpu) v = { 0 };
    IDXGIFactory1* f1 = NULL;
    IDXGIFactory6* f6 = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&f1))) return;
    f1->lpVtbl->QueryInterface(f1, &IID_IDXGIFactory6, (void**)&f6);

    for (UINT i = 0;; ++i) {
        IDXGIAdapter1* a = NULL;
        if (FAILED(adapter_at(f1, f6, i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &a))) break;
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->lpVtbl->GetDesc1(a, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            GrGpu g;
            memset(&g, 0, sizeof g);
            wcsncpy(g.name, d.Description, GR_COUNT(g.name) - 1u);
            g.vendor = d.VendorId; g.device = d.DeviceId; g.luid = d.AdapterLuid;
            g.vram = d.DedicatedVideoMemory; g.shared = d.SharedSystemMemory;
            g.level = 0;                /* found later on a worker: probing loads drivers and wakes sleeping cards */
            g.perf_rank = (int)v.count;
            g.power_rank = -1;
            gr_vec_push(&v, g);
        }
        GR_RELEASE(a);
    }

    int rank = 0;
    for (UINT i = 0; f6; ++i) {
        IDXGIAdapter1* a = NULL;
        if (FAILED(adapter_at(f1, f6, i, DXGI_GPU_PREFERENCE_MINIMUM_POWER, &a))) break;
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->lpVtbl->GetDesc1(a, &d))) {
            for (size_t k = 0; k < v.count; ++k)
                if (v.items[k].luid.LowPart == d.AdapterLuid.LowPart && v.items[k].luid.HighPart == d.AdapterLuid.HighPart)
                    v.items[k].power_rank = rank++;
        }
        GR_RELEASE(a);
    }
    GR_RELEASE(f6);
    GR_RELEASE(f1);

    L->gpu = v.items;
    L->count = (int)v.count;
    L->high_perf = L->low_power = -1;
    for (int k = 0; k < L->count; ++k) {
        GrGpu* g = &L->gpu[k];
        if (g->power_rank < 0) g->power_rank = g->perf_rank;
        if (g->perf_rank == 0) L->high_perf = k;
        if (g->power_rank == 0) L->low_power = k;
    }
    /* Integrated: Windows ranks it first for saving power but not first for speed, or it has hardly
       any memory of its own (it borrows the system's) */
    for (int k = 0; k < L->count; ++k) {
        GrGpu* g = &L->gpu[k];
        bool frugal = L->count > 1 && g->power_rank == 0 && g->perf_rank != 0;
        g->kind = (frugal || g->vram <= (512ull << 20)) ? GR_GPU_INTEGRATED : GR_GPU_DISCRETE;
    }
}

void gr_gpu_free(GrGpuList* L) {
    free(L->gpu);
    memset(L, 0, sizeof(*L));
    L->high_perf = L->low_power = -1;
}

int gr_gpu_find(const GrGpuList* L, LUID luid) {
    for (int k = 0; k < L->count; ++k)
        if (L->gpu[k].luid.LowPart == luid.LowPart && L->gpu[k].luid.HighPart == luid.HighPart) return k;
    return -1;
}

const char* gr_gpu_vendor(uint32_t vendor) {
    switch (vendor) {
        case 0x10DE: return "NVIDIA";
        case 0x1002: case 0x1022: return "AMD";
        case 0x8086: return "Intel";
        case 0x5143: return "Qualcomm";
        case 0x1414: return "Microsoft";
        default:     return "Other";
    }
}

const char* gr_gpu_level(uint32_t level) {
    switch (level) {
        case D3D_FEATURE_LEVEL_12_1: return "12_1";
        case D3D_FEATURE_LEVEL_12_0: return "12_0";
        case D3D_FEATURE_LEVEL_11_1: return "11_1";
        case D3D_FEATURE_LEVEL_11_0: return "11_0";
        case D3D_FEATURE_LEVEL_10_1: return "10_1";
        case D3D_FEATURE_LEVEL_10_0: return "10_0";
        default:                     return "none";
    }
}
