#include "media/gr_feed.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "base/gr_hdr.h"
#include "base/gr_jobs.h"
#include "base/gr_log.h"
#include "media/gr_audiopeek.h"
#include "media/gr_soundread.h"
#include "media/gr_video.h"
#include "media/gr_wgc.h"
#include <dxgi1_5.h>
#include <wincodec.h>
#include <math.h>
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
#define HDR_MAX_SIDE 4096   /* HDR pictures are kept in half floats, twice the memory: 128 MB at most */
static const GUID kPrgbaFloat  = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x1a } };
static const GUID kIidFmtInfo2 = { 0xa9db33a2, 0xaf5f, 0x43c7, { 0xb6, 0x79, 0x74, 0xf5, 0x98, 0x4b, 0x5a, 0xa4 } };
enum { MODE_NONE, MODE_CARD, MODE_MEMORY, MODE_TEXTURE };

struct GrFeed {
    volatile LONG   refs;                 /* the owner, the capture thread and each worker decoding: the last one frees it */
    volatile LONG   topic[2];             /* who hears of it (0: no one) ...  */
    int             users[2];             /* ... and, for a feed shared, how many uses of it each has (interface thread) */
    SRWLOCK         lock;
    GrPreviewSource src;
    LONG            gen;                  /* changes with the source */
    volatile LONG   watchers;
    HANDLE          thread, wake;
    volatile LONG   stop;
    /* The picture handed over */
    volatile LONG   fresh;                /* an event is on its way to the view (one at a time) */
    volatile LONG   pending;              /* a new picture waits for the view to take it */
    int             mode;
    HANDLE          shared;               /* MODE_CARD: the capture's texture */
    LONG            shared_gen;
    int             sw, sh;
    uint8_t*        cpu;                  /* MODE_MEMORY: BGRA, premultiplied; handed over whole (never filled under the lock) */
    size_t          cpu_cap;
    uint8_t*        spare;                /* a buffer the view gave back, for the next frame to be filled into */
    size_t          spare_cap;
    int             cw, ch;
    LUID            ui_luid;
    ID3D11Device*   made_dev;             /* the drawing device, for workers to make pictures on (free threaded) */
    ID3D11Texture2D* ready_tex;           /* MODE_TEXTURE: made whole by a worker, mips and all */
    ID3D11ShaderResourceView* ready_srv;
    int             rw, rh;
    bool            ready_hdr;            /* the texture made is HDR: half floats, linear scRGB */
    float           ready_peak;
    bool            have_luid;
    /* The view's side (drawing thread) */
    GrDevice*       dev;
    ID3D11Texture2D* opened;
    IDXGIKeyedMutex* keyed;
    LONG            opened_gen;
    ID3D11Texture2D* pic;
    ID3D11ShaderResourceView* srv;
    int             pw, ph;
    bool            hdr;                  /* the picture shown is HDR, mastered up to peak nits */
    float           peak;
    LONG            shown_gen;
    /* One pixel read back for the view's readout: two 1x1 copies in flight, never waited for */
    ID3D11Texture2D* probe[2];
    DXGI_FORMAT     probe_fmt;
    int             probe_x[2], probe_y[2];
    bool            probe_busy[2];
    int             got_x, got_y;
    uint32_t        got;
    float           got_nits[3];          /* an HDR picture's: the pixel's light */
    bool            got_ok;
    /* Stats */
    uint64_t        frames, skipped, fps_frames;
    int64_t         fps_t0;
    double          fps;
    bool            on_card;
    wchar_t         status[96];
    wchar_t         info[96];             /* how the source delivers (a camera's mode) */
    GrScope*        scope;                /* an audio source's history (the capture's; read under the lock) */
    /* A video file's transport: asked by the view, done by the capture thread */
    volatile LONG   paused;
    volatile LONG64 seek_to;              /* a time to show next (100 ns), or -1 */
    volatile LONG64 vpos;                 /* the time of the frame shown */
    /* Its sound plays elsewhere (the mixer): the picture keeps to it (under the lock) */
    bool            follow;
    double          follow_ms, follow_at; /* where the sound was, and when (gr_clock_ms) */
    int64_t         vdur;
    double          vfps;
    /* An audio file's history: made by a worker, which lets go of it if the source changes meanwhile */
    GrScope*        fs;
    bool            fs_running;
    int64_t         alen;                 /* its length in frames (as the file says, then as decoded) */
};

static volatile LONG s_threads;           /* capture threads running: waited for at the end */

static void feed_release(GrFeed* P);

static void tell(GrFeed* P, uint32_t what, uint64_t gen) {
    for (int i = 0; i < 2; ++i) if (P->topic[i]) gr_event_post((uint32_t)P->topic[i], what, gen, NULL);
}

static void set_status(GrFeed* P, const wchar_t* s) {
    AcquireSRWLockExclusive(&P->lock);
    wcsncpy(P->status, s ? s : L"", 95);
    P->status[95] = 0;
    ReleaseSRWLockExclusive(&P->lock);
}

/* A picture is ready: one event, however many arrive before the view takes it */
static void delivered(GrFeed* P, bool skipped) {
    AcquireSRWLockExclusive(&P->lock);
    if (skipped) P->skipped++;
    else { P->frames++; P->fps_frames++; }
    const int64_t now = gr_clock_ticks();
    const double secs = gr_clock_ticks_ms(now - P->fps_t0) / 1000.0;
    if (secs >= 1.0) { P->fps = (double)P->fps_frames / secs; P->fps_frames = 0; P->fps_t0 = now; }
    ReleaseSRWLockExclusive(&P->lock);
    if (!skipped) InterlockedExchange(&P->pending, 1);
    if (!skipped && !InterlockedExchange(&P->fresh, 1)) tell(P, GR_PREVIEW_PICTURE, (uint64_t)P->gen);
}

/* ---- Capture: screens, windows, cameras, video files, audio levels ------------------------------- */

/* Every live source hands its frames over the same way: on the card, a shared texture with a keyed
   mutex (capture takes key 0 and gives 1, the view takes 1 and gives 0), so nothing crosses through
   memory; otherwise (another card) read back once into memory. A frame the view hasn't taken yet is
   skipped, never queued. */
typedef struct Cap {
    GrFeed*                 feed;
    int                     kind;         /* what is open */
    LONG                    gen, failed;  /* the source open / one that couldn't be */
    HMONITOR                mon;
    ID3D11Device*           dev;
    ID3D11DeviceContext*    ctx;
    IDXGIOutputDuplication* dup;          /* a screen */
    GrWgc*                  wgc;          /* a window */
    GrVideo*               cam;          /* a camera or a video file */
    GrPeek*                 peek;         /* an audio source */
    GrScope*                scope;        /* its history, shared with the view */
    double                  posted;       /* when the view was last told (ms) */
    double                  base;         /* a file: when its time 0 was shown (ms, gr_clock_ms) */
    int64_t                 drop_until;   /* a file after a seek: frames before this time are decoded, not shown (-1: none) */
    int                     since_seek;   /* frames read since */
    double                  shown;        /* when a frame was last shown */
    double                  jumped;       /* when it last went to where its sound was */
    HANDLE                  frame_ev;     /* the window's frames are announced on it */
    ID3D11Texture2D*        shared;       /* on the card: handed to the view */
    IDXGIKeyedMutex*        keyed;
    ID3D11Texture2D*        staging;      /* through memory */
    uint8_t*                rows;         /* a camera's frame in memory, made opaque */
    size_t                  rows_cap;
    int                     w, h;
    bool                    on_card, first;
    LUID                    luid;
} Cap;

