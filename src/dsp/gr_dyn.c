#include "dsp/gr_dyn.h"
#include <stdlib.h>
#include <string.h>

#define MAX_LOOKAHEAD_MS 20.0
#define PARAM_MS         20.0f      /* glide of threshold, ratio, knee, makeup */

static float finite_or(float v, float d) { return v == v && v < 1e30f && v > -1e30f ? v : d; }

/* ---- A lookahead delay, one ring per channel ---- */

typedef struct Delay { float* buf; int size, pos, len; } Delay;

static bool delay_init(Delay* d, double rate, int channels) {
    d->size = (int)ceil(MAX_LOOKAHEAD_MS * 1e-3 * rate) + 2;
    d->buf = (float*)calloc((size_t)d->size * (size_t)channels, sizeof(float));
    d->pos = 0; d->len = 0;
    return d->buf != NULL;
}

static int delay_samples(float ms, double rate, int size) {
    const int n = (int)lrint(GR_CLAMP(ms, 0.0f, (float)MAX_LOOKAHEAD_MS) * 1e-3 * rate);
    return GR_CLAMP(n, 0, size - 2);
}

/* Writes x for channel c at the current position, returns what went in len samples ago */
static inline float delay_tap(Delay* d, int c, float x) {
    float* b = d->buf + (size_t)c * (size_t)d->size;
    b[d->pos] = x;
    int r = d->pos - d->len;
    if (r < 0) r += d->size;
    return b[r];
}

static inline void delay_step(Delay* d) { if (++d->pos == d->size) d->pos = 0; }

/* ---- Compressor ---- */

struct GrComp {
    double       rate;
    int          ch;
    GrCompParams p;                         /* as set */
    float        thr, slope, knee, mk;      /* gliding */
    float        kparam;
    float        ms[GR_DSP_MAX_CH];         /* RMS state */
    float        g[GR_DSP_MAX_CH], gs[GR_DSP_MAX_CH];   /* gain (dB), and auto release's slow envelope */
    float        gr[GR_DSP_MAX_CH];
    float        hpf_hz;
    GrBiquad     hpf;
    double       hst[GR_DSP_MAX_CH][2];
    Delay        dl;
};

void gr_comp_defaults(GrCompParams* p) {
    memset(p, 0, sizeof *p);
    p->threshold_db = -18.0f; p->ratio = 4.0f; p->knee_db = 6.0f;
    p->attack_ms = 10.0f; p->release_ms = 150.0f;
    p->rms_ms = 10.0f; p->link = 1.0f;
}

static GrCompParams comp_sane(GrCompParams p) {
    p.threshold_db = GR_CLAMP(finite_or(p.threshold_db, -18.0f), -80.0f, 0.0f);
    p.ratio = GR_CLAMP(finite_or(p.ratio, 4.0f), 1.0f, 100.0f);
    p.knee_db = GR_CLAMP(finite_or(p.knee_db, 0.0f), 0.0f, 24.0f);
    p.attack_ms = GR_CLAMP(finite_or(p.attack_ms, 10.0f), 0.01f, 500.0f);
    p.release_ms = GR_CLAMP(finite_or(p.release_ms, 150.0f), 1.0f, 5000.0f);
    p.makeup_db = GR_CLAMP(finite_or(p.makeup_db, 0.0f), -24.0f, 40.0f);
    p.rms_ms = GR_CLAMP(finite_or(p.rms_ms, 10.0f), 1.0f, 300.0f);
    p.link = GR_CLAMP(finite_or(p.link, 1.0f), 0.0f, 1.0f);
    p.lookahead_ms = GR_CLAMP(finite_or(p.lookahead_ms, 0.0f), 0.0f, (float)MAX_LOOKAHEAD_MS);
    p.sc_hpf_hz = GR_CLAMP(finite_or(p.sc_hpf_hz, 0.0f), 0.0f, 2000.0f);
    return p;
}

