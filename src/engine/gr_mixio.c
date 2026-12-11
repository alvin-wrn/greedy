#include "engine/gr_mixio.h"
#include "media/gr_audiopeek.h"
#include "media/gr_soundread.h"
#include "base/gr_mclock.h"
#include "base/gr_clock.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Ours, so nothing depends on which import library defines them */
static const GUID kClsidEnumerator = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const GUID kIidEnumerator   = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const GUID kIidClient       = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const GUID kIidRender       = { 0xf294acfc, 0x3146, 0x4483, { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 } };
static const GUID kIidClock        = { 0xcd63314f, 0x3fba, 0x4a1b, { 0x81, 0x2c, 0xef, 0x96, 0x35, 0x87, 0x28, 0xe7 } };
static const GUID kSubFloat        = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

#define RATE        48000
#define TIMER_BLOCK 480                      /* the own clock's step: 10 ms */
#define RETRY_MS    3000                     /* a device that failed is tried again this often */
#define MAX_IN      GR_MIX_MAX
#define STREAM_AUTOCONVERT 0x80000000u       /* AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM */
#define STREAM_SRC_QUALITY 0x08000000u       /* AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY */

typedef struct In {
    bool        used, file, loop, push;
    GrResKind   kind;
    wchar_t     key[520];
    uint32_t    pid;
    volatile LONG close_req;
    GrMixInInfo info;                        /* under the lock */
    /* The capture thread's */
    GrPeek*     peek;
    int         pch;                         /* the device's channels (the mixer takes up to 8) */
    float*      tmp;
    int         tmp_cap;
    GrTime      last_t;                      /* when the newest frame handed over was caught */
    bool        have_last, filled;           /* filled: silence was made up for a quiet loopback */
    double      retry_at;
    HANDLE      loader;                      /* a file being decoded */
    GrSoundRead* reader;                     /* under the lock */
    struct GrMixIo* io;
} In;

typedef struct Out {
    wchar_t     want[200];
    volatile LONG ver;
    int         state;
    wchar_t     why[96], format[64];
    float       ms;
    uint32_t    glitches;
    HANDLE      th, wake;
} Out;

struct GrMixIo {
    GrMixer*    m;
    CRITICAL_SECTION lock;
    volatile LONG quit;
    Out         out, mon;
    In          in[MAX_IN];
    HANDLE      cap_th;
    /* The monitor's way across: a mixer of its own, one live input fed from the programme's clock */
    GrMixer*    monmix;
    int         monslot;
    volatile LONG mon_live;
    float*      mon_i;                       /* the monitor feed interleaved */
    int         mon_cap;
    double      qpc_freq;
};

/* ---- Time -------------------------------------------------------------------------------------- */

/* WASAPI's timestamps are the performance counter in 100 ns units */
static GrTime qpc100_time(GrMixIo* io, uint64_t q) {
    const double ticks = (double)(q / 10000000ull) * io->qpc_freq + (double)(q % 10000000ull) * io->qpc_freq / 1e7;
    return gr_mclock_at((int64_t)ticks);
}

static void set_mmcss(void) {
    typedef HANDLE (WINAPI* AvSet)(LPCWSTR, LPDWORD);
    static AvSet fn;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE h = LoadLibraryExW(L"avrt.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        fn = h ? (AvSet)(void*)GetProcAddress(h, "AvSetMmThreadCharacteristicsW") : NULL;
    }
    DWORD idx = 0;
    if (!fn || !fn(L"Pro Audio", &idx)) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
}

static void out_status(GrMixIo* io, Out* o, int state, const wchar_t* why, const wchar_t* format, float ms) {
    EnterCriticalSection(&io->lock);
    o->state = state;
    wcsncpy(o->why, why ? why : L"", 95);
    o->why[95] = 0;
    if (format) { wcsncpy(o->format, format, 63); o->format[63] = 0; }
    o->ms = ms;
    LeaveCriticalSection(&io->lock);
}

static void out_want(GrMixIo* io, Out* o, wchar_t* key) {
    EnterCriticalSection(&io->lock);
    wcscpy(key, o->want);
    LeaveCriticalSection(&io->lock);
}

/* ---- Rendering ----------------------------------------------------------------------------------- */