static void cap_close(Cap* c) {
    GrFeed* P = c->feed;
    if (c->dup) { c->dup->lpVtbl->Release(c->dup); c->dup = NULL; }
    if (c->wgc) { gr_wgc_close(c->wgc); c->wgc = NULL; }
    if (c->cam) { gr_video_close(c->cam); c->cam = NULL; }
    if (c->peek) { gr_peek_close(c->peek); c->peek = NULL; }
    if (c->scope) {
        AcquireSRWLockExclusive(&P->lock);
        if (P->scope == c->scope) P->scope = NULL;           /* an audio file's may be there already */
        ReleaseSRWLockExclusive(&P->lock);
        gr_scope_free(c->scope);
        c->scope = NULL;
    }
    if (c->keyed) { c->keyed->lpVtbl->Release(c->keyed); c->keyed = NULL; }
    GR_RELEASE(c->shared);
    GR_RELEASE(c->staging);
    GR_RELEASE(c->ctx);
    GR_RELEASE(c->dev);
    c->w = c->h = 0;
    c->kind = GR_PREVIEW_NONE;
    AcquireSRWLockExclusive(&P->lock);
    P->shared = NULL;
    ReleaseSRWLockExclusive(&P->lock);
}

static bool same_luid(LUID a, LUID b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

static bool ui_on(GrFeed* P, LUID l) {
    AcquireSRWLockShared(&P->lock);
    const bool same = P->have_luid && same_luid(P->ui_luid, l);
    ReleaseSRWLockShared(&P->lock);
    return same;
}

/* A device of the capture's own on a card: video support when asked (for a camera's decoder) */
static bool make_device(Cap* c, IDXGIAdapter1* ad, bool video) {
    const UINT base = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_DRIVER_TYPE dt = ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter*)ad, dt, NULL, base | (video ? D3D11_CREATE_DEVICE_VIDEO_SUPPORT : 0), NULL, 0, D3D11_SDK_VERSION, &c->dev, NULL, &c->ctx);
    if (FAILED(hr) && video) hr = D3D11CreateDevice((IDXGIAdapter*)ad, dt, NULL, base, NULL, 0, D3D11_SDK_VERSION, &c->dev, NULL, &c->ctx);
    return SUCCEEDED(hr);
}

/* On the card that draws Greedy (windows and cameras can be taken on any) */
static bool open_on_ui(Cap* c, bool video) {
    GrFeed* P = c->feed;
    IDXGIFactory1* f = NULL;
    IDXGIAdapter1* found = NULL;
    AcquireSRWLockShared(&P->lock);
    const LUID want = P->ui_luid;
    const bool have = P->have_luid;
    ReleaseSRWLockShared(&P->lock);
    if (have && SUCCEEDED(CreateDXGIFactory1(&kIidFactory1, (void**)&f))) {
        IDXGIAdapter1* ad = NULL;
        for (UINT a = 0; !found && f->lpVtbl->EnumAdapters1(f, a, &ad) == S_OK; ++a) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(ad->lpVtbl->GetDesc1(ad, &d)) && same_luid(d.AdapterLuid, want)) found = ad;
            else ad->lpVtbl->Release(ad);
        }
        f->lpVtbl->Release(f);
    }
    const bool ok = make_device(c, found, video);
    if (found) found->lpVtbl->Release(found);
    if (!ok) return false;
    c->luid = want;
    c->on_card = found != NULL;
    c->first = true;
    c->drop_until = -1;
    return true;
}

static bool open_screen(Cap* c, HMONITOR mon) {
    GrFeed* P = c->feed;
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
    if (!found_out) { set_status(P, L"This screen is not connected to a card that can capture it"); return false; }
    DXGI_ADAPTER_DESC1 add;
    found_ad->lpVtbl->GetDesc1(found_ad, &add);
    c->luid = add.AdapterLuid;
    const bool made = make_device(c, found_ad, false);
    found_ad->lpVtbl->Release(found_ad);
    HRESULT hr = made ? E_FAIL : E_OUTOFMEMORY;
    if (made) {
        /* Eight-bit BGRA whatever the desktop is (HDR desktops too, converted by the system) */
        IDXGIOutput5* o5 = NULL;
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
        set_status(P, hr == E_ACCESSDENIED ? L"Windows does not allow capturing this screen right now" : L"This screen can't be captured");
        return false;
    }
    c->on_card = ui_on(P, c->luid);
    c->mon = mon;
    c->first = true;
    return true;
}

/* The textures frames go through, the size of the picture */
static bool cap_targets(Cap* c, int w, int h) {
    GrFeed* P = c->feed;
    if (c->w == w && c->h == h && (c->shared || c->staging)) return true;
    if (c->keyed) { c->keyed->lpVtbl->Release(c->keyed); c->keyed = NULL; }
    GR_RELEASE(c->shared);
    GR_RELEASE(c->staging);
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)w;
    td.Height = (UINT)h;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    if (c->on_card) {
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        HANDLE sh = NULL;
        IDXGIResource* r = NULL;
        if (FAILED(c->dev->lpVtbl->CreateTexture2D(c->dev, &td, NULL, &c->shared)) ||
            FAILED(c->shared->lpVtbl->QueryInterface(c->shared, &kIidKeyed, (void**)&c->keyed)) ||
            FAILED(c->shared->lpVtbl->QueryInterface(c->shared, &kIidResource, (void**)&r)) ||
            FAILED(r->lpVtbl->GetSharedHandle(r, &sh))) {
            if (r) r->lpVtbl->Release(r);
            c->on_card = false;                       /* through memory, then */
            return cap_targets(c, w, h);
        }
        r->lpVtbl->Release(r);
        AcquireSRWLockExclusive(&P->lock);
        P->shared = sh;
        P->shared_gen++;
        P->sw = w;
        P->sh = h;
        ReleaseSRWLockExclusive(&P->lock);
    } else {
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(c->dev->lpVtbl->CreateTexture2D(c->dev, &td, NULL, &c->staging))) return false;
    }
    c->w = w;
    c->h = h;
    return true;
}

/* A frame in memory, filled outside the lock, becomes the current one: only pointers move under it.
   The buffer it replaces (or one the view gave back) comes back to be filled next time. */
static void publish_memory(Cap* c, int w, int h) {
    GrFeed* P = c->feed;
    AcquireSRWLockExclusive(&P->lock);
    uint8_t* back = P->cpu;
    size_t cap = P->cpu_cap;
    if (!back && P->spare) { back = P->spare; cap = P->spare_cap; P->spare = NULL; P->spare_cap = 0; }
    P->cpu = c->rows;
    P->cpu_cap = c->rows_cap;
    P->cw = w;
    P->ch = h;
    P->mode = MODE_MEMORY;
    P->on_card = false;
    ReleaseSRWLockExclusive(&P->lock);
    c->rows = back;
    c->rows_cap = back ? cap : 0;
}

static uint8_t* fill_target(Cap* c, size_t bytes) {
    if (c->rows_cap < bytes) {
        free(c->rows);
        c->rows = (uint8_t*)malloc(bytes);
        c->rows_cap = c->rows ? bytes : 0;
    }
    return c->rows;
}

/* A frame on the capture's card: the w x h corner of subresource sub of tex (BGRA) */
static void cap_texture(Cap* c, ID3D11Texture2D* tex, UINT sub, int w, int h) {
    GrFeed* P = c->feed;
    D3D11_TEXTURE2D_DESC d;
    tex->lpVtbl->GetDesc(tex, &d);
    if (d.Format != DXGI_FORMAT_B8G8R8A8_UNORM || w < 1 || h < 1 || !cap_targets(c, w, h)) return;
    const D3D11_BOX box = { 0, 0, 0, (UINT)w, (UINT)h, 1 };
    if (c->on_card) {
        if (c->keyed->lpVtbl->AcquireSync(c->keyed, 0, 0) != S_OK) { delivered(P, true); return; }
        c->ctx->lpVtbl->CopySubresourceRegion(c->ctx, (ID3D11Resource*)c->shared, 0, 0, 0, 0, (ID3D11Resource*)tex, sub, &box);
        c->keyed->lpVtbl->ReleaseSync(c->keyed, 1);
        AcquireSRWLockExclusive(&P->lock);
        P->mode = MODE_CARD;
        P->on_card = true;
        ReleaseSRWLockExclusive(&P->lock);
    } else {
        c->ctx->lpVtbl->CopySubresourceRegion(c->ctx, (ID3D11Resource*)c->staging, 0, 0, 0, 0, (ID3D11Resource*)tex, sub, &box);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(c->ctx->lpVtbl->Map(c->ctx, (ID3D11Resource*)c->staging, 0, D3D11_MAP_READ, 0, &m))) return;
        uint8_t* out = fill_target(c, (size_t)w * (size_t)h * 4u);
        if (out) {
            for (int y = 0; y < h; ++y) memcpy(out + (size_t)y * (size_t)w * 4u, (const uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4u);
            if (c->kind == GR_PREVIEW_SCREEN)      /* the desktop's alpha is not meant to be seen: opaque */
                for (size_t i = 3; i < (size_t)w * (size_t)h * 4u; i += 4) out[i] = 255;
        }
        c->ctx->lpVtbl->Unmap(c->ctx, (ID3D11Resource*)c->staging, 0);
        if (!out) return;
        publish_memory(c, w, h);
    }
    delivered(P, false);
}

