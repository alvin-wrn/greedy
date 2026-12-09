#include "base/gr_mclock.h"
#include "base/gr_clock.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

/* The line the master follows: t = base_t + (qpc - base_q) * scale, scale = rate * 1e9 / frequency.
   Written by one thread at a time (a reference), read by any: a sequence counter, odd while it changes. */
typedef struct Line { int64_t base_q; GrTime base_t; double scale; double rate; } Line;

static volatile LONG g_seq;
static Line          g_line;
static int64_t       g_freq;
static char          g_source[32] = "performance counter";
static SRWLOCK       g_write = SRWLOCK_INIT;

void gr_mclock_init(void) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_freq = f.QuadPart;
    g_line.base_q = gr_clock_ticks();
    g_line.base_t = 0;
    g_line.rate = 1.0;
    g_line.scale = 1e9 / (double)g_freq;
}

static Line read_line(void) {
    Line l;
    for (;;) {
        const LONG s0 = InterlockedCompareExchange(&g_seq, 0, 0);
        if (s0 & 1) { YieldProcessor(); continue; }
        l = g_line;
        MemoryBarrier();
        if (InterlockedCompareExchange(&g_seq, 0, 0) == s0) return l;
    }
}

static GrTime on_line(const Line* l, int64_t q) {
    /* Whole counter seconds and the rest apart: exact for any span, no overflow */
    const int64_t d = q - l->base_q;
    const int64_t whole = d / g_freq, rest = d % g_freq;
    return l->base_t + (GrTime)((double)whole * l->rate * 1e9) + (GrTime)((double)rest * l->scale);
}

GrTime gr_mclock_at(int64_t qpc) {
    const Line l = read_line();
    return on_line(&l, qpc);
}

GrTime gr_now(void) { return gr_mclock_at(gr_clock_ticks()); }

void gr_mclock_discipline(int64_t qpc, GrTime t, double rate, const char* source) {
    if (rate <= 0.0) rate = 1.0;
    AcquireSRWLockExclusive(&g_write);
    InterlockedIncrement(&g_seq);
    MemoryBarrier();
    g_line.base_q = qpc;
    g_line.base_t = t;
    g_line.rate = rate;
    g_line.scale = rate * 1e9 / (double)g_freq;
    if (source) { strncpy(g_source, source, sizeof g_source - 1u); g_source[sizeof g_source - 1u] = 0; }
    MemoryBarrier();
    InterlockedIncrement(&g_seq);
    ReleaseSRWLockExclusive(&g_write);
}

double gr_mclock_rate(void) { return read_line().rate; }
const char* gr_mclock_source(void) { return g_source; }

/* floor(a * b / c) for a of any sign, b and c positive and small enough that (c - 1) * b fits */
static int64_t muldiv_floor(int64_t a, int64_t b, int64_t c) {
    int64_t q = a / c, r = a % c;
    if (r < 0) { r += c; q -= 1; }
    return q * b + (r * b) / c;
}

/* Times of samples and frames are rounded up: the first nanosecond inside the sample, so converting back
   (rounding down) gives the same sample at any length */
static int64_t muldiv_ceil(int64_t a, int64_t b, int64_t c) { return -muldiv_floor(-a, b, c); }

int64_t gr_time_to_samples(GrTime t, uint32_t sr) { return muldiv_floor(t, (int64_t)sr, GR_TIME_SECOND); }

GrTime gr_samples_to_time(int64_t s, uint32_t sr) { return sr ? muldiv_ceil(s, GR_TIME_SECOND, (int64_t)sr) : 0; }

int64_t gr_time_to_frames(GrTime t, GrRate r) {
    if (!r.den || !r.num) return 0;
    /* frames = t * num / (den * 1e9): seconds apart first so nothing overflows */
    int64_t sec = t / GR_TIME_SECOND, ns = t % GR_TIME_SECOND;
    if (ns < 0) { ns += GR_TIME_SECOND; sec -= 1; }
    const int64_t a = muldiv_floor(sec, (int64_t)r.num, (int64_t)r.den);
    const int64_t arem = (sec * (int64_t)r.num) - a * (int64_t)r.den;     /* 0..den-1, in frames/den */
    /* the rest: (arem / den) + ns * num / (den * 1e9) frames */
    const int64_t extra = (arem * GR_TIME_SECOND + ns * (int64_t)r.num) / ((int64_t)r.den * GR_TIME_SECOND);
    return a + extra;
}

GrTime gr_frames_to_time(int64_t f, GrRate r) {
    if (!r.num) return 0;
    /* t = f * den * 1e9 / num */
    int64_t q = f / (int64_t)r.num, rem = f % (int64_t)r.num;
    if (rem < 0) { rem += r.num; q -= 1; }
    return q * (int64_t)r.den * GR_TIME_SECOND + muldiv_ceil(rem * (int64_t)r.den, GR_TIME_SECOND, (int64_t)r.num);
}

void gr_timecode(GrTime t, GrRate r, bool drop, char out[24]) {
    if (!r.num || !r.den) { strcpy(out, "--:--:--:--"); return; }
    int64_t f = gr_time_to_frames(t, r);
    const bool neg = f < 0;
    if (neg) f = -f;
    const int fps = (int)((r.num + r.den / 2u) / r.den);          /* nominal: 30 for 29.97 */
    const bool df = drop && r.den == 1001u && (fps == 30 || fps == 60);
    if (df) {
        /* Drop frame: frame numbers 0 and 1 (0-3 at 59.94) skipped each minute, except every tenth */
        const int64_t skip = fps / 15;                              /* 2 or 4 */
        const int64_t per10 = (int64_t)fps * 600 - skip * 9;         /* frames in ten minutes */
        const int64_t per1 = (int64_t)fps * 60 - skip;               /* in a minute that drops */
        const int64_t d = f / per10, m = f % per10;
        f += skip * 9 * d + (m > skip ? skip * ((m - skip) / per1) : 0);
    }
    const int ff = (int)(f % fps);
    const int64_t s = f / fps;
    snprintf(out, 24, "%s%02d:%02d:%02d%c%02d", neg ? "-" : "", (int)(s / 3600 % 100), (int)(s / 60 % 60), (int)(s % 60), df ? ';' : ':', ff);
}
