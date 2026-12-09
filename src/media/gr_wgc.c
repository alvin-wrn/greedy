#include "media/gr_wgc.h"
#include <dxgi.h>
#include <inspectable.h>
#include <winstring.h>
#include <stdlib.h>
#include <string.h>

/* The few Windows Runtime interfaces this needs, declared here (only the parts called), with their IIDs:
   nothing depends on which headers or import libraries the toolchain has. The runtime's functions are
   looked up in combase and d3d11 when first needed. */

static const GUID kIidItemInterop = { 0x3628e81b, 0x3cac, 0x4c60, { 0xb7, 0xf4, 0x23, 0xce, 0x0e, 0x0c, 0x33, 0x56 } };
static const GUID kIidItem        = { 0x79c3f95b, 0x31f7, 0x4ec2, { 0xa4, 0x64, 0x63, 0x2e, 0xf5, 0xd3, 0x07, 0x60 } };
static const GUID kIidPoolStatics = { 0x589b103f, 0x6bbc, 0x5df5, { 0xa9, 0x91, 0x02, 0xe2, 0x8b, 0x3b, 0x66, 0xd5 } };
static const GUID kIidSession2    = { 0x2c39ae40, 0x7d2e, 0x5044, { 0x80, 0x4e, 0x8b, 0x67, 0x99, 0xd4, 0xcf, 0x9e } };
static const GUID kIidSession3    = { 0xf2cdd966, 0x22ae, 0x5ea1, { 0x95, 0x96, 0x3a, 0x28, 0x93, 0x44, 0xc3, 0xbe } };
static const GUID kIidClosable    = { 0x30d5a829, 0x7fa4, 0x4026, { 0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e } };
static const GUID kIidDxgiAccess  = { 0xa9b3d012, 0x3df2, 0x4ee3, { 0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1 } };
static const GUID kIidD3dDevice   = { 0xa37624ab, 0x8d5f, 0x4650, { 0x9d, 0x3e, 0x9e, 0xae, 0x3d, 0x9b, 0xc6, 0x70 } };
static const GUID kIidHandler     = { 0x51a947f7, 0x79cf, 0x5a3e, { 0xa3, 0xa5, 0x12, 0x89, 0xcf, 0xa6, 0xdf, 0xe8 } };
static const GUID kIidAgile       = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };
static const GUID kIidUnknown     = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID kIidDxgiDevice  = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
static const GUID kIidTex2D       = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };

enum { PIXELS_BGRA8 = 87, BUFFERS = 2 };

typedef struct { INT32 w, h; } Size32;
typedef struct { INT64 value; } Token;

#define HEAD(T) \
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(T*, REFIID, void**); \
    ULONG   (STDMETHODCALLTYPE* AddRef)(T*); \
    ULONG   (STDMETHODCALLTYPE* Release)(T*); \
    HRESULT (STDMETHODCALLTYPE* GetIids)(T*, ULONG*, IID**); \
    HRESULT (STDMETHODCALLTYPE* GetRuntimeClassName)(T*, HSTRING*); \
    HRESULT (STDMETHODCALLTYPE* GetTrustLevel)(T*, int*);
#define IUNK(T) \
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(T*, REFIID, void**); \
    ULONG   (STDMETHODCALLTYPE* AddRef)(T*); \
    ULONG   (STDMETHODCALLTYPE* Release)(T*);

typedef struct ItemInterop ItemInterop;
typedef struct Item Item;
typedef struct PoolStatics PoolStatics;
typedef struct Pool Pool;
typedef struct Frame Frame;
typedef struct Session Session;
typedef struct Session2 Session2;
typedef struct Session3 Session3;
typedef struct Closable Closable;
typedef struct DxgiAccess DxgiAccess;
typedef struct Handler Handler;

struct ItemInterop { const struct { IUNK(ItemInterop)
    HRESULT (STDMETHODCALLTYPE* CreateForWindow)(ItemInterop*, HWND, REFIID, void**);
    HRESULT (STDMETHODCALLTYPE* CreateForMonitor)(ItemInterop*, HMONITOR, REFIID, void**); }* lpVtbl; };
