#include "dsp/gr_loudness.h"
#include <stdlib.h>
#include <string.h>

#define STEPS_S   30        /* 3 s of 100 ms steps */
#define STEPS_M   4
#define LUFS_LO   (-70.0)
#define BIN_LU    0.01

struct GrMeter {
    double      rate;
    int         ch;
    float       w[GR_DSP_MAX_CH];
    float       rms_ms, arms;
    GrBiquad    ks, kh;
    double      kst[GR_DSP_MAX_CH][2][2];
    GrTpFilter  tpf;
    GrTpState   tps[GR_DSP_MAX_CH];
    float       ms[GR_DSP_MAX_CH];
    int         step_len, step_n;
    double      step_sum;
    double      steps[STEPS_S];
    int         spos;
    int64_t     nsteps;
    /* Gating blocks and short-term values above -70 LUFS: counts and energies per 0.01 LU */
    uint32_t*   bcnt, *scnt;
    double*     bsum, *ssum;
    double      babs_sum, sabs_sum;
    uint64_t    babs_n, sabs_n;
    GrMeterRead rd;
};

/* BS.1770-4's K-weighting at 48 kHz */
static const double K48[2][5] = {
    { 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585 },
    { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 },
};

/* Undoes the bilinear transform at 48 kHz (in p = s/2fs, a polynomial c2 p^2 + c1 p + c0) and redoes it at rate */
static GrBiquad rebilinear(const double* k, double rate) {
    const double kap = rate / 48000.0;
    double c[2][3];
    const double nb[3] = { k[0], k[1], k[2] }, na[3] = { 1.0, k[3], k[4] };
    const double* v[2] = { nb, na };
    for (int i = 0; i < 2; ++i) {
        c[i][2] = (v[i][0] - v[i][1] + v[i][2]) * kap * kap;
        c[i][1] = 2.0 * (v[i][0] - v[i][2]) * kap;
        c[i][0] = v[i][0] + v[i][1] + v[i][2];
    }
    double z[2][3];
    for (int i = 0; i < 2; ++i) {
        z[i][0] = c[i][2] + c[i][1] + c[i][0];
        z[i][1] = 2.0 * (c[i][0] - c[i][2]);
        z[i][2] = c[i][2] - c[i][1] + c[i][0];
    }
    const GrBiquad b = { z[0][0] / z[1][0], z[0][1] / z[1][0], z[0][2] / z[1][0], z[1][1] / z[1][0], z[1][2] / z[1][0] };
    return b;
}

void gr_kweight_design(double rate, GrBiquad* shelf, GrBiquad* hpf) {
    *shelf = rebilinear(K48[0], rate);
    *hpf = rebilinear(K48[1], rate);
}

GrMeter* gr_meter_create(double rate, int channels) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrMeter* m = (GrMeter*)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->rate = rate; m->ch = channels;
    m->bcnt = (uint32_t*)malloc(sizeof(uint32_t) * GR_LUFS_BINS);
    m->scnt = (uint32_t*)malloc(sizeof(uint32_t) * GR_LUFS_BINS);
    m->bsum = (double*)malloc(sizeof(double) * GR_LUFS_BINS);
    m->ssum = (double*)malloc(sizeof(double) * GR_LUFS_BINS);
    if (!m->bcnt || !m->scnt || !m->bsum || !m->ssum) { gr_meter_free(m); return NULL; }
    for (int c = 0; c < GR_DSP_MAX_CH; ++c) m->w[c] = 1.0f;
    gr_kweight_design(rate, &m->ks, &m->kh);
    gr_tp_design(&m->tpf);
    m->step_len = (int)lrint(rate * 0.1);
    gr_meter_set_rms_ms(m, 300.0f);
    gr_meter_reset(m);
    return m;
}

void gr_meter_free(GrMeter* m) {
    if (!m) return;
    free(m->bcnt); free(m->scnt); free(m->bsum); free(m->ssum);
    free(m);
}

void gr_meter_reset(GrMeter* m) {
    memset(m->kst, 0, sizeof m->kst);
    memset(m->tps, 0, sizeof m->tps);
    memset(m->ms, 0, sizeof m->ms);
    m->step_n = 0; m->step_sum = 0.0; m->spos = 0; m->nsteps = 0;
    memset(m->steps, 0, sizeof m->steps);
    memset(m->bcnt, 0, sizeof(uint32_t) * GR_LUFS_BINS);
    memset(m->scnt, 0, sizeof(uint32_t) * GR_LUFS_BINS);
    memset(m->bsum, 0, sizeof(double) * GR_LUFS_BINS);
    memset(m->ssum, 0, sizeof(double) * GR_LUFS_BINS);
    m->babs_sum = m->sabs_sum = 0.0;
    m->babs_n = m->sabs_n = 0;
    GrMeterRead* r = &m->rd;
    for (int c = 0; c < GR_DSP_MAX_CH; ++c) r->peak_db[c] = r->tp_db[c] = r->rms_db[c] = GR_DSP_FLOOR_DB;
    r->peak_max_db = r->tp_max_db = GR_DSP_FLOOR_DB;
    r->momentary = r->short_term = r->integrated = GR_DSP_FLOOR_DB;
    r->momentary_max = r->short_term_max = GR_DSP_FLOOR_DB;
    r->lra = 0.0f;
    r->seconds = 0.0;
}

void gr_meter_set_weight(GrMeter* m, int ch, float w) { if (ch >= 0 && ch < GR_DSP_MAX_CH) m->w[ch] = GR_CLAMP(w, 0.0f, 10.0f); }

void gr_meter_set_rms_ms(GrMeter* m, float ms) {
    m->rms_ms = GR_CLAMP(ms, 1.0f, 10000.0f);
    m->arms = gr_dsp_coef(m->rms_ms, m->rate);
}

