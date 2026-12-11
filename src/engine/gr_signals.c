#include "engine/gr_signals.h"
#include "base/gr_log.h"
#include <windows.h>
#include <mmsystem.h>
#include <winternl.h>       /* NTSTATUS, which hidpi.h takes for granted */
#include <hidusage.h>
#include <hidpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { DEVS = 16, MIDIS = 16, DOWN = 32, REPORT = 64 };

typedef struct Dev {
    HANDLE   h;
    uint32_t id;                                /* vendor << 16 | product */
    PHIDP_PREPARSED_DATA pre;                   /* what its reports mean (malloc'd) */
    bool     buttons;                           /* it says which of its bits are buttons */
    USAGE_AND_PAGE down[DOWN];                  /* those held now */
    ULONG    ndown;
    uint8_t  last[REPORT];                      /* its last report, where it says nothing about them */
    UINT     nlast;
    bool     seen;                              /* a first report has come: what is held then is no press */
} Dev;

static HWND g_hwnd;
static UINT g_msg;
static bool (*g_heard)(void*, const GrSignal*);
static bool (*g_used)(void*, uint32_t);
static void* g_ctx;
static void (*g_fn)(void*, const GrSignal*);
static void* g_fn_ctx;
static Dev g_dev[DEVS];
static int g_ndev;
static HMIDIIN g_midi[MIDIS];
static int g_nmidi;
static bool g_midi_on;                          /* asked for */
static HANDLE g_thread, g_wake;                  /* the thread that has them open (g_midi and g_nmidi are its own) */
static volatile LONG g_want, g_midis;            /* what it is asked; how many it has */
static int g_listed;                            /* devices raw input was asked for */

static bool tell(const GrSignal* s) {
    if (g_fn) {
        void (*fn)(void*, const GrSignal*) = g_fn;
        g_fn = NULL;
        fn(g_fn_ctx, s);
        return true;
    }
    return g_heard && g_heard(g_ctx, s);
}

void gr_signals_capture(void (*fn)(void*, const GrSignal*), void* ctx) {
    g_fn = fn;
    g_fn_ctx = ctx;
    gr_signals_tick();
}

/* ---- The keyboard ---- */

void gr_signal_key_text(UINT vk, uint32_t mods, wchar_t* out, int cap) {
    static const struct { UINT vk; const wchar_t* t; } k[] = {
        { VK_SPACE, L"Space" }, { VK_RETURN, L"Enter" }, { VK_BACK, L"Backspace" }, { VK_TAB, L"Tab" }, { VK_INSERT, L"Insert" }, { VK_DELETE, L"Delete" },
        { VK_HOME, L"Home" }, { VK_END, L"End" }, { VK_PRIOR, L"Page Up" }, { VK_NEXT, L"Page Down" }, { VK_LEFT, L"Left" }, { VK_RIGHT, L"Right" },
        { VK_UP, L"Up" }, { VK_DOWN, L"Down" }, { VK_PAUSE, L"Pause" }, { VK_APPS, L"Menu" }, { VK_MULTIPLY, L"Num *" }, { VK_ADD, L"Num +" },
        { VK_SUBTRACT, L"Num -" }, { VK_DECIMAL, L"Num ." }, { VK_DIVIDE, L"Num /" },
    };
    wchar_t name[32] = L"";
    if (vk >= VK_F1 && vk <= VK_F24) swprintf(name, 32, L"F%u", vk - VK_F1 + 1);
    else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) swprintf(name, 32, L"Num %u", vk - VK_NUMPAD0);
    else if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) swprintf(name, 32, L"%lc", (wint_t)vk);
    for (size_t i = 0; i < GR_COUNT(k) && !name[0]; ++i) if (k[i].vk == vk) wcscpy(name, k[i].t);
    if (!name[0]) {
        const UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
        if (!sc || !GetKeyNameTextW((LONG)((sc & 0xFFu) << 16 | (sc & 0xFF00u ? 1u << 24 : 0u)), name, 32)) swprintf(name, 32, L"Key %u", vk);
    }
    swprintf(out, (size_t)cap, L"%ls%ls%ls%ls", mods & GR_MOD_CTRL ? L"Ctrl+" : L"", mods & GR_MOD_SHIFT ? L"Shift+" : L"", mods & GR_MOD_ALT ? L"Alt+" : L"", name);
}

