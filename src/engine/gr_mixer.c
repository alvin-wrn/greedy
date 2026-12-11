#include "engine/gr_mixer.h"
#include "dsp/gr_asrc.h"
#include "dsp/gr_dsp.h"
#include "dsp/gr_limiter.h"
#include "base/gr_clock.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define ASRC_TAPS   64              /* -105 dB in the middle of the band, -99 dB at 19 kHz, 0.27% of a core per stereo input */
#define ALIGN_MAX   4096            /* the most a channel is held to line up with the slowest (a compressor's look-ahead) */
#define STEER_MAX   0.003           /* 3000 ppm: further off than any card */
#define KP_LOCK     0.3             /* the queue's pull before the card's rate is known: 1 ms off, 300 ppm */
#define KP_HOLD     0.1             /* and after: 1 ms off, 100 ppm, a sixth of a cent (the rate itself comes from the timestamps) */
#define CREW_MAX    8               /* worker threads beside the clock thread: channels are shared out among them */
#define PER_HAND    4               /* a worker is called in for every this many channels */
#define LATE_SHARE  0.6             /* a worker not back after this much of the block's length is left behind */
#define LATE_MIN    1.0             /* ms: but never sooner than this */
#define SNAPS       32              /* a snapshot every half second: the rates are measured over up to 16 s */

enum { SLOT_FREE, SLOT_ACTIVE, SLOT_CLOSING, SLOT_DEAD };
enum { KIND_LIVE, KIND_CLIP, KIND_STREAM };

typedef struct Chan {
    volatile LONG  slot_state;
    int            kind, ch;
    double         rate;
    /* Settings from the interface, taken whole at the next block */
    GrMixChParams  p;
    volatile LONG  ver;
    LONG           seen;
    GrMixChParams  on;
    /* A live input's queue: interleaved, a power of two of frames */
    float*         q;
    int64_t        qcap;            /* frames */
    volatile LONG64 w, r;           /* frames written (the capture thread) and read (the clock thread) */
    volatile LONG  burst;           /* the largest push seen: what the queue must hold beyond a block */
    volatile LONG  seq;             /* odd while the capture thread writes w and wt */
    volatile GrTime wt;             /* when the newest frame written was caught */
    double         fill_s;          /* the steering's smoothed fill */
    struct { int64_t w, out; GrTime wt, now; } snap[SNAPS];   /* the card's frames and the mixer's, and when */
    int            snap_head, snap_n;
    int64_t        outn;            /* frames this channel has given the mixer */
    double         freq;            /* the card's rate against the mixer's, measured: ratio / nominal - 1 */
    bool           have_freq;
    double         corr;            /* the ratio's correction for the next block (never changed between asking and taking) */
    /* A clip */
    float*         clip;
    int64_t        clip_len, clip_pos;
    bool           loop;
    volatile LONG  play, restart;
    /* A clip read as it plays: the clip above is its first frames, the ring the rest */
    float*         ring;
    int64_t        ring_cap;        /* frames, a power of two */
    volatile LONG64 spos;           /* the next frame it plays (the clock thread) */
    volatile LONG64 sw;             /* frames read so far, from the start of the run */
    volatile LONG  run, ring_run;   /* the run playing, and the one the ring holds */
    volatile LONG64 total;          /* the file's length, once its end was seen */
    /* The way through */
    GrAsrc*        asrc;
    GrStrip*       strip;
    float*         inb[GR_DSP_MAX_CH];    /* inputs for one block, planar */
    int            inb_cap;
    float*         buf[GR_DSP_MAX_CH];    /* one block at the mixer's rate */
    float*         dly[GR_DSP_MAX_CH];    /* the lining-up delay */
    int            dpos, dlen;
    float          ml[GR_DSP_MAX_CH], mr[GR_DSP_MAX_CH];    /* to the programme, as reached at the end of the last block */
    float          pl[GR_DSP_MAX_CH], pr[GR_DSP_MAX_CH];    /* panned at unity: the solo feed */
    /* What it reports */
    volatile int   state;
    volatile float pre, post_l, post_r;
    volatile LONG  underruns, overruns;
    volatile float queue_ms, ppm;
} Chan;

struct GrMixer {
    double      rate;
    CRITICAL_SECTION lock;          /* between the threads that open, set and read (never the clock thread) */
    Chan*       ch[GR_MIX_MAX];
    GrMixMaster mp;
    volatile LONG mver;
    LONG        mseen;
    float       mgain;              /* the master gain reached */
    float       mon_gain;
    GrLimiter*  lim;
    GrMeter*    loud;
    volatile LONG loud_reset;
    float*      sum[2], *pfl[2], *tmp[2];
    volatile float prog_pk[2], mon_pk[2];
    volatile int pfl_on;
    volatile int latency;
    volatile LONG64 frames;
    double      busy_ms, span_ms;   /* processing time over the last second, and the time processed */
    volatile float load;
    /* The crew: each block, the channels are taken one by one by whoever is free (the clock thread too),
       each hand summing into its own buses; the clock thread adds those up in a fixed order.
       A worker that isn't back by the block's deadline is left behind: the block goes out without what it
       had taken, and neither it nor the channel it still holds is touched until it lets go. So the ticket
       carries the block's number (a late worker can't take from the next one), each worker has its own
       copy of the block's terms, and says what it holds before taking it. */
    int         crew_n;
    HANDLE      crew_th[CREW_MAX], crew_go[CREW_MAX], crew_done, crew_timer;
    volatile LONG crew_quit;
    volatile LONG64 ticket;         /* the block's number (high 32 bits) and the next channel to take */
    uint32_t    block_no;
    Chan*       job[GR_MIX_MAX];
    struct Hand { volatile LONG busy, took; Chan* volatile holds; uint32_t no; int n, jobs, lat; bool pfl; GrTime now; } hand[CREW_MAX + 1];
    float*      hsum[CREW_MAX + 1][2], *hpfl[CREW_MAX + 1][2];
    volatile LONG late;             /* blocks that went out without a worker's share */
    volatile LONG stall_ms;         /* tests: the next worker to take a channel sleeps this long */
    volatile LONG top;              /* slots past this one were never used */
};

