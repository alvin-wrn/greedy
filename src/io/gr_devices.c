#include "io/gr_devices.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include "base/gr_mclock.h"
#include "base/gr_res.h"
#include "hw/gr_display.h"
#include <windows.h>
#include <dbt.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <mfapi.h>
#include <mfidl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define WM_DEV_REQUEST  (WM_APP + 1)
#define TIMER_GATHER    1
#define GATHER_MS       25                   /* a burst of notifications becomes one reading */
#define SOURCES         7
#define MAX_APPS        256

/* The GUIDs, here so no particular SDK library version is needed */
static const GUID kClsidEnumerator   = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID kIidEnumerator     = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID kIidNotifyClient   = { 0x7991EEC9, 0x7E89, 0x4D85, { 0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0 } };
static const GUID kIidEndpoint       = { 0x1BE09788, 0x6894, 0x4089, { 0x85, 0x86, 0x9A, 0x2A, 0x6C, 0x26, 0x5A, 0xC5 } };
static const GUID kIidSessionMgr2    = { 0x77AA99A0, 0x1BD6, 0x484F, { 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F } };
static const GUID kIidSessionNotify  = { 0x641DD20B, 0x4D41, 0x49CC, { 0xAB, 0xA3, 0x17, 0x4B, 0x94, 0x77, 0xBB, 0x08 } };
static const GUID kIidSessionEvents  = { 0x24918ACC, 0x64B3, 0x37C1, { 0x8C, 0xA9, 0x74, 0xA6, 0x6E, 0x99, 0x57, 0xA8 } };
static const GUID kIidSessionCtl2    = { 0xBFB7FF88, 0x7239, 0x4FC9, { 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D } };
static const PROPERTYKEY kKeyName    = { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };
static const PROPERTYKEY kKeyAdapter = { { 0x026E516E, 0xB814, 0x414B, { 0x83, 0xCD, 0x85, 0x6D, 0x6F, 0xEF, 0x48, 0x22 } }, 2 };
static const PROPERTYKEY kKeyFormat  = { { 0xF19F064D, 0x082C, 0x4E27, { 0xBC, 0x73, 0x68, 0x82, 0xA1, 0xBB, 0x8E, 0x4C } }, 0 };
static const GUID kCatCamera         = { 0xE5323777, 0xF976, 0x4F5B, { 0x9B, 0x55, 0xB9, 0x46, 0x99, 0xC4, 0x6E, 0x44 } };
static const GUID kCatVideo          = { 0x6994AD05, 0x93EF, 0x11D0, { 0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const GUID kMfSourceType      = { 0xC60AC5FE, 0x252A, 0x478F, { 0xA0, 0xEF, 0xBC, 0x8F, 0xA5, 0xF7, 0xCA, 0xD3 } };
static const GUID kMfVidcap          = { 0x8AC3587A, 0x4AE7, 0x42D8, { 0x99, 0xE0, 0x0A, 0x60, 0x13, 0xEE, 0xF9, 0x0F } };
static const GUID kMfFriendlyName    = { 0x60D0E559, 0x52F8, 0x4FA2, { 0xBB, 0xCE, 0xAC, 0xDB, 0x34, 0xA8, 0xEC, 0x01 } };
static const GUID kMfSymbolicLink    = { 0x58F0AAD8, 0x22BF, 0x4F8A, { 0xBB, 0x3D, 0xD2, 0xC4, 0x97, 0x8C, 0x6E, 0x2F } };

typedef HRESULT (WINAPI* EnumSourcesFn)(IMFAttributes*, IMFActivate***, UINT32*);

static struct {
    HANDLE         thread;
    DWORD          thread_id;
    HWND           hwnd;
    HANDLE         ready;
    volatile LONG  requested;                /* sources asked for from other threads */
    uint32_t       pending;                  /* gathered on the thread */
    int            comp[SOURCES];
    SRWLOCK        stats_lock;
    GrDevStats     stats;
    /* the thread's own */
    IMMDeviceEnumerator* en;
    IAudioSessionManager2* mgr[64];
    int            mgr_count;
    IAudioSessionControl* sessions[512];
    int            session_count;
    HKEY           asio_key[2];
    HANDLE         asio_event[2];
    HWINEVENTHOOK  hooks[4];
    HDEVNOTIFY     notify[2];
    HMODULE        mf;
    EnumSourcesFn  enum_sources;
    bool           mf_started;
    bool           process_loopback;         /* Windows 10 20348 and later */
} D;

static void request(uint32_t what) {
    InterlockedOr(&D.requested, (LONG)what);
    if (D.hwnd) PostMessageW(D.hwnd, WM_DEV_REQUEST, 0, 0);
}

/* ---- COM objects that only pass the news on ------------------------------------------------------ */

static HRESULT STDMETHODCALLTYPE nc_qi(IMMNotificationClient* s, REFIID r, void** o) {
    if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &kIidNotifyClient)) { *o = s; return S_OK; }
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE nc_ref(IMMNotificationClient* s) { (void)s; return 1; }   /* lives as long as the program */
static HRESULT STDMETHODCALLTYPE nc_state(IMMNotificationClient* s, LPCWSTR id, DWORD st) { (void)s; (void)id; (void)st; request(GR_DEV_AUDIO); return S_OK; }
static HRESULT STDMETHODCALLTYPE nc_added(IMMNotificationClient* s, LPCWSTR id) { (void)s; (void)id; request(GR_DEV_AUDIO); return S_OK; }
static HRESULT STDMETHODCALLTYPE nc_removed(IMMNotificationClient* s, LPCWSTR id) { (void)s; (void)id; request(GR_DEV_AUDIO); return S_OK; }
static HRESULT STDMETHODCALLTYPE nc_default(IMMNotificationClient* s, EDataFlow f, ERole r, LPCWSTR id) { (void)s; (void)f; (void)r; (void)id; request(GR_DEV_AUDIO); return S_OK; }
static HRESULT STDMETHODCALLTYPE nc_prop(IMMNotificationClient* s, LPCWSTR id, const PROPERTYKEY k) {
    (void)s; (void)id;
    /* Only what is shown: the name, the adapter, the format */
    if (IsEqualGUID(&k.fmtid, &kKeyName.fmtid) || IsEqualGUID(&k.fmtid, &kKeyAdapter.fmtid) || IsEqualGUID(&k.fmtid, &kKeyFormat.fmtid)) request(GR_DEV_AUDIO);
    return S_OK;
}
static IMMNotificationClientVtbl kNcVtbl = { nc_qi, nc_ref, nc_ref, nc_state, nc_added, nc_removed, nc_default, nc_prop };
static IMMNotificationClient g_nc = { &kNcVtbl };

static HRESULT STDMETHODCALLTYPE sn_qi(IAudioSessionNotification* s, REFIID r, void** o) {
    if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &kIidSessionNotify)) { *o = s; return S_OK; }
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE sn_ref(IAudioSessionNotification* s) { (void)s; return 1; }
static HRESULT STDMETHODCALLTYPE sn_created(IAudioSessionNotification* s, IAudioSessionControl* c) { (void)s; (void)c; request(GR_DEV_APPS); return S_OK; }
static IAudioSessionNotificationVtbl kSnVtbl = { sn_qi, sn_ref, sn_ref, sn_created };
static IAudioSessionNotification g_sn = { &kSnVtbl };

