#include "media/gr_audiofile.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Ours, so nothing depends on which import library defines them */
static const GUID kMtMajor      = { 0x48eba18e, 0xf8c9, 0x4687, { 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f } };
static const GUID kMtSubtype    = { 0xf7e34c9a, 0x42e8, 0x4714, { 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 } };
static const GUID kMtChannels   = { 0x37e48bf5, 0x645e, 0x4c5b, { 0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a } };
static const GUID kMtRate       = { 0x5faeeae7, 0x0290, 0x4c31, { 0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba } };
static const GUID kMtBits       = { 0xf2deb57f, 0x40fa, 0x4764, { 0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69 } };
static const GUID kAudio        = { 0x73647561, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kFloat        = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kPdDuration   = { 0x6c990d33, 0xbb8e, 0x477a, { 0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a } };

#define FIRST_AUDIO 0xFFFFFFFDu
#define ALL_STREAMS 0xFFFFFFFEu
#define MEDIASOURCE 0xFFFFFFFFu

typedef HRESULT (WINAPI* UrlReaderFn)(LPCWSTR, IMFAttributes*, IMFSourceReader**);

struct GrAudioFile {
    IMFSourceReader* reader;
    int              ch;
    double           rate, secs;
    float*           tmp;            /* more channels than a history keeps: the first ones */
    size_t           tmp_cap;
    wchar_t          format[96];
    IMFSample*       sm;             /* the piece handed out last */
    IMFMediaBuffer*  buf;
    bool             locked;
};

/* What the file holds, by its format tag */
static const wchar_t* codec_name(const GUID* g) {
    switch (g->Data1) {
        case 0x0001: return L"PCM";
        case 0x0003: return L"float";
        case 0x0055: return L"MP3";
        case 0x0050: return L"MPEG audio";
        case 0x1610: return L"AAC";
        case 0x1600: return L"AAC";
        case 0xF1AC: return L"FLAC";
        case 0x6C61: return L"ALAC";
        case 0x704F: return L"Opus";
        case 0x0160: case 0x0161: case 0x0162: case 0x0163: return L"WMA";
        case 0x2000: return L"AC-3";
        case 0x0092: return L"Dolby AC-3";
        default:     return NULL;
    }
}

static void let_go(GrAudioFile* f) {
    if (f->buf) { if (f->locked) f->buf->lpVtbl->Unlock(f->buf); f->buf->lpVtbl->Release(f->buf); }
    if (f->sm) f->sm->lpVtbl->Release(f->sm);
    f->buf = NULL;
    f->sm = NULL;
    f->locked = false;
}

void gr_audiofile_close(GrAudioFile* f) {
    if (!f) return;
    let_go(f);
    if (f->reader) f->reader->lpVtbl->Release(f->reader);
    free(f->tmp);
    free(f);
    MFShutdown();
}

GrAudioFile* gr_audiofile_open(const wchar_t* path, const wchar_t** why) {
    *why = NULL;
    static UrlReaderFn make_reader;
    if (!make_reader) {
        HMODULE rw = LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        make_reader = rw ? (UrlReaderFn)(void*)GetProcAddress(rw, "MFCreateSourceReaderFromURL") : NULL;
        if (!make_reader) { *why = L"Media Foundation is missing"; return NULL; }
    }
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) { *why = L"Media Foundation didn't start"; return NULL; }
    GrAudioFile* f = (GrAudioFile*)calloc(1, sizeof *f);
    if (!f) { MFShutdown(); return NULL; }
    if (FAILED(make_reader(path, NULL, &f->reader))) {
        *why = L"This file can't be read here";
        gr_audiofile_close(f);
        return NULL;
    }
    IMFSourceReader* r = f->reader;
    r->lpVtbl->SetStreamSelection(r, ALL_STREAMS, FALSE);
    if (FAILED(r->lpVtbl->SetStreamSelection(r, FIRST_AUDIO, TRUE))) {
        *why = L"No sound in this file";
        gr_audiofile_close(f);
        return NULL;
    }
    /* What it holds, for the header */
    const wchar_t* codec = NULL;
    UINT32 bits = 0;
    IMFMediaType* t = NULL;
    if (SUCCEEDED(r->lpVtbl->GetNativeMediaType(r, FIRST_AUDIO, 0, &t))) {
        GUID sub = { 0 };
        t->lpVtbl->GetGUID(t, &kMtSubtype, &sub);
        t->lpVtbl->GetUINT32(t, &kMtBits, &bits);
        codec = codec_name(&sub);
        t->lpVtbl->Release(t);
    }
    /* Float at its own rate and channels: the reader puts the decoder and a converter in between */
    HRESULT hr = MFCreateMediaType(&t);
    if (SUCCEEDED(hr)) {
        t->lpVtbl->SetGUID(t, &kMtMajor, &kAudio);
        t->lpVtbl->SetGUID(t, &kMtSubtype, &kFloat);
        hr = r->lpVtbl->SetCurrentMediaType(r, FIRST_AUDIO, NULL, t);
        t->lpVtbl->Release(t);
    }
    UINT32 ch = 0, rate = 0;
    if (SUCCEEDED(hr) && SUCCEEDED(r->lpVtbl->GetCurrentMediaType(r, FIRST_AUDIO, &t))) {
        t->lpVtbl->GetUINT32(t, &kMtChannels, &ch);
        t->lpVtbl->GetUINT32(t, &kMtRate, &rate);
        t->lpVtbl->Release(t);
    }
    if (FAILED(hr) || ch == 0 || rate == 0) {
        *why = L"This sound can't be decoded here";
        gr_audiofile_close(f);
        return NULL;
    }
    f->ch = (int)ch;
    f->rate = (double)rate;
    PROPVARIANT d;
    PropVariantInit(&d);
    if (SUCCEEDED(r->lpVtbl->GetPresentationAttribute(r, MEDIASOURCE, &kPdDuration, &d)) && d.vt == VT_UI8) f->secs = (double)d.uhVal.QuadPart / 1.0e7;
    PropVariantClear(&d);
    wchar_t kind[32] = L"";
    if (codec && (codec[0] == L'P' && codec[1] == L'C') && bits) swprintf(kind, 32, L" \x00B7 %u-bit PCM", (unsigned)bits);
    else if (codec) swprintf(kind, 32, L" \x00B7 %ls", codec);
    swprintf(f->format, 96, L"%d ch \x00B7 %g kHz%ls", f->ch, f->rate / 1000.0, kind);
    return f;
}