typedef struct Dev {
    IAudioClient*       client;
    IAudioRenderClient* render;
    IAudioClock*        clock;
    HANDLE              ev;
    UINT32              frames;
    UINT64              freq;
} Dev;

static void dev_close(Dev* d) {
    if (d->client) d->client->lpVtbl->Stop(d->client);
    GR_RELEASE(d->clock);
    GR_RELEASE(d->render);
    GR_RELEASE(d->client);
    if (d->ev) CloseHandle(d->ev);
    memset(d, 0, sizeof *d);
}

/* Shared, event-driven, float stereo at the mixer's rate (Windows converts to the device's own format) */
static bool dev_open(Dev* d, const wchar_t* key, const wchar_t** why) {
    memset(d, 0, sizeof *d);
    IMMDeviceEnumerator* en = NULL;
    IMMDevice* dev = NULL;
    if (SUCCEEDED(CoCreateInstance(&kClsidEnumerator, NULL, CLSCTX_ALL, &kIidEnumerator, (void**)&en))) en->lpVtbl->GetDevice(en, key, &dev);
    GR_RELEASE(en);
    if (!dev) { *why = L"This device isn't connected"; return false; }
    HRESULT hr = dev->lpVtbl->Activate(dev, &kIidClient, CLSCTX_ALL, NULL, (void**)&d->client);
    dev->lpVtbl->Release(dev);
    WAVEFORMATEXTENSIBLE wf;
    memset(&wf, 0, sizeof wf);
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = 2;
    wf.Format.nSamplesPerSec = RATE;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = 8;
    wf.Format.nAvgBytesPerSec = RATE * 8;
    wf.Format.cbSize = 22;
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    wf.SubFormat = kSubFloat;
    if (SUCCEEDED(hr)) hr = d->client->lpVtbl->Initialize(d->client, AUDCLNT_SHAREMODE_SHARED,
                                                           AUDCLNT_STREAMFLAGS_EVENTCALLBACK | STREAM_AUTOCONVERT | STREAM_SRC_QUALITY,
                                                           200000, 0, (WAVEFORMATEX*)&wf, NULL);
    if (SUCCEEDED(hr)) { d->ev = CreateEventW(NULL, FALSE, FALSE, NULL); hr = d->ev ? d->client->lpVtbl->SetEventHandle(d->client, d->ev) : E_FAIL; }
    if (SUCCEEDED(hr)) hr = d->client->lpVtbl->GetBufferSize(d->client, &d->frames);
    if (SUCCEEDED(hr)) hr = d->client->lpVtbl->GetService(d->client, &kIidRender, (void**)&d->render);
    if (SUCCEEDED(hr)) hr = d->client->lpVtbl->GetService(d->client, &kIidClock, (void**)&d->clock);
    if (SUCCEEDED(hr)) hr = d->clock->lpVtbl->GetFrequency(d->clock, &d->freq);
    if (FAILED(hr) || !d->freq) {
        *why = hr == AUDCLNT_E_DEVICE_IN_USE ? L"Another program has this device to itself" :
               hr == AUDCLNT_E_DEVICE_INVALIDATED ? L"This device isn't connected" : L"This device can't be opened";
        dev_close(d);
        return false;
    }
    return true;
}

/* Planar stereo into the device's buffer */
static bool dev_write(Dev* d, const float* l, const float* r, UINT32 n) {
    BYTE* data = NULL;
    if (FAILED(d->render->lpVtbl->GetBuffer(d->render, n, &data))) return false;
    float* o = (float*)data;
    for (UINT32 i = 0; i < n; ++i) { o[2 * i] = l[i]; o[2 * i + 1] = r[i]; }
    return SUCCEEDED(d->render->lpVtbl->ReleaseBuffer(d->render, n, 0));
}

/* The programme's clock has made n frames of monitor feed from time t: across to the monitor's mixer */
static void feed_monitor(GrMixIo* io, float* const* mon, int n, GrTime t) {
    if (!io->mon_live || n > io->mon_cap) return;
    for (int i = 0; i < n; ++i) { io->mon_i[2 * i] = mon[0][i]; io->mon_i[2 * i + 1] = mon[1][i]; }
    gr_mix_push(io->monmix, io->monslot, io->mon_i, n, t + gr_samples_to_time(n - 1, RATE));
}

