#include "dsp/gr_fft.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846

bool gr_fft_init(GrFft* f, int n) {
    memset(f, 0, sizeof *f);
    if (n < 16 || n > 8192 || (n & (n - 1))) return false;
    const int m = n / 2;
    f->n = n; f->m = m;
    f->cs = (float*)malloc(sizeof(float) * (size_t)m);
    f->rc = (float*)malloc(sizeof(float) * 2 * (size_t)(m + 1));
    f->rev = (int*)malloc(sizeof(int) * (size_t)m);
    f->wr = (float*)malloc(sizeof(float) * (size_t)m);
    f->wi = (float*)malloc(sizeof(float) * (size_t)m);
    if (!f->cs || !f->rc || !f->rev || !f->wr || !f->wi) { gr_fft_free(f); return false; }
    for (int k = 0; k < m / 2; ++k) { f->cs[2 * k] = (float)cos(2.0 * PI * k / m); f->cs[2 * k + 1] = (float)sin(2.0 * PI * k / m); }
    for (int k = 0; k <= m; ++k) { f->rc[2 * k] = (float)cos(PI * k / m); f->rc[2 * k + 1] = (float)sin(PI * k / m); }
    int bits = 0;
    while ((1 << bits) < m) ++bits;
    for (int i = 0; i < m; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
        f->rev[i] = r;
    }
    return true;
}

void gr_fft_free(GrFft* f) {
    free(f->cs); free(f->rc); free(f->rev); free(f->wr); free(f->wi);
    memset(f, 0, sizeof *f);
}

/* In place on wr/wi (already bit-reversed): e^-j forward */
static void cfft(const GrFft* f, float* xr, float* xi) {
    const int m = f->m;
    for (int len = 2; len <= m; len <<= 1) {
        const int half = len >> 1, step = m / len;
        for (int i = 0; i < m; i += len) {
            for (int j = 0; j < half; ++j) {
                const float c = f->cs[2 * j * step], s = f->cs[2 * j * step + 1];
                const int a = i + j, b = a + half;
                const float tr = c * xr[b] + s * xi[b], ti = c * xi[b] - s * xr[b];
                xr[b] = xr[a] - tr; xi[b] = xi[a] - ti;
                xr[a] += tr; xi[a] += ti;
            }
        }
    }
}

void gr_fft_forward(GrFft* f, const float* in, float* re, float* im) {
    const int m = f->m;
    float* zr = f->wr, *zi = f->wi;
    for (int k = 0; k < m; ++k) { zr[f->rev[k]] = in[2 * k]; zi[f->rev[k]] = in[2 * k + 1]; }
    cfft(f, zr, zi);
    /* The even samples' spectrum E and the odd ones' O from Z and its mirror, then X = E + W^k O */
    for (int k = 0; k <= m; ++k) {
        const int a = k == m ? 0 : k, b = k == 0 ? 0 : m - k;
        const float ar = zr[a], ai = zi[a], br = zr[b], bi = zi[b];
        const float er = 0.5f * (ar + br), ei = 0.5f * (ai - bi);
        const float orr = 0.5f * (ai + bi), oi = -0.5f * (ar - br);
        const float c = f->rc[2 * k], s = f->rc[2 * k + 1];
        re[k] = er + c * orr + s * oi;
        im[k] = ei + c * oi - s * orr;
    }
    im[0] = 0.0f; im[m] = 0.0f;
}

void gr_fft_inverse(GrFft* f, const float* re, const float* im, float* out) {
    const int m = f->m;
    float* zr = f->wr, *zi = f->wi;
    /* Z = E + jO, conjugated for the inverse through the forward transform */
    for (int k = 0; k < m; ++k) {
        const float xr = re[k], xi = im[k], yr = re[m - k], yi = im[m - k];
        const float er = 0.5f * (xr + yr), ei = 0.5f * (xi - yi);
        const float dr = 0.5f * (xr - yr), di = 0.5f * (xi + yi);
        const float c = f->rc[2 * k], s = f->rc[2 * k + 1];
        const float orr = dr * c - di * s, oi = dr * s + di * c;
        zr[f->rev[k]] = er - oi;
        zi[f->rev[k]] = -(ei + orr);
    }
    cfft(f, zr, zi);
    const float sc = 1.0f / (float)m;
    for (int k = 0; k < m; ++k) { out[2 * k] = zr[k] * sc; out[2 * k + 1] = -zi[k] * sc; }
}