static HRESULT STDMETHODCALLTYPE se_qi(IAudioSessionEvents* s, REFIID r, void** o) {
    if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &kIidSessionEvents)) { *o = s; return S_OK; }
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE se_ref(IAudioSessionEvents* s) { (void)s; return 1; }
static HRESULT STDMETHODCALLTYPE se_name(IAudioSessionEvents* s, LPCWSTR n, LPCGUID g) { (void)s; (void)n; (void)g; request(GR_DEV_APPS); return S_OK; }
static HRESULT STDMETHODCALLTYPE se_icon(IAudioSessionEvents* s, LPCWSTR n, LPCGUID g) { (void)s; (void)n; (void)g; return S_OK; }
static HRESULT STDMETHODCALLTYPE se_vol(IAudioSessionEvents* s, float v, BOOL m, LPCGUID g) { (void)s; (void)v; (void)m; (void)g; return S_OK; }
static HRESULT STDMETHODCALLTYPE se_chvol(IAudioSessionEvents* s, DWORD n, float* v, DWORD c, LPCGUID g) { (void)s; (void)n; (void)v; (void)c; (void)g; return S_OK; }
static HRESULT STDMETHODCALLTYPE se_group(IAudioSessionEvents* s, LPCGUID a, LPCGUID g) { (void)s; (void)a; (void)g; return S_OK; }
static HRESULT STDMETHODCALLTYPE se_state(IAudioSessionEvents* s, AudioSessionState st) { (void)s; (void)st; request(GR_DEV_APPS); return S_OK; }
static HRESULT STDMETHODCALLTYPE se_gone(IAudioSessionEvents* s, AudioSessionDisconnectReason r) { (void)s; (void)r; request(GR_DEV_APPS); return S_OK; }
static IAudioSessionEventsVtbl kSeVtbl = { se_qi, se_ref, se_ref, se_name, se_icon, se_vol, se_chvol, se_group, se_state, se_gone };
static IAudioSessionEvents g_se = { &kSeVtbl };

/* ---- Helpers ------------------------------------------------------------------------------------- */

static void copy_w(wchar_t* dst, size_t cap, const wchar_t* src) {
    if (!src) { dst[0] = 0; return; }
    wcsncpy(dst, src, cap - 1u);
    dst[cap - 1u] = 0;
}

static void prop_string(IPropertyStore* ps, const PROPERTYKEY* k, wchar_t* out, size_t cap) {
    PROPVARIANT v;
    PropVariantInit(&v);
    out[0] = 0;
    if (SUCCEEDED(ps->lpVtbl->GetValue(ps, k, &v)) && v.vt == VT_LPWSTR) copy_w(out, cap, v.pwszVal);
    PropVariantClear(&v);
}

/* "Google Chrome" rather than "chrome.exe": the file's own description, remembered per path */
typedef struct AppName { wchar_t path[MAX_PATH]; wchar_t name[96]; } AppName;
static AppName g_names[MAX_APPS];
static int g_name_count;