/* A frame in memory (BGRX rows, pitch apart, maybe bottom-up): made opaque and uploaded here, on the
   capture's thread, so the view only copies it on the card */
static void cap_pixels(Cap* c, const uint8_t* px, LONG pitch, int w, int h) {
    GrFeed* P = c->feed;
    if (w < 1 || h < 1) return;
    const size_t row = (size_t)w * 4u;
    if (c->on_card) {
        if (!cap_targets(c, w, h)) return;
        if (c->rows_cap < row * (size_t)h) {
            uint8_t* n = (uint8_t*)realloc(c->rows, row * (size_t)h);
            if (!n) return;
            c->rows = n;
            c->rows_cap = row * (size_t)h;
        }
        for (int y = 0; y < h; ++y) {
            const uint32_t* s = (const uint32_t*)(const void*)(px + (ptrdiff_t)y * pitch);
            uint32_t* d = (uint32_t*)(void*)(c->rows + (size_t)y * row);
            for (int x = 0; x < w; ++x) d[x] = s[x] | 0xFF000000u;
        }
        if (c->keyed->lpVtbl->AcquireSync(c->keyed, 0, 0) != S_OK) { delivered(P, true); return; }
        c->ctx->lpVtbl->UpdateSubresource(c->ctx, (ID3D11Resource*)c->shared, 0, NULL, c->rows, (UINT)row, 0);
        c->keyed->lpVtbl->ReleaseSync(c->keyed, 1);
        AcquireSRWLockExclusive(&P->lock);
        P->mode = MODE_CARD;
        P->on_card = false;                          /* decoded in memory, uploaded by the capture */
        ReleaseSRWLockExclusive(&P->lock);
    } else {
        uint8_t* out = fill_target(c, row * (size_t)h);
        if (!out) return;
        for (int y = 0; y < h; ++y) {
            const uint32_t* s = (const uint32_t*)(const void*)(px + (ptrdiff_t)y * pitch);
            uint32_t* d = (uint32_t*)(void*)(out + (size_t)y * row);
            for (int x = 0; x < w; ++x) d[x] = s[x] | 0xFF000000u;
        }
        publish_memory(c, w, h);
    }
    delivered(P, false);
}

static bool cap_open(Cap* c, int kind, uint64_t ext, const wchar_t* path) {
    GrFeed* P = c->feed;
    cap_close(c);
    const wchar_t* why = NULL;
    bool ok = false;
    switch (kind) {
        case GR_PREVIEW_SCREEN:
            ok = open_screen(c, (HMONITOR)(uintptr_t)ext);
            break;
        case GR_PREVIEW_WINDOW:
            if (open_on_ui(c, false)) ok = (c->wgc = gr_wgc_open(c->dev, (HWND)(uintptr_t)ext, c->frame_ev, &why)) != NULL;
            break;
        case GR_PREVIEW_CAMERA:
            if (open_on_ui(c, true)) ok = (c->cam = gr_video_open(c->dev, path, &why)) != NULL;
            break;
        case GR_PREVIEW_VIDEO:
            if (open_on_ui(c, true)) ok = (c->cam = gr_video_open_file(c->dev, path, &why)) != NULL;
            break;
        case GR_PREVIEW_AUDIO:
            ok = (c->peek = gr_peek_open((GrResKind)(ext & 0xFFFF), path, (uint32_t)(ext >> 32), &why)) != NULL;
            if (ok && !(c->scope = gr_scope_make(gr_peek_channels(c->peek), gr_peek_rate(c->peek)))) { ok = false; why = L"Not enough memory for its history"; }
            if (ok) {
                AcquireSRWLockExclusive(&P->lock);
                wcsncpy(P->info, gr_peek_format(c->peek), 95);
                P->info[95] = 0;
                P->scope = c->scope;
                ReleaseSRWLockExclusive(&P->lock);
            }
            break;
        default: break;
    }
    if (!ok) {
        if (why) set_status(P, why);
        cap_close(c);
        return false;
    }
    c->kind = kind;
    set_status(P, NULL);
    return true;
}