bool gr_signals_key(UINT vk, bool typing) {
    /* the modifiers alone wait for what comes with them */
    if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN || vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_PROCESSKEY || vk == VK_PACKET) return g_fn != NULL;
    if (g_fn && vk == VK_ESCAPE) { tell(NULL); return true; }
    if (!g_fn && typing) return false;
    GrSignal s;
    memset(&s, 0, sizeof s);
    s.kind = GR_SIG_KEY;
    s.a = vk;
    s.b = (GetKeyState(VK_CONTROL) < 0 ? GR_MOD_CTRL : 0u) | (GetKeyState(VK_SHIFT) < 0 ? GR_MOD_SHIFT : 0u) | (GetKeyState(VK_MENU) < 0 ? GR_MOD_ALT : 0u);
    gr_signal_key_text(vk, s.b, s.label, (int)GR_COUNT(s.label));
    return tell(&s);
}

/* ---- Any other device ---- */

static void dev_free(Dev* d) { free(d->pre); memset(d, 0, sizeof *d); }

static Dev* dev_of(HANDLE h) {
    for (int i = 0; i < g_ndev; ++i) if (g_dev[i].h == h) return &g_dev[i];
    if (g_ndev == DEVS) { dev_free(&g_dev[0]); memmove(g_dev, g_dev + 1, (DEVS - 1) * sizeof(Dev)); g_ndev--; }
    Dev* d = &g_dev[g_ndev];
    memset(d, 0, sizeof *d);
    RID_DEVICE_INFO info = { .cbSize = sizeof info };
    UINT n = sizeof info;
    if (GetRawInputDeviceInfoW(h, RIDI_DEVICEINFO, &info, &n) == (UINT)-1 || info.dwType != RIM_TYPEHID) return NULL;
    d->h = h;
    d->id = (info.hid.dwVendorId & 0xFFFFu) << 16 | (info.hid.dwProductId & 0xFFFFu);
    n = 0;
    GetRawInputDeviceInfoW(h, RIDI_PREPARSEDDATA, NULL, &n);
    if (n && (d->pre = (PHIDP_PREPARSED_DATA)malloc(n)) != NULL && GetRawInputDeviceInfoW(h, RIDI_PREPARSEDDATA, d->pre, &n) == (UINT)-1) { free(d->pre); d->pre = NULL; }
    HIDP_CAPS caps;
    d->buttons = d->pre && HidP_GetCaps(d->pre, &caps) == HIDP_STATUS_SUCCESS && caps.NumberInputButtonCaps > 0;
    g_ndev++;
    return d;
}

static void dev_tell(const Dev* d, uint32_t b, uint32_t c, const wchar_t* what) {
    GrSignal s;
    memset(&s, 0, sizeof s);
    s.kind = GR_SIG_HID;
    s.a = d->id;
    s.b = b;
    s.c = c;
    wcsncpy(s.label, what, GR_COUNT(s.label) - 1);
    tell(&s);
}

static void report(Dev* d, const uint8_t* r, UINT n) {
    const bool first = !d->seen;
    d->seen = true;
    wchar_t what[48];
    if (d->buttons) {
        USAGE_AND_PAGE now[DOWN];
        ULONG k = DOWN;
        if (HidP_GetUsagesEx(HidP_Input, 0, now, &k, d->pre, (PCHAR)r, n) != HIDP_STATUS_SUCCESS) return;
        USAGE_AND_PAGE was[DOWN];
        const ULONG nwas = d->ndown;
        memcpy(was, d->down, sizeof was);
        memcpy(d->down, now, sizeof now);
        d->ndown = k;
        for (ULONG i = 0; i < k && !first; ++i) {
            bool held = !now[i].Usage;
            for (ULONG q = 0; q < nwas && !held; ++q) held = was[q].Usage == now[i].Usage && was[q].UsagePage == now[i].UsagePage;
            if (held) continue;
            if (now[i].UsagePage == 0x09) swprintf(what, 48, L"Button %u (%04X:%04X)", now[i].Usage, d->id >> 16, d->id & 0xFFFFu);
            else if (now[i].UsagePage == 0x0C) swprintf(what, 48, L"Media key %u", now[i].Usage);
            else swprintf(what, 48, L"Device key %X.%X (%04X:%04X)", now[i].UsagePage, now[i].Usage, d->id >> 16, d->id & 0xFFFFu);
            dev_tell(d, 0, (uint32_t)now[i].UsagePage << 16 | now[i].Usage, what);
        }
        return;
    }
    /* A device that doesn't say: a byte of its report that was nothing and is something */
    n = GR_MIN(n, (UINT)REPORT);
    if (!first && n == d->nlast)
        for (UINT i = 1; i < n; ++i) {
            if (d->last[i] || !r[i]) continue;
            swprintf(what, 48, L"Device code %u.%u (%04X:%04X)", i, r[i], d->id >> 16, d->id & 0xFFFFu);
            dev_tell(d, i << 8 | r[i], 0xFFFFFFFFu, what);
            break;
        }
    memcpy(d->last, r, n);
    d->nlast = n;
}

