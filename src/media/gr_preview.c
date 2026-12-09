#include "media/gr_preview.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "base/gr_jobs.h"
#include "base/gr_log.h"
#include <dxgi1_5.h>
#include <wincodec.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Ours, so nothing depends on which import library defines them */
static const GUID kIidFactory1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
static const GUID kIidOutput1  = { 0x00cddea8, 0x939b, 0x4b83, { 0xa3, 0x40, 0xa6, 0x85, 0x22, 0x66, 0x66, 0xcc } };
static const GUID kIidOutput5  = { 0x80a07424, 0xab52, 0x42eb, { 0x83, 0x3c, 0x0c, 0x42, 0xfd, 0x28, 0x2d, 0x98 } };
static const GUID kIidKeyed    = { 0x9d8e1289, 0xd7b3, 0x465f, { 0x81, 0x26, 0x25, 0x0e, 0x34, 0x9a, 0xf8, 0x5d } };
static const GUID kIidResource = { 0x035f3ab4, 0x482e, 0x4e50, { 0xb4, 0x1f, 0x8a, 0x7f, 0x8b, 0xd8, 0x96, 0x0b } };
static const GUID kIidTex2D    = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
static const GUID kClsidWic    = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const GUID kIidWic      = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID kPbgra       = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 } };

#define MAX_SIDE 8192
enum { MODE_NONE, MODE_CARD, MODE_MEMORY, MODE_TEXTURE };

static struct {
    uint32_t        topic;
    SRWLOCK         lock;
    GrPreviewSource src;
    LONG            gen;                  /* changes with the source */
    volatile LONG   watchers;
    HANDLE          thread, wake;
    volatile LONG   stop;
    /* The picture handed over */
    volatile LONG   fresh;                /* one waits for the view */
    int             mode;
    HANDLE          shared;               /* MODE_CARD: the capture's texture */
    LONG            shared_gen;
    int             sw, sh;
    uint8_t*        cpu;                  /* MODE_MEMORY: BGRA, premultiplied */
    int             cw, ch;
    LUID            ui_luid;
    ID3D11Device*   made_dev;             /* the drawing device, for workers to make pictures on (free threaded) */
    ID3D11Texture2D* ready_tex;           /* MODE_TEXTURE: made whole by a worker, mips and all */
    ID3D11ShaderResourceView* ready_srv;
    int             rw, rh;
    bool            have_luid;
    /* The view's side (drawing thread) */
    GrDevice*       dev;
    ID3D11Texture2D* opened;
    IDXGIKeyedMutex* keyed;
    LONG            opened_gen;
    ID3D11Texture2D* pic;
    ID3D11ShaderResourceView* srv;
    int             pw, ph;
    LONG            shown_gen;
    /* Stats */
    uint64_t        frames, skipped, fps_frames;
    int64_t         fps_t0;
    double          fps;
    bool            on_card;
    wchar_t         status[96];
} P = { .lock = SRWLOCK_INIT };

static void set_status(const wchar_t* s) {
    AcquireSRWLockExclusive(&P.lock);
    wcsncpy(P.status, s ? s : L"", 95);
    P.status[95] = 0;
    ReleaseSRWLockExclusive(&P.lock);
}

/* A picture is ready: one event, however many arrive before the view takes it */
static void delivered(bool skipped) {
    AcquireSRWLockExclusive(&P.lock);
    if (skipped) P.skipped++;
    else { P.frames++; P.fps_frames++; }
    const int64_t now = gr_clock_ticks();
    const double secs = gr_clock_ticks_ms(now - P.fps_t0) / 1000.0;
    if (secs >= 1.0) { P.fps = (double)P.fps_frames / secs; P.fps_frames = 0; P.fps_t0 = now; }
    ReleaseSRWLockExclusive(&P.lock);
    if (!skipped && !InterlockedExchange(&P.fresh, 1)) gr_event_post(P.topic, GR_PREVIEW_PICTURE, (uint64_t)P.gen, NULL);
}

/* ---- Screens ------------------------------------------------------------------------------------- */

