#include "media/gr_audiopeek.h"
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
static const GUID kIidCapture      = { 0xc8adbd64, 0xe71e, 0x48a0, { 0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17 } };
static const GUID kIidDone         = { 0x41d949ab, 0x9862, 0x444a, { 0x80, 0xf6, 0xc2, 0x61, 0x33, 0x4d, 0xa5, 0xeb } };
static const GUID kIidAgile        = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };
static const GUID kIidUnknown      = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID kSubFloat        = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kSubPcm          = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

#define REL(p) do { if (p) { (p)->lpVtbl->Release(p); (p) = NULL; } } while (0)

enum { SAMPLES_F32, SAMPLES_I16, SAMPLES_I24, SAMPLES_I32 };

struct GrPeek {
    IAudioClient*        client;
    IAudioCaptureClient* cap;
    int                  samples, channels, bytes;
    double               rate;
    float*               conv;               /* converted frames, interleaved, up to GR_SCOPE_CH channels */
    size_t               conv_cap;
    int64_t              t0, pushed;         /* the clock and what was added: silence fills what didn't come */
    double               freq;
    bool                 loopback;
    wchar_t              format[64];
};

/* ---- One program's sound: process loopback, activated asynchronously ----------------------------- */

typedef struct Done { const IActivateAudioInterfaceCompletionHandlerVtbl* lpVtbl; volatile LONG ref; HANDLE ev; } Done;

