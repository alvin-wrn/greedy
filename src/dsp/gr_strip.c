#include "dsp/gr_strip.h"
#include "dsp/gr_dsp.h"
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* A delay of a fixed length per channel: a stage that is off delays the sound as it would, so switching it
   never shifts the sound against the picture */
typedef struct Delay { float* buf[GR_DSP_MAX_CH]; int len, pos; } Delay;

struct GrStrip {
    double rate;
    int ch;
    GrStripParams p;                /* as set: each field one aligned store, read whole at the next block */
    volatile LONG ver;
    LONG seen;
    GrStripParams on;               /* as the stages have them */
    GrNr* nr;
    GrGate* gate;
    GrEq* eq;
    GrComp* comp;
    GrLimiter* lim;
    Delay d_nr, d_lim, d_all;       /* stand-ins for the noise reduction, the limiter, and the whole strip */
    float trim;                     /* the gain reached at the end of the last block */
    float* scratch[2][GR_DSP_MAX_CH];
    float in_peak, out_peak;
    bool learning;
};

static bool delay_init(Delay* d, int ch, int len) {
    d->len = len;
    d->pos = 0;
    for (int c = 0; c < ch; ++c) {
        d->buf[c] = len > 0 ? (float*)calloc((size_t)len, sizeof(float)) : NULL;
        if (len > 0 && !d->buf[c]) return false;
    }
    return true;
}

static void delay_free(Delay* d, int ch) { for (int c = 0; c < ch; ++c) free(d->buf[c]); }
static void delay_clear(Delay* d, int ch) { for (int c = 0; c < ch; ++c) if (d->buf[c]) memset(d->buf[c], 0, (size_t)d->len * sizeof(float)); d->pos = 0; }

static void delay_run(Delay* d, int ch, const float* const* in, float* const* out, int n) {
    if (d->len <= 0) { for (int c = 0; c < ch; ++c) if (out[c] != in[c]) memcpy(out[c], in[c], (size_t)n * sizeof(float)); return; }
    int pos = d->pos;
    for (int c = 0; c < ch; ++c) {
        float* b = d->buf[c];
        pos = d->pos;
        for (int i = 0; i < n; ++i) {
            const float x = in[c][i];
            out[c][i] = b[pos];
            b[pos] = x;
            if (++pos == d->len) pos = 0;
        }
    }
    d->pos = pos;
}

void gr_strip_defaults(GrStripParams* p) {
    memset(p, 0, sizeof *p);
    p->on = true;
    GrNrParams nr;
    gr_nr_defaults(&nr);
    p->nr_mode = GR_NR_ADAPTIVE;
    p->nr_preset = nr.preset;
    p->nr_level_db = nr.preset_level_db;
    p->nr_reduction_db = 12.0f;
    p->nr_sensitivity_db = nr.sensitivity_db;
    p->nr_smoothing = nr.smoothing;
    p->nr_hum_hz = 50.0f;
    p->nr_hum_harmonics = nr.hum_harmonics > 0 ? nr.hum_harmonics : 12;
    GrGateParams g;
    gr_gate_defaults(&g);
    p->gate_mode = GR_GATE_GATE;
    p->gate_threshold_db = -50.0f;
    p->gate_hysteresis_db = 6.0f;
    p->gate_range_db = g.range_db;
    p->gate_ratio = g.ratio;
    p->gate_attack_ms = g.attack_ms;
    p->gate_hold_ms = g.hold_ms;
    p->gate_release_ms = g.release_ms;
    p->gate_sc_hpf_hz = g.sc_hpf_hz;
    /* Low cut, low shelf, four bells, high shelf, high cut: the layout of a console's EQ, all flat and off */
    static const struct { int type; float freq, q; } kBands[GR_STRIP_BANDS] = {
        { GR_EQ_LOWCUT, 80.0f, 0.707f }, { GR_EQ_LOWSHELF, 120.0f, 0.707f }, { GR_EQ_BELL, 250.0f, 1.0f }, { GR_EQ_BELL, 800.0f, 1.0f },
        { GR_EQ_BELL, 2500.0f, 1.0f }, { GR_EQ_BELL, 5000.0f, 1.0f }, { GR_EQ_HIGHSHELF, 10000.0f, 0.707f }, { GR_EQ_HIGHCUT, 18000.0f, 0.707f },
    };
    for (int i = 0; i < GR_STRIP_BANDS; ++i) p->eq[i] = (GrStripBand){ false, kBands[i].type, kBands[i].freq, 0.0f, kBands[i].q, 24 };
    GrCompParams c;
    gr_comp_defaults(&c);
    p->comp_threshold_db = -18.0f;
    p->comp_ratio = 3.0f;
    p->comp_knee_db = 6.0f;
    p->comp_attack_ms = 10.0f;
    p->comp_release_ms = 150.0f;
    p->comp_auto_release = true;
    p->comp_makeup_db = 0.0f;
    p->comp_lookahead_ms = 0.0f;
    p->comp_sc_hpf_hz = c.sc_hpf_hz;
    p->comp_rms = c.rms != 0;
    p->lim_ceiling_dbtp = -1.0f;
    p->lim_release_ms = 50.0f;
}