/* The gain (dB, <= 0) the static curve gives level x: slope = 1/ratio - 1, the knee quadratic */
static inline float comp_gain(float x, float thr, float slope, float knee) {
    const float d = x - thr;
    if (knee < 1e-3f) return d > 0.0f ? slope * d : 0.0f;
    if (2.0f * d <= -knee) return 0.0f;
    if (2.0f * d >= knee) return slope * d;
    const float t = d + 0.5f * knee;
    return slope * t * t / (2.0f * knee);
}

static float comp_makeup(const GrCompParams* p) {
    return p->makeup_db + (p->auto_makeup ? -0.5f * comp_gain(0.0f, p->threshold_db, 1.0f / p->ratio - 1.0f, p->knee_db) : 0.0f);
}

float gr_comp_curve(const GrCompParams* pin, float in_db) {
    const GrCompParams p = comp_sane(*pin);
    return in_db + comp_gain(in_db, p.threshold_db, 1.0f / p.ratio - 1.0f, p.knee_db) + comp_makeup(&p);
}

GrComp* gr_comp_create(double rate, int channels) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrComp* c = (GrComp*)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->rate = rate; c->ch = channels;
    if (!delay_init(&c->dl, rate, channels)) { free(c); return NULL; }
    c->kparam = 1.0f - gr_dsp_coef(PARAM_MS, rate);
    gr_comp_defaults(&c->p);
    gr_comp_reset(c);
    return c;
}

void gr_comp_free(GrComp* c) { if (c) { free(c->dl.buf); free(c); } }

void gr_comp_reset(GrComp* c) {
    const GrCompParams p = comp_sane(c->p);
    c->thr = p.threshold_db; c->slope = 1.0f / p.ratio - 1.0f; c->knee = p.knee_db; c->mk = comp_makeup(&p);
    for (int i = 0; i < GR_DSP_MAX_CH; ++i) { c->ms[i] = 0.0f; c->g[i] = c->gs[i] = 0.0f; c->gr[i] = 0.0f; }
    memset(c->hst, 0, sizeof c->hst);
    memset(c->dl.buf, 0, sizeof(float) * (size_t)c->dl.size * (size_t)c->ch);
    c->dl.len = delay_samples(p.lookahead_ms, c->rate, c->dl.size);
    c->hpf_hz = -1.0f;
}

void gr_comp_set(GrComp* c, const GrCompParams* p) { c->p = *p; }

int gr_comp_latency(const GrComp* c) { return delay_samples(comp_sane(c->p).lookahead_ms, c->rate, c->dl.size); }

float gr_comp_gr_db(const GrComp* c, int ch) { return ch >= 0 && ch < c->ch ? c->gr[ch] : 0.0f; }