static double lufs_of(double z) { return z > 0.0 ? -0.691 + 10.0 * log10(z) : GR_DSP_FLOOR_DB; }

static int bin_of(double l) {
    const int b = (int)floor((l - LUFS_LO) / BIN_LU);
    return GR_CLAMP(b, 0, GR_LUFS_BINS - 1);
}

static double bin_centre(int b) { return LUFS_LO + (b + 0.5) * BIN_LU; }

/* Gated loudness from a histogram: the mean energy of the values above (their mean) + rel_lu */
static double gated_mean(const uint32_t* cnt, const double* sum, double abs_sum, uint64_t abs_n, double rel_lu, int* gate_bin, uint64_t* kept) {
    if (!abs_n) return GR_DSP_FLOOR_DB;
    const double gate = lufs_of(abs_sum / (double)abs_n) + rel_lu;
    int b0 = bin_of(gate);
    if (bin_centre(b0) < gate) ++b0;
    double e = 0.0;
    uint64_t n = 0;
    for (int b = GR_MAX(b0, 0); b < GR_LUFS_BINS; ++b) { e += sum[b]; n += cnt[b]; }
    if (gate_bin) *gate_bin = b0;
    if (kept) *kept = n;
    return n ? lufs_of(e / (double)n) : GR_DSP_FLOOR_DB;
}

static void finish_step(GrMeter* m) {
    m->steps[m->spos] = m->step_sum / m->step_len;
    m->spos = (m->spos + 1) % STEPS_S;
    m->nsteps++;
    m->step_sum = 0.0;
    m->step_n = 0;
    GrMeterRead* r = &m->rd;
    if (m->nsteps >= STEPS_M) {
        double z = 0.0;
        for (int k = 1; k <= STEPS_M; ++k) z += m->steps[(m->spos - k + STEPS_S) % STEPS_S];
        z /= STEPS_M;
        const double l = lufs_of(z);
        r->momentary = (float)l;
        r->momentary_max = fmaxf(r->momentary_max, (float)l);
        if (l > LUFS_LO) {                              /* a gating block over the absolute gate */
            const int b = bin_of(l);
            m->bcnt[b]++; m->bsum[b] += z;
            m->babs_n++; m->babs_sum += z;
            r->integrated = (float)gated_mean(m->bcnt, m->bsum, m->babs_sum, m->babs_n, -10.0, NULL, NULL);
        }
    }
    if (m->nsteps >= STEPS_S) {
        double z = 0.0;
        for (int k = 0; k < STEPS_S; ++k) z += m->steps[k];
        z /= STEPS_S;
        const double l = lufs_of(z);
        r->short_term = (float)l;
        r->short_term_max = fmaxf(r->short_term_max, (float)l);
        if (l > LUFS_LO) {
            const int b = bin_of(l);
            m->scnt[b]++; m->ssum[b] += z;
            m->sabs_n++; m->sabs_sum += z;
            int b0;
            uint64_t n;
            gated_mean(m->scnt, m->ssum, m->sabs_sum, m->sabs_n, -20.0, &b0, &n);
            if (n) {                                    /* 10th and 95th percentiles of what passed */
                const double lo_at = 0.10 * (double)(n - 1), hi_at = 0.95 * (double)(n - 1);
                double lo = 0.0, hi = 0.0;
                uint64_t cum = 0;
                bool have_lo = false;
                for (int bb = GR_MAX(b0, 0); bb < GR_LUFS_BINS; ++bb) {
                    if (!m->scnt[bb]) continue;
                    cum += m->scnt[bb];
                    if (!have_lo && (double)cum > lo_at) { lo = bin_centre(bb); have_lo = true; }
                    if ((double)cum > hi_at) { hi = bin_centre(bb); break; }
                }
                r->lra = (float)(hi - lo);
            }
        }
    }
}

void gr_meter_process(GrMeter* m, const float* const* in, int n) {
    const unsigned csr = gr_dsp_flush_begin();
    const int nc = m->ch;
    GrMeterRead* r = &m->rd;
    float pk[GR_DSP_MAX_CH], tp[GR_DSP_MAX_CH];
    for (int c = 0; c < nc; ++c) pk[c] = tp[c] = 0.0f;
    for (int i = 0; i < n; ++i) {
        double e = 0.0;
        for (int c = 0; c < nc; ++c) {
            const float x = in[c][i];
            pk[c] = fmaxf(pk[c], fabsf(x));
            tp[c] = fmaxf(tp[c], gr_tp_push(&m->tpf, &m->tps[c], x));
            m->ms[c] = x * x + (m->ms[c] - x * x) * m->arms;
            double y = gr_bq_run(&m->ks, m->kst[c][0], x);
            y = gr_bq_run(&m->kh, m->kst[c][1], y);
            e += m->w[c] * y * y;
        }
        m->step_sum += e;
        if (++m->step_n == m->step_len) finish_step(m);
    }
    for (int c = 0; c < nc; ++c) {
        r->peak_db[c] = gr_gain_to_db(pk[c]);
        r->tp_db[c] = gr_gain_to_db(tp[c]);
        r->rms_db[c] = m->ms[c] > 1e-20f ? 10.0f * log10f(m->ms[c]) + 3.0103f : GR_DSP_FLOOR_DB;
        r->peak_max_db = fmaxf(r->peak_max_db, r->peak_db[c]);
        r->tp_max_db = fmaxf(r->tp_max_db, r->tp_db[c]);
    }
    r->seconds += n / m->rate;
    gr_dsp_flush_end(csr);
}

void gr_meter_read(const GrMeter* m, GrMeterRead* r) { *r = m->rd; }