void gr_strip_eq_band(const GrStripParams* p, int band, GrEqBand* out) {
    const GrStripBand* b = &p->eq[band];
    *out = (GrEqBand){ b->on && p->eq_on, b->type, b->freq, b->gain_db, b->q, b->slope };
}

void gr_strip_comp(const GrStripParams* p, GrCompParams* out) {
    gr_comp_defaults(out);
    out->threshold_db = p->comp_threshold_db;
    out->ratio = p->comp_ratio;
    out->knee_db = p->comp_knee_db;
    out->attack_ms = p->comp_attack_ms;
    out->release_ms = p->comp_release_ms;
    out->auto_release = p->comp_auto_release;
    out->makeup_db = p->comp_makeup_db;
    out->auto_makeup = p->comp_auto_makeup;
    out->rms = p->comp_rms;
    out->lookahead_ms = p->comp_lookahead_ms;
    out->sc_hpf_hz = p->comp_sc_hpf_hz;
}

void gr_strip_gate(const GrStripParams* p, GrGateParams* out) {
    gr_gate_defaults(out);
    out->mode = p->gate_mode;
    out->threshold_db = p->gate_threshold_db;
    out->hysteresis_db = p->gate_hysteresis_db;
    out->range_db = p->gate_range_db;
    out->ratio = p->gate_ratio;
    out->attack_ms = p->gate_attack_ms;
    out->hold_ms = p->gate_hold_ms;
    out->release_ms = p->gate_release_ms;
    out->sc_hpf_hz = p->gate_sc_hpf_hz;
}

void gr_strip_nr(const GrStripParams* p, GrNrParams* out) {
    gr_nr_defaults(out);
    out->mode = p->nr_mode;
    out->preset = p->nr_preset;
    out->preset_level_db = p->nr_level_db;
    out->reduction_db = p->nr_reduction_db;
    out->sensitivity_db = p->nr_sensitivity_db;
    out->smoothing = p->nr_smoothing;
    out->hum_on = p->nr_hum;
    out->hum_hz = p->nr_hum_hz;
    out->hum_harmonics = p->nr_hum_harmonics;
}

GrStrip* gr_strip_create(double rate, int channels) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrStrip* s = (GrStrip*)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->rate = rate;
    s->ch = channels;
    s->nr = gr_nr_create(rate, channels, 0);
    s->gate = gr_gate_create(rate, channels);
    s->eq = gr_eq_create(rate, channels);
    s->comp = gr_comp_create(rate, channels);
    s->lim = gr_lim_create(rate, channels, 1.5f);
    bool ok = s->nr && s->gate && s->eq && s->comp && s->lim;
    for (int k = 0; k < 2 && ok; ++k)
        for (int c = 0; c < channels && ok; ++c) ok = (s->scratch[k][c] = (float*)malloc(GR_DSP_MAX_BLOCK * sizeof(float))) != NULL;
    ok = ok && delay_init(&s->d_nr, channels, gr_nr_latency(s->nr)) && delay_init(&s->d_lim, channels, gr_lim_latency(s->lim)) &&
         delay_init(&s->d_all, channels, gr_nr_latency(s->nr) + gr_lim_latency(s->lim));
    if (!ok) { gr_strip_free(s); return NULL; }
    gr_strip_defaults(&s->p);
    s->p.on = false;
    s->seen = -1;
    s->trim = 1.0f;
    return s;
}

void gr_strip_free(GrStrip* s) {
    if (!s) return;
    gr_nr_free(s->nr);
    gr_gate_free(s->gate);
    gr_eq_free(s->eq);
    gr_comp_free(s->comp);
    gr_lim_free(s->lim);
    delay_free(&s->d_nr, s->ch);
    delay_free(&s->d_lim, s->ch);
    delay_free(&s->d_all, s->ch);
    for (int k = 0; k < 2; ++k) for (int c = 0; c < s->ch; ++c) free(s->scratch[k][c]);
    free(s);
}

void gr_strip_set(GrStrip* s, const GrStripParams* p) {
    s->p = *p;
    InterlockedIncrement(&s->ver);
}

void gr_strip_reset(GrStrip* s) {
    gr_nr_reset(s->nr);
    gr_gate_reset(s->gate);
    gr_eq_reset(s->eq);
    gr_comp_reset(s->comp);
    gr_lim_reset(s->lim);
    delay_clear(&s->d_nr, s->ch);
    delay_clear(&s->d_lim, s->ch);
    delay_clear(&s->d_all, s->ch);
}

int gr_strip_latency(const GrStrip* s) {
    /* Fixed whatever is on, so sound never moves against picture; the compressor's look-ahead adds to it */
    return s->d_all.len + (s->on.on && s->on.comp_on ? gr_comp_latency(s->comp) : 0);
}

