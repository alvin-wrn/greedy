#include "dsp/gr_eq.h"
#include <stdlib.h>
#include <string.h>

#define SUB      64         /* samples between redesigns while gliding */
#define MAXSEC   4          /* a 48 dB/oct cut */
#define GLIDE_MS 15.0f
#define FADE_MS  20.0

typedef struct EqSet { int n; GrBiquad s[MAXSEC]; } EqSet;

typedef struct Band {
    GrEqBand tgt;           /* as set */
    GrEqBand cur;           /* in use: its structure (on, type, slope) and where the glide is */
    double   lf, lq, g;     /* glide state: log2 of freq, log2 of q, gain */
    EqSet    now, prev;     /* coefficients at the end and the start of this sub-block */
    EqSet    old;           /* the band being faded out */
    double   st[GR_DSP_MAX_CH][MAXSEC][2], ost[GR_DSP_MAX_CH][MAXSEC][2];
    double   hint[MAXSEC][2];   /* where each section's fit ended */
    int      fade;          /* samples of crossfade left */
    bool     ramp;          /* now != prev */
} Band;

struct GrEq {
    double rate;
    int    ch, fade_len;
    double glide;           /* per-sample glide factor */
    Band   b[GR_EQ_BANDS];
};

static bool is_cut(int type) { return type == GR_EQ_LOWCUT || type == GR_EQ_HIGHCUT; }

static GrEqBand sanitize(GrEqBand b, double rate) {
    b.on = b.on != 0;
    if (b.type < GR_EQ_BELL || b.type > GR_EQ_BANDPASS) b.type = GR_EQ_BELL;
    b.freq = (float)GR_CLAMP((double)b.freq, 10.0, 0.49 * rate);
    if (!(b.freq == b.freq)) b.freq = 1000.0f;
    b.gain_db = GR_CLAMP(b.gain_db, -30.0f, 30.0f);
    b.q = GR_CLAMP(b.q, 0.1f, 40.0f);
    b.slope = b.slope >= 48 ? 48 : b.slope >= 24 ? 24 : 12;
    return b;
}

/* hint: per section, where the last fit ended (a glide warm-starts from it); NULL for a cold design */
static void design(EqSet* s, const GrEqBand* b, double rate, double (*hint)[2]) {
    s->n = 0;
    if (!b->on) return;
    static const GrBqShape one[] = { GR_BQ_BELL, GR_BQ_LOWSHELF, GR_BQ_HIGHSHELF, GR_BQ_HIGHPASS, GR_BQ_LOWPASS, GR_BQ_NOTCH, GR_BQ_BANDPASS };
    if (is_cut(b->type)) {
        const int order = b->slope / 6;
        double q[MAXSEC];
        gr_butter_q(order, q);
        s->n = order / 2;
        for (int k = 0; k < s->n; ++k) s->s[k] = gr_bq_design_warm(one[b->type], b->freq, q[k], 0.0, rate, hint ? hint[k] : NULL);
    } else {
        s->n = 1;
        s->s[0] = gr_bq_design_warm(one[b->type], b->freq, b->q, b->gain_db, rate, hint ? hint[0] : NULL);
    }
}

static void land(GrEq* q, Band* b) {
    b->cur = sanitize(b->tgt, q->rate);
    b->lf = log2(b->cur.freq); b->lq = log2(b->cur.q); b->g = b->cur.gain_db;
    memset(b->hint, 0, sizeof b->hint);
    design(&b->now, &b->cur, q->rate, b->hint);
    b->prev = b->now;
    b->ramp = false;
    memset(b->st, 0, sizeof b->st);
}

static void land_quiet(GrEq* q, Band* b) {
    land(q, b);
    b->fade = 0;
    memset(b->ost, 0, sizeof b->ost);
}

GrEq* gr_eq_create(double rate, int channels) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrEq* q = (GrEq*)calloc(1, sizeof *q);
    if (!q) return NULL;
    q->rate = rate;
    q->ch = channels;
    q->fade_len = (int)(FADE_MS * 1e-3 * rate);
    q->glide = gr_dsp_coef(GLIDE_MS, rate);
    for (int i = 0; i < GR_EQ_BANDS; ++i) {
        const GrEqBand d = { 0, GR_EQ_BELL, 1000.0f, 0.0f, 0.7071f, 12 };
        q->b[i].tgt = d;
        land_quiet(q, &q->b[i]);
    }
    return q;
}

void gr_eq_free(GrEq* q) { free(q); }

void gr_eq_reset(GrEq* q) { for (int i = 0; i < GR_EQ_BANDS; ++i) land_quiet(q, &q->b[i]); }

void gr_eq_set_band(GrEq* q, int band, const GrEqBand* b) {
    if (band < 0 || band >= GR_EQ_BANDS) return;
    Band* d = &q->b[band];
    d->tgt.on = b->on; d->tgt.type = b->type; d->tgt.freq = b->freq;
    d->tgt.gain_db = b->gain_db; d->tgt.q = b->q; d->tgt.slope = b->slope;
}

void gr_eq_get_band(const GrEq* q, int band, GrEqBand* b) {
    if (band >= 0 && band < GR_EQ_BANDS) *b = q->b[band].tgt;
}

int gr_eq_latency(const GrEq* q) { (void)q; return 0; }