static HRESULT STDMETHODCALLTYPE d_qi(IActivateAudioInterfaceCompletionHandler* h, REFIID iid, void** out) {
    if (IsEqualGUID(iid, &kIidUnknown) || IsEqualGUID(iid, &kIidDone) || IsEqualGUID(iid, &kIidAgile)) {
        *out = h;
        h->lpVtbl->AddRef(h);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE d_addref(IActivateAudioInterfaceCompletionHandler* h) { return (ULONG)InterlockedIncrement(&((Done*)h)->ref); }
static ULONG STDMETHODCALLTYPE d_release(IActivateAudioInterfaceCompletionHandler* h) {
    Done* d = (Done*)h;
    const LONG n = InterlockedDecrement(&d->ref);
    if (!n) { CloseHandle(d->ev); free(d); }
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE d_completed(IActivateAudioInterfaceCompletionHandler* h, IActivateAudioInterfaceAsyncOperation* op) {
    (void)op;
    SetEvent(((Done*)h)->ev);
    return S_OK;
}
static const IActivateAudioInterfaceCompletionHandlerVtbl kDoneVtbl = { d_qi, d_addref, d_release, d_completed };

typedef struct { DWORD target_pid; int mode; } LoopbackParams;          /* AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS */
typedef struct { int type; LoopbackParams loopback; } ActivationParams;  /* AUDIOCLIENT_ACTIVATION_PARAMS */
typedef HRESULT (WINAPI* ActivateAsyncFn)(LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);

static IAudioClient* activate_program(uint32_t pid, const wchar_t** why) {
    static ActivateAsyncFn activate;
    if (!activate) {
        HMODULE m = LoadLibraryExW(L"mmdevapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        activate = m ? (ActivateAsyncFn)(void*)GetProcAddress(m, "ActivateAudioInterfaceAsync") : NULL;
    }
    if (!activate) { *why = L"This Windows can't capture a single program"; return NULL; }
    Done* d = (Done*)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->lpVtbl = &kDoneVtbl;
    d->ref = 1;
    d->ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    ActivationParams ap = { 1 /* process loopback */, { pid, 0 /* the program and what it starts */ } };
    PROPVARIANT pv;
    memset(&pv, 0, sizeof pv);
    pv.vt = VT_BLOB;
    pv.blob.cbSize = sizeof ap;
    pv.blob.pBlobData = (BYTE*)&ap;
    IActivateAudioInterfaceAsyncOperation* op = NULL;
    IAudioClient* client = NULL;
    HRESULT hr = activate(L"VAD\\Process_Loopback", &kIidClient, &pv, (IActivateAudioInterfaceCompletionHandler*)d, &op);
    if (SUCCEEDED(hr) && WaitForSingleObject(d->ev, 3000) == WAIT_OBJECT_0) {
        HRESULT res = E_FAIL;
        IUnknown* u = NULL;
        if (SUCCEEDED(op->lpVtbl->GetActivateResult(op, &res, &u)) && SUCCEEDED(res) && u) {
            u->lpVtbl->QueryInterface(u, &kIidClient, (void**)&client);
            u->lpVtbl->Release(u);
        }
    }
    REL(op);
    d->lpVtbl->Release((IActivateAudioInterfaceCompletionHandler*)d);
    if (!client) *why = L"This program's sound can't be captured (Windows 10 20348 or later is needed)";
    return client;
}

/* ---- Opening ------------------------------------------------------------------------------------- */

static bool read_format(GrPeek* p, const WAVEFORMATEX* wf) {
    const GUID* sub = wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? &((const WAVEFORMATEXTENSIBLE*)wf)->SubFormat : NULL;
    const bool fl = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (sub && IsEqualGUID(sub, &kSubFloat));
    const bool pcm = wf->wFormatTag == WAVE_FORMAT_PCM || (sub && IsEqualGUID(sub, &kSubPcm));
    p->channels = wf->nChannels;
    p->bytes = wf->nBlockAlign;
    p->rate = wf->nSamplesPerSec;
    if (fl && wf->wBitsPerSample == 32) p->samples = SAMPLES_F32;
    else if (pcm && wf->wBitsPerSample == 16) p->samples = SAMPLES_I16;
    else if (pcm && wf->wBitsPerSample == 24) p->samples = SAMPLES_I24;
    else if (pcm && wf->wBitsPerSample == 32) p->samples = SAMPLES_I32;
    else return false;
    swprintf(p->format, 64, L"%d ch \x00B7 %g kHz \x00B7 %d-bit%ls", wf->nChannels, wf->nSamplesPerSec / 1000.0, wf->wBitsPerSample, fl ? L" float" : L"");
    return p->channels > 0;
}

GrPeek* gr_peek_open(GrResKind kind, const wchar_t* key, uint32_t pid, const wchar_t** why) {
    *why = NULL;
    GrPeek* p = (GrPeek*)calloc(1, sizeof *p);
    if (!p) return NULL;
    WAVEFORMATEX* mix = NULL;
    WAVEFORMATEX fixed;
    const WAVEFORMATEX* wf = NULL;
    HRESULT hr = E_FAIL;
    DWORD flags = 0;
    if (kind == GR_RES_APP_LOOPBACK) {
        p->client = activate_program(pid, why);
        /* Process loopback has no mix format of its own: it converts to the one asked for */
        memset(&fixed, 0, sizeof fixed);
        fixed.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        fixed.nChannels = 2;
        fixed.nSamplesPerSec = 48000;
        fixed.wBitsPerSample = 32;
        fixed.nBlockAlign = 8;
        fixed.nAvgBytesPerSec = 48000 * 8;
        wf = &fixed;
        flags = AUDCLNT_STREAMFLAGS_LOOPBACK;
        hr = p->client ? S_OK : E_FAIL;
    } else {
        IMMDeviceEnumerator* en = NULL;
        IMMDevice* d = NULL;
        if (!wcsncmp(key, L"loopback:", 9)) key += 9;
        if (SUCCEEDED(CoCreateInstance(&kClsidEnumerator, NULL, CLSCTX_ALL, &kIidEnumerator, (void**)&en))) en->lpVtbl->GetDevice(en, key, &d);
        REL(en);
        if (!d) { *why = L"This device is gone"; free(p); return NULL; }
        hr = d->lpVtbl->Activate(d, &kIidClient, CLSCTX_ALL, NULL, (void**)&p->client);
        d->lpVtbl->Release(d);
        if (SUCCEEDED(hr)) hr = p->client->lpVtbl->GetMixFormat(p->client, &mix);
        wf = mix;
        if (kind != GR_RES_AUDIO_IN) flags = AUDCLNT_STREAMFLAGS_LOOPBACK;    /* what the device plays */
    }
    p->loopback = flags == AUDCLNT_STREAMFLAGS_LOOPBACK;
    if (SUCCEEDED(hr) && !read_format(p, wf)) hr = E_FAIL;
    /* Shared, a fifth of a second of room: read every 10 ms or so */
    if (SUCCEEDED(hr)) hr = p->client->lpVtbl->Initialize(p->client, AUDCLNT_SHAREMODE_SHARED, flags, 2000000, 0, wf, NULL);
    if (SUCCEEDED(hr)) hr = p->client->lpVtbl->GetService(p->client, &kIidCapture, (void**)&p->cap);
    if (SUCCEEDED(hr)) hr = p->client->lpVtbl->Start(p->client);
    if (mix) CoTaskMemFree(mix);
    if (FAILED(hr)) {
        if (!*why) *why = hr == E_ACCESSDENIED ? L"Windows' privacy settings don't let apps use this microphone" :
                          hr == AUDCLNT_E_DEVICE_IN_USE ? L"Another program has this device to itself" : L"This device can't be opened";
        gr_peek_close(p);
        return NULL;
    }
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    p->freq = (double)f.QuadPart;
    p->t0 = t.QuadPart;
    return p;
}

int    gr_peek_channels(const GrPeek* p) { return p->channels < GR_SCOPE_CH ? p->channels : GR_SCOPE_CH; }
double gr_peek_rate(const GrPeek* p) { return p->rate; }

static void convert(GrPeek* p, const BYTE* data, UINT32 frames, float* out) {
    const int n = gr_peek_channels(p);
    for (UINT32 f = 0; f < frames; ++f) {
        const BYTE* s = data + (size_t)f * (size_t)p->bytes;
        float* o = out + (size_t)f * (size_t)n;
        switch (p->samples) {
            case SAMPLES_F32: memcpy(o, s, (size_t)n * 4u); break;
            case SAMPLES_I16: for (int c = 0; c < n; ++c) { int16_t x; memcpy(&x, s + c * 2, 2); o[c] = (float)x * (1.0f / 32768.0f); } break;
            case SAMPLES_I24: for (int c = 0; c < n; ++c) o[c] = (float)(int32_t)((uint32_t)s[c * 3] << 8 | (uint32_t)s[c * 3 + 1] << 16 | (uint32_t)s[c * 3 + 2] << 24) * (1.0f / 2147483648.0f); break;
            default:          for (int c = 0; c < n; ++c) { int32_t x; memcpy(&x, s + c * 4, 4); o[c] = (float)x * (1.0f / 2147483648.0f); } break;
        }
    }
}

int gr_peek_pump(GrPeek* p, GrScope* s) {
    const int n = gr_peek_channels(p);
    int added = 0;
    for (;;) {
        BYTE* data = NULL;
        UINT32 frames = 0;
        DWORD flags = 0;
        const HRESULT hr = p->cap->lpVtbl->GetBuffer(p->cap, &data, &frames, &flags, NULL, NULL);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
        if (FAILED(hr)) return -1;
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) gr_scope_push(s, NULL, frames);
        else {
            if (p->conv_cap < (size_t)frames * (size_t)n) {
                float* c = (float*)realloc(p->conv, (size_t)frames * (size_t)n * sizeof(float));
                if (!c) { p->cap->lpVtbl->ReleaseBuffer(p->cap, frames); return -1; }
                p->conv = c;
                p->conv_cap = (size_t)frames * (size_t)n;
            }
            convert(p, data, frames, p->conv);
            gr_scope_push(s, p->conv, frames);
        }
        p->cap->lpVtbl->ReleaseBuffer(p->cap, frames);
        p->pushed += frames;
        added += (int)frames;
    }
    /* Loopbacks deliver nothing while nothing plays: time goes on as silence. A device whose clock runs
       ahead of this one moves the start instead, so the two never drift apart. */
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    const double due = (double)(t.QuadPart - p->t0) / p->freq * p->rate;
    if (due - (double)p->pushed > p->rate * 0.1) {
        const int64_t gap = (int64_t)(due - (double)p->pushed - p->rate * 0.02);
        gr_scope_push(s, NULL, gap);
        p->pushed += gap;
        added += (int)gap;
    } else if ((double)p->pushed - due > p->rate * 0.25) {
        p->t0 = t.QuadPart - (int64_t)((double)p->pushed / p->rate * p->freq);
    }
    return added;
}

int gr_peek_read(GrPeek* p, GrPeekSink sink, void* ctx) {
    const int n = gr_peek_channels(p);
    int added = 0;
    for (;;) {
        BYTE* data = NULL;
        UINT32 frames = 0;
        DWORD flags = 0;
        UINT64 pos = 0, qpc = 0;
        const HRESULT hr = p->cap->lpVtbl->GetBuffer(p->cap, &data, &frames, &flags, &pos, &qpc);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
        if (FAILED(hr)) return -1;
        const bool gap = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) sink(ctx, NULL, (int)frames, (uint64_t)qpc, gap);
        else {
            if (p->conv_cap < (size_t)frames * (size_t)n) {
                float* c = (float*)realloc(p->conv, (size_t)frames * (size_t)n * sizeof(float));
                if (!c) { p->cap->lpVtbl->ReleaseBuffer(p->cap, frames); return -1; }
                p->conv = c;
                p->conv_cap = (size_t)frames * (size_t)n;
            }
            convert(p, data, frames, p->conv);
            sink(ctx, p->conv, (int)frames, (uint64_t)qpc, gap);
        }
        p->cap->lpVtbl->ReleaseBuffer(p->cap, frames);
        added += (int)frames;
    }
    return added;
}

bool gr_peek_is_loopback(const GrPeek* p) { return p->loopback; }

void gr_peek_close(GrPeek* p) {
    if (!p) return;
    if (p->client) p->client->lpVtbl->Stop(p->client);
    REL(p->cap);
    REL(p->client);
    free(p->conv);
    free(p);
}

const wchar_t* gr_peek_format(const GrPeek* p) { return p->format; }