static void chan_block(GrMixer* m, Chan* c, int n, int lat_max, bool pfl, float* const* sum, float* const* pf, GrTime now);

/* The next channel of block `no`, NULL when none is left or the block is closed */
static Chan* take(GrMixer* m, struct Hand* d) {
    for (;;) {
        const LONG64 k = InterlockedCompareExchange64(&m->ticket, 0, 0);
        const uint32_t i = (uint32_t)k;
        if ((uint32_t)((uint64_t)k >> 32) != d->no || i >= (uint32_t)d->jobs) break;
        Chan* c = m->job[i];
        InterlockedExchangePointer((void* volatile*)&d->holds, c);
        if (InterlockedCompareExchange64(&m->ticket, k + 1, k) == k) return c;
    }
    InterlockedExchangePointer((void* volatile*)&d->holds, NULL);
    return NULL;
}

/* One hand's share of the block: its buses cleared, then channels until none is left */
static void hand(GrMixer* m, int h) {
    struct Hand* d = &m->hand[h];
    const int n = d->n;
    for (int c = 0; c < 2; ++c) { memset(m->hsum[h][c], 0, (size_t)n * sizeof(float)); memset(m->hpfl[h][c], 0, (size_t)n * sizeof(float)); }
    Chan* ch;
    while ((ch = take(m, d)) != NULL) {
        InterlockedExchange(&d->took, 1);
        if (h && m->stall_ms) { const LONG ms = InterlockedExchange(&m->stall_ms, 0); if (ms) Sleep((DWORD)ms); }
        chan_block(m, ch, n, d->lat, d->pfl, m->hsum[h], m->hpfl[h], d->now);
    }
}

/* A channel a worker left behind still holds */
static bool held(const GrMixer* m, const Chan* c) {
    for (int h = 1; h <= m->crew_n; ++h) if (m->hand[h].busy && m->hand[h].holds == c) return true;
    return false;
}

typedef struct { GrMixer* m; int h; } CrewArg;

static DWORD WINAPI crew_main(LPVOID arg) {
    GrMixer* m = ((CrewArg*)arg)->m;
    const int h = ((CrewArg*)arg)->h;
    free(arg);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    gr_dsp_flush_begin();
    for (;;) {
        WaitForSingleObject(m->crew_go[h - 1], INFINITE);
        if (m->crew_quit) break;
        hand(m, h);
        InterlockedExchange(&m->hand[h].busy, 0);
        SetEvent(m->crew_done);
    }
    return 0;
}
GrMixer* gr_mix_create(double rate) {
    if (rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrMixer* m = (GrMixer*)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->rate = rate;
    InitializeCriticalSection(&m->lock);
    m->lim = gr_lim_create(rate, 2, 1.5f);
    m->loud = gr_meter_create(rate, 2);
    bool ok = m->lim && m->loud;
    for (int c = 0; c < 2 && ok; ++c) {
        ok = (m->sum[c] = (float*)calloc(GR_MIX_BLOCK, sizeof(float))) && (m->pfl[c] = (float*)calloc(GR_MIX_BLOCK, sizeof(float))) &&
             (m->tmp[c] = (float*)calloc(GR_MIX_BLOCK, sizeof(float)));
    }
    if (!ok) { gr_mix_free(m); return NULL; }
    m->mp = (GrMixMaster){ 0.0f, -1.0f, 0.0f, false };
    m->mver = 1;
    m->mseen = 0;
    m->mgain = 1.0f;
    m->mon_gain = 1.0f;
    GrLimParams lp = { -1.0f, 50.0f };
    gr_lim_set(m->lim, &lp);
    for (int c = 0; c < 2; ++c) { m->hsum[0][c] = m->sum[c]; m->hpfl[0][c] = m->pfl[c]; }
    const int cores = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    const int want = GR_CLAMP(cores - 1, 0, CREW_MAX);
    m->crew_done = CreateEventW(NULL, FALSE, FALSE, NULL);
    m->crew_timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!m->crew_timer) m->crew_timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    for (int h = 1; h <= want && m->crew_done; ++h) {
        bool fine = true;
        for (int c = 0; c < 2; ++c)
            fine = fine && (m->hsum[h][c] = (float*)calloc(GR_MIX_BLOCK, sizeof(float))) && (m->hpfl[h][c] = (float*)calloc(GR_MIX_BLOCK, sizeof(float)));
        m->crew_go[h - 1] = fine ? CreateEventW(NULL, FALSE, FALSE, NULL) : NULL;
        CrewArg* a = m->crew_go[h - 1] ? (CrewArg*)malloc(sizeof *a) : NULL;
        if (a) { a->m = m; a->h = h; }
        m->crew_th[h - 1] = a ? CreateThread(NULL, 0, crew_main, a, 0, NULL) : NULL;
        if (!m->crew_th[h - 1]) {
            free(a);
            if (m->crew_go[h - 1]) CloseHandle(m->crew_go[h - 1]);
            m->crew_go[h - 1] = NULL;
            break;
        }
        m->crew_n = h;
    }
    return m;
}

