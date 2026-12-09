#include "asio/gr_resample.h"
#include <math.h>
#define GR_PI 3.14159265358979323846
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>

#define BETA   9.0                  /* Kaiser: about -90 dB of stopband */
#define CUT    0.955                /* the cutoff, as a part of the lower Nyquist */

static uint32_t gcd(uint32_t a, uint32_t b) { while (b) { const uint32_t t = a % b; a = b; b = t; } return a; }

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 64; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

bool gr_rs_init(GrRs* r, uint32_t in_rate, uint32_t out_rate, uint32_t channels) {
    memset(r, 0, sizeof *r);
    if (!in_rate || !out_rate || !channels) return false;
    const uint32_t g = gcd(in_rate, out_rate);
    r->L = out_rate / g;
    r->M = in_rate / g;
    r->channels = channels;
    r->bypass = r->L == r->M;
    /* Taps: 128, times the ratio when going down, so the transition is always 9% of the lower Nyquist */
    uint32_t taps = GR_RS_TAPS;
    if (r->M > r->L) taps = (uint32_t)((uint64_t)GR_RS_TAPS * r->M / r->L + 15u) & ~15u;
    if (taps > 1024) taps = 1024;
    r->taps = r->bypass ? 16 : taps;
    const uint32_t T = r->taps;
    r->hist = (float*)_mm_malloc((size_t)channels * 2u * T * sizeof(float), 16);
    if (!r->hist) return false;
    if (r->bypass) { gr_rs_reset(r); return true; }
    if (r->L > 4096) { gr_rs_free(r); return false; }   /* rates with no small common measure: not offered */
    r->h = (float*)_mm_malloc((size_t)r->L * T * sizeof(float), 16);
    if (!r->h) { gr_rs_free(r); return false; }
    const double fc = (r->L < r->M ? (double)r->L / r->M : 1.0) * CUT;
    const double i0b = bessel_i0(BETA), half = T / 2.0;
    for (uint32_t p = 0; p < r->L; ++p) {
        double c[1024], sum = 0.0;
        const double tau = (T / 2 - 1) + (double)p / r->L;
        for (int k = 0; k < (int)T; ++k) {
            const double x = k - tau;
            const double s = fabs(x) < 1e-12 ? 1.0 : sin(GR_PI * fc * x) / (GR_PI * fc * x);
            const double u = x / half;
            const double w = fabs(u) < 1.0 ? bessel_i0(BETA * sqrt(1.0 - u * u)) / i0b : 0.0;
            c[k] = s * w;
            sum += c[k];
        }
        for (int k = 0; k < (int)T; ++k) r->h[(size_t)p * T + k] = (float)(c[k] / sum);   /* unity at DC, every phase */
    }
    gr_rs_reset(r);
    return true;
}

void gr_rs_free(GrRs* r) {
    if (r->h) _mm_free(r->h);
    if (r->hist) _mm_free(r->hist);
    memset(r, 0, sizeof *r);
}

void gr_rs_reset(GrRs* r) {
    if (r->hist) memset(r->hist, 0, (size_t)r->channels * 2u * r->taps * sizeof(float));
    r->pos = 0;
    r->phase = 0;
    r->need = 0;
}

uint32_t gr_rs_delay_in(const GrRs* r) { return r->bypass ? 0 : r->taps / 2; }

void gr_rs_plan_out(GrRs* r, uint32_t outputs, GrRsPlan* p) {
    p->outputs = outputs;
    p->inputs = 0;
    p->tail = 0;
    if (r->bypass) { p->inputs = outputs; return; }
    for (uint32_t j = 0; j < outputs; ++j) {
        p->adv[j] = (uint16_t)r->need;
        p->inputs += r->need;
        p->ph[j] = (uint16_t)r->phase;
        r->phase += r->M;
        r->need = r->phase / r->L;
        r->phase %= r->L;
    }
}

void gr_rs_plan_in(GrRs* r, uint32_t inputs, uint32_t max_out, GrRsPlan* p) {
    p->outputs = 0;
    p->inputs = inputs;
    p->tail = 0;
    if (r->bypass) { p->outputs = inputs < max_out ? inputs : max_out; p->inputs = p->outputs; return; }
    uint32_t rem = inputs, j = 0;
    while (j < max_out && r->need <= rem) {
        p->adv[j] = (uint16_t)r->need;
        rem -= r->need;
        p->ph[j] = (uint16_t)r->phase;
        j++;
        r->phase += r->M;
        r->need = r->phase / r->L;
        r->phase %= r->L;
    }
    p->outputs = j;
    p->tail = rem;                       /* fewer than the next output needs (max_out is sized so) */
    r->need -= rem < r->need ? rem : r->need;
}

static inline float dot(const float* x, const float* h, uint32_t T) {
    __m128 a0 = _mm_setzero_ps(), a1 = _mm_setzero_ps(), a2 = _mm_setzero_ps(), a3 = _mm_setzero_ps();
    for (uint32_t k = 0; k < T; k += 16) {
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

void gr_rs_run(GrRs* r, uint32_t ch, const GrRsPlan* p, const float* in, float* out) {
    if (r->bypass) { memcpy(out, in, (size_t)p->outputs * sizeof(float)); return; }
    const uint32_t T = r->taps;
    float* hist = r->hist + (size_t)ch * 2u * T;
    uint32_t pos = r->pos, at = 0;
    for (uint32_t j = 0; j < p->outputs; ++j) {
        for (uint32_t a = p->adv[j]; a; --a) {
            const float s = in[at++];
            hist[pos] = s;
            hist[pos + T] = s;
            if (++pos == T) pos = 0;
        }
        out[j] = dot(hist + pos, r->h + (size_t)p->ph[j] * T, T);
    }
    for (uint32_t a = p->tail; a; --a) {
        const float s = in[at++];
        hist[pos] = s;
        hist[pos + T] = s;
        if (++pos == T) pos = 0;
    }
}

void gr_rs_commit(GrRs* r, const GrRsPlan* p) {
    if (!r->bypass) r->pos = (uint32_t)((r->pos + p->inputs) % r->taps);
}