struct Item { const struct { HEAD(Item)
    HRESULT (STDMETHODCALLTYPE* get_DisplayName)(Item*, HSTRING*);
    HRESULT (STDMETHODCALLTYPE* get_Size)(Item*, Size32*); }* lpVtbl; };
struct PoolStatics { const struct { HEAD(PoolStatics)
    HRESULT (STDMETHODCALLTYPE* CreateFreeThreaded)(PoolStatics*, IInspectable*, int, INT32, Size32, Pool**); }* lpVtbl; };
struct Pool { const struct { HEAD(Pool)
    HRESULT (STDMETHODCALLTYPE* Recreate)(Pool*, IInspectable*, int, INT32, Size32);
    HRESULT (STDMETHODCALLTYPE* TryGetNextFrame)(Pool*, Frame**);
    HRESULT (STDMETHODCALLTYPE* add_FrameArrived)(Pool*, Handler*, Token*);
    HRESULT (STDMETHODCALLTYPE* remove_FrameArrived)(Pool*, Token);
    HRESULT (STDMETHODCALLTYPE* CreateCaptureSession)(Pool*, Item*, Session**); }* lpVtbl; };
struct Frame { const struct { HEAD(Frame)
    HRESULT (STDMETHODCALLTYPE* get_Surface)(Frame*, IInspectable**);
    HRESULT (STDMETHODCALLTYPE* get_SystemRelativeTime)(Frame*, INT64*);
    HRESULT (STDMETHODCALLTYPE* get_ContentSize)(Frame*, Size32*); }* lpVtbl; };
struct Session { const struct { HEAD(Session)
    HRESULT (STDMETHODCALLTYPE* StartCapture)(Session*); }* lpVtbl; };
struct Session2 { const struct { HEAD(Session2)
    HRESULT (STDMETHODCALLTYPE* get_IsCursorCaptureEnabled)(Session2*, boolean*);
    HRESULT (STDMETHODCALLTYPE* put_IsCursorCaptureEnabled)(Session2*, boolean); }* lpVtbl; };
struct Session3 { const struct { HEAD(Session3)
    HRESULT (STDMETHODCALLTYPE* get_IsBorderRequired)(Session3*, boolean*);
    HRESULT (STDMETHODCALLTYPE* put_IsBorderRequired)(Session3*, boolean); }* lpVtbl; };
struct Closable { const struct { HEAD(Closable)
    HRESULT (STDMETHODCALLTYPE* Close)(Closable*); }* lpVtbl; };
struct DxgiAccess { const struct { IUNK(DxgiAccess)
    HRESULT (STDMETHODCALLTYPE* GetInterface)(DxgiAccess*, REFIID, void**); }* lpVtbl; };

/* The frame-arrived delegate: ours, it only sets the event (the pool calls it on a thread of its own) */
typedef struct HandlerVtbl { IUNK(Handler)
    HRESULT (STDMETHODCALLTYPE* Invoke)(Handler*, Pool*, IInspectable*); } HandlerVtbl;
struct Handler { const HandlerVtbl* lpVtbl; volatile LONG ref; HANDLE ev; };

