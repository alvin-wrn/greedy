#include "hw/gr_display.h"
#include "base/gr_vec.h"
#include <dxgi1_6.h>
#include <shellscalingapi.h>
#include <string.h>
#include <wchar.h>

typedef GR_VEC(GrDisplay) DisplayVec;

static BOOL CALLBACK on_monitor(HMONITOR m, HDC dc, LPRECT r, LPARAM user) {
    (void)dc; (void)r;
    DisplayVec* v = (DisplayVec*)user;
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(m, (MONITORINFO*)&mi)) return TRUE;
    GrDisplay d;
    memset(&d, 0, sizeof d);
    d.monitor = m;
    wcsncpy(d.device, mi.szDevice, GR_COUNT(d.device) - 1u);
    d.rect = mi.rcMonitor;
    d.work = mi.rcWork;
    d.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    UINT dx = 96, dy = 96;
    if (SUCCEEDED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy))) d.dpi = dx; else d.dpi = 96;
    d.gpu = -1;
    d.bits = 8;
    gr_vec_push(v, d);
    return TRUE;
}

static int find_device(const DisplayVec* v, const wchar_t* dev) {
    for (size_t i = 0; i < v->count; ++i) if (!wcscmp(v->items[i].device, dev)) return (int)i;
    return -1;
}

/* Which card drives each screen, and its HDR state, from DXGI */
static void from_dxgi(DisplayVec* v, const GrGpuList* gpus) {
    IDXGIFactory1* f = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&f))) return;
    for (UINT a = 0;; ++a) {
        IDXGIAdapter1* ad = NULL;
        if (FAILED(f->lpVtbl->EnumAdapters1(f, a, &ad))) break;
        DXGI_ADAPTER_DESC1 ah;
        int gpu = SUCCEEDED(ad->lpVtbl->GetDesc1(ad, &ah)) ? gr_gpu_find(gpus, ah.AdapterLuid) : -1;
        for (UINT o = 0;; ++o) {
            IDXGIOutput* out = NULL;
            if (FAILED(ad->lpVtbl->EnumOutputs(ad, o, &out))) break;
            IDXGIOutput6* o6 = NULL;
            if (SUCCEEDED(out->lpVtbl->QueryInterface(out, &IID_IDXGIOutput6, (void**)&o6))) {
                DXGI_OUTPUT_DESC1 od;
                if (SUCCEEDED(o6->lpVtbl->GetDesc1(o6, &od))) {
                    int k = find_device(v, od.DeviceName);
                    if (k >= 0) {
                        GrDisplay* d = &v->items[k];
                        d->gpu = gpu;
                        d->hdr = od.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                        d->bits = (int)od.BitsPerColor;
                        d->max_nits = od.MaxLuminance;
                        d->min_nits = od.MinLuminance;
                        d->full_frame_nits = od.MaxFullFrameLuminance;
                    }
                }
                GR_RELEASE(o6);
            }
            GR_RELEASE(out);
        }
        GR_RELEASE(ad);
    }
    GR_RELEASE(f);
}

/* The screen's own name, the exact refresh rate and the SDR white level, from the display configuration */
typedef struct SdrWhite { DISPLAYCONFIG_DEVICE_INFO_HEADER header; ULONG level; } SdrWhite;

static void from_config(DisplayVec* v) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np) return;
    DISPLAYCONFIG_PATH_INFO* paths = (DISPLAYCONFIG_PATH_INFO*)calloc(np, sizeof *paths);
    DISPLAYCONFIG_MODE_INFO* modes = (DISPLAYCONFIG_MODE_INFO*)calloc(nm ? nm : 1u, sizeof *modes);
    if (paths && modes && QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, NULL) == ERROR_SUCCESS) {
        for (UINT32 i = 0; i < np; ++i) {
            const DISPLAYCONFIG_PATH_INFO* p = &paths[i];
            DISPLAYCONFIG_SOURCE_DEVICE_NAME src;
            memset(&src, 0, sizeof src);
            src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            src.header.size = sizeof src;
            src.header.adapterId = p->sourceInfo.adapterId;
            src.header.id = p->sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
            int k = find_device(v, src.viewGdiDeviceName);
            if (k < 0) continue;
            GrDisplay* d = &v->items[k];

            DISPLAYCONFIG_TARGET_DEVICE_NAME tn;
            memset(&tn, 0, sizeof tn);
            tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            tn.header.size = sizeof tn;
            tn.header.adapterId = p->targetInfo.adapterId;
            tn.header.id = p->targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&tn.header) == ERROR_SUCCESS && tn.monitorFriendlyDeviceName[0])
                wcsncpy(d->name, tn.monitorFriendlyDeviceName, GR_COUNT(d->name) - 1u);

            const DISPLAYCONFIG_RATIONAL rr = p->targetInfo.refreshRate;
            if (rr.Denominator) d->refresh_hz = (double)rr.Numerator / (double)rr.Denominator;

            SdrWhite w;
            memset(&w, 0, sizeof w);
            w.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            w.header.size = sizeof w;
            w.header.adapterId = p->targetInfo.adapterId;
            w.header.id = p->targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&w.header) == ERROR_SUCCESS) d->sdr_white_nits = (float)w.level / 1000.0f * 80.0f;
        }
    }
    free(paths);
    free(modes);
}

void gr_display_detect(GrDisplayList* L, const GrGpuList* gpus) {
    gr_display_free(L);
    DisplayVec v = { 0 };
    EnumDisplayMonitors(NULL, NULL, on_monitor, (LPARAM)&v);
    from_dxgi(&v, gpus);
    from_config(&v);
    for (size_t i = 0; i < v.count; ++i) {
        GrDisplay* d = &v.items[i];
        if (!d->name[0]) wcsncpy(d->name, d->device, GR_COUNT(d->name) - 1u);
        if (d->refresh_hz <= 0.0) {                     /* the configuration did not say: the mode does */
            DEVMODEW dm;
            memset(&dm, 0, sizeof dm);
            dm.dmSize = sizeof dm;
            if (EnumDisplaySettingsW(d->device, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
                d->refresh_hz = dm.dmDisplayFrequency;
            else
                d->refresh_hz = 60.0;
        }
    }
    L->d = v.items;
    L->count = (int)v.count;
}

void gr_display_free(GrDisplayList* L) {
    free(L->d);
    memset(L, 0, sizeof(*L));
}

int gr_display_find(const GrDisplayList* L, HMONITOR m) {
    for (int i = 0; i < L->count; ++i) if (L->d[i].monitor == m) return i;
    return -1;
}