typedef struct Cap {
    HMONITOR                mon;
    LONG                    gen;
    ID3D11Device*           dev;
    ID3D11DeviceContext*    ctx;
    IDXGIOutputDuplication* dup;
    ID3D11Texture2D*        shared;       /* on the card: handed to the view */
    IDXGIKeyedMutex*        keyed;
    ID3D11Texture2D*        staging;      /* through memory */
    int                     w, h;
    bool                    on_card, first;
    LUID                    luid;
} Cap;

static void cap_close(Cap* c) {
    if (c->dup) { c->dup->lpVtbl->Release(c->dup); c->dup = NULL; }
    if (c->keyed) { c->keyed->lpVtbl->Release(c->keyed); c->keyed = NULL; }
    GR_RELEASE(c->shared);
    GR_RELEASE(c->staging);
    GR_RELEASE(c->ctx);
    GR_RELEASE(c->dev);
    c->w = c->h = 0;
    AcquireSRWLockExclusive(&P.lock);
    P.shared = NULL;
    ReleaseSRWLockExclusive(&P.lock);
}

static bool cap_open(Cap* c, HMONITOR mon) {
    cap_close(c);
    IDXGIFactory1* f = NULL;
    if (FAILED(CreateDXGIFactory1(&kIidFactory1, (void**)&f))) return false;
    IDXGIAdapter1* found_ad = NULL;
    IDXGIOutput* found_out = NULL;
    IDXGIAdapter1* ad = NULL;
    for (UINT a = 0; !found_out && f->lpVtbl->EnumAdapters1(f, a, &ad) == S_OK; ++a) {
        IDXGIOutput* o = NULL;
        for (UINT i = 0; !found_out && ad->lpVtbl->EnumOutputs(ad, i, &o) == S_OK; ++i) {
            DXGI_OUTPUT_DESC od;
            if (SUCCEEDED(o->lpVtbl->GetDesc(o, &od)) && od.Monitor == mon) { found_out = o; found_ad = ad; ad->lpVtbl->AddRef(ad); }
            else o->lpVtbl->Release(o);
        }
        ad->lpVtbl->Release(ad);
    }
    f->lpVtbl->Release(f);
    if (!found_out) { set_status(L"This screen is not connected to a card that can capture it"); return false; }
    DXGI_ADAPTER_DESC1 add;
    found_ad->lpVtbl->GetDesc1(found_ad, &add);
    c->luid = add.AdapterLuid;
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter*)found_ad, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &c->dev, NULL, &c->ctx);
    found_ad->lpVtbl->Release(found_ad);
    if (SUCCEEDED(hr)) {
        /* Eight-bit BGRA whatever the desktop is (HDR desktops too, converted by the system) */
        IDXGIOutput5* o5 = NULL;
        hr = E_FAIL;
        if (SUCCEEDED(found_out->lpVtbl->QueryInterface(found_out, &kIidOutput5, (void**)&o5))) {
            const DXGI_FORMAT fmts[1] = { DXGI_FORMAT_B8G8R8A8_UNORM };
            hr = o5->lpVtbl->DuplicateOutput1(o5, (IUnknown*)c->dev, 0, 1, fmts, &c->dup);
            o5->lpVtbl->Release(o5);
        }
        if (FAILED(hr)) {
            IDXGIOutput1* o1 = NULL;
            if (SUCCEEDED(found_out->lpVtbl->QueryInterface(found_out, &kIidOutput1, (void**)&o1))) {
                hr = o1->lpVtbl->DuplicateOutput(o1, (IUnknown*)c->dev, &c->dup);
                o1->lpVtbl->Release(o1);
            }
        }
    }
    found_out->lpVtbl->Release(found_out);
    if (FAILED(hr) || !c->dup) {
        set_status(hr == E_ACCESSDENIED ? L"Windows does not allow capturing this screen right now" : L"This screen can't be captured");
        cap_close(c);
        return false;
    }
    AcquireSRWLockShared(&P.lock);
    c->on_card = P.have_luid && P.ui_luid.LowPart == c->luid.LowPart && P.ui_luid.HighPart == c->luid.HighPart;
    ReleaseSRWLockShared(&P.lock);
    c->mon = mon;
    c->first = true;
    set_status(NULL);
    return true;
}