static HRESULT STDMETHODCALLTYPE h_qi(Handler* h, REFIID iid, void** out) {
    if (IsEqualGUID(iid, &kIidUnknown) || IsEqualGUID(iid, &kIidHandler) || IsEqualGUID(iid, &kIidAgile)) {
        *out = h;
        InterlockedIncrement(&h->ref);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE h_addref(Handler* h) { return (ULONG)InterlockedIncrement(&h->ref); }
static ULONG STDMETHODCALLTYPE h_release(Handler* h) {
    const LONG n = InterlockedDecrement(&h->ref);
    if (!n) free(h);
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE h_invoke(Handler* h, Pool* sender, IInspectable* args) {
    (void)sender; (void)args;
    SetEvent(h->ev);
    return S_OK;
}
static const HandlerVtbl kHandlerVtbl = { h_qi, h_addref, h_release, h_invoke };

/* The runtime's entry points */
typedef HRESULT (WINAPI* RoGetFactoryFn)(HSTRING, REFIID, void**);
typedef HRESULT (WINAPI* StringRefFn)(PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);
typedef HRESULT (WINAPI* FromDxgiFn)(IDXGIDevice*, IInspectable**);
static RoGetFactoryFn ro_factory;
static StringRefFn    str_ref;
static FromDxgiFn     from_dxgi;

static bool runtime(void) {
    static volatile LONG done;
    static bool ok;
    if (InterlockedCompareExchange(&done, 1, 0) == 0) {
        HMODULE cb = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE dx = GetModuleHandleW(L"d3d11.dll");
        if (cb) {
            ro_factory = (RoGetFactoryFn)(void*)GetProcAddress(cb, "RoGetActivationFactory");
            str_ref = (StringRefFn)(void*)GetProcAddress(cb, "WindowsCreateStringReference");
        }
        if (dx) from_dxgi = (FromDxgiFn)(void*)GetProcAddress(dx, "CreateDirect3D11DeviceFromDXGIDevice");
        ok = ro_factory && str_ref && from_dxgi;
        InterlockedExchange(&done, 2);
    }
    while (done == 1) Sleep(0);
    return ok;
}

static HRESULT factory(const wchar_t* cls, const GUID* iid, void** out) {
    HSTRING_HEADER hh;
    HSTRING s = NULL;
    const HRESULT hr = str_ref(cls, (UINT32)wcslen(cls), &hh, &s);
    return FAILED(hr) ? hr : ro_factory(s, iid, out);
}

#define REL(p) do { if (p) { (p)->lpVtbl->Release(p); (p) = NULL; } } while (0)

struct GrWgc {
    IInspectable* device;          /* the Direct3D device as the runtime sees it */
    Item*         item;
    Pool*         pool;
    Session*      session;
    Handler*      handler;
    Token         token;
    Size32        size;            /* the pool's buffers */
    Frame*        frame;           /* the one taken, until gr_wgc_done */
    Size32        content;
};

static void close_obj(void* obj) {
    IUnknown* u = (IUnknown*)obj;
    Closable* c = NULL;
    if (u && SUCCEEDED(u->lpVtbl->QueryInterface(u, &kIidClosable, (void**)&c))) { c->lpVtbl->Close(c); c->lpVtbl->Release(c); }
}

void gr_wgc_close(GrWgc* w) {
    if (!w) return;
    REL(w->frame);
    if (w->pool && w->handler) w->pool->lpVtbl->remove_FrameArrived(w->pool, w->token);
    if (w->session) { close_obj(w->session); REL(w->session); }
    if (w->pool) { close_obj(w->pool); REL(w->pool); }
    REL(w->item);
    REL(w->device);
    if (w->handler) w->handler->lpVtbl->Release(w->handler);
    free(w);
}

GrWgc* gr_wgc_open(ID3D11Device* dev, HWND hwnd, HANDLE frame_event, const wchar_t** why) {
    *why = NULL;
    if (!runtime()) { *why = L"This Windows can't capture single windows (Windows 10 1903 or later is needed)"; return NULL; }
    if (!IsWindow(hwnd)) { *why = L"The window is gone"; return NULL; }
    GrWgc* w = (GrWgc*)calloc(1, sizeof *w);
    if (!w) return NULL;
    IDXGIDevice* dx = NULL;
    ItemInterop* interop = NULL;
    PoolStatics* statics = NULL;
    IInspectable* insp = NULL;
    HRESULT hr = dev->lpVtbl->QueryInterface(dev, &kIidDxgiDevice, (void**)&dx);
    if (SUCCEEDED(hr)) hr = from_dxgi(dx, &insp);
    if (SUCCEEDED(hr)) hr = insp->lpVtbl->QueryInterface(insp, &kIidD3dDevice, (void**)&w->device);
    if (SUCCEEDED(hr)) hr = factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", &kIidItemInterop, (void**)&interop);
    if (SUCCEEDED(hr)) {
        hr = interop->lpVtbl->CreateForWindow(interop, hwnd, &kIidItem, (void**)&w->item);
        if (FAILED(hr)) *why = L"Windows doesn't allow capturing this window";
    }
    if (SUCCEEDED(hr)) hr = w->item->lpVtbl->get_Size(w->item, &w->size);
    if (SUCCEEDED(hr)) {
        if (w->size.w < 1) w->size.w = 1;
        if (w->size.h < 1) w->size.h = 1;
        hr = factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &kIidPoolStatics, (void**)&statics);
    }
    if (SUCCEEDED(hr)) hr = statics->lpVtbl->CreateFreeThreaded(statics, w->device, PIXELS_BGRA8, BUFFERS, w->size, &w->pool);
    if (SUCCEEDED(hr)) {
        w->handler = (Handler*)calloc(1, sizeof *w->handler);
        if (!w->handler) hr = E_OUTOFMEMORY;
        else {
            w->handler->lpVtbl = &kHandlerVtbl;
            w->handler->ref = 1;
            w->handler->ev = frame_event;
            hr = w->pool->lpVtbl->add_FrameArrived(w->pool, w->handler, &w->token);
            if (FAILED(hr)) { w->handler->lpVtbl->Release(w->handler); w->handler = NULL; }
        }
    }
    if (SUCCEEDED(hr)) hr = w->pool->lpVtbl->CreateCaptureSession(w->pool, w->item, &w->session);
    if (SUCCEEDED(hr)) {
        /* No yellow frame around the window (Windows 11), and no cursor: it is a picture of the window */
        Session3* s3 = NULL;
        if (SUCCEEDED(w->session->lpVtbl->QueryInterface(w->session, &kIidSession3, (void**)&s3))) { s3->lpVtbl->put_IsBorderRequired(s3, 0); s3->lpVtbl->Release(s3); }
        Session2* s2 = NULL;
        if (SUCCEEDED(w->session->lpVtbl->QueryInterface(w->session, &kIidSession2, (void**)&s2))) { s2->lpVtbl->put_IsCursorCaptureEnabled(s2, 0); s2->lpVtbl->Release(s2); }
        hr = w->session->lpVtbl->StartCapture(w->session);
    }
    REL(statics);
    REL(interop);
    REL(insp);
    REL(dx);
    if (FAILED(hr)) {
        if (!*why) *why = L"This window can't be captured";
        gr_wgc_close(w);
        return NULL;
    }
    return w;
}

ID3D11Texture2D* gr_wgc_frame(GrWgc* w, int* cw, int* ch) {
    REL(w->frame);
    /* The newest one: older ones waiting behind it are let go */
    Frame* f = NULL;
    while (SUCCEEDED(w->pool->lpVtbl->TryGetNextFrame(w->pool, &f)) && f) { REL(w->frame); w->frame = f; f = NULL; }
    if (!w->frame) return NULL;
    IInspectable* surface = NULL;
    DxgiAccess* access = NULL;
    ID3D11Texture2D* tex = NULL;
    w->frame->lpVtbl->get_ContentSize(w->frame, &w->content);
    if (SUCCEEDED(w->frame->lpVtbl->get_Surface(w->frame, &surface)) &&
        SUCCEEDED(surface->lpVtbl->QueryInterface(surface, &kIidDxgiAccess, (void**)&access)))
        access->lpVtbl->GetInterface(access, &kIidTex2D, (void**)&tex);
    REL(access);
    REL(surface);
    if (!tex) { REL(w->frame); return NULL; }
    tex->lpVtbl->Release(tex);                       /* the frame keeps it alive until gr_wgc_done */
    *cw = GR_MIN(w->content.w, w->size.w);
    *ch = GR_MIN(w->content.h, w->size.h);
    return tex;
}

void gr_wgc_done(GrWgc* w) {
    REL(w->frame);
    /* The window was resized: buffers its new size, from the next frame on */
    if (w->content.w > 0 && w->content.h > 0 && (w->content.w != w->size.w || w->content.h != w->size.h)) {
        w->size = w->content;
        w->pool->lpVtbl->Recreate(w->pool, w->device, PIXELS_BGRA8, BUFFERS, w->size);
    }
}