static void app_name(const wchar_t* path, wchar_t* out, size_t cap) {
    for (int i = 0; i < g_name_count; ++i) if (!_wcsicmp(g_names[i].path, path)) { copy_w(out, cap, g_names[i].name); return; }
    wchar_t name[96] = L"";
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &dummy);
    if (size && size < (1u << 20)) {
        void* data = malloc(size);
        if (data && GetFileVersionInfoW(path, 0, size, data)) {
            struct { WORD lang, cp; }* tr = NULL;
            UINT len = 0;
            if (VerQueryValueW(data, L"\\VarFileInfo\\Translation", (void**)&tr, &len) && len >= sizeof *tr) {
                wchar_t q[64];
                swprintf(q, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->lang, tr->cp);
                wchar_t* desc = NULL;
                if (VerQueryValueW(data, q, (void**)&desc, &len) && desc && len > 1) copy_w(name, GR_COUNT(name), desc);
            }
        }
        free(data);
    }
    if (!name[0]) {                          /* the file name, without ".exe" */
        const wchar_t* b = wcsrchr(path, L'\\');
        copy_w(name, GR_COUNT(name), b ? b + 1 : path);
        wchar_t* dot = wcsrchr(name, L'.');
        if (dot) *dot = 0;
    }
    if (g_name_count < MAX_APPS) { copy_w(g_names[g_name_count].path, MAX_PATH, path); copy_w(g_names[g_name_count].name, 96, name); g_name_count++; }
    copy_w(out, cap, name);
}

static bool process_path(DWORD pid, wchar_t* out, DWORD cap) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    const BOOL ok = QueryFullProcessImageNameW(h, 0, out, &cap);
    CloseHandle(h);
    return ok != 0;
}

/* Which programs are open: the executables (as hashes of their lowercased paths) that have a window on
   the taskbar. Audio sessions of any other program are background ones (tray apps, helpers). By path, not
   process: a browser plays from a child process without windows, and it is still the open browser. */
static uint64_t g_open[512], g_opening[512];
static int      g_open_count, g_opening_count;
static uint64_t g_open_sum;

static uint64_t path_hash(const wchar_t* path) {
    uint64_t h = 1469598103934665603ull;
    for (; *path; ++path) { h ^= (uint64_t)towlower(*path); h *= 1099511628211ull; }
    return h;
}

static bool is_open(const wchar_t* path) {
    const uint64_t h = path_hash(path);
    for (int i = 0; i < g_open_count; ++i) if (g_open[i] == h) return true;
    return false;
}

/* ---- Audio endpoints ----------------------------------------------------------------------------- */

static void release_sessions(void) {
    for (int i = 0; i < D.session_count; ++i) {
        D.sessions[i]->lpVtbl->UnregisterAudioSessionNotification(D.sessions[i], &g_se);
        D.sessions[i]->lpVtbl->Release(D.sessions[i]);
    }
    D.session_count = 0;
}

static void release_managers(void) {
    release_sessions();
    for (int i = 0; i < D.mgr_count; ++i) {
        D.mgr[i]->lpVtbl->UnregisterSessionNotification(D.mgr[i], &g_sn);
        D.mgr[i]->lpVtbl->Release(D.mgr[i]);
    }
    D.mgr_count = 0;
}

static void sync_apps(void* arg);