/* One device, until it is changed, fails or everything stops. mixer: whose clock this device is. */
static void render_run(GrMixIo* io, Out* o, Dev* d, GrMixer* mixer, bool program, LONG ver) {
    const int cap = (int)d->frames;
    float* buf = (float*)calloc((size_t)cap * 4, sizeof(float));
    if (!buf) return;
    float* prog[2] = { buf, buf + cap }, *mon[2] = { buf + 2 * cap, buf + 3 * cap };
    /* A buffer of silence first, then it plays */
    BYTE* data = NULL;
    if (SUCCEEDED(d->render->lpVtbl->GetBuffer(d->render, d->frames, &data))) d->render->lpVtbl->ReleaseBuffer(d->render, d->frames, AUDCLNT_BUFFERFLAGS_SILENT);
    int64_t written = d->frames;
    const wchar_t* why = NULL;
    if (FAILED(d->client->lpVtbl->Start(d->client))) why = L"This device can't start";
    if (!program) InterlockedExchange(&io->mon_live, 1);
    while (!why && !io->quit && o->ver == ver) {
        if (WaitForSingleObject(d->ev, 200) != WAIT_OBJECT_0) continue;
        UINT32 pad = 0;
        HRESULT hr = d->client->lpVtbl->GetCurrentPadding(d->client, &pad);
        if (FAILED(hr)) { why = hr == AUDCLNT_E_DEVICE_INVALIDATED ? L"This device was disconnected" : L"This device stopped"; break; }
        if (pad == 0) { EnterCriticalSection(&io->lock); o->glitches++; LeaveCriticalSection(&io->lock); }
        const int n = (int)(d->frames - pad);
        if (n <= 0) continue;
        /* When the first of these frames will be heard: the device's position, and what is queued before them */
        UINT64 pos = 0, qpc = 0;
        GrTime t;
        if (SUCCEEDED(d->clock->lpVtbl->GetPosition(d->clock, &pos, &qpc)) && qpc)
            t = qpc100_time(io, qpc) + (GrTime)(((double)written - (double)pos * RATE / (double)d->freq) / RATE * 1e9);
        else t = gr_now() + gr_samples_to_time(pad, RATE);
        gr_mix_process(mixer, prog, mon, n, t);
        if (program) feed_monitor(io, mon, n, t);
        if (!dev_write(d, prog[0], prog[1], (UINT32)n)) { why = L"This device was disconnected"; break; }
        written += n;
        o->ms = (float)(pad + n) * 1000.0f / RATE;
    }
    if (!program) InterlockedExchange(&io->mon_live, 0);
    free(buf);
    if (why) out_status(io, o, GR_MIXIO_FAILED, why, NULL, 0.0f);
}

/* No device: the mixer on the performance counter, until `until` (ms of gr_clock) or a change */
static void timer_run(GrMixIo* io, LONG ver, double until) {
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!tm) tm = CreateWaitableTimerW(NULL, FALSE, NULL);
    static float b[4][TIMER_BLOCK];
    float* prog[2] = { b[0], b[1] }, *mon[2] = { b[2], b[3] };
    LARGE_INTEGER due;
    due.QuadPart = -50000;                                              /* every 5 ms */
    SetWaitableTimer(tm, &due, 5, NULL, NULL, FALSE);
    const int64_t q0 = gr_clock_ticks();
    const GrTime t0 = gr_mclock_at(q0);
    int64_t done = 0;
    while (!io->quit && io->out.ver == ver && (until <= 0.0 || gr_clock_ms() < until)) {
        WaitForSingleObject(tm, 50);
        const int64_t now = (int64_t)((double)(gr_clock_ticks() - q0) / io->qpc_freq * RATE);
        if (now - done > RATE / 2) done = now - TIMER_BLOCK;            /* the machine slept: don't catch up */
        while (done + TIMER_BLOCK <= now) {
            const GrTime t = t0 + gr_samples_to_time(done, RATE);
            gr_mix_process(io->m, prog, mon, TIMER_BLOCK, t);
            feed_monitor(io, mon, TIMER_BLOCK, t);
            done += TIMER_BLOCK;
        }
    }
    CloseHandle(tm);
}

