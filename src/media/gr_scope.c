#include "media/gr_scope.h"
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define L1 64                       /* samples per block, first summary */
#define L2 4096                     /* second summary */
#define BUDGET (32u << 20)          /* bytes for one source, all channels */
#define FILE_RAW (192u << 20)       /* a file's samples, at most (17 minutes of stereo at 48 kHz) */

typedef struct Acc { float lo, hi; double sq; } Acc;

struct GrScope {
    int              ch;
    double           rate;
    int64_t          raw_len, l1_len, l2_len;      /* ring lengths: samples, blocks, blocks */
    float*           raw;                          /* [c][raw_len] */
    float*           l1;                           /* [c][l1_len][3]: lo, hi, mean square */
    float*           l2;
    volatile LONG64  written;
    int64_t          pos;                          /* the writer's own count */
    Acc              a1[GR_SCOPE_CH], a2[GR_SCOPE_CH];
};

static GrScope* make(int ch, double rate, double raw_secs, double sum_secs) {
    GrScope* s = (GrScope*)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->ch = ch;
    s->rate = rate;
    s->raw_len = (int64_t)(raw_secs * rate) + 64;
    s->l1_len = (int64_t)(sum_secs * rate / L1) + 2;
    s->l2_len = (int64_t)(sum_secs * rate / L2) + 2;
    s->raw = (float*)calloc((size_t)(s->raw_len * ch), sizeof(float));
    s->l1 = (float*)calloc((size_t)(s->l1_len * ch * 3), sizeof(float));
    s->l2 = (float*)calloc((size_t)(s->l2_len * ch * 3), sizeof(float));
    if (!s->raw || !s->l1 || !s->l2) { gr_scope_free(s); return NULL; }
    for (int c = 0; c < ch; ++c) { s->a1[c] = (Acc){ 1e9f, -1e9f, 0.0 }; s->a2[c] = s->a1[c]; }
    return s;
}

static void norm(int* ch, double* rate) {
    if (*ch < 1) *ch = 1;
    if (*ch > GR_SCOPE_CH) *ch = GR_SCOPE_CH;
    if (*rate < 1000.0) *rate = 48000.0;
}

GrScope* gr_scope_make(int ch, double rate) {
    norm(&ch, &rate);
    /* Half the budget for samples (at most 30 s), the rest for the summaries (at most an hour) */
    const double per_sec_raw = rate * 4.0 * ch;
    double raw_secs = (BUDGET * 0.5) / per_sec_raw;
    if (raw_secs > 30.0) raw_secs = 30.0;
    if (raw_secs < 2.0) raw_secs = 2.0;
    const double per_sec_sum = (rate / L1 + rate / L2) * 12.0 * ch;
    double sum_secs = (BUDGET * 0.5) / per_sec_sum;
    if (sum_secs > 3600.0) sum_secs = 3600.0;
    if (sum_secs < raw_secs) sum_secs = raw_secs;
    return make(ch, rate, raw_secs, sum_secs);
}

GrScope* gr_scope_make_for(int ch, double rate, double secs) {
    norm(&ch, &rate);
    if (secs < 1.0) secs = 1.0;
    /* Every sample when it fits (a reader trusts nine tenths of a ring: a ninth more), summaries of it all */
    const double whole = secs * 10.0 / 9.0 + 1.0;
    double raw_secs = (double)FILE_RAW / (rate * 4.0 * ch);
    if (raw_secs > whole) raw_secs = whole;
    if (raw_secs < 2.0) raw_secs = 2.0;
    return make(ch, rate, raw_secs, whole);
}

void gr_scope_free(GrScope* s) {
    if (!s) return;
    free(s->raw);
    free(s->l1);
    free(s->l2);
    free(s);
}

static void close_block(float* ring, int64_t len, int c, int64_t block, Acc* a, int n) {
    float* b = ring + ((size_t)c * (size_t)len + (size_t)(block % len)) * 3u;
    b[0] = a->lo;
    b[1] = a->hi;
    b[2] = (float)(a->sq / n);
    *a = (Acc){ 1e9f, -1e9f, 0.0 };
}

void gr_scope_push(GrScope* s, const float* frames, int64_t count) {
    const int ch = s->ch;
    for (int64_t i = 0; i < count; ++i) {
        const int64_t at = s->pos + i;
        const size_t slot = (size_t)(at % s->raw_len);
        for (int c = 0; c < ch; ++c) {
            const float v = frames ? frames[i * ch + c] : 0.0f;
            s->raw[(size_t)c * (size_t)s->raw_len + slot] = v;
            Acc* a = &s->a1[c];
            if (v < a->lo) a->lo = v;
            if (v > a->hi) a->hi = v;
            a->sq += (double)v * v;
        }
        if ((at + 1) % L1 == 0) {
            const int64_t blk = at / L1;
            for (int c = 0; c < ch; ++c) {
                /* the second summary is made of the first's blocks */
                Acc* b = &s->a2[c];
                if (s->a1[c].lo < b->lo) b->lo = s->a1[c].lo;
                if (s->a1[c].hi > b->hi) b->hi = s->a1[c].hi;
                b->sq += s->a1[c].sq;
                close_block(s->l1, s->l1_len, c, blk, &s->a1[c], L1);
            }
            if ((at + 1) % L2 == 0)
                for (int c = 0; c < ch; ++c) close_block(s->l2, s->l2_len, c, at / L2, &s->a2[c], L2);
        }
    }
    s->pos += count;
    InterlockedExchange64(&s->written, s->pos);          /* published after the data, with a full barrier */
}