static void sync_audio(void* arg) {
    (void)arg;
    if (!D.en) return;
    wchar_t def_out[200] = L"", def_in[200] = L"";
    IMMDevice* dev = NULL;
    LPWSTR id = NULL;
    if (SUCCEEDED(D.en->lpVtbl->GetDefaultAudioEndpoint(D.en, eRender, eConsole, &dev))) {
        if (SUCCEEDED(dev->lpVtbl->GetId(dev, &id))) { copy_w(def_out, 200, id); CoTaskMemFree(id); }
        dev->lpVtbl->Release(dev);
    }
    if (SUCCEEDED(D.en->lpVtbl->GetDefaultAudioEndpoint(D.en, eCapture, eConsole, &dev))) {
        if (SUCCEEDED(dev->lpVtbl->GetId(dev, &id))) { copy_w(def_in, 200, id); CoTaskMemFree(id); }
        dev->lpVtbl->Release(dev);
    }
    release_managers();
    gr_res_begin(GR_RES_AUDIO_IN);
    gr_res_begin(GR_RES_AUDIO_OUT);
    gr_res_begin(GR_RES_AUDIO_LOOPBACK);
    IMMDeviceCollection* col = NULL;
    UINT n = 0;
    if (SUCCEEDED(D.en->lpVtbl->EnumAudioEndpoints(D.en, eAll, DEVICE_STATE_ACTIVE, &col))) col->lpVtbl->GetCount(col, &n);
    for (UINT i = 0; i < n; ++i) {
        if (FAILED(col->lpVtbl->Item(col, i, &dev))) continue;
        GrResInfo r;
        memset(&r, 0, sizeof r);
        r.present = true;
        r.exclusive = -1;
        if (SUCCEEDED(dev->lpVtbl->GetId(dev, &id))) { copy_w(r.key, GR_COUNT(r.key), id); CoTaskMemFree(id); }
        EDataFlow flow = eRender;
        IMMEndpoint* ep = NULL;
        if (SUCCEEDED(dev->lpVtbl->QueryInterface(dev, &kIidEndpoint, (void**)&ep))) { ep->lpVtbl->GetDataFlow(ep, &flow); ep->lpVtbl->Release(ep); }
        IPropertyStore* ps = NULL;
        uint32_t ch = 0, rate = 0;
        if (SUCCEEDED(dev->lpVtbl->OpenPropertyStore(dev, STGM_READ, &ps))) {
            prop_string(ps, &kKeyName, r.name, GR_COUNT(r.name));
            prop_string(ps, &kKeyAdapter, r.detail, GR_COUNT(r.detail));
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(ps->lpVtbl->GetValue(ps, &kKeyFormat, &v)) && v.vt == VT_BLOB && v.blob.cbSize >= sizeof(WAVEFORMATEX)) {
                const WAVEFORMATEX* wf = (const WAVEFORMATEX*)v.blob.pBlobData;
                ch = wf->nChannels;
                rate = wf->nSamplesPerSec;
            }
            PropVariantClear(&v);
            ps->lpVtbl->Release(ps);
        }
        r.rate = rate;
        if (flow == eCapture) {
            r.kind = GR_RES_AUDIO_IN;
            r.in_ch = ch;
            r.is_default = !wcscmp(r.key, def_in);
            gr_res_publish(&r);
        } else {
            r.kind = GR_RES_AUDIO_OUT;
            r.out_ch = ch;
            r.is_default = !wcscmp(r.key, def_out);
            gr_res_publish(&r);
            /* What it plays, as a source */
            GrResInfo lb = r;
            lb.kind = GR_RES_AUDIO_LOOPBACK;
            lb.in_ch = ch;
            lb.out_ch = 0;
            wchar_t key[200];
            swprintf(key, 200, L"loopback:%ls", r.key);
            copy_w(lb.key, GR_COUNT(lb.key), key);
            gr_res_publish(&lb);
            /* And the sessions of the applications that play through it */
            IAudioSessionManager2* m = NULL;
            if (D.mgr_count < (int)GR_COUNT(D.mgr) && SUCCEEDED(dev->lpVtbl->Activate(dev, &kIidSessionMgr2, CLSCTX_ALL, NULL, (void**)&m))) {
                IAudioSessionEnumerator* se = NULL;     /* asked once, or no session notifications come */
                if (SUCCEEDED(m->lpVtbl->GetSessionEnumerator(m, &se))) se->lpVtbl->Release(se);
                m->lpVtbl->RegisterSessionNotification(m, &g_sn);
                D.mgr[D.mgr_count++] = m;
            }
        }
        dev->lpVtbl->Release(dev);
    }
    if (col) col->lpVtbl->Release(col);
    gr_res_end(GR_RES_AUDIO_IN);
    gr_res_end(GR_RES_AUDIO_OUT);
    gr_res_end(GR_RES_AUDIO_LOOPBACK);
    sync_apps(NULL);
}

/* ---- What each application plays ----------------------------------------------------------------- */

static void sync_apps(void* arg) {
    (void)arg;
    release_sessions();
    static GrResInfo apps[MAX_APPS];
    int count = 0;
    for (int m = 0; m < D.mgr_count; ++m) {
        IAudioSessionEnumerator* se = NULL;
        int n = 0;
        if (FAILED(D.mgr[m]->lpVtbl->GetSessionEnumerator(D.mgr[m], &se))) continue;
        se->lpVtbl->GetCount(se, &n);
        for (int i = 0; i < n; ++i) {
            IAudioSessionControl* c = NULL;
            if (FAILED(se->lpVtbl->GetSession(se, i, &c))) continue;
            AudioSessionState st = AudioSessionStateExpired;
            c->lpVtbl->GetState(c, &st);
            IAudioSessionControl2* c2 = NULL;
            DWORD pid = 0;
            bool system = false;
            if (SUCCEEDED(c->lpVtbl->QueryInterface(c, &kIidSessionCtl2, (void**)&c2))) {
                system = c2->lpVtbl->IsSystemSoundsSession(c2) == S_OK;
                c2->lpVtbl->GetProcessId(c2, &pid);
                c2->lpVtbl->Release(c2);
            }
            /* Watched while it lasts: when it ends or starts playing, this is read again */
            if (st != AudioSessionStateExpired && D.session_count < (int)GR_COUNT(D.sessions)) {
                c->lpVtbl->RegisterAudioSessionNotification(c, &g_se);
                D.sessions[D.session_count++] = c;
                c->lpVtbl->AddRef(c);
            }
            wchar_t path[MAX_PATH];
            if (st != AudioSessionStateExpired && !system && pid && process_path(pid, path, MAX_PATH)) {
                for (wchar_t* p = path; *p; ++p) *p = (wchar_t)towlower(*p);
                int k = 0;
                while (k < count && wcscmp(apps[k].key, path)) ++k;
                if (k == count && count < MAX_APPS) {
                    GrResInfo* r = &apps[count++];
                    memset(r, 0, sizeof *r);
                    r->kind = GR_RES_APP_LOOPBACK;
                    r->present = true;
                    r->exclusive = -1;
                    r->in_ch = 2;
                    r->ext = pid;
                    copy_w(r->key, GR_COUNT(r->key), path);
                    app_name(path, r->name, GR_COUNT(r->name));
                    const wchar_t* b = wcsrchr(path, L'\\');
                    swprintf(r->detail, GR_COUNT(r->detail), L"%ls \x00B7 process %lu", b ? b + 1 : path, (unsigned long)pid);
                    if (!D.process_loopback) r->state |= GR_APP_NO_CAPTURE;
                    if (!is_open(path)) r->state |= GR_APP_BACKGROUND;
                }
                if (k < count && st == AudioSessionStateActive) { apps[k].state |= GR_APP_PLAYING; apps[k].ext = pid; }
            }
            c->lpVtbl->Release(c);
        }
        se->lpVtbl->Release(se);
    }
    gr_res_begin(GR_RES_APP_LOOPBACK);
    for (int i = 0; i < count; ++i) gr_res_publish(&apps[i]);
    gr_res_end(GR_RES_APP_LOOPBACK);
}

