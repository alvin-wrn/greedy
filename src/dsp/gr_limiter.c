#include "dsp/gr_limiter.h"
#include <stdlib.h>
#include <string.h>

struct GrLimiter {
    double      rate;
    int         ch;
    int         W, L, D;            /* lookahead, running-minimum window (W + 11), latency (W + 10) */
    GrLimParams p;
    GrTpFilter  tpf;
    GrTpState   tps[GR_DSP_MAX_CH];
    /* The running minimum: a deque of increasing values, a ring of Q slots */
    float*      qv;
    uint32_t*   qi;
    uint32_t    qmask, qh, qt, idx;
    /* The moving average of the released envelope */
    float*      box;
    int         bpos;
    double      sum;
    float       env;
    /* The audio's delay */
    float*      dl;
    int         dsize, dpos;
    float       gr_db;
};

GrLimiter* gr_lim_create(double rate, int channels, float lookahead_ms) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrLimiter* l = (GrLimiter*)calloc(1, sizeof *l);
    if (!l) return NULL;
    l->rate = rate; l->ch = channels;
    lookahead_ms = GR_CLAMP(lookahead_ms == lookahead_ms ? lookahead_ms : 1.5f, 0.5f, 20.0f);
    l->W = GR_MAX(4, (int)lrint(lookahead_ms * 1e-3 * rate));
    l->L = l->W + 2 * GR_TP_DELAY - 1;
    l->D = l->W + 2 * GR_TP_DELAY - 2;
    uint32_t q = 1;
    while (q < (uint32_t)l->L + 1) q <<= 1;
    l->qmask = q - 1;
    l->dsize = l->D + 1;
    l->qv = (float*)malloc(sizeof(float) * q);
    l->qi = (uint32_t*)malloc(sizeof(uint32_t) * q);
    l->box = (float*)malloc(sizeof(float) * (size_t)l->W);
    l->dl = (float*)malloc(sizeof(float) * (size_t)l->dsize * (size_t)channels);
    if (!l->qv || !l->qi || !l->box || !l->dl) { gr_lim_free(l); return NULL; }
    gr_tp_design(&l->tpf);
    l->p.ceiling_dbtp = -1.0f;
    l->p.release_ms = 50.0f;
    gr_lim_reset(l);
    return l;
}

void gr_lim_free(GrLimiter* l) {
    if (!l) return;
    free(l->qv); free(l->qi); free(l->box); free(l->dl);
    free(l);
}

void gr_lim_reset(GrLimiter* l) {
    memset(l->tps, 0, sizeof l->tps);
    l->qh = l->qt = l->idx = 0;
    for (int i = 0; i < l->W; ++i) l->box[i] = 1.0f;
    l->bpos = 0;
    l->sum = l->W;
    l->env = 1.0f;
    memset(l->dl, 0, sizeof(float) * (size_t)l->dsize * (size_t)l->ch);
    l->dpos = 0;
    l->gr_db = 0.0f;
}

void gr_lim_set(GrLimiter* l, const GrLimParams* p) { l->p = *p; }

int gr_lim_latency(const GrLimiter* l) { return l->D; }

float gr_lim_gr_db(const GrLimiter* l) { return l->gr_db; }

void gr_lim_process(GrLimiter* l, const float* const* in, float* const* out, int n) {
    const unsigned csr = gr_dsp_flush_begin();
    const float cdb = l->p.ceiling_dbtp, rms = l->p.release_ms;
    const float ceil_g = gr_db_to_gain(GR_CLAMP(cdb == cdb ? cdb : -1.0f, -20.0f, 0.0f));
    const float arel = gr_dsp_coef(GR_CLAMP(rms == rms ? rms : 50.0f, 1.0f, 2000.0f), l->rate);
    const int nc = l->ch, W = l->W;
    const uint32_t L = (uint32_t)l->L, mask = l->qmask;
    float lo = 1.0f;
    for (int i = 0; i < n; ++i) {
        /* The true peak of the interval 6 samples back, over all channels, and the gain it asks for */
        float pk = 0.0f;
        for (int c = 0; c < nc; ++c) pk = fmaxf(pk, gr_tp_push(&l->tpf, &l->tps[c], in[c][i]));
        const float r = pk > ceil_g ? ceil_g / pk : 1.0f;
        /* Running minimum over the last L asks */
        while (l->qt != l->qh && l->qv[(l->qt - 1) & mask] >= r) l->qt--;
        l->qv[l->qt & mask] = r;
        l->qi[l->qt & mask] = l->idx;
        l->qt++;
        while (l->idx - l->qi[l->qh & mask] >= L) l->qh++;
        const float q = l->qv[l->qh & mask];
        l->idx++;
        /* Release towards 1, never above the minimum; then the moving average */
        float e = 1.0f - (1.0f - l->env) * arel;
        e = fminf(e, q);
        l->env = e;
        l->sum += (double)e - (double)l->box[l->bpos];
        l->box[l->bpos] = e;
        if (++l->bpos == W) {                           /* re-add exactly once a window: no drift */
            l->bpos = 0;
            double s = 0.0;
            for (int k = 0; k < W; ++k) s += l->box[k];
            l->sum = s;
        }
        const float g = fminf((float)(l->sum / W), 1.0f);
        lo = fminf(lo, g);
        int rp = l->dpos - l->D;
        if (rp < 0) rp += l->dsize;
        for (int c = 0; c < nc; ++c) {
            float* d = l->dl + (size_t)c * (size_t)l->dsize;
            d[l->dpos] = in[c][i];
            const float y = d[rp] * g;
            out[c][i] = GR_CLAMP(y, -ceil_g, ceil_g);
        }
        if (++l->dpos == l->dsize) l->dpos = 0;
    }
    l->gr_db = -gr_gain_to_db(lo);
    gr_dsp_flush_end(csr);
}