void gr_signals_input(HRAWINPUT in) {
    if (!g_fn && !(g_used && g_used(g_ctx, GR_SIG_HID))) return;
    union { RAWINPUT r; uint8_t b[1024]; } u;
    UINT n = sizeof u;
    const UINT got = GetRawInputData(in, RID_INPUT, &u, &n, sizeof(RAWINPUTHEADER));
    if (got == (UINT)-1 || got < sizeof(RAWINPUTHEADER) || u.r.header.dwType != RIM_TYPEHID) return;
    const size_t head = (size_t)((const uint8_t*)u.r.data.hid.bRawData - u.b);
    if (head > got || (size_t)u.r.data.hid.dwSizeHid * u.r.data.hid.dwCount > got - head) return;
    for (DWORD i = 0; i < u.r.data.hid.dwCount; ++i) {
        Dev* d = dev_of(u.r.header.hDevice);        /* (a signal may have changed the list) */
        if (!d) return;
        report(d, u.r.data.hid.bRawData + i * u.r.data.hid.dwSizeHid, u.r.data.hid.dwSizeHid);
    }
}

static void midi_ask(bool on);

/* Every kind of device there is now, but the ones Windows already turns into keys and a pointer, touch
   screens, and sensors that never stop talking */
static void register_devices(void) {
    UINT n = 0;
    g_listed = 0;
    if (GetRawInputDeviceList(NULL, &n, sizeof(RAWINPUTDEVICELIST)) == (UINT)-1 || !n) return;
    RAWINPUTDEVICELIST* l = (RAWINPUTDEVICELIST*)malloc((n + 8) * sizeof *l);
    if (!l) return;
    n += 8;
    const UINT got = GetRawInputDeviceList(l, &n, sizeof *l);
    RAWINPUTDEVICE ask[32];
    UINT k = 0;
    for (UINT i = 0; got != (UINT)-1 && i < got && k < 32; ++i) {
        if (l[i].dwType != RIM_TYPEHID) continue;
        RID_DEVICE_INFO info = { .cbSize = sizeof info };
        UINT sz = sizeof info;
        if (GetRawInputDeviceInfoW(l[i].hDevice, RIDI_DEVICEINFO, &info, &sz) == (UINT)-1) continue;
        const USHORT page = info.hid.usUsagePage, usage = info.hid.usUsage;
        if (page == 0x0D || page == 0x20 || (page == 0x01 && (usage == 0x02 || usage == 0x06 || usage == 0x80))) continue;
        g_listed++;
        bool had = false;
        for (UINT q = 0; q < k; ++q) had |= ask[q].usUsagePage == page && ask[q].usUsage == usage;
        if (!had) ask[k++] = (RAWINPUTDEVICE){ page, usage, RIDEV_INPUTSINK, g_hwnd };
    }
    free(l);
    /* one at a time: one refused (a device of another program's) doesn't take the rest with it */
    for (UINT i = 0; i < k; ++i) RegisterRawInputDevices(&ask[i], 1, sizeof ask[i]);
}

void gr_signals_devices_changed(void) {
    if (!g_hwnd) return;
    for (int i = 0; i < g_ndev; ++i) dev_free(&g_dev[i]);
    g_ndev = 0;
    register_devices();
    if (g_midi_on) midi_ask(true);              /* opened again: there may be others */
}

/* ---- MIDI ---- */

static void CALLBACK midi_in(HMIDIIN h, UINT msg, DWORD_PTR inst, DWORD_PTR a, DWORD_PTR b) {
    (void)h; (void)inst; (void)b;
    if (msg != MIM_DATA) return;
    const uint32_t st = (uint32_t)a & 0xF0u, val = (uint32_t)(a >> 16) & 0x7Fu;
    /* a note going on, a control going past its middle, a program chosen */
    if ((st == 0x90 && val) || st == 0xB0 || st == 0xC0) PostMessageW(g_hwnd, g_msg, (WPARAM)(a & 0xFFFFFFu), 0);
}