/* ---- ASIO: every driver installed ---------------------------------------------------------------- */

static void asio_watch(int view) {
    const REGSAM sam = KEY_READ | KEY_NOTIFY | (view ? KEY_WOW64_32KEY : KEY_WOW64_64KEY);
    if (D.asio_key[view]) RegCloseKey(D.asio_key[view]);
    D.asio_key[view] = NULL;
    /* The ASIO key if there is one; otherwise SOFTWARE, to see it appear */
    bool subtree = true;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, sam, &D.asio_key[view]) != ERROR_SUCCESS) {
        subtree = false;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE", 0, sam, &D.asio_key[view]) != ERROR_SUCCESS) { D.asio_key[view] = NULL; return; }
    }
    RegNotifyChangeKeyValue(D.asio_key[view], subtree, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, D.asio_event[view], TRUE);
}

static void reg_string(HKEY k, const wchar_t* value, wchar_t* out, DWORD cap) {
    DWORD type = 0, size = cap * sizeof(wchar_t);
    out[0] = 0;
    if (RegQueryValueExW(k, value, NULL, &type, (BYTE*)out, &size) != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) { out[0] = 0; return; }
    out[GR_MIN(size / sizeof(wchar_t), cap - 1u)] = 0;
    if (type == REG_EXPAND_SZ) {
        wchar_t x[MAX_PATH];
        if (ExpandEnvironmentStringsW(out, x, MAX_PATH)) copy_w(out, cap, x);
    }
}

static void sync_asio(void* arg) {
    (void)arg;
    static GrResInfo drv[256];
    int count = 0;
    for (int view = 0; view < 2; ++view) {
        const REGSAM sam = KEY_READ | (view ? KEY_WOW64_32KEY : KEY_WOW64_64KEY);
        HKEY root;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, sam, &root) != ERROR_SUCCESS) continue;
        wchar_t sub[256];
        for (DWORD i = 0;; ++i) {
            DWORD len = GR_COUNT(sub);
            if (RegEnumKeyExW(root, i, sub, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            HKEY k;
            if (RegOpenKeyExW(root, sub, 0, sam, &k) != ERROR_SUCCESS) continue;
            wchar_t clsid[64], desc[96], dll[MAX_PATH] = L"";
            reg_string(k, L"CLSID", clsid, GR_COUNT(clsid));
            reg_string(k, L"Description", desc, GR_COUNT(desc));
            RegCloseKey(k);
            if (!clsid[0]) continue;
            for (wchar_t* p = clsid; *p; ++p) *p = (wchar_t)towupper(*p);
            wchar_t path[128];
            swprintf(path, 128, L"CLSID\\%ls\\InprocServer32", clsid);
            HKEY ks;
            if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, sam, &ks) == ERROR_SUCCESS) { reg_string(ks, NULL, dll, MAX_PATH); RegCloseKey(ks); }
            int d = 0;
            while (d < count && wcscmp(drv[d].key, clsid)) ++d;
            if (d == count) {
                if (count == (int)GR_COUNT(drv)) continue;
                GrResInfo* r = &drv[count++];
                memset(r, 0, sizeof *r);
                r->kind = GR_RES_ASIO;
                r->present = true;
                r->exclusive = -1;
                copy_w(r->key, GR_COUNT(r->key), clsid);
                copy_w(r->name, GR_COUNT(r->name), desc[0] ? desc : sub);
            }
            GrResInfo* r = &drv[d];
            r->state |= view ? GR_ASIO_32 : GR_ASIO_64;
            const wchar_t* file = wcsrchr(dll, L'\\');
            file = file ? file + 1 : dll;
            if (!_wcsnicmp(file, L"GreedyAsio", 10)) r->state |= GR_ASIO_GREEDY;
            if (!dll[0] || GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES) r->state |= GR_ASIO_MISSING;
            if (!r->detail[0] && file[0]) copy_w(r->detail, GR_COUNT(r->detail), file);
        }
        RegCloseKey(root);
    }
    gr_res_begin(GR_RES_ASIO);
    for (int i = 0; i < count; ++i) {
        GrResInfo* r = &drv[i];
        wchar_t file[96];
        copy_w(file, 96, r->detail);
        swprintf(r->detail, GR_COUNT(r->detail), L"%ls%ls%ls%ls", (r->state & GR_ASIO_64) ? L"64-bit" : L"",
                 (r->state & GR_ASIO_64) && (r->state & GR_ASIO_32) ? L" \x00B7 " : L"", (r->state & GR_ASIO_32) ? L"32-bit" : L"",
                 (r->state & GR_ASIO_MISSING) ? L" \x00B7 driver file missing" : L"");
        (void)file;
        gr_res_publish(r);
    }
    gr_res_end(GR_RES_ASIO);
}