void gr_comp_process(GrComp* c, const float* const* in, float* const* out, const float* const* sc, int n) {
    const unsigned csr = gr_dsp_flush_begin();
    const GrCompParams p = comp_sane(c->p);
    const int nc = c->ch;
    const float aa = gr_dsp_coef(p.attack_ms, c->rate), ar = gr_dsp_coef(p.release_ms, c->rate);
    const float arf = gr_dsp_coef(GR_MAX(p.release_ms * 0.2f, 1.0f), c->rate), asa = gr_dsp_coef(2.0f * p.release_ms, c->rate);
    const float arms = gr_dsp_coef(p.rms_ms, c->rate);
    const float thr_t = p.threshold_db, slope_t = 1.0f / p.ratio - 1.0f, knee_t = p.knee_db, mk_t = comp_makeup(&p);
    const float kp = c->kparam;
    if (p.sc_hpf_hz != c->hpf_hz) {
        c->hpf_hz = p.sc_hpf_hz;
        if (p.sc_hpf_hz > 0.0f) c->hpf = gr_bq_design(GR_BQ_HIGHPASS, p.sc_hpf_hz, 0.70710678, 0.0, c->rate);
    }
    const bool hpf = p.sc_hpf_hz > 0.0f;
    c->dl.len = delay_samples(p.lookahead_ms, c->rate, c->dl.size);
    const float* key[GR_DSP_MAX_CH];
    for (int k = 0; k < nc; ++k) key[k] = p.external_sc && sc && sc[k] ? sc[k] : in[k];
    float lo[GR_DSP_MAX_CH], lvl[GR_DSP_MAX_CH];
    for (int k = 0; k < nc; ++k) lo[k] = 0.0f;

    for (int i = 0; i < n; ++i) {
        c->thr += (thr_t - c->thr) * kp; c->slope += (slope_t - c->slope) * kp;
        c->knee += (knee_t - c->knee) * kp; c->mk += (mk_t - c->mk) * kp;
        float top = -1000.0f;
        for (int k = 0; k < nc; ++k) {
            float s = key[k][i];
            if (hpf) s = (float)gr_bq_run(&c->hpf, c->hst[k], s);
            float l;
            if (p.rms) {
                c->ms[k] = s * s + (c->ms[k] - s * s) * arms;
                l = 3.01029996f * gr_log2_fast(c->ms[k] + 1e-30f) + 3.01029996f;    /* 10 log10, +3 dB: AES17 */
            } else {
                l = gr_db_fast(fabsf(s));
            }
            lvl[k] = l;
            top = fmaxf(top, l);
        }
        for (int k = 0; k < nc; ++k) {
            const float x = lvl[k] + (top - lvl[k]) * p.link;
            const float gc = comp_gain(x, c->thr, c->slope, c->knee);
            float g = c->g[k];
            if (!p.auto_release) {
                g = gc + (g - gc) * (gc < g ? aa : ar);
            } else {
                g = gc + (g - gc) * (gc < g ? aa : arf);
                c->gs[k] = gc + (c->gs[k] - gc) * (gc < c->gs[k] ? asa : ar);
            }
            c->g[k] = g;
            const float ge = p.auto_release ? fminf(g, c->gs[k]) : g;
            lo[k] = fminf(lo[k], ge);
            out[k][i] = delay_tap(&c->dl, k, in[k][i]) * gr_gain_fast(ge + c->mk);
        }
        delay_step(&c->dl);
    }
    for (int k = 0; k < nc; ++k) c->gr[k] = -lo[k];
    gr_dsp_flush_end(csr);
}

/* ---- Gate, expander, ducker ---- */

#define DET_HOLD_MS  10.0f
#define DET_FALL_MS  5.0f

struct GrGate {
    double       rate;
    int          ch, mode;
    GrGateParams p;
    float        hp_hz, lp_hz;
    GrBiquad     hp, lp;
    double       hst[GR_DSP_MAX_CH][2], lst[GR_DSP_MAX_CH][2];
    float        env[GR_DSP_MAX_CH];
    int          dhold[GR_DSP_MAX_CH], hold[GR_DSP_MAX_CH], open[GR_DSP_MAX_CH];
    float        gain[GR_DSP_MAX_CH], gdb[GR_DSP_MAX_CH];   /* linear (gate, ducker), dB (expander) */
    float        afall;
    int          dhold_len;
    Delay        dl;
};

void gr_gate_defaults(GrGateParams* p) {
    memset(p, 0, sizeof *p);
    p->mode = GR_GATE_GATE; p->threshold_db = -45.0f; p->hysteresis_db = 6.0f; p->range_db = -80.0f;
    p->ratio = 2.0f; p->attack_ms = 1.0f; p->hold_ms = 50.0f; p->release_ms = 150.0f; p->link = 1;
}