static void screen_step(Cap* c) {
    GrFeed* P = c->feed;
    DXGI_OUTDUPL_FRAME_INFO fi;
    IDXGIResource* res = NULL;
    const HRESULT hr = c->dup->lpVtbl->AcquireNextFrame(c->dup, 100, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return;
    if (FAILED(hr)) {                     /* the mode changed, the secure desktop came up...: open it again */
        c->gen = -1;
        WaitForSingleObject(P->wake, 100);
        return;
    }
    /* Only a new image counts (the mouse moving alone brings none) */
    if (fi.LastPresentTime.QuadPart || c->first) {
        ID3D11Texture2D* tex = NULL;
        if (SUCCEEDED(res->lpVtbl->QueryInterface(res, &kIidTex2D, (void**)&tex))) {
            D3D11_TEXTURE2D_DESC d;
            tex->lpVtbl->GetDesc(tex, &d);
            cap_texture(c, tex, 0, (int)d.Width, (int)d.Height);
            tex->lpVtbl->Release(tex);
            c->first = false;
        }
    }
    res->lpVtbl->Release(res);
    c->dup->lpVtbl->ReleaseFrame(c->dup);
}

static void window_step(Cap* c, HWND hwnd) {
    GrFeed* P = c->feed;
    const HANDLE evs[2] = { c->frame_ev, P->wake };
    const DWORD r = WaitForMultipleObjects(2, evs, FALSE, 500);
    if (r == WAIT_OBJECT_0) {
        int w = 0, h = 0;
        ID3D11Texture2D* tex = gr_wgc_frame(c->wgc, &w, &h);
        if (tex) { cap_texture(c, tex, 0, w, h); c->first = false; }
        gr_wgc_done(c->wgc);
        if (!P->status[0]) return;
        set_status(P, NULL);
    } else if (r == WAIT_TIMEOUT) {
        if (!IsWindow(hwnd)) { set_status(P, L"The window was closed"); c->failed = c->gen; cap_close(c); }
        else if (c->first && IsIconic(hwnd)) set_status(P, L"The window is minimized: it shows when it is restored");
    }
}

/* Where the file's sound is now (ms), if it is playing */
static bool sound_pos(GrFeed* P, double* ms) {
    AcquireSRWLockShared(&P->lock);
    const bool on = P->follow && gr_clock_ms() - P->follow_at < 2000.0;
    *ms = P->follow_ms + (gr_clock_ms() - P->follow_at);
    ReleaseSRWLockShared(&P->lock);
    return on;
}

void gr_feed_follow(GrFeed* P, bool on, double seconds) {
    AcquireSRWLockExclusive(&P->lock);
    P->follow = on;
    P->follow_ms = seconds * 1000.0;
    P->follow_at = gr_clock_ms();
    ReleaseSRWLockExclusive(&P->lock);
}

static void video_step(Cap* c) {
    GrFeed* P = c->feed;
    const bool file = c->kind == GR_PREVIEW_VIDEO;
    if (file) {
        /* The view asked for a time: from the key frame before it, decoding up to it */
        const LONG64 to = InterlockedExchange64(&P->seek_to, -1);
        if (to >= 0) {
            if (gr_video_seek(c->cam, to)) { c->drop_until = to; c->since_seek = 0; }
        } else if (P->paused && c->drop_until < 0 && !c->first) {
            WaitForSingleObject(P->wake, INFINITE);      /* paused: nothing until asked */
            return;
        }
    }
    GrVideoFrame f;
    bool gone = false;
    double heard = 0.0;
    if (gr_video_read(c->cam, &f, &gone)) {
        if (file) {
            const double due = (double)f.time / 10000.0;
            if (c->drop_until >= 0) {
                /* Up to the frame asked for (the one that covers its time); a file that came round
                   again (asked past its end) stops there */
                const int64_t half = P->vfps > 0.0 ? (int64_t)(5.0e6 / P->vfps) : 0;
                const bool looped = f.restart && c->since_seek++ > 0;
                if (f.time + half < c->drop_until && !looped) { gr_video_done(c->cam); return; }
                c->drop_until = -1;
                c->base = gr_clock_ms() - due;          /* shown now; playing goes on from here */
            } else if (sound_pos(P, &heard)) {
                /* Its sound sets the time: early waits; late reads on without showing until it has caught up (decoding is
                   many times faster than playing); far off goes there. Round the end of a
                   file that repeats, the nearer way. */
                const double dur = (double)P->vdur / 10000.0;
                double wait = due - heard;
                if (dur > 0.0) { if (wait > dur * 0.5) wait -= dur; else if (wait < -dur * 0.5) wait += dur; }
                c->base = gr_clock_ms() - due;
                if ((wait > 700.0 || wait < -5000.0) && gr_clock_ms() - c->jumped > 500.0) {
                    c->jumped = gr_clock_ms();
                    gr_video_done(c->cam);
                    InterlockedExchange64(&P->seek_to, (LONG64)((dur > 0.0 ? fmod(heard, dur) : heard) * 10000.0));
                    return;
                }
                if (wait < -50.0 && gr_clock_ms() - c->shown < 250.0) { gr_video_done(c->cam); return; }
                if (wait > 1.0 && WaitForSingleObject(P->wake, (DWORD)GR_MIN(wait, 500.0)) == WAIT_OBJECT_0) {
                    gr_video_done(c->cam);
                    return;
                }
            } else if (!P->paused) {
                /* A file is shown at its own pace: each frame waits for its time */
                double wait = due - (gr_clock_ms() - c->base);
                /* A new run, a jump ahead, or far behind (the machine was busy, a pause): its clock starts again here */
                if (f.restart || wait > 1000.0 || wait < -250.0) { c->base = gr_clock_ms() - due; wait = 0.0; }
                if (wait > 1.0 && WaitForSingleObject(P->wake, (DWORD)wait) == WAIT_OBJECT_0) {
                    gr_video_done(c->cam);
                    return;
                }
            }
        }
        c->shown = gr_clock_ms();
        if (f.tex) cap_texture(c, f.tex, f.sub, f.w, f.h);
        else cap_pixels(c, f.pixels, f.pitch, f.w, f.h);
        if (file) InterlockedExchange64(&P->vpos, f.time);
        if (c->first) {
            c->first = false;
            AcquireSRWLockExclusive(&P->lock);
            wcsncpy(P->info, gr_video_mode(c->cam), 95);
            P->info[95] = 0;
            if (file) { P->vdur = gr_video_duration(c->cam); P->vfps = gr_video_fps(c->cam); }
            ReleaseSRWLockExclusive(&P->lock);
        }
    }
    gr_video_done(c->cam);
    if (gone) {                          /* unplugged, or taken by another program: tried again soon */
        set_status(P, c->kind == GR_PREVIEW_VIDEO ? L"This video stopped decoding" : L"The camera stopped (unplugged, or taken by another program)");
        c->gen = -1;
        WaitForSingleObject(P->wake, 1000);
    }
}

static void audio_step(Cap* c) {
    GrFeed* P = c->feed;
    WaitForSingleObject(P->wake, 10);                    /* WASAPI's own period */
    if (!c->peek) return;
    if (gr_peek_pump(c->peek, c->scope) < 0) {
        set_status(P, L"The device stopped");
        c->gen = -1;
        WaitForSingleObject(P->wake, 1000);
        return;
    }
    /* The view scrolls with it: told at most about 60 times a second, and only once until it has drawn */
    const double now = gr_clock_ms();
    if (now - c->posted >= 16.0 && !InterlockedExchange(&P->fresh, 1)) {
        c->posted = now;
        tell(P, GR_PREVIEW_PICTURE, (uint64_t)P->gen);
    }
}

static bool is_live(int kind) {
    return kind == GR_PREVIEW_SCREEN || kind == GR_PREVIEW_WINDOW || kind == GR_PREVIEW_CAMERA || kind == GR_PREVIEW_VIDEO || kind == GR_PREVIEW_AUDIO;
}

static DWORD WINAPI capture_main(void* arg) {
    GrFeed* P = (GrFeed*)arg;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);     /* the window capture's runtime, the camera */
    Cap c;
    memset(&c, 0, sizeof c);
    c.feed = P;
    c.gen = c.failed = -1;
    c.frame_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    while (!P->stop) {
        AcquireSRWLockShared(&P->lock);
        const int kind = P->src.kind;
        const bool live = is_live(kind) && P->watchers > 0;
        const uint64_t ext = P->src.ext;
        wchar_t path[MAX_PATH];
        wcscpy(path, P->src.path);
        const LONG gen = P->gen;
        /* The view moved to another card: frames are handed over differently */
        const bool moved = c.dev && P->have_luid && c.on_card != same_luid(P->ui_luid, c.luid) && kind != GR_PREVIEW_CAMERA;
        ReleaseSRWLockShared(&P->lock);
        if (!live) {
            if (c.dev || c.kind) cap_close(&c);
            c.gen = -1;
            WaitForSingleObject(P->wake, INFINITE);
            continue;
        }
        /* A source that couldn't be opened: a window again only when another source comes (it won't come
           back), a screen or a camera tried again every second (the secure desktop, a cable) */
        if (c.failed == gen) {
            if (kind == GR_PREVIEW_WINDOW) { WaitForSingleObject(P->wake, INFINITE); continue; }
            WaitForSingleObject(P->wake, 1000);
            c.failed = -1;
            continue;
        }
        if (!c.kind || c.gen != gen || moved) {
            c.gen = gen;
            if (!cap_open(&c, kind, ext, path)) { c.failed = gen; continue; }
        }
        switch (c.kind) {
            case GR_PREVIEW_SCREEN: screen_step(&c); break;
            case GR_PREVIEW_WINDOW: window_step(&c, (HWND)(uintptr_t)ext); break;
            case GR_PREVIEW_CAMERA:
            case GR_PREVIEW_VIDEO:  video_step(&c); break;
            case GR_PREVIEW_AUDIO:  audio_step(&c); break;
            default: break;
        }
    }
    cap_close(&c);
    free(c.rows);
    if (c.frame_ev) CloseHandle(c.frame_ev);
    if (SUCCEEDED(com)) CoUninitialize();
    feed_release(P);
    InterlockedDecrement(&s_threads);
    return 0;
}
/* ---- Audio files --------------------------------------------------------------------------------- */

typedef struct SoundJob { GrFeed* feed; LONG gen; wchar_t path[MAX_PATH]; } SoundJob;