/* ---- Screens, windows, cameras ------------------------------------------------------------------- */

static void sync_displays(void* arg) {
    (void)arg;
    GrGpuList none;
    memset(&none, 0, sizeof none);
    GrDisplayList L;
    memset(&L, 0, sizeof L);
    gr_display_detect(&L, &none);
    gr_res_begin(GR_RES_DISPLAY);
    for (int i = 0; i < L.count; ++i) {
        const GrDisplay* g = &L.d[i];
        GrResInfo r;
        memset(&r, 0, sizeof r);
        r.kind = GR_RES_DISPLAY;
        r.present = true;
        r.exclusive = -1;
        r.is_default = g->primary;
        r.ext = (uint64_t)(uintptr_t)g->monitor;
        r.rate = (uint32_t)(g->refresh_hz * 1000.0 + 0.5);
        copy_w(r.key, GR_COUNT(r.key), g->device);
        if (g->name[0] && wcscmp(g->name, g->device)) copy_w(r.name, GR_COUNT(r.name), g->name);
        else {                               /* a built-in panel often has no name of its own */
            const wchar_t* num = g->device + wcslen(g->device);
            while (num > g->device && iswdigit(num[-1])) --num;
            swprintf(r.name, GR_COUNT(r.name), L"Screen %ls", *num ? num : L"");
        }
        const double hz = g->refresh_hz;
        swprintf(r.detail, GR_COUNT(r.detail), fabs(hz - (double)(long)(hz + 0.5)) < 0.005 ? L"%ld \x00D7 %ld \x00B7 %.0f Hz%ls" : L"%ld \x00D7 %ld \x00B7 %.2f Hz%ls",
                 (long)(g->rect.right - g->rect.left), (long)(g->rect.bottom - g->rect.top), hz, g->hdr ? L" \x00B7 HDR" : L"");
        gr_res_publish(&r);
    }
    gr_res_end(GR_RES_DISPLAY);
    gr_display_free(&L);
}

/* The windows listed now: only news about these (or a new top-level window) means reading again */
static HWND g_listed[2048], g_listing[2048];
static int g_listed_count, g_listing_count;
static bool listed(HWND h) {
    for (int i = 0; i < g_listed_count; ++i) if (g_listed[i] == h) return true;
    return false;
}

static BOOL CALLBACK each_window(HWND h, LPARAM lp) {
    (void)lp;
    if (!IsWindowVisible(h)) return TRUE;
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return TRUE;
    if (GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return TRUE;
    RECT rc;
    if (!GetWindowRect(h, &rc) || rc.right - rc.left < 2 || rc.bottom - rc.top < 2) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    GrResInfo r;
    memset(&r, 0, sizeof r);
    if (GetWindowTextW(h, r.name, GR_COUNT(r.name)) <= 0) return TRUE;
    r.kind = GR_RES_WINDOW;
    r.present = true;
    r.exclusive = -1;
    r.ext = (uint64_t)(uintptr_t)h;
    r.state = IsIconic(h) ? 1u : 0u;
    swprintf(r.key, GR_COUNT(r.key), L"hwnd:%llX", (unsigned long long)(uintptr_t)h);
    if (g_listing_count < (int)GR_COUNT(g_listing)) g_listing[g_listing_count++] = h;
    wchar_t path[MAX_PATH];
    if (process_path(pid, path, MAX_PATH)) {
        app_name(path, r.detail, GR_COUNT(r.detail));
        const uint64_t ph = path_hash(path);
        int k = 0;
        while (k < g_opening_count && g_opening[k] != ph) ++k;
        if (k == g_opening_count && g_opening_count < (int)GR_COUNT(g_opening)) g_opening[g_opening_count++] = ph;
    }
    gr_res_publish(&r);
    return TRUE;
}

static void sync_windows(void* arg) {
    (void)arg;
    g_listing_count = 0;
    g_opening_count = 0;
    gr_res_begin(GR_RES_WINDOW);
    EnumWindows(each_window, 0);
    gr_res_end(GR_RES_WINDOW);
    memcpy(g_listed, g_listing, (size_t)g_listing_count * sizeof(HWND));
    g_listed_count = g_listing_count;
    /* The set of open programs changed (order aside): what the apps play is sorted again */
    uint64_t sum = (uint64_t)g_opening_count * 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < g_opening_count; ++i) sum += g_opening[i] * 0xBF58476D1CE4E5B9ull ^ (g_opening[i] >> 31);
    memcpy(g_open, g_opening, (size_t)g_opening_count * sizeof(uint64_t));
    g_open_count = g_opening_count;
    if (sum != g_open_sum) { g_open_sum = sum; request(GR_DEV_APPS); }
}