static GrGateParams gate_sane(GrGateParams p) {
    if (p.mode < GR_GATE_GATE || p.mode > GR_GATE_DUCKER) p.mode = GR_GATE_GATE;
    p.threshold_db = GR_CLAMP(finite_or(p.threshold_db, -45.0f), -100.0f, 0.0f);
    p.hysteresis_db = GR_CLAMP(finite_or(p.hysteresis_db, 0.0f), 0.0f, 30.0f);
    p.range_db = GR_CLAMP(finite_or(p.range_db, -80.0f), -120.0f, 0.0f);
    p.ratio = GR_CLAMP(finite_or(p.ratio, 2.0f), 1.0f, 20.0f);
    p.attack_ms = GR_CLAMP(finite_or(p.attack_ms, 1.0f), 0.05f, 500.0f);
    p.hold_ms = GR_CLAMP(finite_or(p.hold_ms, 0.0f), 0.0f, 5000.0f);
    p.release_ms = GR_CLAMP(finite_or(p.release_ms, 150.0f), 1.0f, 5000.0f);
    p.lookahead_ms = GR_CLAMP(finite_or(p.lookahead_ms, 0.0f), 0.0f, (float)MAX_LOOKAHEAD_MS);
    p.sc_hpf_hz = GR_CLAMP(finite_or(p.sc_hpf_hz, 0.0f), 0.0f, 20000.0f);
    p.sc_lpf_hz = GR_CLAMP(finite_or(p.sc_lpf_hz, 0.0f), 0.0f, 24000.0f);
    return p;
}

GrGate* gr_gate_create(double rate, int channels) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrGate* g = (GrGate*)calloc(1, sizeof *g);
    if (!g) return NULL;
    g->rate = rate; g->ch = channels;
    if (!delay_init(&g->dl, rate, channels)) { free(g); return NULL; }
    g->afall = gr_dsp_coef(DET_FALL_MS, rate);
    g->dhold_len = (int)(DET_HOLD_MS * 1e-3 * rate);
    gr_gate_defaults(&g->p);
    gr_gate_reset(g);
    return g;
}

void gr_gate_free(GrGate* g) { if (g) { free(g->dl.buf); free(g); } }

void gr_gate_reset(GrGate* g) {
    const GrGateParams p = gate_sane(g->p);
    g->mode = p.mode;
    const float rest = p.mode == GR_GATE_GATE ? gr_db_to_gain(p.range_db) : 1.0f;
    for (int k = 0; k < GR_DSP_MAX_CH; ++k) {
        g->env[k] = 0.0f; g->dhold[k] = g->hold[k] = g->open[k] = 0;
        g->gain[k] = rest; g->gdb[k] = p.mode == GR_GATE_EXPANDER ? p.range_db : 0.0f;
    }
    memset(g->hst, 0, sizeof g->hst);
    memset(g->lst, 0, sizeof g->lst);
    memset(g->dl.buf, 0, sizeof(float) * (size_t)g->dl.size * (size_t)g->ch);
    g->dl.len = delay_samples(p.lookahead_ms, g->rate, g->dl.size);
    g->hp_hz = g->lp_hz = -1.0f;
}

void gr_gate_set(GrGate* g, const GrGateParams* p) { g->p = *p; }

int gr_gate_latency(const GrGate* g) { return delay_samples(gate_sane(g->p).lookahead_ms, g->rate, g->dl.size); }

float gr_gate_gain_db(const GrGate* g, int ch) {
    if (ch < 0 || ch >= g->ch) return 0.0f;
    return g->mode == GR_GATE_EXPANDER ? g->gdb[ch] : gr_gain_to_db(g->gain[ch]);
}

int gr_gate_open(const GrGate* g, int ch) { return ch >= 0 && ch < g->ch ? g->open[ch] : 0; }

