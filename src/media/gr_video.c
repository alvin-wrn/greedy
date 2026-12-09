#include "media/gr_video.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Ours, so nothing depends on which import library defines them */
static const GUID kMtMajor        = { 0x48eba18e, 0xf8c9, 0x4687, { 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f } };
static const GUID kMtSubtype      = { 0xf7e34c9a, 0x42e8, 0x4714, { 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 } };
static const GUID kMtFrameSize    = { 0x1652c33d, 0xd6b2, 0x4012, { 0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d } };
static const GUID kMtFrameRate    = { 0xc459a2e8, 0x3d2c, 0x4e44, { 0xb1, 0x32, 0xfe, 0xe5, 0x15, 0x6c, 0x7b, 0xb0 } };
static const GUID kMtAperture     = { 0xd7388766, 0x18fe, 0x48c6, { 0xa1, 0x77, 0xee, 0x89, 0x48, 0x67, 0xc8, 0xc4 } };
static const GUID kMtStride       = { 0x644b4e48, 0x1e02, 0x4516, { 0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6 } };
static const GUID kVideo          = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kRgb32          = { 0x00000016, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kArgb32         = { 0x00000015, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kVideoProc      = { 0xfb394f3d, 0xccf1, 0x42ee, { 0xbb, 0xb3, 0xf9, 0xb8, 0x45, 0xd5, 0x68, 0x1d } };
static const GUID kAdvancedProc   = { 0x0f81da2c, 0xb537, 0x4672, { 0xa8, 0xb2, 0xa6, 0x81, 0xb1, 0x73, 0x07, 0xa3 } };
static const GUID kD3dManager     = { 0xec822da2, 0xe1e9, 0x4b29, { 0xa0, 0xd8, 0x56, 0x3c, 0x71, 0x9f, 0x52, 0x69 } };
static const GUID kLowLatency     = { 0x9c27891a, 0xed7a, 0x40e1, { 0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee } };
static const GUID kSourceType     = { 0xc60ac5fe, 0x252a, 0x478f, { 0xa0, 0xef, 0xbc, 0x8f, 0xa5, 0xf7, 0xca, 0xd3 } };
static const GUID kVidcap         = { 0x8ac3587a, 0x4ae7, 0x42d8, { 0x99, 0xe0, 0x0a, 0x60, 0x13, 0xee, 0xf9, 0x0f } };
static const GUID kSymbolicLink   = { 0x58f0aad8, 0x22bf, 0x4f8a, { 0xbb, 0x3d, 0xd2, 0xc4, 0x97, 0x8c, 0x6e, 0x2f } };
static const GUID kIid2dBuffer    = { 0x7dc9d5f9, 0x9ed9, 0x44ec, { 0x9b, 0xbf, 0x06, 0x00, 0xbb, 0x58, 0x9f, 0xbb } };
static const GUID kIidDxgiBuffer  = { 0xe7174cfa, 0x1c9e, 0x48b1, { 0x88, 0x66, 0x62, 0x62, 0x26, 0xbf, 0xc2, 0x58 } };
static const GUID kIidMultithread = { 0x9b7e4e00, 0x342c, 0x4106, { 0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0 } };
static const GUID kIidTex2D       = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };

static const GUID kTimeFormat     = { 0 };
static const GUID kPdDuration     = { 0x6c990d33, 0xbb8e, 0x477a, { 0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a } };   /* MF_PD_DURATION */
#define MEDIASOURCE 0xFFFFFFFFu   /* GUID_NULL: 100 ns units */

#define FIRST_VIDEO 0xFFFFFFFCu
#define ALL_STREAMS 0xFFFFFFFEu

typedef struct Multithread Multithread;
struct Multithread { const struct {
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(Multithread*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE* AddRef)(Multithread*);
    ULONG   (STDMETHODCALLTYPE* Release)(Multithread*);
    void    (STDMETHODCALLTYPE* Enter)(Multithread*);
    void    (STDMETHODCALLTYPE* Leave)(Multithread*);
    BOOL    (STDMETHODCALLTYPE* SetMultithreadProtected)(Multithread*, BOOL);
    BOOL    (STDMETHODCALLTYPE* GetMultithreadProtected)(Multithread*); }* lpVtbl; };

typedef HRESULT (WINAPI* DeviceSourceFn)(IMFAttributes*, IMFMediaSource**);
typedef HRESULT (WINAPI* ReaderFn)(IMFMediaSource*, IMFAttributes*, IMFSourceReader**);
typedef HRESULT (WINAPI* UrlReaderFn)(LPCWSTR, IMFAttributes*, IMFSourceReader**);
typedef HRESULT (WINAPI* ManagerFn)(UINT*, IMFDXGIDeviceManager**);

#define REL(p) do { if (p) { (p)->lpVtbl->Release(p); (p) = NULL; } } while (0)

struct GrVideo {
    IMFMediaSource*       source;
    IMFSourceReader*      reader;
    IMFDXGIDeviceManager* manager;
    bool                  on_card, file, restart;
    int                   w, h;
    LONG                  stride;
    IMFSample*            sample;          /* the frame read, until gr_video_done */
    IMFMediaBuffer*       buf;
    IMF2DBuffer*          buf2d;
    ID3D11Texture2D*      tex;
    bool                  locked;
    int64_t               duration;
    double                fps;
    wchar_t               mode[96];
};

static void read_size(GrVideo* c) {
    IMFMediaType* t = NULL;
    if (FAILED(c->reader->lpVtbl->GetCurrentMediaType(c->reader, FIRST_VIDEO, &t))) return;
    UINT64 fs = 0;
    if (SUCCEEDED(t->lpVtbl->GetUINT64(t, &kMtFrameSize, &fs))) { c->w = (int)(fs >> 32); c->h = (int)(fs & 0xFFFFFFFFu); }
    UINT32 st = 0;
    c->stride = SUCCEEDED(t->lpVtbl->GetUINT32(t, &kMtStride, &st)) ? (LONG)st : c->w * 4;
    /* Decoders pad to whole blocks (1088 rows for 1080): only what is meant to be seen */
    MFVideoArea area;
    UINT32 got = 0;
    if (SUCCEEDED(t->lpVtbl->GetBlob(t, &kMtAperture, (UINT8*)&area, sizeof area, &got)) && got == sizeof area &&
        area.OffsetX.value == 0 && area.OffsetY.value == 0 && area.Area.cx > 0 && area.Area.cy > 0 && area.Area.cx <= c->w && area.Area.cy <= c->h) {
        c->w = (int)area.Area.cx;
        c->h = (int)area.Area.cy;
    }
    t->lpVtbl->Release(t);
}

static void describe(GrVideo* c, IMFMediaType* t) {
    GUID sub = { 0 };
    UINT64 fs = 0;
    t->lpVtbl->GetGUID(t, &kMtSubtype, &sub);
    t->lpVtbl->GetUINT64(t, &kMtFrameSize, &fs);
    const char cc[5] = { (char)(sub.Data1 & 0xFF), (char)((sub.Data1 >> 8) & 0xFF), (char)((sub.Data1 >> 16) & 0xFF), (char)(sub.Data1 >> 24), 0 };
    const bool printable = cc[0] >= 0x20 && cc[0] < 0x7F && cc[1] >= 0x20 && cc[2] >= 0x20 && cc[3] >= 0x20;
    swprintf(c->mode, 96, L"%u \x00D7 %u%ls%hs", (unsigned)(fs >> 32), (unsigned)(fs & 0xFFFFFFFFu), printable ? L" \x00B7 " : L"", printable ? cc : "");
}

/* The camera's largest mode, the fastest of those; the reader decodes and converts from it */
static bool choose_mode(GrVideo* c) {
    IMFMediaType* best = NULL;
    UINT64 best_area = 0;
    double best_fps = 0.0;
    for (DWORD i = 0;; ++i) {
        IMFMediaType* t = NULL;
        if (FAILED(c->reader->lpVtbl->GetNativeMediaType(c->reader, FIRST_VIDEO, i, &t))) break;
        UINT64 fs = 0, fr = 0;
        t->lpVtbl->GetUINT64(t, &kMtFrameSize, &fs);
        t->lpVtbl->GetUINT64(t, &kMtFrameRate, &fr);
        const UINT64 area = (fs >> 32) * (fs & 0xFFFFFFFFu);
        const double fps = (fr & 0xFFFFFFFFu) ? (double)(fr >> 32) / (double)(fr & 0xFFFFFFFFu) : 0.0;
        if (area > best_area || (area == best_area && fps > best_fps)) {
            REL(best);
            best = t;
            best_area = area;
            best_fps = fps;
        } else {
            t->lpVtbl->Release(t);
        }
    }
    if (!best) return false;
    describe(c, best);
    const HRESULT hr = c->reader->lpVtbl->SetCurrentMediaType(c->reader, FIRST_VIDEO, NULL, best);
    best->lpVtbl->Release(best);
    return SUCCEEDED(hr);
}

static bool set_output(GrVideo* c, const GUID* subtype) {
    IMFMediaType* t = NULL;
    if (FAILED(MFCreateMediaType(&t))) return false;
    t->lpVtbl->SetGUID(t, &kMtMajor, &kVideo);
    t->lpVtbl->SetGUID(t, &kMtSubtype, subtype);
    const HRESULT hr = c->reader->lpVtbl->SetCurrentMediaType(c->reader, FIRST_VIDEO, NULL, t);
    t->lpVtbl->Release(t);
    return SUCCEEDED(hr);
}

static void close_reader(GrVideo* c) {
    gr_video_done(c);
    REL(c->reader);
    REL(c->manager);
}

void gr_video_close(GrVideo* c) {
    if (!c) return;
    close_reader(c);
    if (c->source) { c->source->lpVtbl->Shutdown(c->source); REL(c->source); }
    free(c);
    MFShutdown();
}

static ReaderFn    make_reader;
static UrlReaderFn make_url_reader;
static ManagerFn   make_manager;

static bool open_reader(GrVideo* c, ID3D11Device* dev, const wchar_t* url) {
    IMFAttributes* a = NULL;
    if (FAILED(MFCreateAttributes(&a, 4))) return false;
    if (!url) a->lpVtbl->SetUINT32(a, &kLowLatency, TRUE);
    c->on_card = false;
    if (dev && make_manager) {
        UINT token = 0;
        Multithread* mt = NULL;
        if (SUCCEEDED(dev->lpVtbl->QueryInterface(dev, &kIidMultithread, (void**)&mt))) { mt->lpVtbl->SetMultithreadProtected(mt, TRUE); mt->lpVtbl->Release(mt); }
        if (SUCCEEDED(make_manager(&token, &c->manager)) && SUCCEEDED(c->manager->lpVtbl->ResetDevice(c->manager, (IUnknown*)dev, token))) {
            a->lpVtbl->SetUnknown(a, &kD3dManager, (IUnknown*)c->manager);
            a->lpVtbl->SetUINT32(a, &kAdvancedProc, TRUE);
            c->on_card = true;
        } else {
            REL(c->manager);
        }
    }
    if (!c->on_card) a->lpVtbl->SetUINT32(a, &kVideoProc, TRUE);
    const HRESULT hr = url ? make_url_reader(url, a, &c->reader) : make_reader(c->source, a, &c->reader);
    a->lpVtbl->Release(a);
    if (FAILED(hr)) { REL(c->manager); return false; }
    bool ok;
    if (url) {
        /* The picture only: the sound is not decoded */
        c->reader->lpVtbl->SetStreamSelection(c->reader, ALL_STREAMS, FALSE);
        ok = SUCCEEDED(c->reader->lpVtbl->SetStreamSelection(c->reader, FIRST_VIDEO, TRUE));
        IMFMediaType* t = NULL;
        if (ok && SUCCEEDED(c->reader->lpVtbl->GetNativeMediaType(c->reader, FIRST_VIDEO, 0, &t))) {
            describe(c, t);
            UINT64 fr = 0;
            if (SUCCEEDED(t->lpVtbl->GetUINT64(t, &kMtFrameRate, &fr)) && (fr & 0xFFFFFFFFu)) c->fps = (double)(fr >> 32) / (double)(fr & 0xFFFFFFFFu);
            t->lpVtbl->Release(t);
        }
        PROPVARIANT d;
        PropVariantInit(&d);
        if (SUCCEEDED(c->reader->lpVtbl->GetPresentationAttribute(c->reader, MEDIASOURCE, &kPdDuration, &d)) && d.vt == VT_UI8) c->duration = (int64_t)d.uhVal.QuadPart;
        PropVariantClear(&d);
    } else {
        ok = choose_mode(c);
    }
    if (!ok || !set_output(c, c->on_card ? &kArgb32 : &kRgb32)) { close_reader(c); return false; }
    read_size(c);
    return true;
}

static DeviceSourceFn make_source;

static bool start(const wchar_t** why) {
    if (!make_source) {
        HMODULE mf = LoadLibraryExW(L"mf.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE rw = LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE pl = LoadLibraryExW(L"mfplat.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        make_reader = rw ? (ReaderFn)(void*)GetProcAddress(rw, "MFCreateSourceReaderFromMediaSource") : NULL;
        make_url_reader = rw ? (UrlReaderFn)(void*)GetProcAddress(rw, "MFCreateSourceReaderFromURL") : NULL;
        make_manager = pl ? (ManagerFn)(void*)GetProcAddress(pl, "MFCreateDXGIDeviceManager") : NULL;
        make_source = mf ? (DeviceSourceFn)(void*)GetProcAddress(mf, "MFCreateDeviceSource") : NULL;
    }
    if (!make_source || !make_reader || !make_url_reader) { *why = L"Media Foundation is missing"; return false; }
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) { *why = L"Media Foundation didn't start"; return false; }
    return true;
}

GrVideo* gr_video_open_file(ID3D11Device* dev, const wchar_t* path, const wchar_t** why) {
    *why = NULL;
    if (!start(why)) return NULL;
    GrVideo* c = (GrVideo*)calloc(1, sizeof *c);
    if (!c) { MFShutdown(); return NULL; }
    c->file = true;
    c->restart = true;
    if (!open_reader(c, dev, path) && !(dev && open_reader(c, NULL, path))) {
        *why = L"This video can't be decoded here";
        gr_video_close(c);
        return NULL;
    }
    return c;
}

GrVideo* gr_video_open(ID3D11Device* dev, const wchar_t* link, const wchar_t** why) {
    *why = NULL;
    if (!start(why)) return NULL;
    GrVideo* c = (GrVideo*)calloc(1, sizeof *c);
    if (!c) { MFShutdown(); return NULL; }
    IMFAttributes* a = NULL;
    HRESULT hr = MFCreateAttributes(&a, 2);
    if (SUCCEEDED(hr)) {
        a->lpVtbl->SetGUID(a, &kSourceType, &kVidcap);
        a->lpVtbl->SetString(a, &kSymbolicLink, link);
        hr = make_source(a, &c->source);
        a->lpVtbl->Release(a);
    }
    if (FAILED(hr)) {
        *why = hr == (HRESULT)0x80070005 ? L"Windows' privacy settings don't let apps use this camera" : L"The camera can't be opened (another program may be using it)";
        gr_video_close(c);
        return NULL;
    }
    /* On the card if it can; otherwise in memory */
    if (!open_reader(c, dev, NULL) && !(dev && open_reader(c, NULL, NULL))) {
        *why = L"No usable picture format on this camera";
        gr_video_close(c);
        return NULL;
    }
    return c;
}

bool gr_video_read(GrVideo* c, GrVideoFrame* out, bool* gone) {
    gr_video_done(c);
    *gone = false;
    DWORD stream = 0, flags = 0;
    LONGLONG ts = 0;
    const HRESULT hr = c->reader->lpVtbl->ReadSample(c->reader, FIRST_VIDEO, 0, &stream, &flags, &ts, &c->sample);
    if (SUCCEEDED(hr) && c->file && (flags & MF_SOURCE_READERF_ENDOFSTREAM) && !(flags & MF_SOURCE_READERF_ERROR)) {
        /* A file plays again from the start */
        PROPVARIANT pos;
        memset(&pos, 0, sizeof pos);
        pos.vt = VT_I8;
        gr_video_done(c);
        if (FAILED(c->reader->lpVtbl->SetCurrentPosition(c->reader, &kTimeFormat, &pos))) *gone = true;
        c->restart = true;
        return false;
    }
    if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) { *gone = true; return false; }
    if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) read_size(c);
    if (!c->sample || FAILED(c->sample->lpVtbl->GetBufferByIndex(c->sample, 0, &c->buf))) { gr_video_done(c); return false; }
    memset(out, 0, sizeof *out);
    out->w = c->w;
    out->h = c->h;
    out->time = ts;
    out->restart = c->restart;
    c->restart = false;
    IMFDXGIBuffer* db = NULL;
    if (c->on_card && SUCCEEDED(c->buf->lpVtbl->QueryInterface(c->buf, &kIidDxgiBuffer, (void**)&db))) {
        UINT sub = 0;
        if (SUCCEEDED(db->lpVtbl->GetResource(db, &kIidTex2D, (void**)&c->tex))) db->lpVtbl->GetSubresourceIndex(db, &sub);
        db->lpVtbl->Release(db);
        if (!c->tex) { gr_video_done(c); return false; }
        out->tex = c->tex;
        out->sub = sub;
        return true;
    }
    BYTE* scan0 = NULL;
    LONG pitch = 0;
    if (SUCCEEDED(c->buf->lpVtbl->QueryInterface(c->buf, &kIid2dBuffer, (void**)&c->buf2d)) &&
        SUCCEEDED(c->buf2d->lpVtbl->Lock2D(c->buf2d, &scan0, &pitch))) {
        c->locked = true;
    } else {
        REL(c->buf2d);
        DWORD len = 0;
        BYTE* p = NULL;
        if (FAILED(c->buf->lpVtbl->Lock(c->buf, &p, NULL, &len))) { gr_video_done(c); return false; }
        c->locked = true;
        /* A plain buffer: rows as the type says, bottom-up when the stride is negative */
        pitch = c->stride;
        scan0 = pitch < 0 ? p + (size_t)(-pitch) * (size_t)(c->h - 1) : p;
        if ((size_t)len < (size_t)(pitch < 0 ? -pitch : pitch) * (size_t)c->h) { gr_video_done(c); return false; }
    }
    out->pixels = scan0;
    out->pitch = pitch;
    return true;
}

void gr_video_done(GrVideo* c) {
    if (c->locked) {
        if (c->buf2d) c->buf2d->lpVtbl->Unlock2D(c->buf2d);
        else if (c->buf) c->buf->lpVtbl->Unlock(c->buf);
        c->locked = false;
    }
    REL(c->tex);
    REL(c->buf2d);
    REL(c->buf);
    REL(c->sample);
}

const wchar_t* gr_video_mode(const GrVideo* c) { return c->mode; }
int64_t gr_video_duration(const GrVideo* c) { return c->duration; }
double  gr_video_fps(const GrVideo* c) { return c->fps; }

bool gr_video_seek(GrVideo* c, int64_t t) {
    if (!c->file) return false;
    gr_video_done(c);
    PROPVARIANT pos;
    memset(&pos, 0, sizeof pos);
    pos.vt = VT_I8;
    pos.hVal.QuadPart = t < 0 ? 0 : t;
    c->restart = true;
    return SUCCEEDED(c->reader->lpVtbl->SetCurrentPosition(c->reader, &kTimeFormat, &pos));
}