static DWORD WINAPI program_main(LPVOID arg) {
    GrMixIo* io = (GrMixIo*)arg;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    set_mmcss();
    wchar_t key[200];
    while (!io->quit) {
        const LONG ver = io->out.ver;
        out_want(io, &io->out, key);
        if (!key[0]) { out_status(io, &io->out, GR_MIXIO_OFF, NULL, L"", 0.0f); timer_run(io, ver, 0.0); continue; }
        out_status(io, &io->out, GR_MIXIO_OPENING, NULL, L"", 0.0f);
        Dev d;
        const wchar_t* why = NULL;
        if (dev_open(&d, key, &why)) {
            wchar_t f[64];
            swprintf(f, 64, L"48 kHz \x00B7 float \x00B7 %.0f ms buffer", d.frames * 1000.0 / RATE);
            out_status(io, &io->out, GR_MIXIO_RUNNING, NULL, f, 0.0f);
            render_run(io, &io->out, &d, io->m, true, ver);
            dev_close(&d);
            if (io->out.state != GR_MIXIO_FAILED || io->quit || io->out.ver != ver) continue;
        } else out_status(io, &io->out, GR_MIXIO_FAILED, why, L"", 0.0f);
        timer_run(io, ver, gr_clock_ms() + RETRY_MS);                   /* on its own clock meanwhile, then again */
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

static DWORD WINAPI monitor_main(LPVOID arg) {
    GrMixIo* io = (GrMixIo*)arg;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    set_mmcss();
    wchar_t key[200], prog_key[200];
    while (!io->quit) {
        const LONG ver = io->mon.ver;
        out_want(io, &io->mon, key);
        out_want(io, &io->out, prog_key);
        if (!key[0] || !wcscmp(key, prog_key)) {
            out_status(io, &io->mon, GR_MIXIO_OFF, key[0] ? L"It's the programme's device" : NULL, L"", 0.0f);
            WaitForSingleObject(io->mon.wake, INFINITE);
            continue;
        }
        out_status(io, &io->mon, GR_MIXIO_OPENING, NULL, L"", 0.0f);
        Dev d;
        const wchar_t* why = NULL;
        if (dev_open(&d, key, &why)) {
            wchar_t f[64];
            swprintf(f, 64, L"48 kHz \x00B7 float \x00B7 %.0f ms buffer", d.frames * 1000.0 / RATE);
            out_status(io, &io->mon, GR_MIXIO_RUNNING, NULL, f, 0.0f);
            render_run(io, &io->mon, &d, io->monmix, false, ver);
            dev_close(&d);
            if (io->mon.state != GR_MIXIO_FAILED || io->quit || io->mon.ver != ver) continue;
        } else out_status(io, &io->mon, GR_MIXIO_FAILED, why, L"", 0.0f);
        WaitForSingleObject(io->mon.wake, RETRY_MS);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

/* ---- Capturing ----------------------------------------------------------------------------------- */

static void in_status(GrMixIo* io, In* in, int state, const wchar_t* why) {
    EnterCriticalSection(&io->lock);
    in->info.state = state;
    wcsncpy(in->info.why, why ? why : L"", 95);
    in->info.why[95] = 0;
    LeaveCriticalSection(&io->lock);
}

static void push_silence(GrMixIo* io, In* in, int64_t n) {
    while (n > 0) {
        const int k = (int)GR_MIN(n, 4800);
        in->last_t += gr_samples_to_time(k, (uint32_t)in->info.rate);
        gr_mix_push(io->m, in->info.slot, NULL, k, in->last_t);
        n -= k;
    }
}

static void sink(void* ctx, const float* fr, int count, uint64_t qpc100, bool gap) {
    In* in = (In*)ctx;
    GrMixIo* io = in->io;
    const double rate = in->info.rate;
    const uint32_t ir = (uint32_t)rate;
    GrTime t0 = qpc100 ? qpc100_time(io, qpc100) : gr_now() - gr_samples_to_time(count, ir);
    if (in->have_last) {
        /* Frames between the newest handed over and this packet's first */
        const double d = (double)(t0 - in->last_t) * 1e-9 * rate - 1.0;
        if (in->filled && d < -0.5) {                                   /* silence was made up into its time: drop what overlaps */
            const int skip = (int)(-d + 0.5);
            if (skip >= count) return;
            if (fr) fr += (size_t)skip * (size_t)in->pch;
            count -= skip;
            t0 += gr_samples_to_time(skip, ir);
        } else if ((gap || in->filled) && d > rate * 0.002) push_silence(io, in, (int64_t)GR_MIN(d, rate * 0.2));
    }
    in->filled = false;
    const int ch = in->info.channels;
    if (fr && in->pch != ch) {                                          /* more than the mixer takes: the first ones */
        if (in->tmp_cap < count * ch) {
            float* t = (float*)realloc(in->tmp, (size_t)count * (size_t)ch * sizeof(float));
            if (!t) return;
            in->tmp = t;
            in->tmp_cap = count * ch;
        }
        for (int i = 0; i < count; ++i) memcpy(in->tmp + (size_t)i * ch, fr + (size_t)i * in->pch, (size_t)ch * sizeof(float));
        fr = in->tmp;
    }
    in->last_t = t0 + gr_samples_to_time(count - 1, ir);
    in->have_last = true;
    gr_mix_push(io->m, in->info.slot, fr, count, in->last_t);
}

static void in_open(GrMixIo* io, In* in) {
    const wchar_t* why = NULL;
    GrPeek* p = gr_peek_open(in->kind, in->key, in->pid, &why);
    if (!p) { in_status(io, in, GR_MIXIO_FAILED, why); in->retry_at = gr_clock_ms() + RETRY_MS; return; }
    const int pch = gr_peek_channels(p), ch = GR_MIN(pch, GR_DSP_MAX_CH);
    const double rate = gr_peek_rate(p);
    /* Back after being gone, the same way: the same channel goes on */
    if (in->info.slot >= 0 && (ch != in->info.channels || rate != in->info.rate)) { gr_mix_close(io->m, in->info.slot); in->info.slot = -1; }
    int slot = in->info.slot;
    if (slot < 0) slot = gr_mix_open_live(io->m, ch, rate);
    if (slot < 0) { gr_peek_close(p); in_status(io, in, GR_MIXIO_FAILED, L"The mixer is full"); return; }
    in->peek = p;
    in->pch = pch;
    in->have_last = gr_peek_is_loopback(p);                             /* a quiet loopback is silence from now on */
    in->last_t = gr_now();
    in->filled = false;
    EnterCriticalSection(&io->lock);
    in->info.slot = slot;
    in->info.channels = ch;
    in->info.rate = rate;
    wcsncpy(in->info.format, gr_peek_format(p), 63);
    in->info.format[63] = 0;
    LeaveCriticalSection(&io->lock);
    in_status(io, in, GR_MIXIO_RUNNING, NULL);
}

/* ---- Sound files ---- */

static GrSoundRead* reader_open(GrMixIo* io, In* in, GrSoundInfo* si, const wchar_t** why) {
    GrSoundRead* r = gr_soundread_open(in->key, si, why);
    EnterCriticalSection(&io->lock);
    in->reader = r;
    LeaveCriticalSection(&io->lock);
    return r;
}

static void reader_close(GrMixIo* io, In* in) {
    EnterCriticalSection(&io->lock);
    GrSoundRead* r = in->reader;
    in->reader = NULL;
    LeaveCriticalSection(&io->lock);
    gr_soundread_close(r);
}

/* Another thread wants this input gone: a read that waits gives up */
static void reader_stop(GrMixIo* io, In* in) {
    EnterCriticalSection(&io->lock);
    gr_soundread_stop(in->reader);
    LeaveCriticalSection(&io->lock);
}

#define PIECE 4096                           /* frames read at a time */

/* Mono to GR_DSP_MAX_CH: the first channels of each frame, in place */
static void first_channels(float* x, int64_t n, int from, int to) {
    if (from == to) return;
    for (int64_t i = 0; i < n; ++i) memmove(x + i * to, x + i * from, (size_t)to * sizeof(float));
}

/* A long file, read as it plays until it is closed */
static const wchar_t* stream_run(GrMixIo* io, In* in, GrSoundInfo* si, int ch, int64_t have) {
    float* buf = (float*)malloc((size_t)PIECE * (size_t)si->channels * sizeof(float));
    if (!buf) return L"Not enough memory for this file";
    int run = 0;
    int64_t file_at = have, skip = 0;        /* the next frame the reader gives, and how many to let by first */
    bool ended = false;
    const wchar_t* why = NULL;
    while (!in->close_req && !io->quit) {
        int want;
        int64_t at, room;
        if (!gr_mix_stream_want(io->m, in->info.slot, &want, &at, &room)) break;
        if (want != run || (ended && in->loop)) {
            /* Cued again (its first frames are in memory), or round to the start */
            skip = want != run ? at : 0;
            run = want;
            ended = false;
            file_at = 0;
            reader_close(io, in);
            if (!reader_open(io, in, si, &why)) break;
        }
        if (ended || room < PIECE) { Sleep(20); continue; }
        int64_t n = gr_soundread_next(in->reader, buf, PIECE);
        if (n < 0) { if (!in->close_req) why = L"Decoding stopped partway: the file may be damaged"; break; }
        if (n == 0) {
            if (file_at == 0) { why = L"This file can't be read"; break; }
            ended = true;
            gr_mix_stream_end(io->m, in->info.slot, file_at);
            continue;
        }
        first_channels(buf, n, si->channels, ch);
        file_at += n;
        const int64_t drop = GR_MIN(skip, n);
        skip -= drop;
        if (n > drop) gr_mix_stream_put(io->m, in->info.slot, run, buf + drop * ch, n - drop);
    }
    free(buf);
    return why;
}

/* A sound file, on its own thread: one that ends within its first seconds is held whole, a longer one
   keeps those and is read on as it plays */
static DWORD WINAPI file_main(LPVOID arg) {
    In* in = (In*)arg;
    GrMixIo* io = in->io;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    const wchar_t* why = NULL;
    GrSoundInfo si;
    float* frames = NULL;
    GrSoundRead* r = reader_open(io, in, &si, &why);
    if (r) {
        const int ch = GR_MIN(si.channels, GR_DSP_MAX_CH);
        const int64_t head = (int64_t)(si.rate * 10.0);
        int64_t count = 0, n = 0;
        frames = (float*)malloc((size_t)head * (size_t)si.channels * sizeof(float));
        while (frames && count < head && !in->close_req && !io->quit && (n = gr_soundread_next(r, frames + count * ch, GR_MIN(head - count, PIECE))) > 0) {
            first_channels(frames + count * ch, n, si.channels, ch);
            count += n;
        }
        if (!frames) why = L"Not enough memory for this file";
        else if (n < 0) why = L"Decoding stopped partway: the file may be damaged";
        else if (count == 0) why = L"No sound in this file";
        if (!why && !in->close_req && !io->quit) {
            const bool whole = n == 0;
            if (whole) reader_close(io, in);
            const int slot = whole ? gr_mix_open_clip(io->m, frames, count, ch, si.rate, in->loop)
                                   : gr_mix_open_stream(io->m, frames, count, ch, si.rate, in->loop);
            frames = NULL;                                              /* the mixer's now */
            EnterCriticalSection(&io->lock);
            in->info.slot = slot;
            in->info.channels = ch;
            in->info.rate = si.rate;
            wcsncpy(in->info.format, si.format, 63);
            in->info.format[63] = 0;
            LeaveCriticalSection(&io->lock);
            in_status(io, in, slot >= 0 ? GR_MIXIO_RUNNING : GR_MIXIO_FAILED, slot >= 0 ? NULL : L"The mixer is full");
            if (slot >= 0 && !whole) why = stream_run(io, in, &si, ch, count);
        }
    }
    free(frames);
    reader_close(io, in);
    if (why) in_status(io, in, GR_MIXIO_FAILED, why);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

static DWORD WINAPI capture_main(LPVOID arg) {
    GrMixIo* io = (GrMixIo*)arg;
    const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    set_mmcss();
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, 0x00000002, TIMER_ALL_ACCESS);
    if (!tm) tm = CreateWaitableTimerW(NULL, FALSE, NULL);
    LARGE_INTEGER due;
    due.QuadPart = -30000;
    SetWaitableTimer(tm, &due, 3, NULL, NULL, FALSE);                   /* every 3 ms */
    while (!io->quit) {
        WaitForSingleObject(tm, 20);
        for (int i = 0; i < MAX_IN; ++i) {
            In* in = &io->in[i];
            if (!in->used) continue;
            if (in->close_req) {
                if (in->loader && WaitForSingleObject(in->loader, 0) != WAIT_OBJECT_0) { reader_stop(io, in); continue; }   /* let it see the request first */
                if (in->loader) { CloseHandle(in->loader); in->loader = NULL; }
                gr_peek_close(in->peek);
                in->peek = NULL;
                if (in->info.slot >= 0) gr_mix_close(io->m, in->info.slot);
                free(in->tmp);
                EnterCriticalSection(&io->lock);
                memset(in, 0, sizeof *in);
                LeaveCriticalSection(&io->lock);
                continue;
            }
            if (in->push) continue;
            if (in->file) {
                if (!in->loader && in->info.state == GR_MIXIO_OPENING) {
                    in->io = io;
                    in->loader = CreateThread(NULL, 0, file_main, in, 0, NULL);
                    if (!in->loader) in_status(io, in, GR_MIXIO_FAILED, L"This file can't be read");
                }
                continue;
            }
            if (!in->peek) {
                if (in->info.state == GR_MIXIO_OPENING || gr_clock_ms() >= in->retry_at) { in->io = io; in_open(io, in); }
                continue;
            }
            if (gr_peek_read(in->peek, sink, in) < 0) {
                gr_peek_close(in->peek);
                in->peek = NULL;
                in->retry_at = gr_clock_ms() + RETRY_MS;
                in_status(io, in, GR_MIXIO_FAILED, L"This device was disconnected");
                continue;
            }
            /* A loopback delivers nothing while nothing plays: that is silence, and time goes on */
            if (gr_peek_is_loopback(in->peek) && in->have_last) {
                const GrTime now = gr_now();
                if (now - in->last_t > 40000000) {
                    push_silence(io, in, gr_time_to_samples(now - 10000000 - in->last_t, (uint32_t)in->info.rate));
                    in->filled = true;
                }
            }
        }
    }
    for (int i = 0; i < MAX_IN; ++i) {
        In* in = &io->in[i];
        if (in->loader) {
            while (WaitForSingleObject(in->loader, 50) == WAIT_TIMEOUT) reader_stop(io, in);
            CloseHandle(in->loader);
        }
        gr_peek_close(in->peek);
        free(in->tmp);
    }
    CloseHandle(tm);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

/* ---- Interface ----------------------------------------------------------------------------------- */

GrMixIo* gr_mixio_create(GrMixer* m) {
    if (!m || gr_mix_rate(m) != RATE) return NULL;
    GrMixIo* io = (GrMixIo*)calloc(1, sizeof *io);
    if (!io) return NULL;
    io->m = m;
    InitializeCriticalSection(&io->lock);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    io->qpc_freq = (double)f.QuadPart;
    io->monmix = gr_mix_create(RATE);
    io->monslot = io->monmix ? gr_mix_open_live(io->monmix, 2, RATE) : -1;
    io->mon_cap = 1 << 16;
    io->mon_i = (float*)malloc((size_t)io->mon_cap * 2 * sizeof(float));
    if (io->monslot >= 0) {
        GrMixMaster mp = { 0.0f, 0.0f, 0.0f, false };
        gr_mix_set_master(io->monmix, &mp);
    }
    for (int i = 0; i < MAX_IN; ++i) io->in[i].info.slot = -1;
    io->mon.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    io->out.th = CreateThread(NULL, 0, program_main, io, 0, NULL);
    if (io->monslot >= 0 && io->mon_i) io->mon.th = CreateThread(NULL, 0, monitor_main, io, 0, NULL);
    io->cap_th = CreateThread(NULL, 0, capture_main, io, 0, NULL);
    return io;
}

void gr_mixio_free(GrMixIo* io) {
    if (!io) return;
    io->quit = 1;
    SetEvent(io->mon.wake);
    HANDLE th[3] = { io->out.th, io->mon.th, io->cap_th };
    for (int i = 0; i < 3; ++i) if (th[i]) { WaitForSingleObject(th[i], INFINITE); CloseHandle(th[i]); }
    CloseHandle(io->mon.wake);
    for (int i = 0; i < MAX_IN; ++i) if (io->in[i].used && io->in[i].info.slot >= 0) gr_mix_close(io->m, io->in[i].info.slot);
    gr_mix_free(io->monmix);
    free(io->mon_i);
    DeleteCriticalSection(&io->lock);
    free(io);
}

static void set_out(GrMixIo* io, Out* o, const wchar_t* key) {
    EnterCriticalSection(&io->lock);
    const bool same = !wcscmp(o->want, key ? key : L"");
    if (!same) { wcsncpy(o->want, key ? key : L"", 199); o->want[199] = 0; }
    LeaveCriticalSection(&io->lock);
    if (same) return;
    InterlockedIncrement(&o->ver);
    InterlockedIncrement(&io->mon.ver);                                 /* the monitor minds which the programme's is */
    SetEvent(io->mon.wake);
}

void gr_mixio_set_output(GrMixIo* io, const wchar_t* key) { set_out(io, &io->out, key); }
void gr_mixio_set_monitor(GrMixIo* io, const wchar_t* key) { set_out(io, &io->mon, key); }

void gr_mixio_status(GrMixIo* io, GrMixIoStatus* s) {
    EnterCriticalSection(&io->lock);
    s->out_state = io->out.state;
    s->mon_state = io->mon.state;
    wcscpy(s->out_why, io->out.why);
    wcscpy(s->mon_why, io->mon.why);
    wcscpy(s->out_format, io->out.format);
    wcscpy(s->mon_format, io->mon.format);
    s->out_ms = io->out.ms;
    s->mon_ms = io->mon.ms;
    s->out_glitches = io->out.glitches;
    s->mon_glitches = io->mon.glitches;
    LeaveCriticalSection(&io->lock);
}

static int new_in(GrMixIo* io) {
    for (int i = 0; i < MAX_IN; ++i)
        if (!io->in[i].used) {
            In* in = &io->in[i];
            memset(in, 0, sizeof *in);
            in->info.slot = -1;
            in->info.state = GR_MIXIO_OPENING;
            in->io = io;
            return i;
        }
    return -1;
}

int gr_mixio_open_input(GrMixIo* io, GrResKind kind, const wchar_t* key, uint32_t pid) {
    EnterCriticalSection(&io->lock);
    const int i = new_in(io);
    if (i >= 0) {
        In* in = &io->in[i];
        in->kind = kind;
        wcsncpy(in->key, key ? key : L"", 519);
        in->pid = pid;
        MemoryBarrier();
        in->used = true;
    }
    LeaveCriticalSection(&io->lock);
    return i;
}

int gr_mixio_open_file(GrMixIo* io, const wchar_t* path, bool loop) {
    EnterCriticalSection(&io->lock);
    const int i = new_in(io);
    if (i >= 0) {
        In* in = &io->in[i];
        in->file = true;
        in->loop = loop;
        wcsncpy(in->key, path, 519);
        MemoryBarrier();
        in->used = true;
    }
    LeaveCriticalSection(&io->lock);
    return i;
}

int gr_mixio_open_push(GrMixIo* io, int channels, double rate, const wchar_t* format) {
    const int ch = GR_CLAMP(channels, 1, GR_DSP_MAX_CH);
    const int slot = gr_mix_open_live(io->m, ch, rate);
    if (slot < 0) return -1;
    EnterCriticalSection(&io->lock);
    const int i = new_in(io);
    if (i >= 0) {
        In* in = &io->in[i];
        in->push = true;
        in->info.state = GR_MIXIO_RUNNING;
        in->info.slot = slot;
        in->info.channels = ch;
        in->info.rate = rate;
        wcsncpy(in->info.format, format ? format : L"", 63);
        MemoryBarrier();
        in->used = true;
    }
    LeaveCriticalSection(&io->lock);
    if (i < 0) gr_mix_close(io->m, slot);
    return i;
}

void gr_mixio_push(GrMixIo* io, int id, const float* frames, int count, GrTime t) {
    if (id < 0 || id >= MAX_IN || !io->in[id].push) return;
    gr_mix_push(io->m, io->in[id].info.slot, frames, count, t);
}

void gr_mixio_close_input(GrMixIo* io, int id) {
    if (id < 0 || id >= MAX_IN) return;
    EnterCriticalSection(&io->lock);
    if (io->in[id].used) io->in[id].close_req = 1;
    LeaveCriticalSection(&io->lock);
}

bool gr_mixio_input(GrMixIo* io, int id, GrMixInInfo* out) {
    if (id < 0 || id >= MAX_IN) return false;
    EnterCriticalSection(&io->lock);
    const bool ok = io->in[id].used && !io->in[id].close_req;
    if (ok) *out = io->in[id].info;
    LeaveCriticalSection(&io->lock);
    return ok;
}