/* The textures the pictures go through, the size of the screen */
static bool cap_targets(Cap* c, const D3D11_TEXTURE2D_DESC* src) {
    if (c->w == (int)src->Width && c->h == (int)src->Height && (c->shared || c->staging)) return true;
    if (c->keyed) { c->keyed->lpVtbl->Release(c->keyed); c->keyed = NULL; }
    GR_RELEASE(c->shared);
    GR_RELEASE(c->staging);
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = src->Width;
    td.Height = src->Height;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    if (c->on_card) {
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        HANDLE h = NULL;
        IDXGIResource* r = NULL;
        if (FAILED(c->dev->lpVtbl->CreateTexture2D(c->dev, &td, NULL, &c->shared)) ||
            FAILED(c->shared->lpVtbl->QueryInterface(c->shared, &kIidKeyed, (void**)&c->keyed)) ||
            FAILED(c->shared->lpVtbl->QueryInterface(c->shared, &kIidResource, (void**)&r)) ||
            FAILED(r->lpVtbl->GetSharedHandle(r, &h))) {
            if (r) r->lpVtbl->Release(r);
            c->on_card = false;                       /* through memory, then */
            return cap_targets(c, src);
        }
        r->lpVtbl->Release(r);
        AcquireSRWLockExclusive(&P.lock);
        P.shared = h;
        P.shared_gen++;
        P.sw = (int)td.Width;
        P.sh = (int)td.Height;
        ReleaseSRWLockExclusive(&P.lock);
    } else {
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(c->dev->lpVtbl->CreateTexture2D(c->dev, &td, NULL, &c->staging))) return false;
    }
    c->w = (int)td.Width;
    c->h = (int)td.Height;
    return true;
}

static void cap_frame(Cap* c, ID3D11Texture2D* tex) {
    D3D11_TEXTURE2D_DESC d;
    tex->lpVtbl->GetDesc(tex, &d);
    if (d.Format != DXGI_FORMAT_B8G8R8A8_UNORM || !cap_targets(c, &d)) return;
    if (c->on_card) {
        /* Only when the view has taken the last one: otherwise this one is skipped, the next will do */
        if (c->keyed->lpVtbl->AcquireSync(c->keyed, 0, 0) != S_OK) { delivered(true); return; }
        c->ctx->lpVtbl->CopyResource(c->ctx, (ID3D11Resource*)c->shared, (ID3D11Resource*)tex);
        c->keyed->lpVtbl->ReleaseSync(c->keyed, 1);
        AcquireSRWLockExclusive(&P.lock);
        P.mode = MODE_CARD;
        P.on_card = true;
        ReleaseSRWLockExclusive(&P.lock);
    } else {
        c->ctx->lpVtbl->CopyResource(c->ctx, (ID3D11Resource*)c->staging, (ID3D11Resource*)tex);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(c->ctx->lpVtbl->Map(c->ctx, (ID3D11Resource*)c->staging, 0, D3D11_MAP_READ, 0, &m))) return;
        AcquireSRWLockExclusive(&P.lock);
        if (!P.cpu || P.cw != c->w || P.ch != c->h) {
            free(P.cpu);
            P.cpu = (uint8_t*)malloc((size_t)c->w * (size_t)c->h * 4u);
            P.cw = P.cpu ? c->w : 0;
            P.ch = P.cpu ? c->h : 0;
        }
        if (P.cpu) {
            for (int y = 0; y < c->h; ++y) memcpy(P.cpu + (size_t)y * (size_t)c->w * 4u, (const uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)c->w * 4u);
            /* The desktop's alpha is not meant to be seen: opaque */
            for (size_t i = 3; i < (size_t)c->w * (size_t)c->h * 4u; i += 4) P.cpu[i] = 255;
        }
        P.mode = MODE_MEMORY;
        P.on_card = false;
        ReleaseSRWLockExclusive(&P.lock);
        c->ctx->lpVtbl->Unmap(c->ctx, (ID3D11Resource*)c->staging, 0);
    }
    delivered(false);
}