static void chan_free(Chan* c) {
    if (!c) return;
    gr_asrc_free(c->asrc);
    gr_strip_free(c->strip);
    for (int k = 0; k < GR_DSP_MAX_CH; ++k) { free(c->inb[k]); free(c->buf[k]); free(c->dly[k]); }
    free(c->q);
    free(c->clip);
    free(c->ring);
    free(c);
}

void gr_mix_free(GrMixer* m) {
    if (!m) return;
    m->crew_quit = 1;
    for (int h = 0; h < m->crew_n; ++h) SetEvent(m->crew_go[h]);
    /* A worker that never comes back keeps what it may still touch: leaving it is safer than freeing under it */
    if (m->crew_n && WaitForMultipleObjects((DWORD)m->crew_n, m->crew_th, TRUE, 5000) == WAIT_TIMEOUT) return;
    for (int h = 0; h < m->crew_n; ++h) { CloseHandle(m->crew_th[h]); CloseHandle(m->crew_go[h]); }
    if (m->crew_timer) CloseHandle(m->crew_timer);
    for (int h = 1; h <= CREW_MAX; ++h) for (int c = 0; c < 2; ++c) { free(m->hsum[h][c]); free(m->hpfl[h][c]); }
    if (m->crew_done) CloseHandle(m->crew_done);
    for (int i = 0; i < GR_MIX_MAX; ++i) chan_free(m->ch[i]);
    DeleteCriticalSection(&m->lock);
    gr_lim_free(m->lim);
    gr_meter_free(m->loud);
    for (int c = 0; c < 2; ++c) { free(m->sum[c]); free(m->pfl[c]); free(m->tmp[c]); }
    free(m);
}

double gr_mix_rate(const GrMixer* m) { return m->rate; }

/* ---- Interface thread ---------------------------------------------------------------------------- */

/* Channels the clock thread has let go of are freed here, on the interface thread */
static void collect(GrMixer* m) {
    for (int i = 0; i < GR_MIX_MAX; ++i)
        if (m->ch[i] && m->ch[i]->slot_state == SLOT_DEAD) { chan_free(m->ch[i]); m->ch[i] = NULL; }
}

static Chan* chan_new(GrMixer* m, int channels, double rate) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    Chan* c = (Chan*)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->ch = channels;
    c->rate = rate;
    c->asrc = gr_asrc_create(rate, m->rate, channels, ASRC_TAPS);
    c->strip = gr_strip_create(m->rate, channels);
    c->inb_cap = (int)ceil(GR_MIX_BLOCK * (rate / m->rate) * (1.0 + 2.0 * STEER_MAX)) + 4;
    bool ok = c->asrc && c->strip;
    for (int k = 0; k < channels && ok; ++k)
        ok = (c->inb[k] = (float*)calloc((size_t)c->inb_cap, sizeof(float))) && (c->buf[k] = (float*)calloc(GR_MIX_BLOCK, sizeof(float))) &&
             (c->dly[k] = (float*)calloc(ALIGN_MAX, sizeof(float)));
    if (!ok) { chan_free(c); return NULL; }
    c->p = (GrMixChParams){ 0.0f, 0.0f, false, false, 1.0f };
    c->ver = 1;
    c->seen = 0;
    c->pre = c->post_l = c->post_r = 0.0f;
    GrStripParams sp;
    gr_strip_defaults(&sp);
    gr_strip_set(c->strip, &sp);
    return c;
}

static int place(GrMixer* m, Chan* c) {
    for (int i = 0; i < GR_MIX_MAX; ++i)
        if (!m->ch[i]) { m->ch[i] = c; if (i >= m->top) m->top = i + 1; MemoryBarrier(); c->slot_state = SLOT_ACTIVE; return i; }
    chan_free(c);
    return -1;
}

int gr_mix_open_live(GrMixer* m, int channels, double rate) {
    EnterCriticalSection(&m->lock);
    collect(m);
    Chan* c = chan_new(m, channels, rate);
    if (!c) { LeaveCriticalSection(&m->lock); return -1; }
    c->kind = KIND_LIVE;
    int64_t cap = 1;
    while (cap < (int64_t)(rate * 1.5)) cap <<= 1;                  /* a second and a half of room */
    c->qcap = cap;
    c->q = (float*)calloc((size_t)(cap * channels), sizeof(float));
    if (!c->q) { chan_free(c); LeaveCriticalSection(&m->lock); return -1; }
    c->state = GR_MIX_PRIMING;
    const int s = place(m, c);
    LeaveCriticalSection(&m->lock);
    return s;
}

int gr_mix_open_clip(GrMixer* m, float* frames, int64_t count, int channels, double rate, bool loop) {
    EnterCriticalSection(&m->lock);
    collect(m);
    Chan* c = chan_new(m, channels, rate);
    if (!c) { free(frames); LeaveCriticalSection(&m->lock); return -1; }
    c->kind = KIND_CLIP;
    c->clip = frames;
    c->clip_len = count;
    c->loop = loop;
    c->state = GR_MIX_IDLE;
    const int s = place(m, c);
    LeaveCriticalSection(&m->lock);
    return s;
}

#define RING_FRAMES (1 << 18)         /* 5.5 s at 48 kHz: longer than a busy disk keeps anyone waiting */

