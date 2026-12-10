#include "dsp/gr_asrc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>

#define ASRC_PI 3.14159265358979323846
#define ONE     4294967296.0            /* 1.0 in 32.32 */

struct GrAsrc {
    int      ch, T;
    double   nominal;                   /* inputs per output */
    uint64_t step;                      /* 32.32, now */
    uint64_t frac;                      /* where the next output falls past the newest sample taken, 32.32 */
    uint32_t pos;                       /* write position in each channel's window */
    float*   h;                         /* (PHASES + 1) x T */
    float*   dh;                        /* PHASES x T: next phase minus this one */
    float*   hh;                        /* T: the filter of one output */
    float*   hist;                      /* per channel: 2 x T, written twice for one contiguous read */
};

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 64; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

GrAsrc* gr_asrc_create(double in_rate, double out_rate, int channels, int taps) {
    if (in_rate <= 0.0 || out_rate <= 0.0 || channels < 1 || channels > GR_ASRC_MAX_CH || taps < 32 || taps > 256 || (taps & 15)) return NULL;
    GrAsrc* a = (GrAsrc*)calloc(1, sizeof *a);
    if (!a) return NULL;
    a->ch = channels;
    a->T = taps;
    a->nominal = in_rate / out_rate;
    a->step = (uint64_t)(a->nominal * ONE + 0.5);
    const int T = taps;
    a->h = (float*)_mm_malloc((size_t)(GR_ASRC_PHASES + 1) * (size_t)T * sizeof(float), 16);
    a->dh = (float*)_mm_malloc((size_t)GR_ASRC_PHASES * (size_t)T * sizeof(float), 16);
    a->hh = (float*)_mm_malloc((size_t)T * sizeof(float), 16);
    a->hist = (float*)_mm_malloc((size_t)channels * 2u * (size_t)T * sizeof(float), 16);
    if (!a->h || !a->dh || !a->hh || !a->hist) { gr_asrc_free(a); return NULL; }
    /* Kaiser beta and cutoff by length: the transition band is what the length buys, put just under Nyquist */
    const double beta = T >= 128 ? 10.0 : T >= 64 ? 9.0 : 7.5;
    const double trans = (beta * 0.91 + 0.8) / (double)T;           /* about (A - 8) / (2.285 pi N), in Nyquists */
    const double fc = (a->nominal > 1.0 ? 1.0 / a->nominal : 1.0) * (1.0 - trans * 0.5);
    const double i0b = bessel_i0(beta), half = T / 2.0;
    double* c = (double*)malloc((size_t)T * sizeof(double));
    if (!c) { gr_asrc_free(a); return NULL; }
    for (int p = 0; p <= GR_ASRC_PHASES; ++p) {
        double sum = 0.0;
        const double tau = (T / 2 - 1) + (double)p / GR_ASRC_PHASES;
        for (int k = 0; k < T; ++k) {
            const double x = k - tau;
            const double s = fabs(x) < 1e-12 ? 1.0 : sin(ASRC_PI * fc * x) / (ASRC_PI * fc * x);
            const double u = x / half;
            const double w = fabs(u) < 1.0 ? bessel_i0(beta * sqrt(1.0 - u * u)) / i0b : 0.0;
            c[k] = s * w;
            sum += c[k];
        }
        for (int k = 0; k < T; ++k) a->h[(size_t)p * T + k] = (float)(c[k] / sum);     /* unity at DC, every phase */
    }
    free(c);
    for (int p = 0; p < GR_ASRC_PHASES; ++p)
        for (int k = 0; k < T; ++k) a->dh[(size_t)p * T + k] = a->h[(size_t)(p + 1) * T + k] - a->h[(size_t)p * T + k];
    gr_asrc_reset(a);
    return a;
}

void gr_asrc_free(GrAsrc* a) {
    if (!a) return;
    if (a->h) _mm_free(a->h);
    if (a->dh) _mm_free(a->dh);
    if (a->hh) _mm_free(a->hh);
    if (a->hist) _mm_free(a->hist);
    free(a);
}

void gr_asrc_reset(GrAsrc* a) {
    memset(a->hist, 0, (size_t)a->ch * 2u * (size_t)a->T * sizeof(float));
    a->pos = 0;
    a->frac = 0;
}

void gr_asrc_correct(GrAsrc* a, double correction) {
    if (correction < -0.05) correction = -0.05;
    if (correction > 0.05) correction = 0.05;
    a->step = (uint64_t)(a->nominal * (1.0 + correction) * ONE + 0.5);
}

double gr_asrc_step(const GrAsrc* a) { return (double)a->step / ONE; }
double gr_asrc_delay(const GrAsrc* a) { return a->T / 2 - 1; }
int    gr_asrc_taps(const GrAsrc* a) { return a->T; }

int gr_asrc_need(const GrAsrc* a, int n) {
    /* Each output first moves the position by one step; the whole samples it crosses are taken in */
    const uint64_t end = a->frac + a->step * (uint64_t)n;
    return (int)(end >> 32);
}

static inline float dot(const float* x, const float* h, int T) {
    __m128 a0 = _mm_setzero_ps(), a1 = _mm_setzero_ps(), a2 = _mm_setzero_ps(), a3 = _mm_setzero_ps();
    for (int k = 0; k < T; k += 16) {
        a0 = _mm_add_ps(a0, _mm_mul_ps(_mm_loadu_ps(x + k),      _mm_load_ps(h + k)));
        a1 = _mm_add_ps(a1, _mm_mul_ps(_mm_loadu_ps(x + k + 4),  _mm_load_ps(h + k + 4)));
        a2 = _mm_add_ps(a2, _mm_mul_ps(_mm_loadu_ps(x + k + 8),  _mm_load_ps(h + k + 8)));
        a3 = _mm_add_ps(a3, _mm_mul_ps(_mm_loadu_ps(x + k + 12), _mm_load_ps(h + k + 12)));
    }
    __m128 s = _mm_add_ps(_mm_add_ps(a0, a1), _mm_add_ps(a2, a3));
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 1));
    return _mm_cvtss_f32(s);
}

void gr_asrc_process(GrAsrc* a, const float* const* in, float* const* out, int n) {
    const int T = a->T, ch = a->ch;
    int at = 0;
    for (int j = 0; j < n; ++j) {
        a->frac += a->step;
        int adv = (int)(a->frac >> 32);
        a->frac &= 0xFFFFFFFFull;
        for (; adv > 0; --adv) {
            for (int c = 0; c < ch; ++c) {
                float* hist = a->hist + (size_t)c * 2u * (size_t)T;
                const float s = in[c][at];
                hist[a->pos] = s;
                hist[a->pos + T] = s;
            }
            at++;
            if (++a->pos == (uint32_t)T) a->pos = 0;
        }
        /* The filter for this position: the nearest phase below, moved toward the next one */
        const uint64_t f = a->frac * GR_ASRC_PHASES;                   /* 32.32 of phases */
        const int p = (int)(f >> 32);
        const float t = (float)((double)(f & 0xFFFFFFFFull) / ONE);
        const float* h0 = a->h + (size_t)p * T;
        const float* d0 = a->dh + (size_t)p * T;
        const __m128 tv = _mm_set1_ps(t);
        for (int k = 0; k < T; k += 4) _mm_store_ps(a->hh + k, _mm_add_ps(_mm_load_ps(h0 + k), _mm_mul_ps(tv, _mm_load_ps(d0 + k))));
        for (int c = 0; c < ch; ++c) out[c][j] = dot(a->hist + (size_t)c * 2u * (size_t)T + a->pos, a->hh, T);
    }
}