/* Decoded on a worker into a history sized for the file; the view shows it filling in */
static void load_sound(void* arg) {
    SoundJob* j = (SoundJob*)arg;
    GrFeed* P = j->feed;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    const wchar_t* why = NULL;
    GrSoundInfo si;
    GrSoundRead* f = gr_soundread_open(j->path, &si, &why);
    GrScope* s = NULL;
    if (f) {
        s = gr_scope_make_for(si.channels, si.rate, si.seconds > 0.0 ? si.seconds : 3600.0);
        if (!s) why = L"Not enough memory for this file";
    }
    bool mine = false;
    AcquireSRWLockExclusive(&P->lock);
    if (j->gen == P->gen) {
        if (s) {
            P->scope = P->fs = s;
            P->fs_running = mine = true;
            P->alen = (int64_t)(si.seconds * si.rate + 0.5);
            wcsncpy(P->info, si.format, 95);
            P->info[95] = 0;
        } else {
            wcsncpy(P->status, why ? why : L"This file can't be read here", 95);
            P->status[95] = 0;
        }
    }
    ReleaseSRWLockExclusive(&P->lock);
    tell(P, GR_PREVIEW_PICTURE, (uint64_t)j->gen);
    int64_t n = 0;
    if (mine) {
        double told = gr_clock_ms();
        while ((n = gr_soundread_scope(f, s)) > 0 && j->gen == P->gen) {
            const double now = gr_clock_ms();
            if (now - told >= 33.0 && !InterlockedExchange(&P->fresh, 1)) {     /* the view follows, ~30 times a second */
                told = now;
                tell(P, GR_PREVIEW_PICTURE, (uint64_t)j->gen);
            }
        }
        AcquireSRWLockExclusive(&P->lock);
        const bool kept = P->fs == s;
        if (kept) {
            P->fs_running = false;
            P->alen = gr_scope_written(s);                   /* now known exactly */
            if (n < 0) { wcsncpy(P->status, L"Decoding stopped partway: the file may be damaged", 95); P->status[95] = 0; }
        }
        ReleaseSRWLockExclusive(&P->lock);
        if (!kept) gr_scope_free(s);                        /* the source changed meanwhile */
        else tell(P, GR_PREVIEW_PICTURE, (uint64_t)j->gen);
    } else {
        gr_scope_free(s);
    }
    gr_soundread_close(f);
    if (SUCCEEDED(com)) CoUninitialize();
    feed_release(P);
    free(j);
}

/* ---- Image files --------------------------------------------------------------------------------- */

typedef struct ImageJob { GrFeed* feed; LONG gen; wchar_t path[MAX_PATH]; } ImageJob;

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

/* The same in half floats for an HDR picture (linear scRGB, premultiplied): levels averaged as light */
static bool make_texture_half(ID3D11Device* dev, const uint16_t* px, int w, int h, ID3D11Texture2D** tex, ID3D11ShaderResourceView** srv) {
    int levels = 1;
    for (int m = w > h ? w : h; m > 1; m >>= 1) ++levels;
    if (levels > 16) return false;
    D3D11_SUBRESOURCE_DATA init[16];
    size_t total = 0;
    for (int l = 1, lw = w, lh = h; l < levels; ++l) { lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1; total += (size_t)lw * (size_t)lh * 4u; }
    uint16_t* chain = total ? (uint16_t*)malloc(total * 2u) : NULL;
    if (total && !chain) return false;
    init[0].pSysMem = px;
    init[0].SysMemPitch = (UINT)w * 8u;
    init[0].SysMemSlicePitch = 0;
    const uint16_t* src = px;
    uint16_t* dst = chain;
    int sw = w, sh = h;
    for (int l = 1; l < levels; ++l) {
        const int dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
        for (int y = 0; y < dh; ++y) {
            const uint16_t* r0 = src + (size_t)GR_MIN(2 * y, sh - 1) * (size_t)sw * 4u;
            const uint16_t* r1 = src + (size_t)GR_MIN(2 * y + 1, sh - 1) * (size_t)sw * 4u;
            uint16_t* o = dst + (size_t)y * (size_t)dw * 4u;
            for (int x = 0; x < dw; ++x) {
                const size_t a = (size_t)GR_MIN(2 * x, sw - 1) * 4u, b = (size_t)GR_MIN(2 * x + 1, sw - 1) * 4u;
                for (int k = 0; k < 4; ++k)
                    o[x * 4 + k] = gr_half_from(0.25f * (gr_half_to(r0[a + k]) + gr_half_to(r0[b + k]) + gr_half_to(r1[a + k]) + gr_half_to(r1[b + k])));
            }
        }
        init[l].pSysMem = dst;
        init[l].SysMemPitch = (UINT)dw * 8u;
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
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = SUCCEEDED(dev->lpVtbl->CreateTexture2D(dev, &td, init, tex)) &&
              SUCCEEDED(dev->lpVtbl->CreateShaderResourceView(dev, (ID3D11Resource*)*tex, NULL, srv));
    if (!ok) { GR_RELEASE(*srv); GR_RELEASE(*tex); }
    free(chain);
    return ok;
}

/* Whether a picture's pixels are light beyond white (floating or fixed point: JPEG XR, OpenEXR, Radiance
   through their codecs) rather than 0..1 codes */
static bool hdr_format(IWICImagingFactory* f, IWICBitmapSource* src) {
    WICPixelFormatGUID pf;
    if (FAILED(IWICBitmapSource_GetPixelFormat(src, &pf))) return false;
    IWICComponentInfo* ci = NULL;
    IWICPixelFormatInfo2* pi = NULL;
    bool hdr = false;
    if (SUCCEEDED(IWICImagingFactory_CreateComponentInfo(f, &pf, &ci)) && SUCCEEDED(ci->lpVtbl->QueryInterface(ci, &kIidFmtInfo2, (void**)&pi))) {
        WICPixelFormatNumericRepresentation r;
        if (SUCCEEDED(IWICPixelFormatInfo2_GetNumericRepresentation(pi, &r)))
            hdr = r == WICPixelFormatNumericRepresentationFloat || r == WICPixelFormatNumericRepresentationFixed;
    }
    if (pi) IWICPixelFormatInfo2_Release(pi);
    if (ci) IWICComponentInfo_Release(ci);
    return hdr;
}

/* An HDR picture read as linear scRGB in half floats, a strip at a time (never all of it in 32-bit floats),
   and the light it is mastered to: the brightest channel's 99.98th percentile, so a few hot pixels don't set it */
static bool read_hdr(IWICImagingFactory* f, IWICBitmapSource* src, UINT w, UINT h, uint16_t** out, float* peak) {
    IWICFormatConverter* cv = NULL;
    enum { STRIP = 64, BINS = 1024 };
    float* strip = (float*)malloc((size_t)w * STRIP * 16u);
    uint16_t* hx = (uint16_t*)malloc((size_t)w * h * 8u);
    uint32_t* hist = (uint32_t*)calloc(BINS, sizeof(uint32_t));
    bool ok = strip && hx && hist && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &cv)) &&
              SUCCEEDED(IWICFormatConverter_Initialize(cv, src, &kPrgbaFloat, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom));
    for (UINT y0 = 0; ok && y0 < h; y0 += STRIP) {
        const UINT n = GR_MIN((UINT)STRIP, h - y0);
        const WICRect rc = { 0, (INT)y0, (INT)w, (INT)n };
        if (FAILED(IWICFormatConverter_CopyPixels(cv, &rc, w * 16u, w * n * 16u, (BYTE*)strip))) { ok = false; break; }
        for (size_t i = 0; i < (size_t)w * n; ++i) {
            const float* p = strip + i * 4;
            uint16_t* o = hx + ((size_t)y0 * w + i) * 4;
            for (int k = 0; k < 4; ++k) o[k] = gr_half_from(isfinite(p[k]) ? GR_CLAMP(p[k], -65000.0f, 65000.0f) : 0.0f);
            const float a = p[3] > 1e-6f ? p[3] : 1.0f;
            const float m = fmaxf(p[0], fmaxf(p[1], p[2])) / a * GR_SCRGB_NITS;
            hist[GR_CLAMP((int)(gr_pq_encode(m) * (BINS - 1) + 0.5f), 0, BINS - 1)]++;
        }
    }
    if (ok) {
        const uint64_t total = (uint64_t)w * h, keep = total - total / 5000u;
        uint64_t run = 0;
        int b = 0;
        for (; b < BINS - 1 && run + hist[b] < keep; ++b) run += hist[b];
        *peak = fmaxf(gr_pq_decode((float)b / (BINS - 1)), 100.0f);
        *out = hx;
        hx = NULL;
    }
    if (cv) IWICFormatConverter_Release(cv);
    free(strip);
    free(hx);
    free(hist);
    return ok;
}