int gr_mix_open_stream(GrMixer* m, float* head, int64_t head_n, int channels, double rate, bool loop) {
    EnterCriticalSection(&m->lock);
    collect(m);
    Chan* c = chan_new(m, channels, rate);
    if (c) c->ring = (float*)malloc((size_t)RING_FRAMES * (size_t)channels * sizeof(float));
    if (!c || !c->ring) { if (c) chan_free(c); free(head); LeaveCriticalSection(&m->lock); return -1; }
    c->kind = KIND_STREAM;
    c->clip = head;
    c->clip_len = head_n;
    c->ring_cap = RING_FRAMES;
    c->sw = head_n;
    c->loop = loop;
    c->state = GR_MIX_IDLE;
    const int s = place(m, c);
    LeaveCriticalSection(&m->lock);
    return s;
}

static Chan* stream_of(GrMixer* m, int slot) {
    if (slot < 0 || slot >= GR_MIX_MAX) return NULL;
    Chan* c = m->ch[slot];
    return c && c->kind == KIND_STREAM && c->slot_state == SLOT_ACTIVE ? c : NULL;
}

bool gr_mix_stream_want(GrMixer* m, int slot, int* run, int64_t* at, int64_t* room) {
    Chan* c = stream_of(m, slot);
    if (!c) return false;
    *run = (int)c->run;
    if (c->ring_run != *run) { c->sw = c->clip_len; MemoryBarrier(); InterlockedExchange(&c->ring_run, *run); }   /* only this thread fills it */
    *at = c->sw;
    *room = c->ring_cap - (c->sw - GR_MAX(c->spos, c->clip_len)) - 64;
    return true;
}

void gr_mix_stream_put(GrMixer* m, int slot, int run, const float* frames, int64_t n) {
    Chan* c = stream_of(m, slot);
    if (!c || c->run != run || c->ring_run != run) return;          /* cued again meanwhile: that was the old run */
    const int64_t mask = c->ring_cap - 1;
    for (int64_t i = 0; i < n;) {
        const int64_t at = (c->sw + i) & mask, k = GR_MIN(n - i, c->ring_cap - at);
        memcpy(c->ring + at * c->ch, frames + i * c->ch, (size_t)k * (size_t)c->ch * sizeof(float));
        i += k;
    }
    MemoryBarrier();
    c->sw += n;
}

void gr_mix_stream_end(GrMixer* m, int slot, int64_t total) {
    Chan* c = stream_of(m, slot);
    if (c) InterlockedExchange64(&c->total, total);
}

void gr_mix_close(GrMixer* m, int slot) {
    if (slot < 0 || slot >= GR_MIX_MAX) return;
    EnterCriticalSection(&m->lock);
    if (m->ch[slot]) InterlockedCompareExchange(&m->ch[slot]->slot_state, SLOT_CLOSING, SLOT_ACTIVE);
    collect(m);
    LeaveCriticalSection(&m->lock);
}

static Chan* live_slot(GrMixer* m, int slot) {
    if (slot < 0 || slot >= GR_MIX_MAX) return NULL;
    Chan* c = m->ch[slot];
    return c && c->slot_state == SLOT_ACTIVE ? c : NULL;
}

void gr_mix_set(GrMixer* m, int slot, const GrMixChParams* p) {
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    if (c) { c->p = *p; InterlockedIncrement(&c->ver); }
    LeaveCriticalSection(&m->lock);
}

void gr_mix_set_fx(GrMixer* m, int slot, const GrStripParams* p) {
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    if (c) gr_strip_set(c->strip, p);
    LeaveCriticalSection(&m->lock);
}

void gr_mix_learn(GrMixer* m, int slot, float seconds) {
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    if (c) gr_strip_learn(c->strip, seconds);
    LeaveCriticalSection(&m->lock);
}

GrStrip* gr_mix_strip(GrMixer* m, int slot) {
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    LeaveCriticalSection(&m->lock);
    return c ? c->strip : NULL;
}

void gr_mix_clip_play(GrMixer* m, int slot, bool play, bool from_start) {
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    if (c && c->kind != KIND_LIVE) {
        if (from_start) InterlockedExchange(&c->restart, 1);
        InterlockedExchange(&c->play, play ? 1 : 0);
    }
    LeaveCriticalSection(&m->lock);
}

bool gr_mix_clip_at(GrMixer* m, int slot, double* pos, double* len) {
    *pos = *len = 0.0;
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    bool on = false;
    if (c && c->kind != KIND_LIVE) {
        const int64_t total = c->kind == KIND_CLIP ? c->clip_len : c->total;
        const int64_t p = c->kind == KIND_CLIP ? c->clip_pos : c->spos;
        *pos = c->restart ? 0.0 : (double)(total > 0 && c->loop ? p % total : p) / c->rate;
        *len = (double)total / c->rate;
        on = c->play != 0;
    }
    LeaveCriticalSection(&m->lock);
    return on;
}

void gr_mix_set_master(GrMixer* m, const GrMixMaster* p) { m->mp = *p; InterlockedIncrement(&m->mver); }

/* ---- Capture thread -------------------------------------------------------------------------------- */

void gr_mix_push(GrMixer* m, int slot, const float* frames, int count, GrTime t) {
    if (slot < 0 || slot >= GR_MIX_MAX || count <= 0) return;
    Chan* c = m->ch[slot];
    if (!c || c->kind != KIND_LIVE || c->slot_state != SLOT_ACTIVE) return;
    const int64_t w = c->w, r = c->r;
    if (w + count - r > c->qcap) { InterlockedIncrement(&c->overruns); return; }   /* nobody is taking: drop the newest */
    const int ch = c->ch;
    const int64_t mask = c->qcap - 1;
    for (int i = 0; i < count; ++i) {
        float* d = c->q + ((w + i) & mask) * ch;
        if (frames) memcpy(d, frames + (size_t)i * (size_t)ch, (size_t)ch * sizeof(float));
        else memset(d, 0, (size_t)ch * sizeof(float));
    }
    if (count > c->burst) InterlockedExchange(&c->burst, count);
    InterlockedIncrement(&c->seq);
    c->w = w + count;
    c->wt = t;
    InterlockedIncrement(&c->seq);
}