int     gr_scope_channels(const GrScope* s) { return s->ch; }
double  gr_scope_rate(const GrScope* s) { return s->rate; }
int64_t gr_scope_written(const GrScope* s) { return s->written; }

/* What a reader can trust: the newest tenth of each ring may be written over while it reads */
static int64_t keep(int64_t len) { return len - len / 10; }

int64_t gr_scope_oldest(const GrScope* s) {
    const int64_t w = s->written;
    const int64_t o = w - keep(s->l2_len) * L2;
    return o > 0 ? o : 0;
}

double gr_scope_seconds(const GrScope* s) { return (double)(keep(s->l2_len) * L2) / s->rate; }

static float raw_at(const GrScope* s, int c, int64_t i) { return s->raw[(size_t)c * (size_t)s->raw_len + (size_t)(i % s->raw_len)]; }

static bool from_blocks(const float* ring, int64_t len, int n, int c, int64_t w, double a, double b, GrScopeSpan* out) {
    int64_t k0 = (int64_t)floor(a / n), k1 = (int64_t)floor(b / n);
    const int64_t done = w / n;                         /* blocks finished */
    const int64_t first = done - keep(len);
    if (k0 < first) k0 = first;
    if (k0 < 0) k0 = 0;
    if (k1 >= done) k1 = done - 1;
    if (k1 < k0) return false;
    float lo = 1e9f, hi = -1e9f;
    double sq = 0.0;
    const float* base = ring + (size_t)c * (size_t)len * 3u;
    for (int64_t k = k0; k <= k1; ++k) {
        const float* x = base + (size_t)(k % len) * 3u;
        if (x[0] < lo) lo = x[0];
        if (x[1] > hi) hi = x[1];
        sq += x[2];
    }
    out->lo = lo;
    out->hi = hi;
    out->rms = (float)sqrt(sq / (double)(k1 - k0 + 1));
    return true;
}

bool gr_scope_span(const GrScope* s, int c, double a, double b, GrScopeSpan* out) {
    if (c < 0 || c >= s->ch || b <= a) return false;
    const int64_t w = s->written;
    const double spp = b - a;
    if (spp >= 2.0 * L2) return from_blocks(s->l2, s->l2_len, L2, c, w, a, b, out);
    const int64_t raw_first = w - keep(s->raw_len);
    if (spp >= 2.0 * L1 || a < (double)raw_first) return from_blocks(s->l1, s->l1_len, L1, c, w, a, b, out);
    /* The samples: the straight line between them, so a close zoom draws a continuous trace */
    if (a < 0.0) a = 0.0;
    if (b > (double)(w - 1)) b = (double)(w - 1);
    if (b <= a) return false;
    const int64_t i0 = (int64_t)floor(a), i1 = (int64_t)ceil(b);
    const float va = raw_at(s, c, i0) + (raw_at(s, c, i0 + 1) - raw_at(s, c, i0)) * (float)(a - (double)i0);
    const int64_t j = (int64_t)floor(b);
    const float vb = raw_at(s, c, j) + (raw_at(s, c, j + 1 <= w - 1 ? j + 1 : j) - raw_at(s, c, j)) * (float)(b - (double)j);
    float lo = va < vb ? va : vb, hi = va < vb ? vb : va;
    double sq = (double)va * va + (double)vb * vb;
    int n = 2;
    for (int64_t i = i0 + 1; i < i1; ++i) {
        const float v = raw_at(s, c, i);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        sq += (double)v * v;
        ++n;
    }
    out->lo = lo;
    out->hi = hi;
    out->rms = (float)sqrt(sq / n);
    return true;
}

int gr_scope_read(const GrScope* s, int c, int64_t from, float* out, int n) {
    if (!s || c < 0 || c >= s->ch || n <= 0 || !s->raw) return 0;
    const int64_t w = (int64_t)s->written;
    /* What the writer may be overwriting now is not trusted: keep a margin from the ring's far end */
    const int64_t oldest = w - s->raw_len + s->raw_len / 10;
    if (from < oldest) from = oldest;
    if (from < 0 || from >= w) return 0;
    const int64_t m = GR_MIN((int64_t)n, w - from);
    const float* r = s->raw + (size_t)c * (size_t)s->raw_len;
    for (int64_t i = 0; i < m; ++i) out[i] = r[(size_t)((from + i) % s->raw_len)];
    return (int)m;
}