static void load_image(void* arg) {
    ImageJob* j = (ImageJob*)arg;
    GrFeed* P = j->feed;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory* f = NULL;
    IWICBitmapDecoder* dec = NULL;
    IWICBitmapFrameDecode* fr = NULL;
    IWICBitmapScaler* sc = NULL;
    IWICFormatConverter* cv = NULL;
    uint8_t* px = NULL;
    uint16_t* hx = NULL;                                   /* an HDR picture's half floats */
    float peak = 0.0f;
    bool hdr = false;
    UINT w = 0, h = 0;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(&kClsidWic, NULL, CLSCTX_INPROC_SERVER, &kIidWic, (void**)&f)) &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(f, j->path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) &&
        SUCCEEDED(IWICBitmapFrameDecode_GetSize(fr, &w, &h)) && w && h) {
        IWICBitmapSource* src = (IWICBitmapSource*)fr;
        hdr = hdr_format(f, src);
        const UINT side = hdr ? HDR_MAX_SIDE : MAX_SIDE;
        if (w > side || h > side) {                    /* larger than any card shows at once: scaled down */
            const double k = (double)side / (double)(w > h ? w : h);
            const UINT nw = (UINT)((double)w * k), nh = (UINT)((double)h * k);
            if (SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(f, &sc)) && SUCCEEDED(IWICBitmapScaler_Initialize(sc, src, nw ? nw : 1, nh ? nh : 1, WICBitmapInterpolationModeFant))) {
                src = (IWICBitmapSource*)sc;
                w = nw ? nw : 1;
                h = nh ? nh : 1;
            }
        }
        if (hdr) ok = read_hdr(f, src, w, h, &hx, &peak);
        else if (SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &cv)) &&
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
    AcquireSRWLockShared(&P->lock);
    if (ok && P->made_dev && j->gen == P->gen) { dev = P->made_dev; dev->lpVtbl->AddRef(dev); }
    ReleaseSRWLockShared(&P->lock);
    const bool made = dev && (hdr ? make_texture_half(dev, hx, (int)w, (int)h, &tex, &srv) : make_texture(dev, px, (int)w, (int)h, &tex, &srv));
    if (ok && hdr && !made) {
        /* No card to take it: shown tone mapped into 8 bits instead */
        px = (uint8_t*)malloc((size_t)w * h * 4u);
        if (!px) ok = false;
        for (size_t i = 0; px && i < (size_t)w * h; ++i) {
            const float a = gr_half_to(hx[i * 4 + 3]), ia = a > 1e-6f ? 1.0f / a : 1.0f;
            const float n[3] = { gr_half_to(hx[i * 4]) * ia * GR_SCRGB_NITS, gr_half_to(hx[i * 4 + 1]) * ia * GR_SCRGB_NITS, gr_half_to(hx[i * 4 + 2]) * ia * GR_SCRGB_NITS };
            float s[3];
            gr_hdr_to_sdr(n, peak, s);
            const float aa = GR_CLAMP(a, 0.0f, 1.0f);
            px[i * 4 + 0] = (uint8_t)(s[2] * aa * 255.0f + 0.5f);
            px[i * 4 + 1] = (uint8_t)(s[1] * aa * 255.0f + 0.5f);
            px[i * 4 + 2] = (uint8_t)(s[0] * aa * 255.0f + 0.5f);
            px[i * 4 + 3] = (uint8_t)(aa * 255.0f + 0.5f);
        }
    }
    free(hx);
    AcquireSRWLockExclusive(&P->lock);
    const bool current = j->gen == P->gen;
    if (current && made && dev == P->made_dev) {
        GR_RELEASE(P->ready_srv);
        GR_RELEASE(P->ready_tex);
        P->ready_tex = tex;
        P->ready_srv = srv;
        tex = NULL;
        srv = NULL;
        P->rw = (int)w;
        P->rh = (int)h;
        P->ready_hdr = hdr;
        P->ready_peak = peak;
        P->mode = MODE_TEXTURE;
        P->on_card = false;
    } else if (current && ok) {
        free(P->cpu);
        P->cpu = px;
        P->cpu_cap = (size_t)w * h * 4u;
        P->cw = (int)w;
        P->ch = (int)h;
        P->mode = MODE_MEMORY;
        P->on_card = false;
        px = NULL;
    }
    if (current && !ok) wcscpy(P->status, L"Windows can't read this image");
    ReleaseSRWLockExclusive(&P->lock);
    GR_RELEASE(srv);
    GR_RELEASE(tex);
    GR_RELEASE(dev);
    free(px);
    if (current && ok) delivered(P, false);
    else if (current) tell(P, GR_PREVIEW_PICTURE, (uint64_t)j->gen);
    feed_release(P);
    free(j);
}

/* ---- The source ---------------------------------------------------------------------------------- */

GrFeed* gr_feed_create(uint32_t topic) {
    GrFeed* P = (GrFeed*)calloc(1, sizeof *P);
    if (!P) return NULL;
    InitializeSRWLock(&P->lock);
    P->refs = 2;
    P->topic[0] = (LONG)topic;
    P->seek_to = -1;
    P->fps_t0 = gr_clock_ticks();
    P->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    P->thread = P->wake ? CreateThread(NULL, 0, capture_main, P, CREATE_SUSPENDED, NULL) : NULL;
    if (!P->thread) { if (P->wake) CloseHandle(P->wake); free(P); return NULL; }
    SetThreadDescription(P->thread, L"Greedy capture");
    InterlockedIncrement(&s_threads);
    ResumeThread(P->thread);
    return P;
}

static void feed_release(GrFeed* P) {
    if (InterlockedDecrement(&P->refs)) return;
    GR_RELEASE(P->ready_srv);
    GR_RELEASE(P->ready_tex);
    free(P->cpu);
    free(P->spare);
    if (P->fs) gr_scope_free(P->fs);
    CloseHandle(P->thread);
    CloseHandle(P->wake);
    free(P);
}

void gr_feed_free(GrFeed* P) {
    if (!P) return;
    gr_feed_device_lost(P);
    AcquireSRWLockExclusive(&P->lock);
    ++P->gen;                                           /* a worker still decoding for it throws its work away */
    if (P->fs) {
        if (P->scope == P->fs) P->scope = NULL;
        if (!P->fs_running) gr_scope_free(P->fs);       /* else its worker frees it */
        P->fs = NULL;
    }
    ReleaseSRWLockExclusive(&P->lock);
    InterlockedExchange(&P->stop, 1);
    SetEvent(P->wake);
    feed_release(P);
}

/* ---- Shared ---- */

#define SHARED_MAX 64
static GrFeed* s_shared[SHARED_MAX];

static bool same_source(const GrPreviewSource* a, const GrPreviewSource* b) {
    return a->kind == b->kind && a->ext == b->ext && !wcscmp(a->path, b->path);
}

GrFeed* gr_feed_share(const GrPreviewSource* s, uint32_t topic) {
    int free_at = -1;
    GrFeed* f = NULL;
    for (int i = 0; i < SHARED_MAX && !f; ++i) {
        if (!s_shared[i]) { if (free_at < 0) free_at = i; }
        else if (same_source(&s_shared[i]->src, s)) f = s_shared[i];
    }
    if (!f) {
        if (free_at < 0 || !(f = gr_feed_create(topic))) return NULL;
        f->users[0] = 1;
        s_shared[free_at] = f;
        gr_feed_show(f, s);
        return f;
    }
    for (int i = 0; i < 2; ++i) if (f->topic[i] == (LONG)topic) { f->users[i]++; return f; }
    for (int i = 0; i < 2; ++i) if (!f->users[i]) { f->users[i] = 1; InterlockedExchange(&f->topic[i], (LONG)topic); return f; }
    return NULL;
}

void gr_feed_unshare(GrFeed* f, uint32_t topic) {
    if (!f) return;
    for (int i = 0; i < 2; ++i)
        if (f->users[i] && f->topic[i] == (LONG)topic && !--f->users[i]) InterlockedExchange(&f->topic[i], 0);
    if (f->users[0] || f->users[1]) return;
    for (int i = 0; i < SHARED_MAX; ++i) if (s_shared[i] == f) s_shared[i] = NULL;
    gr_feed_free(f);
}

bool gr_feed_wait_all(int ms) {
    for (const double end = gr_clock_ms() + ms; s_threads > 0; Sleep(2)) if (gr_clock_ms() > end) return false;
    return true;
}
void gr_feed_heard(GrFeed* P) { InterlockedExchange(&P->fresh, 0); }