/* ---- Clock thread --------------------------------------------------------------------------------- */

/* Gains to the left and right of the programme for each of its channels, at unity: pan or balance, or a
   downmix of more channels (WAVE order: FL FR FC LFE BL BR SL SR; the LFE is left out) */
static void pan_matrix(int ch, float pan, float* l, float* r) {
    pan = GR_CLAMP(pan, -1.0f, 1.0f);
    if (ch == 1) {
        const float a = (pan + 1.0f) * 0.25f * 3.14159265f;            /* constant power: -3 dB each in the middle */
        l[0] = cosf(a);
        r[0] = sinf(a);
        return;
    }
    const float bl = pan > 0.0f ? cosf(pan * 1.5707963f) : 1.0f, br = pan < 0.0f ? cosf(-pan * 1.5707963f) : 1.0f;
    for (int k = 0; k < ch; ++k) { l[k] = 0.0f; r[k] = 0.0f; }
    l[0] = bl;
    r[1] = br;
    const float h = 0.70710678f;
    if (ch == 4) { l[2] = h * bl; r[3] = h * br; return; }                       /* quad: FL FR BL BR */
    if (ch >= 3) { l[2] = h * bl; r[2] = h * br; }                               /* the centre */
    if (ch >= 5) {
        /* 5.0 (FL FR FC BL BR), 5.1, 7.1 */
        const int first_back = ch == 5 ? 3 : 4;
        for (int k = first_back; k < ch; ++k) { if (((k - first_back) & 1) == 0) l[k] = h * bl; else r[k] = h * br; }
    }
}