static DWORD WINAPI capture_main(void* arg) {
    (void)arg;
    Cap c;
    memset(&c, 0, sizeof c);
    while (!P.stop) {
        AcquireSRWLockShared(&P.lock);
        const bool want = P.src.kind == GR_PREVIEW_SCREEN && P.watchers > 0;
        const HMONITOR mon = (HMONITOR)(uintptr_t)P.src.ext;
        const LONG gen = P.gen;
        const bool luid_moved = c.dev && P.have_luid && (c.on_card != (P.ui_luid.LowPart == c.luid.LowPart && P.ui_luid.HighPart == c.luid.HighPart));
        ReleaseSRWLockShared(&P.lock);
        if (!want) {
            if (c.dev) cap_close(&c);
            WaitForSingleObject(P.wake, INFINITE);
            continue;
        }
        if (!c.dup || c.gen != gen || c.mon != mon || luid_moved) {
            c.gen = gen;
            if (!cap_open(&c, mon)) { WaitForSingleObject(P.wake, 500); continue; }
        }
        DXGI_OUTDUPL_FRAME_INFO fi;
        IDXGIResource* res = NULL;
        const HRESULT hr = c.dup->lpVtbl->AcquireNextFrame(c.dup, 100, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) {                 /* the mode changed, the secure desktop came up...: open it again */
            if (c.dup) { c.dup->lpVtbl->Release(c.dup); c.dup = NULL; }
            WaitForSingleObject(P.wake, 100);
            continue;
        }
        /* Only a new image counts (the mouse moving alone brings none) */
        if (fi.LastPresentTime.QuadPart || c.first) {
            ID3D11Texture2D* tex = NULL;
            if (SUCCEEDED(res->lpVtbl->QueryInterface(res, &kIidTex2D, (void**)&tex))) { cap_frame(&c, tex); tex->lpVtbl->Release(tex); c.first = false; }
        }
        res->lpVtbl->Release(res);
        c.dup->lpVtbl->ReleaseFrame(c.dup);
    }
    cap_close(&c);
    return 0;
}

/* ---- Image files --------------------------------------------------------------------------------- */

typedef struct ImageJob { LONG gen; wchar_t path[MAX_PATH]; } ImageJob;

/* The picture as a texture with every mip level, made here on the worker: the drawing thread only swaps
   it in. Levels are 2x2 averages of premultiplied pixels (right for premultiplied alpha); an odd edge
   repeats its last pixel. */
static bool make_texture(ID3D11Device* dev, const uint8_t* px, int w, int h, ID3D11Texture2D** tex, ID3D11ShaderResourceView** srv) {
    int levels = 1;
    for (int m = w > h ? w : h; m > 1; m >>= 1) ++levels;
    D3D11_SUBRESOURCE_DATA init[16];
    uint8_t* chain = NULL;
    size_t total = 0;
    for (int l = 1, lw = w, lh = h; l < levels; ++l) { lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1; total += (size_t)lw * (size_t)lh * 4u; }
    if (levels > 16 || (total && !(chain = (uint8_t*)malloc(total)))) return false;
    init[0].pSysMem = px;
    init[0].SysMemPitch = (UINT)w * 4u;
    init[0].SysMemSlicePitch = 0;
    const uint8_t* src = px;
    uint8_t* dst = chain;
    int sw = w, sh = h;
    for (int l = 1; l < levels; ++l) {
        const int dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
        for (int y = 0; y < dh; ++y) {
            const uint8_t* r0 = src + (size_t)GR_MIN(2 * y, sh - 1) * (size_t)sw * 4u;
            const uint8_t* r1 = src + (size_t)GR_MIN(2 * y + 1, sh - 1) * (size_t)sw * 4u;
            uint8_t* o = dst + (size_t)y * (size_t)dw * 4u;
            for (int x = 0; x < dw; ++x) {
                const size_t a = (size_t)GR_MIN(2 * x, sw - 1) * 4u, b = (size_t)GR_MIN(2 * x + 1, sw - 1) * 4u;
                for (int k = 0; k < 4; ++k) o[x * 4 + k] = (uint8_t)((r0[a + k] + r0[b + k] + r1[a + k] + r1[b + k] + 2u) >> 2);
            }
        }
        init[l].pSysMem = dst;
        init[l].SysMemPitch = (UINT)dw * 4u;
        init[l].SysMemSlicePitch = 0;
        src = dst;
        dst += (size_t)dw * (size_t)dh * 4u;
        sw = dw;
        sh = dh;
    }
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)w;
    td.Height = (UINT)h;
    td.MipLevels = (UINT)levels;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = SUCCEEDED(dev->lpVtbl->CreateTexture2D(dev, &td, init, tex)) &&
              SUCCEEDED(dev->lpVtbl->CreateShaderResourceView(dev, (ID3D11Resource*)*tex, NULL, srv));
    if (!ok) { GR_RELEASE(*srv); GR_RELEASE(*tex); }
    free(chain);
    return ok;
}