static void sync_cameras(void* arg) {
    (void)arg;
    if (!D.enum_sources) return;
    IMFAttributes* a = NULL;
    if (FAILED(MFCreateAttributes(&a, 1))) return;
    a->lpVtbl->SetGUID(a, &kMfSourceType, &kMfVidcap);
    IMFActivate** list = NULL;
    UINT32 n = 0;
    gr_res_begin(GR_RES_CAMERA);
    if (SUCCEEDED(D.enum_sources(a, &list, &n))) {
        for (UINT32 i = 0; i < n; ++i) {
            GrResInfo r;
            memset(&r, 0, sizeof r);
            r.kind = GR_RES_CAMERA;
            r.present = true;
            r.exclusive = -1;
            WCHAR* s = NULL;
            UINT32 len = 0;
            if (SUCCEEDED(list[i]->lpVtbl->GetAllocatedString(list[i], &kMfFriendlyName, &s, &len))) { copy_w(r.name, GR_COUNT(r.name), s); CoTaskMemFree(s); }
            if (SUCCEEDED(list[i]->lpVtbl->GetAllocatedString(list[i], &kMfSymbolicLink, &s, &len))) { copy_w(r.key, GR_COUNT(r.key), s); CoTaskMemFree(s); }
            copy_w(r.detail, GR_COUNT(r.detail), wcsstr(r.key, L"usb#") || wcsstr(r.key, L"USB#") ? L"USB camera" : L"Camera");
            if (r.key[0]) gr_res_publish(&r);
            list[i]->lpVtbl->Release(list[i]);
        }
        CoTaskMemFree(list);
    }
    gr_res_end(GR_RES_CAMERA);
    a->lpVtbl->Release(a);
}

static void sync_drives(void* arg) { (void)arg; }   /* the Media Browser reads them; the event is the news */

/* ---- The thread ---------------------------------------------------------------------------------- */

typedef void (*SyncFn)(void*);
static const SyncFn kSync[SOURCES] = { sync_audio, sync_apps, sync_asio, sync_displays, sync_windows, sync_cameras, sync_drives };
static const char* const kNames[SOURCES] = { "devices.audio", "devices.apps", "devices.asio", "devices.displays", "devices.windows", "devices.cameras", "devices.drives" };

static void run(uint32_t what) {
    if (what & GR_DEV_AUDIO) what &= ~(uint32_t)GR_DEV_APPS;    /* reading the outputs reads the apps too */
    uint32_t done = 0;
    for (int i = 0; i < SOURCES; ++i) {
        if (!(what & (1u << i)) || !gr_comp_ok(D.comp[i])) continue;
        const int64_t t0 = gr_clock_ticks();
        gr_guard(D.comp[i], kSync[i], NULL);
        const double ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
        AcquireSRWLockExclusive(&D.stats_lock);
        D.stats.syncs[i]++;
        D.stats.last_ms[i] = ms;
        D.stats.last_at[i] = gr_now();
        ReleaseSRWLockExclusive(&D.stats_lock);
        done |= 1u << i;
        if (i == 0) done |= GR_DEV_APPS;
    }
    if (done) gr_event_post(GR_EV_DEVICES, done, 0, NULL);
}

static void gather(uint32_t what) {
    D.pending |= what;
    SetTimer(D.hwnd, TIMER_GATHER, GATHER_MS, NULL);
}

static void CALLBACK on_win_event(HWINEVENTHOOK hook, DWORD ev, HWND h, LONG obj, LONG child, DWORD thread, DWORD time) {
    (void)hook; (void)ev; (void)thread; (void)time;
    if (obj != OBJID_WINDOW || child != CHILDID_SELF || !h || (D.pending & GR_DEV_WINDOWS)) return;
    bool news;
    switch (ev) {
        case EVENT_OBJECT_SHOW: case EVENT_OBJECT_UNCLOAKED:
            news = listed(h) || GetAncestor(h, GA_ROOT) == h;              /* a new top-level window */
            break;
        default:                                                         /* gone, hidden, renamed, minimised */
            news = listed(h);
            break;
    }
    if (news) gather(GR_DEV_WINDOWS);
}