/* The inputs of one block, from the queue (steered) or the clip; false: silence this block */
static bool take_inputs(GrMixer* m, Chan* c, int n, int* need_out, GrTime now) {
    const int ch = c->ch;
    if (c->kind == KIND_CLIP) {
        if (InterlockedExchange(&c->restart, 0)) { c->clip_pos = 0; gr_asrc_reset(c->asrc); }
        if (!c->play) { c->state = c->clip_pos >= c->clip_len && c->clip_len > 0 && !c->loop ? GR_MIX_ENDED : GR_MIX_IDLE; return false; }
        c->state = GR_MIX_RUNNING;
        const int need = gr_asrc_need(c->asrc, n);
        for (int i = 0; i < need; ++i) {
            if (c->clip_pos >= c->clip_len) {
                if (c->loop && c->clip_len > 0) c->clip_pos = 0;
                else { for (int k = 0; k < ch; ++k) c->inb[k][i] = 0.0f; continue; }
            }
            const float* s = c->clip + c->clip_pos * ch;
            for (int k = 0; k < ch; ++k) c->inb[k][i] = s[k];
            c->clip_pos++;
        }
        if (c->clip_pos >= c->clip_len && !c->loop) InterlockedExchange(&c->play, 0);   /* it has played out (its tail goes on through) */
        *need_out = need;
        return true;
    }
    if (c->kind == KIND_STREAM) {
        if (InterlockedExchange(&c->restart, 0)) {
            if (c->spos > 0) { InterlockedIncrement(&c->run); c->spos = 0; }      /* its reader starts over; the head plays meanwhile */
            gr_asrc_reset(c->asrc);
        }
        const int64_t end = c->loop ? 0 : c->total;
        if (!c->play) { c->state = end && c->spos >= end ? GR_MIX_ENDED : GR_MIX_IDLE; return false; }
        c->state = GR_MIX_RUNNING;
        const int need = gr_asrc_need(c->asrc, n);
        int64_t p = c->spos;
        const int64_t sw = c->ring_run == c->run ? c->sw : c->clip_len, mask = c->ring_cap - 1;
        bool dry = false;
        for (int i = 0; i < need; ++i) {
            const float* s = p < c->clip_len ? c->clip + p * ch : p < sw && p >= sw - c->ring_cap ? c->ring + (p & mask) * ch : NULL;
            if (!s) { for (int k = 0; k < ch; ++k) c->inb[k][i] = 0.0f; dry = dry || !end || p < end; continue; }
            for (int k = 0; k < ch; ++k) c->inb[k][i] = s[k];
            p++;
        }
        c->spos = p;
        if (dry) InterlockedIncrement(&c->underruns);
        if (end && p >= end) InterlockedExchange(&c->play, 0);
        *need_out = need;
        return true;
    }
    /* A live input: how much it must hold beyond this block, from the bursts it comes in */
    const double blk = (double)n / m->rate;
    gr_asrc_correct(c->asrc, c->corr);
    const int need = gr_asrc_need(c->asrc, n);
    const int64_t target = (int64_t)(1.5 * c->burst) + (int64_t)(c->rate * 0.004) + need;
    /* What has been written and when the newest was caught, read together */
    int64_t w;
    GrTime wt;
    for (;;) {
        const LONG s0 = c->seq;
        MemoryBarrier();
        w = c->w;
        wt = c->wt;
        MemoryBarrier();
        if (!(s0 & 1) && s0 == c->seq) break;
        YieldProcessor();
    }
    int64_t r = c->r;
    int64_t fill = w - r;
    if (c->state == GR_MIX_PRIMING) {
        if (fill < target + need) { c->queue_ms = (float)(fill / c->rate * 1000.0); return false; }
        r = w - (target + need);                                        /* start from the target: the newest, not the oldest */
        c->fill_s = (double)target;
        c->state = GR_MIX_RUNNING;
        fill = w - r;
    }
    if (fill < need) {                                                  /* ran dry: silence, and prime again */
        InterlockedIncrement(&c->underruns);
        c->state = GR_MIX_PRIMING;
        c->r = r;
        return false;
    }
    if (fill > c->qcap - 2 * (int64_t)c->inb_cap) {                     /* far too full: back to the target */
        InterlockedIncrement(&c->overruns);
        r = w - (target + need);
        fill = target + need;
        c->snap_n = 0;                                                  /* frames went missing: measure afresh */
    }
    const int64_t mask = c->qcap - 1;
    for (int i = 0; i < need; ++i) {
        const float* s = c->q + ((r + i) & mask) * ch;
        for (int k = 0; k < ch; ++k) c->inb[k][i] = s[k];
    }
    r += need;
    MemoryBarrier();
    c->r = r;
    /* Steering, in two parts. The rate: the card's frames against the mixer's, both over the master clock,
       measured over up to 16 s from the timestamps (a slope, so the bursts and the jitter of single blocks
       wash out). The queue: as it stands now, between pushes (what was written, plus what the card has
       caught since the newest of it, less what was taken), smoothed over a second, pulled gently to its
       target. The correction then glides over a second: the pitch never wobbles. */
    if (c->snap_n == 0 || now - c->snap[(c->snap_head + SNAPS - 1) % SNAPS].now >= (GrTime)500000000) {
        c->snap[c->snap_head].w = w;
        c->snap[c->snap_head].wt = wt;
        c->snap[c->snap_head].out = c->outn;
        c->snap[c->snap_head].now = now;
        c->snap_head = (c->snap_head + 1) % SNAPS;
        if (c->snap_n < SNAPS) c->snap_n++;
    }
    c->outn += n;
    {
        const int o = (c->snap_head + SNAPS - c->snap_n) % SNAPS;
        const double dwt = (double)(wt - c->snap[o].wt) * 1e-9, dnow = (double)(now - c->snap[o].now) * 1e-9;
        if (dwt >= 2.0 && dnow >= 2.0) {
            const double card = (double)(w - c->snap[o].w) / dwt, mix = (double)(c->outn - n - c->snap[o].out) / dnow;
            const double f = card / mix / (c->rate / m->rate) - 1.0;
            if (fabs(f) < STEER_MAX) {
                c->freq = c->have_freq ? c->freq + (f - c->freq) * fmin(1.0, blk / 2.0) : f;
                c->have_freq = true;
            }
        }
    }
    const double after = (double)(w - r);
    const double since = GR_CLAMP((double)(now - wt) * 1e-9 * c->rate, -2.0 * c->burst, 2.0 * c->burst);
    c->fill_s += (after + since - c->fill_s) * fmin(1.0, blk / 1.0);
    const double err = (c->fill_s - (double)target) / c->rate;          /* seconds too many: after taking, the target should be left */
    const double want = c->have_freq ? c->freq + KP_HOLD * err : KP_LOCK * err;
    c->corr += (GR_CLAMP(want, -STEER_MAX, STEER_MAX) - c->corr) * fmin(1.0, blk / 1.0);
    const double corr = c->corr;
    c->ppm = (float)((c->have_freq ? c->freq : corr) * 1e6);
    c->queue_ms = (float)(after / c->rate * 1000.0);
    *need_out = need;
    return true;
}