static void load_image(void* arg) {
    ImageJob* j = (ImageJob*)arg;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory* f = NULL;
    IWICBitmapDecoder* dec = NULL;
    IWICBitmapFrameDecode* fr = NULL;
    IWICBitmapScaler* sc = NULL;
    IWICFormatConverter* cv = NULL;
    uint8_t* px = NULL;
    UINT w = 0, h = 0;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(&kClsidWic, NULL, CLSCTX_INPROC_SERVER, &kIidWic, (void**)&f)) &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(f, j->path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) &&
        SUCCEEDED(IWICBitmapFrameDecode_GetSize(fr, &w, &h)) && w && h) {
        IWICBitmapSource* src = (IWICBitmapSource*)fr;
        if (w > MAX_SIDE || h > MAX_SIDE) {            /* larger than any card shows at once: scaled down */
            const double k = (double)MAX_SIDE / (double)(w > h ? w : h);
            const UINT nw = (UINT)((double)w * k), nh = (UINT)((double)h * k);
            if (SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(f, &sc)) && SUCCEEDED(IWICBitmapScaler_Initialize(sc, src, nw ? nw : 1, nh ? nh : 1, WICBitmapInterpolationModeFant))) {
                src = (IWICBitmapSource*)sc;
                w = nw ? nw : 1;
                h = nh ? nh : 1;
            }
        }
        if (SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &cv)) &&
            SUCCEEDED(IWICFormatConverter_Initialize(cv, src, &kPbgra, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)) &&
            (px = (uint8_t*)malloc((size_t)w * h * 4u)) != NULL &&
            SUCCEEDED(IWICFormatConverter_CopyPixels(cv, NULL, w * 4u, w * h * 4u, px)))
            ok = true;
    }
    if (cv) IWICFormatConverter_Release(cv);
    if (sc) IWICBitmapScaler_Release(sc);
    if (fr) IWICBitmapFrameDecode_Release(fr);
    if (dec) IWICBitmapDecoder_Release(dec);
    if (f) IWICImagingFactory_Release(f);
    if (SUCCEEDED(com)) CoUninitialize();
    /* On the drawing device straight away, when there is one */
    ID3D11Device* dev = NULL;
    ID3D11Texture2D* tex = NULL;
    ID3D11ShaderResourceView* srv = NULL;
    AcquireSRWLockShared(&P.lock);
    if (ok && P.made_dev && j->gen == P.gen) { dev = P.made_dev; dev->lpVtbl->AddRef(dev); }
    ReleaseSRWLockShared(&P.lock);
    const bool made = dev && make_texture(dev, px, (int)w, (int)h, &tex, &srv);
    AcquireSRWLockExclusive(&P.lock);
    const bool current = j->gen == P.gen;
    if (current && made && dev == P.made_dev) {
        GR_RELEASE(P.ready_srv);
        GR_RELEASE(P.ready_tex);
        P.ready_tex = tex;
        P.ready_srv = srv;
        tex = NULL;
        srv = NULL;
        P.rw = (int)w;
        P.rh = (int)h;
        P.mode = MODE_TEXTURE;
        P.on_card = false;
    } else if (current && ok) {
        free(P.cpu);
        P.cpu = px;
        P.cw = (int)w;
        P.ch = (int)h;
        P.mode = MODE_MEMORY;
        P.on_card = false;
        px = NULL;
    }
    if (current && !ok) wcscpy(P.status, L"Windows can't read this image");
    ReleaseSRWLockExclusive(&P.lock);
    GR_RELEASE(srv);
    GR_RELEASE(tex);
    GR_RELEASE(dev);
    free(px);
    if (current && ok) delivered(false);
    else if (current) gr_event_post(P.topic, GR_PREVIEW_PICTURE, (uint64_t)j->gen, NULL);
    free(j);
}