void gr_gate_process(GrGate* g, const float* const* in, float* const* out, const float* const* sc, int n) {
    const unsigned csr = gr_dsp_flush_begin();
    const GrGateParams p = gate_sane(g->p);
    const int nc = g->ch, units = p.link ? 1 : nc;
    if (p.mode != g->mode) {                            /* carry the gain over between domains */
        for (int k = 0; k < nc; ++k) {
            if (p.mode == GR_GATE_EXPANDER) g->gdb[k] = fmaxf(gr_gain_to_db(g->gain[k]), p.range_db);
            else if (g->mode == GR_GATE_EXPANDER) g->gain[k] = gr_db_to_gain(g->gdb[k]);
        }
        g->mode = p.mode;
    }
    if (p.sc_hpf_hz != g->hp_hz) { g->hp_hz = p.sc_hpf_hz; if (p.sc_hpf_hz > 0.0f) g->hp = gr_bq_design(GR_BQ_HIGHPASS, p.sc_hpf_hz, 0.70710678, 0.0, g->rate); }
    if (p.sc_lpf_hz != g->lp_hz) { g->lp_hz = p.sc_lpf_hz; if (p.sc_lpf_hz > 0.0f) g->lp = gr_bq_design(GR_BQ_LOWPASS, p.sc_lpf_hz, 0.70710678, 0.0, g->rate); }
    const bool hpf = p.sc_hpf_hz > 0.0f, lpf = p.sc_lpf_hz > 0.0f && p.sc_lpf_hz < 0.49f * g->rate;
    g->dl.len = delay_samples(p.lookahead_ms, g->rate, g->dl.size);
    const float aa = gr_dsp_coef(p.attack_ms, g->rate), ar = gr_dsp_coef(p.release_ms, g->rate);
    const float t_open = gr_db_to_gain(p.threshold_db), t_close = gr_db_to_gain(p.threshold_db - p.hysteresis_db);
    const float floor_g = gr_db_to_gain(p.range_db);
    const int hold_len = (int)(p.hold_ms * 1e-3 * g->rate);
    const float* key[GR_DSP_MAX_CH];
    for (int k = 0; k < nc; ++k) key[k] = p.external_sc && sc && sc[k] ? sc[k] : in[k];

    for (int i = 0; i < n; ++i) {
        float a[GR_DSP_MAX_CH];
        for (int k = 0; k < nc; ++k) {
            double s = key[k][i];
            if (hpf) s = gr_bq_run(&g->hp, g->hst[k], s);
            if (lpf) s = gr_bq_run(&g->lp, g->lst[k], s);
            a[k] = fabsf((float)s);
        }
        if (p.link) for (int k = 1; k < nc; ++k) a[0] = fmaxf(a[0], a[k]);
        for (int u = 0; u < units; ++u) {
            /* The detector: peaks held DET_HOLD_MS, then falling */
            if (a[u] >= g->env[u]) { g->env[u] = a[u]; g->dhold[u] = g->dhold_len; }
            else if (g->dhold[u] > 0) g->dhold[u]--;
            else g->env[u] *= g->afall;
            const float e = g->env[u];
            if (p.mode == GR_GATE_EXPANDER) {
                const float l = gr_db_fast(e);
                float t = 0.0f;
                if (l >= p.threshold_db) { g->hold[u] = hold_len; g->open[u] = 1; }
                else if (g->hold[u] > 0) g->hold[u]--;
                else { t = fmaxf((l - p.threshold_db) * (p.ratio - 1.0f), p.range_db); g->open[u] = 0; }
                g->gdb[u] = t + (g->gdb[u] - t) * (t > g->gdb[u] ? aa : ar);
                g->gain[u] = gr_gain_fast(g->gdb[u]);
            } else {
                if (!g->open[u]) { if (e > t_open) { g->open[u] = 1; g->hold[u] = hold_len; } }
                else if (e > t_close) g->hold[u] = hold_len;
                else if (g->hold[u] > 0) g->hold[u]--;
                else g->open[u] = 0;
                const bool duck = p.mode == GR_GATE_DUCKER;
                const float t = (g->open[u] != 0) != duck ? 1.0f : floor_g;
                const bool up = t > g->gain[u];
                g->gain[u] = t + (g->gain[u] - t) * (up != duck ? aa : ar);
            }
        }
        for (int k = 0; k < nc; ++k) out[k][i] = delay_tap(&g->dl, k, in[k][i]) * g->gain[p.link ? 0 : k];
        delay_step(&g->dl);
    }
    if (p.link)
        for (int k = 1; k < nc; ++k) { g->gain[k] = g->gain[0]; g->gdb[k] = g->gdb[0]; g->open[k] = g->open[0]; g->env[k] = g->env[0]; g->hold[k] = g->hold[0]; g->dhold[k] = g->dhold[0]; }
    gr_dsp_flush_end(csr);
}