const GrScope* gr_feed_scope_lock(GrFeed* P) {
    InterlockedExchange(&P->fresh, 0);
    AcquireSRWLockShared(&P->lock);
    return P->scope;
}

void gr_feed_scope_unlock(GrFeed* P) { ReleaseSRWLockShared(&P->lock); }

void gr_feed_show(GrFeed* P, const GrPreviewSource* s) {
    AcquireSRWLockExclusive(&P->lock);
    P->src = *s;
    P->src.name[127] = P->src.detail[127] = P->src.path[MAX_PATH - 1] = 0;
    const LONG gen = ++P->gen;
    P->mode = MODE_NONE;
    P->status[0] = 0;
    P->info[0] = 0;
    P->frames = P->skipped = P->fps_frames = 0;
    P->fps = 0.0;
    P->fps_t0 = gr_clock_ticks();
    P->vdur = 0;
    P->vfps = 0.0;
    P->alen = 0;
    GrScope* dead = NULL;
    if (P->fs) {                                         /* the last audio file's: freed now, or by its worker */
        if (P->scope == P->fs) P->scope = NULL;
        if (!P->fs_running) dead = P->fs;                 /* up to an hour of sound: freed after the lock */
        P->fs = NULL;
    }
    ReleaseSRWLockExclusive(&P->lock);
    if (dead) gr_scope_free(dead);
    InterlockedExchange(&P->paused, 0);
    InterlockedExchange64(&P->seek_to, -1);
    InterlockedExchange64(&P->vpos, 0);
    InterlockedExchange(&P->fresh, 0);
    InterlockedExchange(&P->pending, 0);
    if (s->kind == GR_PREVIEW_SOUND) {
        SoundJob* j = (SoundJob*)calloc(1, sizeof *j);
        if (j) {
            j->feed = P;
            InterlockedIncrement(&P->refs);
            j->gen = gen;
            wcsncpy(j->path, s->path, MAX_PATH - 1);
            if (!gr_jobs_run(load_sound, j)) { feed_release(P); free(j); }
        }
    }
    if (s->kind == GR_PREVIEW_IMAGE) {
        ImageJob* j = (ImageJob*)calloc(1, sizeof *j);
        if (j) {
            j->feed = P;
            InterlockedIncrement(&P->refs);
            j->gen = gen;
            wcsncpy(j->path, s->path, MAX_PATH - 1);
            if (!gr_jobs_run(load_image, j)) { feed_release(P); free(j); }
        }
    }
    if (P->wake) SetEvent(P->wake);
    tell(P, GR_PREVIEW_SOURCE, (uint64_t)gen);
}

void gr_feed_get(GrFeed* P, GrPreviewSource* out) {
    AcquireSRWLockShared(&P->lock);
    *out = P->src;
    ReleaseSRWLockShared(&P->lock);
}

void gr_feed_watch(GrFeed* P, bool on) {
    InterlockedAdd(&P->watchers, on ? 1 : -1);
    if (P->wake) SetEvent(P->wake);
}

void gr_feed_transport(GrFeed* P, GrPreviewTransport* out) {
    AcquireSRWLockShared(&P->lock);
    out->has = P->src.kind == GR_PREVIEW_VIDEO && P->vfps > 0.0;
    out->dur = P->vdur;
    out->fps = P->vfps;
    ReleaseSRWLockShared(&P->lock);
    out->paused = P->paused != 0;
    out->pos = (int64_t)P->vpos;
    const LONG64 to = P->seek_to;
    if (to >= 0) out->pos = (int64_t)to;                /* asked for: shown as there already */
}

void gr_feed_play(GrFeed* P, bool on) {
    InterlockedExchange(&P->paused, on ? 0 : 1);
    if (P->wake) SetEvent(P->wake);
}

void gr_feed_seek(GrFeed* P, int64_t t) {
    AcquireSRWLockShared(&P->lock);
    const int64_t dur = P->vdur;
    const double fps = P->vfps;
    ReleaseSRWLockShared(&P->lock);
    const int64_t frame = fps > 0.0 ? (int64_t)(1.0e7 / fps) : 0;
    if (dur > frame && t > dur - frame) t = dur - frame;      /* the last frame, not past the end */
    if (t < 0) t = 0;
    InterlockedExchange64(&P->seek_to, t);
    if (P->wake) SetEvent(P->wake);
}

void gr_feed_step(GrFeed* P, int frames) {
    GrPreviewTransport tr;
    gr_feed_transport(P, &tr);
    if (!tr.has) return;
    InterlockedExchange(&P->paused, 1);
    gr_feed_seek(P, tr.pos + (int64_t)((double)frames * 1.0e7 / tr.fps + (frames > 0 ? 0.5 : -0.5)));
}

bool gr_feed_pixel(GrFeed* P, GrDevice* d, int x, int y, uint32_t* bgra) {
    if (!d || !d->dev || !P->pic || x < 0 || y < 0 || x >= P->pw || y >= P->ph) return false;
    ID3D11DeviceContext* cx = d->ctx;
    D3D11_TEXTURE2D_DESC pd;
    P->pic->lpVtbl->GetDesc(P->pic, &pd);
    if (pd.Format != P->probe_fmt) {
        for (int i = 0; i < 2; ++i) { GR_RELEASE(P->probe[i]); P->probe_busy[i] = false; }
        P->probe_fmt = pd.Format;
    }
    /* What came back since */
    for (int i = 0; i < 2; ++i) {
        if (!P->probe_busy[i]) continue;
        D3D11_MAPPED_SUBRESOURCE m;
        if (cx->lpVtbl->Map(cx, (ID3D11Resource*)P->probe[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) == S_OK) {
            if (P->probe_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                /* HDR: the pixel's light, and the colour the screen shows for it */
                const uint16_t* hp = (const uint16_t*)m.pData;
                const float a = gr_half_to(hp[3]), ia = a > 1e-6f ? 1.0f / a : 1.0f;
                for (int k = 0; k < 3; ++k) P->got_nits[k] = fmaxf(gr_half_to(hp[k]) * ia, 0.0f) * GR_SCRGB_NITS;
                float s[3];
                gr_hdr_to_sdr(P->got_nits, P->peak, s);
                P->got = 0xFF000000u | ((uint32_t)(s[0] * 255.0f + 0.5f) << 16) | ((uint32_t)(s[1] * 255.0f + 0.5f) << 8) | (uint32_t)(s[2] * 255.0f + 0.5f);
            } else P->got = *(const uint32_t*)m.pData;
            P->got_x = P->probe_x[i];
            P->got_y = P->probe_y[i];
            P->got_ok = true;
            cx->lpVtbl->Unmap(cx, (ID3D11Resource*)P->probe[i], 0);
            P->probe_busy[i] = false;
        }
    }
    /* Asked again each frame: a live picture changes under a still pointer */
    for (int i = 0; i < 2; ++i) {
        if (P->probe_busy[i]) continue;
        if (!P->probe[i]) {
            D3D11_TEXTURE2D_DESC td;
            memset(&td, 0, sizeof td);
            td.Width = td.Height = td.MipLevels = td.ArraySize = 1;
            td.Format = pd.Format;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_STAGING;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(d->dev->lpVtbl->CreateTexture2D(d->dev, &td, NULL, &P->probe[i]))) break;
        }
        const D3D11_BOX box = { (UINT)x, (UINT)y, 0, (UINT)x + 1, (UINT)y + 1, 1 };
        cx->lpVtbl->CopySubresourceRegion(cx, (ID3D11Resource*)P->probe[i], 0, 0, 0, 0, (ID3D11Resource*)P->pic, 0, &box);
        P->probe_x[i] = x;
        P->probe_y[i] = y;
        P->probe_busy[i] = true;
        break;
    }
    const bool ok = P->got_ok && P->got_x == x && P->got_y == y;
    /* Not back yet: one more frame (a damage made while drawing would be lost; an event comes after it) */
    if (!ok) tell(P, GR_PREVIEW_PICTURE, (uint64_t)P->gen);
    if (ok && bgra) *bgra = P->got;
    return ok;
}