static void take(GrStrip* s) {
    const LONG v = s->ver;
    if (v == s->seen) return;
    s->seen = v;
    s->on = s->p;
    GrNrParams nr;
    gr_strip_nr(&s->on, &nr);
    gr_nr_set(s->nr, &nr);
    GrGateParams g;
    gr_strip_gate(&s->on, &g);
    gr_gate_set(s->gate, &g);
    for (int i = 0; i < GR_STRIP_BANDS; ++i) { GrEqBand b; gr_strip_eq_band(&s->on, i, &b); gr_eq_set_band(s->eq, i, &b); }
    GrCompParams c;
    gr_strip_comp(&s->on, &c);
    gr_comp_set(s->comp, &c);
    GrLimParams l = { s->on.lim_ceiling_dbtp, s->on.lim_release_ms };
    gr_lim_set(s->lim, &l);
}

static float peak_of(const float* const* x, int ch, int n) {
    float m = 0.0f;
    for (int c = 0; c < ch; ++c) for (int i = 0; i < n; ++i) { const float a = fabsf(x[c][i]); if (a > m) m = a; }
    return m;
}

void gr_strip_process(GrStrip* s, const float* const* in, float* const* out, int n) {
    if (n <= 0) return;
    if (n > GR_DSP_MAX_BLOCK) {
        /* Longer than a processor takes: in pieces */
        const float* ip[GR_DSP_MAX_CH];
        float* op[GR_DSP_MAX_CH];
        for (int at = 0; at < n; at += GR_DSP_MAX_BLOCK) {
            for (int c = 0; c < s->ch; ++c) { ip[c] = in[c] + at; op[c] = out[c] + at; }
            gr_strip_process(s, ip, op, GR_MIN(GR_DSP_MAX_BLOCK, n - at));
        }
        return;
    }
    take(s);
    const GrStripParams* p = &s->on;
    const int ch = s->ch;
    s->in_peak = peak_of(in, ch, n);
    if (!p->on) {
        delay_run(&s->d_all, ch, in, out, n);
        s->out_peak = peak_of((const float* const*)out, ch, n);
        return;
    }
    /* Trim into the first scratch, gliding over the block */
    float* a[GR_DSP_MAX_CH], *b[GR_DSP_MAX_CH];
    for (int c = 0; c < ch; ++c) { a[c] = s->scratch[0][c]; b[c] = s->scratch[1][c]; }
    const float to = gr_db_to_gain(GR_CLAMP(p->trim_db, -24.0f, 24.0f)), from = s->trim, step = (to - from) / (float)n;
    for (int c = 0; c < ch; ++c) for (int i = 0; i < n; ++i) a[c][i] = in[c][i] * (from + step * (float)(i + 1));
    s->trim = to;
    float** cur = a, **nxt = b, **t;
#define STAGE(call) do { call; t = cur; cur = nxt; nxt = t; } while (0)
    if (p->nr_on) STAGE(gr_nr_process(s->nr, (const float* const*)cur, nxt, n));
    else STAGE(delay_run(&s->d_nr, ch, (const float* const*)cur, nxt, n));
    if (p->gate_on) STAGE(gr_gate_process(s->gate, (const float* const*)cur, nxt, NULL, n));
    if (p->eq_on) STAGE(gr_eq_process(s->eq, (const float* const*)cur, nxt, n));
    if (p->comp_on) STAGE(gr_comp_process(s->comp, (const float* const*)cur, nxt, NULL, n));
    if (p->lim_on) STAGE(gr_lim_process(s->lim, (const float* const*)cur, nxt, n));
    else STAGE(delay_run(&s->d_lim, ch, (const float* const*)cur, nxt, n));
#undef STAGE
    for (int c = 0; c < ch; ++c) memcpy(out[c], cur[c], (size_t)n * sizeof(float));
    s->out_peak = peak_of((const float* const*)out, ch, n);
}

void gr_strip_meters(const GrStrip* s, GrStripMeters* m) {
    const GrStripParams* p = &s->on;
    memset(m, 0, sizeof *m);
    m->in_peak_db = gr_gain_to_db(s->in_peak);
    m->out_peak_db = gr_gain_to_db(s->out_peak);
    if (p->on && p->nr_on) for (int c = 0; c < s->ch; ++c) m->nr_db = fmaxf(m->nr_db, gr_nr_reduction_db(s->nr, c));
    if (p->on && p->gate_on) {
        for (int c = 0; c < s->ch; ++c) { m->gate_db = fmaxf(m->gate_db, -gr_gate_gain_db(s->gate, c)); m->gate_open |= gr_gate_open(s->gate, c) != 0; }
    } else m->gate_open = true;
    if (p->on && p->comp_on) for (int c = 0; c < s->ch; ++c) m->comp_db = fmaxf(m->comp_db, gr_comp_gr_db(s->comp, c));
    if (p->on && p->lim_on) m->lim_db = gr_lim_gr_db(s->lim);
    const float lp = gr_nr_learn_progress(s->nr);
    m->learn = s->learning && lp < 1.0f ? lp : -1.0f;
}

void gr_strip_learn(GrStrip* s, float seconds) { gr_nr_learn(s->nr, seconds); s->learning = true; }
GrNr* gr_strip_nr_of(GrStrip* s) { return s->nr; }
GrEq* gr_strip_eq_of(GrStrip* s) { return s->eq; }