static void chan_block(GrMixer* m, Chan* c, int n, int lat_max, bool pfl, float* const* sum, float* const* pf, GrTime now) {
    const int ch = c->ch;
    if (c->ver != c->seen) { c->seen = c->ver; c->on = c->p; }
    const GrMixChParams* p = &c->on;
    int need = 0;
    const bool have = take_inputs(m, c, n, &need, now);
    if (have) gr_asrc_process(c->asrc, (const float* const*)c->inb, c->buf, n);
    else for (int k = 0; k < ch; ++k) memset(c->buf[k], 0, (size_t)n * sizeof(float));
    /* Through the strip (it keeps running on silence, so its tails and meters settle) */
    gr_strip_process(c->strip, (const float* const*)c->buf, c->buf, n);
    /* Lined up with the slowest channel */
    const int want = GR_CLAMP(lat_max - gr_strip_latency(c->strip), 0, ALIGN_MAX - 1);
    if (want != c->dlen) { c->dlen = want; c->dpos = 0; for (int k = 0; k < ch; ++k) memset(c->dly[k], 0, ALIGN_MAX * sizeof(float)); }
    if (c->dlen > 0) {
        int pos = c->dpos;
        for (int k = 0; k < ch; ++k) {
            float* d = c->dly[k], *b = c->buf[k];
            pos = c->dpos;
            for (int i = 0; i < n; ++i) { const float x = b[i]; b[i] = d[pos]; d[pos] = x; if (++pos == c->dlen) pos = 0; }
        }
        c->dpos = pos;
    }
    float pk = 0.0f;
    for (int k = 0; k < ch; ++k) for (int i = 0; i < n; ++i) { const float a = fabsf(c->buf[k][i]); if (a > pk) pk = a; }
    if (pk > c->pre) c->pre = pk;
    /* Into the programme: the gains glide from where they were to where they go over the block */
    float nl[GR_DSP_MAX_CH], nr[GR_DSP_MAX_CH], ul[GR_DSP_MAX_CH], ur[GR_DSP_MAX_CH];
    pan_matrix(ch, p->pan, ul, ur);
    const float g = p->mute || p->fader_db <= -90.0f ? 0.0f : gr_db_to_gain(GR_MIN(p->fader_db, 12.0f)) * GR_CLAMP(p->air, 0.0f, 4.0f);
    const float inv = 1.0f / (float)n;
    for (int k = 0; k < ch; ++k) {
        nl[k] = ul[k] * g;
        nr[k] = ur[k] * g;
        const float* b = c->buf[k];
        const float dl = (nl[k] - c->ml[k]) * inv, dr = (nr[k] - c->mr[k]) * inv;
        if (dl == 0.0f && dr == 0.0f) {
            if (nl[k] != 0.0f) for (int i = 0; i < n; ++i) sum[0][i] += b[i] * nl[k];
            if (nr[k] != 0.0f) for (int i = 0; i < n; ++i) sum[1][i] += b[i] * nr[k];
        } else {
            for (int i = 0; i < n; ++i) {
                const float t = (float)(i + 1);
                sum[0][i] += b[i] * (c->ml[k] + dl * t);
                sum[1][i] += b[i] * (c->mr[k] + dr * t);
            }
        }
        c->ml[k] = nl[k];
        c->mr[k] = nr[k];
        if (pfl && p->solo) {
            const float sl = (ul[k] - c->pl[k]) * inv, sr = (ur[k] - c->pr[k]) * inv;
            for (int i = 0; i < n; ++i) { const float t = (float)(i + 1); pf[0][i] += b[i] * (c->pl[k] + sl * t); pf[1][i] += b[i] * (c->pr[k] + sr * t); }
            c->pl[k] = ul[k];
            c->pr[k] = ur[k];
        } else { c->pl[k] = 0.0f; c->pr[k] = 0.0f; }
    }
    /* Post-fader peaks: the block's peak times the gain it reached (close enough for a meter) */
    float al = 0.0f, ar = 0.0f;
    for (int k = 0; k < ch; ++k) {
        float bk = 0.0f;
        for (int i = 0; i < n; ++i) { const float a = fabsf(c->buf[k][i]); if (a > bk) bk = a; }
        al = fmaxf(al, bk * fabsf(nl[k]));
        ar = fmaxf(ar, bk * fabsf(nr[k]));
    }
    if (al > c->post_l) c->post_l = al;
    if (ar > c->post_r) c->post_r = ar;
}

static void block(GrMixer* m, float* const* prog, float* const* mon, int n, GrTime now) {
    /* Who goes, who soloes, how late the slowest is */
    const double t0 = gr_clock_ms();
    bool pfl = false;
    int lat_max = 0, jobs = 0;
    bool away = false;                                                  /* some worker is still out with an earlier block */
    for (int h = 1; h <= m->crew_n; ++h) away = away || m->hand[h].busy;
    const int top = m->top;
    for (int i = 0; i < top; ++i) {
        Chan* c = m->ch[i];
        if (!c || (away && held(m, c))) continue;
        if (c->slot_state == SLOT_CLOSING) { c->slot_state = SLOT_DEAD; continue; }
        if (c->slot_state != SLOT_ACTIVE) continue;
        if (c->p.solo) pfl = true;
        lat_max = GR_MAX(lat_max, gr_strip_latency(c->strip));
        m->job[jobs++] = c;
    }
    /* Shared out: as many hands as the channels call for */
    const uint32_t no = ++m->block_no;
    InterlockedExchange64(&m->ticket, (LONG64)((uint64_t)no << 32));
    const struct Hand terms = { 1, 0, NULL, no, n, jobs, lat_max, pfl, now };
    int called[CREW_MAX], calls = 0;
    const int helpers = GR_MIN(m->crew_n, jobs / PER_HAND);
    for (int h = 1; h <= m->crew_n && calls < helpers; ++h) {
        if (m->hand[h].busy) continue;
        m->hand[h] = terms;
        MemoryBarrier();
        called[calls++] = h;
        SetEvent(m->crew_go[h - 1]);
    }
    m->hand[0] = terms;
    hand(m, 0);
    if (calls > 0) {
        /* Waited for, but not past the block's deadline */
        const double limit = fmax(LATE_MIN, (double)n / m->rate * 1000.0 * LATE_SHARE);
        for (;;) {
            int out = 0;
            for (int k = 0; k < calls; ++k) out += m->hand[called[k]].busy != 0;
            if (!out) break;
            const double left = limit - (gr_clock_ms() - t0);
            if (left <= 0.0) break;
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)(left * 10000.0) - 1;
            SetWaitableTimer(m->crew_timer, &due, 0, NULL, NULL, FALSE);
            const HANDLE w[2] = { m->crew_done, m->crew_timer };
            WaitForMultipleObjects(2, w, FALSE, 1000);
        }
        InterlockedExchange64(&m->ticket, (LONG64)(((uint64_t)no << 32) | 0x7FFFFFFFu));   /* closed: nothing more is taken from it */
        MemoryBarrier();
        bool missed = false;
        for (int k = 0; k < calls; ++k) {
            const int h = called[k];
            if (m->hand[h].busy) { missed = missed || m->hand[h].took || m->hand[h].holds; continue; }
            for (int c = 0; c < 2; ++c) {
                float* s = m->sum[c], *p = m->pfl[c];
                const float* hs = m->hsum[h][c], *hp = m->hpfl[h][c];
                for (int i = 0; i < n; ++i) { s[i] += hs[i]; p[i] += hp[i]; }
            }
        }
        if (missed) InterlockedIncrement(&m->late);
    }    /* The programme: master gain, gliding, then the safety limiter */
    if (m->mver != m->mseen) {
        m->mseen = m->mver;
        GrLimParams lp = { GR_CLAMP(m->mp.ceiling_dbtp, -20.0f, 0.0f), 50.0f };
        gr_lim_set(m->lim, &lp);
    }
    const float mg = gr_db_to_gain(GR_CLAMP(m->mp.gain_db, -90.0f, 12.0f)), dg = (mg - m->mgain) / (float)n;
    for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) m->sum[c][i] *= m->mgain + dg * (float)(i + 1);
    m->mgain = mg;
    gr_lim_process(m->lim, (const float* const*)m->sum, prog, n);
    gr_meter_process(m->loud, (const float* const*)prog, n);
    /* The monitor: the soloed channels, or the programme; its level and dim, gliding */
    const float mo = gr_db_to_gain(GR_CLAMP(m->mp.mon_db, -90.0f, 12.0f) + (m->mp.mon_dim ? -20.0f : 0.0f)), dm = (mo - m->mon_gain) / (float)n;
    for (int c = 0; c < 2; ++c) {
        const float* src = pfl ? m->pfl[c] : prog[c];
        for (int i = 0; i < n; ++i) mon[c][i] = src[i] * (m->mon_gain + dm * (float)(i + 1));
    }
    m->mon_gain = mo;
    for (int c = 0; c < 2; ++c) {
        float a = 0.0f, b = 0.0f;
        for (int i = 0; i < n; ++i) { a = fmaxf(a, fabsf(prog[c][i])); b = fmaxf(b, fabsf(mon[c][i])); }
        if (a > m->prog_pk[c]) m->prog_pk[c] = a;
        if (b > m->mon_pk[c]) m->mon_pk[c] = b;
    }
    m->pfl_on = pfl;
    m->latency = (ASRC_TAPS / 2) + lat_max + gr_lim_latency(m->lim);
}