/* Under the lock already (between gr_preview_scope_lock and unlock): an SRW lock taken twice by one
   thread deadlocks as soon as a writer waits between the two */
static void stats_of(GrFeed* P, GrPreviewStats* out);
void gr_feed_stats_locked(GrFeed* P, GrPreviewStats* out) { stats_of(P, out); }

void gr_feed_stats(GrFeed* P, GrPreviewStats* out) {
    AcquireSRWLockShared(&P->lock);
    stats_of(P, out);
    ReleaseSRWLockShared(&P->lock);
}

static void stats_of(GrFeed* P, GrPreviewStats* out) {
    out->w = P->pw;
    out->h = P->ph;
    const double since = gr_clock_ticks_ms(gr_clock_ticks() - P->fps_t0) / 1000.0;
    out->fps = since >= 2.0 ? (double)P->fps_frames / since : P->fps;    /* nothing new for a while: it shows */
    out->frames = P->frames;
    out->skipped = P->skipped;
    out->on_card = P->on_card;
    wcscpy(out->status, P->status);
    wcscpy(out->info, P->info);
    out->length = P->alen;
    out->loading = P->fs != NULL && P->fs_running;
}

/* ---- The view's side ----------------------------------------------------------------------------- */

static void drop_opened(GrFeed* P) {
    if (P->keyed) { P->keyed->lpVtbl->Release(P->keyed); P->keyed = NULL; }
    GR_RELEASE(P->opened);
    P->opened_gen = -1;
}

void gr_feed_device_lost(GrFeed* P) {
    drop_opened(P);
    AcquireSRWLockExclusive(&P->lock);
    GR_RELEASE(P->ready_srv);
    GR_RELEASE(P->ready_tex);
    GR_RELEASE(P->made_dev);
    ReleaseSRWLockExclusive(&P->lock);
    GR_RELEASE(P->srv);
    GR_RELEASE(P->pic);
    P->pw = P->ph = 0;
    P->dev = NULL;
    for (int i = 0; i < 2; ++i) { GR_RELEASE(P->probe[i]); P->probe_busy[i] = false; }
    P->got_ok = false;
}

/* The view's own picture, with every mip level, made again when the size changes */
static bool ensure_pic(GrFeed* P, GrDevice* d, int w, int h) {
    if (P->pic && P->pw == w && P->ph == h) return true;
    GR_RELEASE(P->srv);
    GR_RELEASE(P->pic);
    P->pw = P->ph = 0;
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
    if (FAILED(d->dev->lpVtbl->CreateTexture2D(d->dev, &td, NULL, &P->pic)) ||
        FAILED(d->dev->lpVtbl->CreateShaderResourceView(d->dev, (ID3D11Resource*)P->pic, NULL, &P->srv))) {
        GR_RELEASE(P->srv);
        GR_RELEASE(P->pic);
        return false;
    }
    P->pw = w;                                           /* the stats read these without caring for a torn read */
    P->ph = h;
    return true;
}

void gr_feed_use_device(GrFeed* P, GrDevice* d) {
    if (!d || !d->dev) return;
    if (P->dev == d && P->made_dev == d->dev && P->have_luid && memcmp(&P->ui_luid, &d->luid, sizeof(LUID)) == 0) return;
    gr_feed_device_lost(P);
    P->dev = d;
    AcquireSRWLockExclusive(&P->lock);
    P->ui_luid = d->luid;
    P->have_luid = true;
    P->made_dev = d->dev;
    d->dev->lpVtbl->AddRef(d->dev);
    ReleaseSRWLockExclusive(&P->lock);
    if (P->wake) SetEvent(P->wake);                      /* the capture decides again how to hand pictures over */
}

ID3D11ShaderResourceView* gr_feed_picture(GrFeed* P, GrDevice* d, int* w, int* h) {
    if (!d || !d->dev) return NULL;
    gr_feed_use_device(P, d);
    const LONG gen = P->gen;
    if (P->shown_gen != gen) {                           /* another source: the old picture is not shown */
        P->shown_gen = gen;
        P->hdr = false;
        GR_RELEASE(P->srv);
        GR_RELEASE(P->pic);
        P->pw = P->ph = 0;
    }
    if (InterlockedExchange(&P->pending, 0)) {
        ID3D11DeviceContext* cx = d->ctx;
        AcquireSRWLockShared(&P->lock);
        const int mode = P->mode;
        const HANDLE shared = P->shared;
        const LONG sgen = P->shared_gen;
        const int sw = P->sw, sh = P->sh;
        ReleaseSRWLockShared(&P->lock);
        if (mode == MODE_CARD && shared) {
            if (P->opened_gen != sgen) {
                drop_opened(P);
                if (SUCCEEDED(d->dev->lpVtbl->OpenSharedResource(d->dev, shared, &kIidTex2D, (void**)&P->opened)) &&
                    SUCCEEDED(P->opened->lpVtbl->QueryInterface(P->opened, &kIidKeyed, (void**)&P->keyed)))
                    P->opened_gen = sgen;
                else drop_opened(P);
            }
            if (P->keyed && P->keyed->lpVtbl->AcquireSync(P->keyed, 1, 0) == S_OK) {
                P->hdr = false;
                if (ensure_pic(P, d, sw, sh)) {
                    cx->lpVtbl->CopySubresourceRegion(cx, (ID3D11Resource*)P->pic, 0, 0, 0, 0, (ID3D11Resource*)P->opened, 0, NULL);
                    cx->lpVtbl->GenerateMips(cx, P->srv);
                }
                P->keyed->lpVtbl->ReleaseSync(P->keyed, 0);
            }
        } else if (mode == MODE_TEXTURE) {
            /* (HDR comes only this way: an image made by the worker) */
            AcquireSRWLockExclusive(&P->lock);           /* made already: only taken */
            if (P->ready_srv) {
                GR_RELEASE(P->srv);
                GR_RELEASE(P->pic);
                P->pic = P->ready_tex;
                P->srv = P->ready_srv;
                P->ready_tex = NULL;
                P->ready_srv = NULL;
                P->pw = P->rw;
                P->ph = P->rh;
                P->hdr = P->ready_hdr;
                P->peak = P->ready_peak;
            }
            ReleaseSRWLockExclusive(&P->lock);
        } else if (mode == MODE_MEMORY) {
            /* Taken out under the lock (pointers only), uploaded outside it: the capture never waits for
               the upload, nor the upload for the capture */
            AcquireSRWLockExclusive(&P->lock);
            uint8_t* buf = P->cpu;
            const size_t cap = P->cpu_cap;
            const int bw = P->cw, bh = P->ch;
            const LONG gen = P->gen;
            P->cpu = NULL;
            P->cpu_cap = 0;
            ReleaseSRWLockExclusive(&P->lock);
            P->hdr = false;
            if (buf && ensure_pic(P, d, bw, bh)) {
                cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)P->pic, 0, NULL, buf, (UINT)bw * 4u, 0);
                cx->lpVtbl->GenerateMips(cx, P->srv);
            }
            /* Still the latest: back where it was (a pixel can be read from it); else a spare to fill */
            AcquireSRWLockExclusive(&P->lock);
            if (buf && !P->cpu && P->gen == gen && P->mode == MODE_MEMORY) { P->cpu = buf; P->cpu_cap = cap; P->cw = bw; P->ch = bh; buf = NULL; }
            else if (buf && !P->spare) { P->spare = buf; P->spare_cap = cap; buf = NULL; }
            ReleaseSRWLockExclusive(&P->lock);
            free(buf);
        }
    }
    if (w) *w = P->pw;
    if (h) *h = P->ph;
    return P->srv;
}

bool gr_feed_hdr(GrFeed* P, float* peak_nits) {
    if (peak_nits) *peak_nits = P->peak;
    return P->hdr && P->pic;
}

bool gr_feed_pixel_nits(GrFeed* P, float nits[3]) {
    if (!P->hdr || !P->got_ok) return false;
    for (int k = 0; k < 3; ++k) nits[k] = P->got_nits[k];
    return true;
}