static LRESULT CALLBACK dev_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_DEV_REQUEST:
            gather((uint32_t)InterlockedExchange(&D.requested, 0));
            return 0;
        case WM_TIMER:
            if (wp == TIMER_GATHER) {
                KillTimer(h, TIMER_GATHER);
                const uint32_t what = D.pending;
                D.pending = 0;
                run(what);
            }
            return 0;
        case WM_DISPLAYCHANGE:
            gather(GR_DEV_DISPLAYS | GR_DEV_WINDOWS);
            return 0;
        case WM_DEVICECHANGE: {
            const DEV_BROADCAST_HDR* b = (const DEV_BROADCAST_HDR*)lp;
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
                if (b && b->dbch_devicetype == DBT_DEVTYP_VOLUME) gather(GR_DEV_DRIVES);
                else if (b && b->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE) gather(GR_DEV_CAMERAS);
            } else if (wp == DBT_DEVNODES_CHANGED) {
                gather(GR_DEV_CAMERAS);
            }
            return TRUE;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static DWORD WINAPI dev_main(void* arg) {
    (void)arg;
    SetThreadDescription(GetCurrentThread(), L"Greedy devices");
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    D.mf_started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    D.mf = LoadLibraryExW(L"mf.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (D.mf) D.enum_sources = (EnumSourcesFn)(void*)GetProcAddress(D.mf, "MFEnumDeviceSources");
    {
        typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);
        RtlGetVersionFn rgv = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        OSVERSIONINFOW vi = { sizeof vi, 0, 0, 0, 0, { 0 } };
        if (rgv && rgv(&vi) == 0) D.process_loopback = vi.dwMajorVersion > 10 || (vi.dwMajorVersion == 10 && vi.dwBuildNumber >= 20348);
    }
    /* A hidden top-level window: screens and devices are announced to top-level windows only */
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = dev_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GreedyDevices";
    RegisterClassExW(&wc);
    D.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    for (int i = 0; i < 2; ++i) {
        DEV_BROADCAST_DEVICEINTERFACE_W f;
        memset(&f, 0, sizeof f);
        f.dbcc_size = sizeof f;
        f.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        f.dbcc_classguid = i ? kCatVideo : kCatCamera;
        D.notify[i] = RegisterDeviceNotificationW(D.hwnd, &f, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    if (SUCCEEDED(CoCreateInstance(&kClsidEnumerator, NULL, CLSCTX_ALL, &kIidEnumerator, (void**)&D.en)))
        D.en->lpVtbl->RegisterEndpointNotificationCallback(D.en, &g_nc);
    for (int v = 0; v < 2; ++v) { D.asio_event[v] = CreateEventW(NULL, FALSE, FALSE, NULL); asio_watch(v); }
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    D.hooks[0] = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, NULL, on_win_event, 0, 0, flags);   /* destroy, show, hide */
    D.hooks[1] = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, on_win_event, 0, 0, flags);
    D.hooks[2] = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, NULL, on_win_event, 0, 0, flags);
    D.hooks[3] = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, NULL, on_win_event, 0, 0, flags);
    run(GR_DEV_ALL & ~(uint32_t)GR_DEV_DRIVES);
    SetEvent(D.ready);
    for (;;) {
        const DWORD r = MsgWaitForMultipleObjectsEx(2, D.asio_event, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r == WAIT_OBJECT_0 || r == WAIT_OBJECT_0 + 1) {
            asio_watch((int)(r - WAIT_OBJECT_0));    /* again: a notification is good for one change */
            gather(GR_DEV_ASIO);
            continue;
        }
        MSG m;
        bool quit = false;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { quit = true; break; }
            DispatchMessageW(&m);
        }
        if (quit) break;
    }
    for (int i = 0; i < 4; ++i) if (D.hooks[i]) UnhookWinEvent(D.hooks[i]);
    for (int i = 0; i < 2; ++i) if (D.notify[i]) UnregisterDeviceNotification(D.notify[i]);
    for (int v = 0; v < 2; ++v) { if (D.asio_key[v]) RegCloseKey(D.asio_key[v]); if (D.asio_event[v]) CloseHandle(D.asio_event[v]); }
    release_managers();
    if (D.en) { D.en->lpVtbl->UnregisterEndpointNotificationCallback(D.en, &g_nc); D.en->lpVtbl->Release(D.en); }
    DestroyWindow(D.hwnd);
    D.hwnd = NULL;
    if (D.mf) FreeLibrary(D.mf);
    if (D.mf_started) MFShutdown();
    CoUninitialize();
    return 0;
}

bool gr_devices_start(void) {
    if (D.thread) return true;
    InitializeSRWLock(&D.stats_lock);
    for (int i = 0; i < SOURCES; ++i) D.comp[i] = gr_comp_register(kNames[i]);
    D.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    D.thread = CreateThread(NULL, 256 * 1024, dev_main, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, &D.thread_id);
    if (!D.thread) { CloseHandle(D.ready); return false; }
    /* Not waited for: the first reading arrives as events, the window doesn't wait for drivers */
    return true;
}

void gr_devices_stop(void) {
    if (!D.thread) return;
    WaitForSingleObject(D.ready, 5000);
    PostThreadMessageW(D.thread_id, WM_QUIT, 0, 0);
    if (WaitForSingleObject(D.thread, 5000) != WAIT_OBJECT_0)
        gr_incident(GR_INC_WARN, GR_COMP_CORE, "devices.stop", "the devices thread did not stop in 5 s (a driver holding it)");
    CloseHandle(D.thread);
    CloseHandle(D.ready);
    D.thread = NULL;
}

void gr_devices_changed(void) { request(GR_DEV_CAMERAS | GR_DEV_DRIVES); }
void gr_devices_refresh(uint32_t what) { request(what); }

void gr_devices_stats(GrDevStats* out) {
    AcquireSRWLockShared(&D.stats_lock);
    *out = D.stats;
    ReleaseSRWLockShared(&D.stats_lock);
}