void gr_mix_process(GrMixer* m, float* const* prog, float* const* mon, int n, GrTime t) {
    const int64_t t0 = gr_clock_ticks();
    const unsigned csr = gr_dsp_flush_begin();
    if (InterlockedExchange(&m->loud_reset, 0)) gr_meter_reset(m->loud);
    for (int at = 0; at < n; at += GR_MIX_BLOCK) {
        const int k = GR_MIN(GR_MIX_BLOCK, n - at);
        float* po[2] = { prog[0] + at, prog[1] + at };
        float* mo[2] = { mon[0] + at, mon[1] + at };
        block(m, po, mo, k, t + gr_samples_to_time(at, (uint32_t)m->rate));
    }
    gr_dsp_flush_end(csr);
    m->frames += n;
    m->busy_ms += gr_clock_ticks_ms(gr_clock_ticks() - t0);
    m->span_ms += (double)n / m->rate * 1000.0;
    if (m->span_ms >= 1000.0) { m->load = (float)(m->busy_ms / m->span_ms); m->busy_ms = 0.0; m->span_ms = 0.0; }
}

/* ---- Meters ------------------------------------------------------------------------------------------ */

static float take_db(volatile float* v) { const float x = *v; *v = 0.0f; return gr_gain_to_db(x); }

void gr_mix_ch_meters(GrMixer* m, int slot, GrMixChMeters* out) {
    memset(out, 0, sizeof *out);
    out->pre_db = out->post_db[0] = out->post_db[1] = GR_DSP_FLOOR_DB;
    EnterCriticalSection(&m->lock);
    Chan* c = live_slot(m, slot);
    if (!c) { LeaveCriticalSection(&m->lock); return; }
    out->state = c->state;
    out->pre_db = take_db(&c->pre);
    out->post_db[0] = take_db(&c->post_l);
    out->post_db[1] = take_db(&c->post_r);
    gr_strip_meters(c->strip, &out->strip);
    out->underruns = (uint32_t)c->underruns;
    out->overruns = (uint32_t)c->overruns;
    out->queue_ms = c->queue_ms;
    out->ppm = c->ppm;
    if (c->kind == KIND_STREAM) {
        out->clip_pos = (double)(c->total > 0 ? c->spos % c->total : c->spos) / c->rate;
        out->clip_len = (double)c->total / c->rate;
    }
    if (c->kind == KIND_CLIP) { out->clip_pos = (double)c->clip_pos / c->rate; out->clip_len = (double)c->clip_len / c->rate; }
    LeaveCriticalSection(&m->lock);
}

void gr_mix_meters(GrMixer* m, GrMixMeters* out) {
    memset(out, 0, sizeof *out);
    for (int c = 0; c < 2; ++c) { out->prog_db[c] = take_db(&m->prog_pk[c]); out->mon_db[c] = take_db(&m->mon_pk[c]); }
    out->lim_db = gr_lim_gr_db(m->lim);
    out->pfl = m->pfl_on != 0;
    gr_meter_read(m->loud, &out->loud);
    out->latency = m->latency;
    out->frames = (uint64_t)m->frames;
    out->load = m->load;
    out->hands = m->crew_n + 1;
    out->late = (uint32_t)m->late;
}

void gr_mix_reset_loudness(GrMixer* m) { InterlockedExchange(&m->loud_reset, 1); }
uint32_t gr_mix_late(const GrMixer* m) { return (uint32_t)m->late; }
void gr_mix_test_stall(GrMixer* m, int ms) { InterlockedExchange(&m->stall_ms, ms); }