/* ---- The source ---------------------------------------------------------------------------------- */

void gr_preview_start(void) {
    P.topic = gr_event_topic("preview");
    P.fps_t0 = gr_clock_ticks();
    P.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    P.thread = CreateThread(NULL, 0, capture_main, NULL, 0, NULL);
    if (P.thread) SetThreadDescription(P.thread, L"Greedy preview capture");
}

void gr_preview_stop(void) {
    if (P.thread) {
        InterlockedExchange(&P.stop, 1);
        SetEvent(P.wake);
        WaitForSingleObject(P.thread, 2000);
        CloseHandle(P.thread);
        P.thread = NULL;
    }
    if (P.wake) { CloseHandle(P.wake); P.wake = NULL; }
    gr_preview_device_lost();
    free(P.cpu);
    P.cpu = NULL;
}

uint32_t gr_preview_topic(void) { return P.topic; }

void gr_preview_show(const GrPreviewSource* s) {
    AcquireSRWLockExclusive(&P.lock);
    P.src = *s;
    P.src.name[127] = P.src.detail[127] = P.src.path[MAX_PATH - 1] = 0;
    const LONG gen = ++P.gen;
    P.mode = MODE_NONE;
    P.status[0] = 0;
    P.frames = P.skipped = P.fps_frames = 0;
    P.fps = 0.0;
    P.fps_t0 = gr_clock_ticks();
    ReleaseSRWLockExclusive(&P.lock);
    InterlockedExchange(&P.fresh, 0);
    if (s->kind == GR_PREVIEW_IMAGE) {
        ImageJob* j = (ImageJob*)calloc(1, sizeof *j);
        if (j) {
            j->gen = gen;
            wcsncpy(j->path, s->path, MAX_PATH - 1);
            if (!gr_jobs_run(load_image, j)) free(j);
        }
    }
    if (P.wake) SetEvent(P.wake);
    gr_event_post(P.topic, GR_PREVIEW_SOURCE, (uint64_t)gen, NULL);
}

void gr_preview_get(GrPreviewSource* out) {
    AcquireSRWLockShared(&P.lock);
    *out = P.src;
    ReleaseSRWLockShared(&P.lock);
}

void gr_preview_watch(bool on) {
    InterlockedAdd(&P.watchers, on ? 1 : -1);
    if (P.wake) SetEvent(P.wake);
}

void gr_preview_stats(GrPreviewStats* out) {
    AcquireSRWLockShared(&P.lock);
    out->w = P.pw;
    out->h = P.ph;
    const double since = gr_clock_ticks_ms(gr_clock_ticks() - P.fps_t0) / 1000.0;
    out->fps = since >= 2.0 ? (double)P.fps_frames / since : P.fps;    /* nothing new for a while: it shows */
    out->frames = P.frames;
    out->skipped = P.skipped;
    out->on_card = P.on_card;
    wcscpy(out->status, P.status);
    ReleaseSRWLockShared(&P.lock);
}

/* ---- The view's side ----------------------------------------------------------------------------- */

static void drop_opened(void) {
    if (P.keyed) { P.keyed->lpVtbl->Release(P.keyed); P.keyed = NULL; }
    GR_RELEASE(P.opened);
    P.opened_gen = -1;
}

void gr_preview_device_lost(void) {
    drop_opened();
    AcquireSRWLockExclusive(&P.lock);
    GR_RELEASE(P.ready_srv);
    GR_RELEASE(P.ready_tex);
    GR_RELEASE(P.made_dev);
    ReleaseSRWLockExclusive(&P.lock);
    GR_RELEASE(P.srv);
    GR_RELEASE(P.pic);
    P.pw = P.ph = 0;
    P.dev = NULL;
}