/* Once per sub-block of m samples: a crossfade when the structure changed, else a step of the glide */
static void band_step(GrEq* q, Band* b, int m) {
    const GrEqBand t = sanitize(b->tgt, q->rate);
    const bool structural = t.on != b->cur.on || t.type != b->cur.type || (is_cut(t.type) && t.slope != b->cur.slope);
    b->ramp = false;
    if (structural) {
        if (b->fade > 0) return;                        /* one crossfade at a time: this one waits */
        b->old = b->now;
        memcpy(b->ost, b->st, sizeof b->st);
        land(q, b);
        b->fade = q->fade_len;
        return;
    }
    const double lf = log2(t.freq), lq = log2(t.q), g = t.gain_db;
    if (lf == b->lf && lq == b->lq && g == b->g) return;
    const double k = 1.0 - pow(q->glide, m);
    b->lf += (lf - b->lf) * k; b->lq += (lq - b->lq) * k; b->g += (g - b->g) * k;
    if (fabs(lf - b->lf) < 1e-4 && fabs(lq - b->lq) < 1e-4 && fabs(g - b->g) < 1e-3) { b->lf = lf; b->lq = lq; b->g = g; }
    b->cur.freq = (float)exp2(b->lf); b->cur.q = (float)exp2(b->lq); b->cur.gain_db = (float)b->g;
    b->prev = b->now;
    design(&b->now, &b->cur, q->rate, b->hint);
    b->ramp = true;
}

static void run_set(const EqSet* now, const EqSet* prev, bool ramp, double st[][2], double* x, int m) {
    for (int s = 0; s < now->n; ++s) {
        double* z = st[s];
        if (!ramp) {
            const GrBiquad c = now->s[s];
            for (int i = 0; i < m; ++i) x[i] = gr_bq_run(&c, z, x[i]);
        } else {
            const GrBiquad a = prev->s[s], e = now->s[s];
            const double r = 1.0 / m;
            const GrBiquad d = { (e.b0 - a.b0) * r, (e.b1 - a.b1) * r, (e.b2 - a.b2) * r, (e.a1 - a.a1) * r, (e.a2 - a.a2) * r };
            GrBiquad c = a;
            for (int i = 0; i < m; ++i) {
                c.b0 += d.b0; c.b1 += d.b1; c.b2 += d.b2; c.a1 += d.a1; c.a2 += d.a2;
                x[i] = gr_bq_run(&c, z, x[i]);
            }
        }
    }
}

void gr_eq_process(GrEq* q, const float* const* in, float* const* out, int n) {
    const unsigned csr = gr_dsp_flush_begin();
    double x[SUB], y[SUB];
    for (int at = 0; at < n; at += SUB) {
        const int m = GR_MIN(SUB, n - at);
        for (int i = 0; i < GR_EQ_BANDS; ++i) band_step(q, &q->b[i], m);
        for (int c = 0; c < q->ch; ++c) {
            const float* src = in[c] + at;
            for (int i = 0; i < m; ++i) x[i] = src[i];
            for (int k = 0; k < GR_EQ_BANDS; ++k) {
                Band* b = &q->b[k];
                if (!b->fade) {
                    if (b->now.n) run_set(&b->now, &b->prev, b->ramp, b->st[c], x, m);
                    continue;
                }
                memcpy(y, x, sizeof(double) * (size_t)m);
                run_set(&b->old, &b->old, false, b->ost[c], y, m);
                run_set(&b->now, &b->prev, b->ramp, b->st[c], x, m);
                const double inv = 1.0 / q->fade_len;
                for (int i = 0; i < m; ++i) {
                    const double t = GR_MAX(0.0, (double)(b->fade - i - 1)) * inv;     /* the old band's share */
                    x[i] += (y[i] - x[i]) * t;
                }
            }
            float* dst = out[c] + at;
            for (int i = 0; i < m; ++i) dst[i] = (float)x[i];
        }
        for (int i = 0; i < GR_EQ_BANDS; ++i) q->b[i].fade = GR_MAX(0, q->b[i].fade - m);
    }
    gr_dsp_flush_end(csr);
}

void gr_eq_band_response(const GrEq* q, int band, const float* freqs, float* db, int n) {
    for (int i = 0; i < n; ++i) db[i] = 0.0f;
    if (band < 0 || band >= GR_EQ_BANDS) return;
    const GrEqBand t = sanitize(q->b[band].tgt, q->rate);
    EqSet s;
    design(&s, &t, q->rate, NULL);
    for (int i = 0; i < n; ++i) {
        const double w = 2.0 * GR_DSP_PI * GR_CLAMP((double)freqs[i], 0.0, 0.5 * q->rate) / q->rate;
        double sum = 0.0;
        for (int k = 0; k < s.n; ++k) sum += 10.0 * log10(fmax(gr_bq_mag2(&s.s[k], w), 1e-30));
        db[i] = (float)sum;
    }
}

void gr_eq_response(const GrEq* q, const float* freqs, float* db, int n) {
    float tmp[256];
    for (int i = 0; i < n; ++i) db[i] = 0.0f;
    for (int at = 0; at < n; at += 256) {
        const int m = GR_MIN(256, n - at);
        for (int k = 0; k < GR_EQ_BANDS; ++k) {
            if (!q->b[k].tgt.on) continue;
            gr_eq_band_response(q, k, freqs + at, tmp, m);
            for (int i = 0; i < m; ++i) db[at + i] += tmp[i];
        }
    }
}