int            gr_audiofile_channels(const GrAudioFile* f) { return f->ch; }
double         gr_audiofile_rate(const GrAudioFile* f) { return f->rate; }
double         gr_audiofile_seconds(const GrAudioFile* f) { return f->secs; }
const wchar_t* gr_audiofile_format(const GrAudioFile* f) { return f->format; }

int64_t gr_audiofile_next(GrAudioFile* f, const float** frames) {
    *frames = NULL;
    let_go(f);
    DWORD stream = 0, flags = 0;
    LONGLONG ts = 0;
    const HRESULT hr = f->reader->lpVtbl->ReadSample(f->reader, FIRST_AUDIO, 0, &stream, &flags, &ts, &f->sm);
    if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) { let_go(f); return -1; }
    if (!f->sm) return (flags & MF_SOURCE_READERF_ENDOFSTREAM) ? 0 : 1;      /* a gap with nothing in it: go on */
    BYTE* p = NULL;
    DWORD len = 0;
    if (FAILED(f->sm->lpVtbl->ConvertToContiguousBuffer(f->sm, &f->buf))) { let_go(f); return -1; }
    if (FAILED(f->buf->lpVtbl->Lock(f->buf, &p, NULL, &len))) { let_go(f); return -1; }
    f->locked = true;
    const int64_t n = (int64_t)(len / (4u * (DWORD)f->ch));
    if (n <= 0) return 1;
    *frames = (const float*)p;
    return n;
}

int64_t gr_audiofile_read(GrAudioFile* f, GrScope* s) {
    const float* in;
    const int64_t frames = gr_audiofile_next(f, &in);
    if (frames <= 0 || !in) return frames;
    const int keep = gr_scope_channels(s);
    if (keep == f->ch) { gr_scope_push(s, in, frames); return frames; }
    /* The first channels the history keeps */
    const size_t need = (size_t)frames * (size_t)keep;
    if (need > f->tmp_cap) {
        float* n = (float*)realloc(f->tmp, need * sizeof(float));
        if (!n) return frames;
        f->tmp = n;
        f->tmp_cap = need;
    }
    for (int64_t i = 0; i < frames; ++i)
        for (int c = 0; c < keep; ++c) f->tmp[i * keep + c] = c < f->ch ? in[i * f->ch + c] : 0.0f;
    gr_scope_push(s, f->tmp, frames);
    return frames;
}