/* The view's own picture, with every mip level, made again when the size changes */
static bool ensure_pic(GrDevice* d, int w, int h) {
    if (P.pic && P.pw == w && P.ph == h) return true;
    GR_RELEASE(P.srv);
    GR_RELEASE(P.pic);
    P.pw = P.ph = 0;
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)w;
    td.Height = (UINT)h;
    td.MipLevels = 0;                                   /* all of them */
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(d->dev->lpVtbl->CreateTexture2D(d->dev, &td, NULL, &P.pic)) ||
        FAILED(d->dev->lpVtbl->CreateShaderResourceView(d->dev, (ID3D11Resource*)P.pic, NULL, &P.srv))) {
        GR_RELEASE(P.srv);
        GR_RELEASE(P.pic);
        return false;
    }
    P.pw = w;                                           /* the stats read these without caring for a torn read */
    P.ph = h;
    return true;
}

void gr_preview_use_device(GrDevice* d) {
    if (!d || !d->dev) return;
    if (P.dev == d && P.made_dev == d->dev && P.have_luid && memcmp(&P.ui_luid, &d->luid, sizeof(LUID)) == 0) return;
    gr_preview_device_lost();
    P.dev = d;
    AcquireSRWLockExclusive(&P.lock);
    P.ui_luid = d->luid;
    P.have_luid = true;
    P.made_dev = d->dev;
    d->dev->lpVtbl->AddRef(d->dev);
    ReleaseSRWLockExclusive(&P.lock);
    if (P.wake) SetEvent(P.wake);                      /* the capture decides again how to hand pictures over */
}

ID3D11ShaderResourceView* gr_preview_picture(GrDevice* d, int* w, int* h) {
    if (!d || !d->dev) return NULL;
    gr_preview_use_device(d);
    const LONG gen = P.gen;
    if (P.shown_gen != gen) {                           /* another source: the old picture is not shown */
        P.shown_gen = gen;
        GR_RELEASE(P.srv);
        GR_RELEASE(P.pic);
        P.pw = P.ph = 0;
    }
    if (InterlockedExchange(&P.fresh, 0)) {
        ID3D11DeviceContext* cx = d->ctx;
        AcquireSRWLockShared(&P.lock);
        const int mode = P.mode;
        const HANDLE shared = P.shared;
        const LONG sgen = P.shared_gen;
        const int sw = P.sw, sh = P.sh;
        ReleaseSRWLockShared(&P.lock);
        if (mode == MODE_CARD && shared) {
            if (P.opened_gen != sgen) {
                drop_opened();
                if (SUCCEEDED(d->dev->lpVtbl->OpenSharedResource(d->dev, shared, &kIidTex2D, (void**)&P.opened)) &&
                    SUCCEEDED(P.opened->lpVtbl->QueryInterface(P.opened, &kIidKeyed, (void**)&P.keyed)))
                    P.opened_gen = sgen;
                else drop_opened();
            }
            if (P.keyed && P.keyed->lpVtbl->AcquireSync(P.keyed, 1, 0) == S_OK) {
                if (ensure_pic(d, sw, sh)) {
                    cx->lpVtbl->CopySubresourceRegion(cx, (ID3D11Resource*)P.pic, 0, 0, 0, 0, (ID3D11Resource*)P.opened, 0, NULL);
                    cx->lpVtbl->GenerateMips(cx, P.srv);
                }
                P.keyed->lpVtbl->ReleaseSync(P.keyed, 0);
            }
        } else if (mode == MODE_TEXTURE) {
            AcquireSRWLockExclusive(&P.lock);           /* made already: only taken */
            if (P.ready_srv) {
                GR_RELEASE(P.srv);
                GR_RELEASE(P.pic);
                P.pic = P.ready_tex;
                P.srv = P.ready_srv;
                P.ready_tex = NULL;
                P.ready_srv = NULL;
                P.pw = P.rw;
                P.ph = P.rh;
            }
            ReleaseSRWLockExclusive(&P.lock);
        } else if (mode == MODE_MEMORY) {
            AcquireSRWLockShared(&P.lock);
            if (P.cpu && ensure_pic(d, P.cw, P.ch)) {
                cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)P.pic, 0, NULL, P.cpu, (UINT)P.cw * 4u, 0);
                cx->lpVtbl->GenerateMips(cx, P.srv);
            }
            ReleaseSRWLockShared(&P.lock);
        }
    }
    if (w) *w = P.pw;
    if (h) *h = P.ph;
    return P.srv;
}