void gr_signals_midi(WPARAM wp, LPARAM lp) {
    if (lp) return;
    static uint8_t ctl[16][128];
    const uint32_t st = (uint32_t)wp & 0xF0u, ch = (uint32_t)wp & 0x0Fu, no = (uint32_t)(wp >> 8) & 0x7Fu, val = (uint32_t)(wp >> 16) & 0x7Fu;
    if (st == 0xB0) { const bool rose = val >= 64 && ctl[ch][no] < 64; ctl[ch][no] = (uint8_t)val; if (!rose) return; }
    GrSignal s;
    memset(&s, 0, sizeof s);
    s.kind = GR_SIG_MIDI;
    s.a = st;
    s.b = ch << 8 | no;
    swprintf(s.label, GR_COUNT(s.label), L"MIDI %ls %u, channel %u", st == 0x90 ? L"note" : st == 0xB0 ? L"control" : L"program", no, ch + 1);
    tell(&s);
}

/* Opening and closing MIDI inputs, on a thread of its own: Windows' driver for them can take a second and
   more to answer, and the interface must not wait for it */
static void midi_close(void) {
    for (int i = 0; i < g_nmidi; ++i) { midiInStop(g_midi[i]); midiInClose(g_midi[i]); }
    g_nmidi = 0;
    InterlockedExchange(&g_midis, 0);
}

static DWORD WINAPI midi_main(void* arg) {
    (void)arg;
    LONG done = 0;                              /* the request last attended to */
    while (WaitForSingleObject(g_wake, INFINITE) == WAIT_OBJECT_0) {
        const LONG want = InterlockedCompareExchange(&g_want, 0, 0);
        if (want < 0) break;
        if (want == done) continue;
        done = want;
        midi_close();
        if (!(want & 1)) continue;
        const UINT n = midiInGetNumDevs();
        for (UINT i = 0; i < n && g_nmidi < MIDIS; ++i) {
            HMIDIIN h;
            if (midiInOpen(&h, i, (DWORD_PTR)midi_in, 0, CALLBACK_FUNCTION) != MMSYSERR_NOERROR) continue;     /* another program's */
            midiInStart(h);
            g_midi[g_nmidi++] = h;
            InterlockedExchange(&g_midis, g_nmidi);
        }
        PostMessageW(g_hwnd, g_msg, 0, 1);      /* so that how many is shown */
    }
    midi_close();
    return 0;
}

/* A request: odd to have them open, even to have them closed; always another number */
static void midi_ask(bool on) {
    if (!g_thread) {
        if (!on) return;
        g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        g_thread = g_wake ? CreateThread(NULL, 0, midi_main, NULL, 0, NULL) : NULL;
        if (!g_thread) return;
    }
    LONG w = InterlockedCompareExchange(&g_want, 0, 0) + 1;
    if ((w & 1) != (on ? 1 : 0)) w++;
    InterlockedExchange(&g_want, w);
    SetEvent(g_wake);
}

void gr_signals_tick(void) {
    const bool want = g_hwnd && (g_fn || (g_used && g_used(g_ctx, GR_SIG_MIDI)));
    if (want == g_midi_on) return;
    g_midi_on = want;
    midi_ask(want);
}

const wchar_t* gr_signals_devices(void) {
    static wchar_t t[96];
    const LONG midis = InterlockedCompareExchange(&g_midis, 0, 0);
    swprintf(t, 96, L"Listening to the keyboard, %d device%ls and %d MIDI input%ls", g_listed, g_listed == 1 ? L"" : L"s", (int)midis, midis == 1 ? L"" : L"s");
    return t;
}

void gr_signals_start(HWND hwnd, UINT msg, bool (*heard)(void*, const GrSignal*), bool (*used)(void*, uint32_t), void* ctx) {
    g_hwnd = hwnd;
    g_msg = msg;
    g_heard = heard;
    g_used = used;
    g_ctx = ctx;
    register_devices();
    gr_log("Signals  %d devices besides the keyboard and the mouse", g_listed);
}

void gr_signals_stop(void) {
    if (g_thread) {
        InterlockedExchange(&g_want, -1);
        SetEvent(g_wake);
        WaitForSingleObject(g_thread, 500);     /* a driver that doesn't answer doesn't hold the program open */
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    for (int i = 0; i < g_ndev; ++i) dev_free(&g_dev[i]);
    g_ndev = 0;
    g_hwnd = NULL;
    g_fn = NULL;
}
