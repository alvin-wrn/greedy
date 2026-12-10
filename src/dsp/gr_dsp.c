#include "dsp/gr_dsp.h"
#include <string.h>
#include <xmmintrin.h>

float gr_dsp_coef(float ms, double rate) { return gr_dsp_coef_every(ms, rate, 1); }

float gr_dsp_coef_every(float ms, double rate, int every) {
    if (!(ms > 0.0f)) return 0.0f;
    return (float)exp(-(double)every / (ms * 1e-3 * rate));
}

/* MXCSR bit 15 flushes results to zero, bit 6 reads denormal inputs as zero */
unsigned gr_dsp_flush_begin(void) {
    const unsigned saved = _mm_getcsr();
    _mm_setcsr(saved | 0x8040u);
    return saved;
}

void gr_dsp_flush_end(unsigned saved) { _mm_setcsr(saved); }

/* ---- Second-order sections ---- */

/* The analog prototype, s normalised to radians per sample: (n2 s^2 + n1 s + n0) / (s^2 + d1 s + d0) */
typedef struct Proto { double n2, n1, n0, d1, d0; } Proto;

static Proto proto(GrBqShape shape, double w0, double q, double gain_db) {
    const double A = pow(10.0, gain_db / 40.0), sA = sqrt(A), w2 = w0 * w0;
    Proto p = { 0, 0, 0, w0 / q, w2 };
    switch (shape) {
    case GR_BQ_BELL:      p.n2 = 1; p.n1 = w0 * A / q; p.n0 = w2; p.d1 = w0 / (A * q); break;
    case GR_BQ_LOWSHELF:  p.n2 = 1; p.n1 = sA * w0 / q; p.n0 = A * w2; p.d1 = w0 / (sA * q); p.d0 = w2 / A; break;
    case GR_BQ_HIGHSHELF: p.n2 = A * A; p.n1 = A * sA * w0 / q; p.n0 = A * w2; p.d1 = sA * w0 / q; p.d0 = A * w2; break;
    case GR_BQ_LOWPASS:   p.n0 = w2; break;
    case GR_BQ_HIGHPASS:  p.n2 = 1; break;
    case GR_BQ_NOTCH:     p.n2 = 1; p.n0 = w2; break;
    case GR_BQ_BANDPASS:  p.n1 = w0 / q; break;
    }
    return p;
}

static double proto_mag2(const Proto* p, double W) {
    const double W2 = W * W, nr = p->n0 - p->n2 * W2, ni = p->n1 * W, dr = p->d0 - W2, di = p->d1 * W;
    return (nr * nr + ni * ni) / (dr * dr + di * di);
}

static double clamp_freq(double f, double rate) { return GR_CLAMP(f, 1.0, 0.49 * rate); }

double gr_bq_analog_mag2(GrBqShape shape, double freq, double q, double gain_db, double f) {
    /* the prototype does not depend on the rate: scale both frequencies by the same 1 Hz */
    const Proto p = proto(shape, 2.0 * GR_DSP_PI * freq, GR_CLAMP(q, 0.05, 100.0), gain_db);
    return proto_mag2(&p, 2.0 * GR_DSP_PI * f);
}

/* |B(e^jw)|^2 of b0 + b1 z^-1 + b2 z^-2 is B0 p0 + B1 p1 + B2 p2 with p1 = sin^2(w/2), p0 = 1 - p1,
   p2 = 4 p0 p1, B0 = (b0+b1+b2)^2, B1 = (b0-b1+b2)^2, B2 = -4 b0 b2: linear in the three B, which is
   what lets three magnitudes fix a numerator */
double gr_bq_mag2(const GrBiquad* b, double w) {
    const double s = sin(0.5 * w), p1 = s * s, p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double nb0 = b->b0 + b->b1 + b->b2, nb1 = b->b0 - b->b1 + b->b2;
    const double da0 = 1.0 + b->a1 + b->a2, da1 = 1.0 - b->a1 + b->a2;
    const double num = nb0 * nb0 * p0 + nb1 * nb1 * p1 - 4.0 * b->b0 * b->b2 * p2;
    const double den = da0 * da0 * p0 + da1 * da1 * p1 - 4.0 * b->a2 * p2;
    return num / den;
}

/* Poles from a natural frequency wp and damping z (mapped by z = e^s, real or complex), then the numerator
   that matches the analog magnitude at DC, Nyquist and w0. False when no real numerator does (the match at
   w0 is then only approached). */
static bool solve(const Proto* p, double w0, double wp, double z, GrBiquad* b) {
    const double e = exp(-z * wp);
    b->a1 = z < 1.0 ? -2.0 * e * cos(wp * sqrt(1.0 - z * z)) : -2.0 * e * cosh(wp * sqrt(z * z - 1.0));
    b->a2 = e * e;
    const double A0 = (1.0 + b->a1 + b->a2) * (1.0 + b->a1 + b->a2), A1 = (1.0 - b->a1 + b->a2) * (1.0 - b->a1 + b->a2), A2 = -4.0 * b->a2;
    const double B0 = proto_mag2(p, 0.0) * A0, B1 = proto_mag2(p, GR_DSP_PI) * A1;
    const double s = sin(0.5 * w0), p1 = s * s, p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double T = proto_mag2(p, w0) * (A0 * p0 + A1 * p1 + A2 * p2);
    const double B2 = (T - B0 * p0 - B1 * p1) / p2;
    /* Back to coefficients: sqrt(B0) = N(1), sqrt(B1) = N(-1) (both positive for a minimum-phase numerator),
       b0 b2 = -B2/4; b0 and b2 are the roots of t^2 - (b0+b2) t + b0 b2, the larger first */
    const double W = sqrt(B0), V = sqrt(B1), S = 0.5 * (W + V), P = -0.25 * B2;
    const double disc = S * S - 4.0 * P;
    b->b1 = 0.5 * (W - V);
    b->b0 = 0.5 * (S + sqrt(disc > 0.0 ? disc : 0.0));
    b->b2 = S - b->b0;
    return disc >= -1e-12 * S * S;
}

/* The fit: 16 points log-spaced from w0/4 to just under Nyquist, plus DC, w0 and Nyquist themselves, each
   with its sin^2 terms, the analog |H|^2 (0: a zero to hold) and a weight */
#define FIT_N   16
#define FIT_MAX (FIT_N + 3)

typedef struct Fit {
    double p0[FIT_MAX], p1[FIT_MAX], p2[FIT_MAX], t[FIT_MAX], wt[FIT_MAX];
    int    n;
} Fit;

static void fit_add(Fit* f, const Proto* p, double w, double wt) {
    const double s = sin(0.5 * w), t = proto_mag2(p, w);
    const int i = f->n++;
    f->p1[i] = s * s; f->p0[i] = 1.0 - s * s; f->p2[i] = 4.0 * f->p0[i] * f->p1[i];
    f->t[i] = t > 1e-24 ? t : 0.0;
    f->wt[i] = wt;
}

static double den_at(const GrBiquad* b, const Fit* f, int i) {
    const double da0 = 1.0 + b->a1 + b->a2, da1 = 1.0 - b->a1 + b->a2;
    return da0 * da0 * f->p0[i] + da1 * da1 * f->p1[i] - 4.0 * b->a2 * f->p2[i];
}

static double mag2_at(const GrBiquad* b, const Fit* f, int i) {
    const double nb0 = b->b0 + b->b1 + b->b2, nb1 = b->b0 - b->b1 + b->b2;
    return (nb0 * nb0 * f->p0[i] + nb1 * nb1 * f->p1[i] - 4.0 * b->b0 * b->b2 * f->p2[i]) / den_at(b, f, i);
}

/* The poles of natural frequency e^lwp and damping e^lz, then the numerator. |N|^2 = B0 p0 + B1 p1 + B2 p2
   is linear in B: DC fixes B0 and the magnitude at w0 ties B2 to B1, both exactly, and B1 (the magnitude at
   Nyquist) is the one left free: chosen by least squares on the relative error over the grid, in closed
   form. Then realised as the minimum-phase numerator with those magnitudes. Point dc and point wc of the fit
   are DC and w0. */
static bool fit_design(const Fit* f, int dc, int wc, double lwp, double lz, GrBiquad* b) {
    const double wp = exp(lwp), z = exp(lz), e = exp(-z * wp);
    b->a1 = z < 1.0 ? -2.0 * e * cos(wp * sqrt(1.0 - z * z)) : -2.0 * e * cosh(wp * sqrt(z * z - 1.0));
    b->a2 = e * e;
    const double B0 = f->t[dc] * den_at(b, f, dc);
    const double c = (f->t[wc] * den_at(b, f, wc) - B0 * f->p0[wc]) / f->p2[wc], r = f->p1[wc] / f->p2[wc];
    double saa = 0.0, sab = 0.0;                        /* B2 = c - r B1 */
    for (int i = 0; i < f->n; ++i) {
        if (i == dc || i == wc || f->t[i] <= 0.0) continue;
        const double k = f->wt[i] / (f->t[i] * den_at(b, f, i));
        const double ai = k * (f->p1[i] - r * f->p2[i]), bi = k * (B0 * f->p0[i] + c * f->p2[i]) - f->wt[i];
        saa += ai * ai; sab += ai * bi;
    }
    if (!(saa > 0.0)) return false;
    const double B1 = fmax(-sab / saa, 0.0), B2 = c - r * B1;
    const double W = sqrt(fmax(B0, 0.0)), V = sqrt(B1), S = 0.5 * (W + V), P = -0.25 * B2;
    const double disc = S * S - 4.0 * P;
    b->b1 = 0.5 * (W - V);
    b->b0 = 0.5 * (S + sqrt(disc > 0.0 ? disc : 0.0));
    b->b2 = S - b->b0;
    return true;
}

/* ln x for positive normal doubles, to about 2e-11: the exponent, the mantissa folded into [0.71, 1.41),
   and the odd series of ln((1+t)/(1-t)) to t^11. Several times cheaper than log() and the fit takes ~20 a step. */
static double ln_fast(double x) {
    union { double d; uint64_t u; } v;
    v.d = x;
    int e = (int)((v.u >> 52) & 0x7FF) - 1023;
    v.u = (v.u & 0x000FFFFFFFFFFFFFull) | 0x3FF0000000000000ull;
    double m = v.d;
    if (m > 1.4142135623730951) { m *= 0.5; ++e; }
    const double t = (m - 1.0) / (m + 1.0), t2 = t * t;
    const double s = t * (2.0 + t2 * (2.0 / 3.0 + t2 * (2.0 / 5.0 + t2 * (2.0 / 7.0 + t2 * (2.0 / 9.0 + t2 * (2.0 / 11.0))))));
    return e * 0.69314718055994531 + s;
}

static double fit_err(const Fit* f, const GrBiquad* b, double* e) {
    double s = 0.0;
    for (int i = 0; i < f->n; ++i) {
        if (f->t[i] <= 0.0) { e[i] = 0.0; continue; }
        const double m = mag2_at(b, f, i) / f->t[i];
        e[i] = (m > 1e-300 && m < 1e300 ? ln_fast(m) : 50.0) * f->wt[i];
        s += e[i] * e[i];
    }
    return s;
}

static double fit_eval(const Fit* f, double lwp, double lz, double* e, GrBiquad* b) {
    if (!fit_design(f, FIT_N, FIT_N + 1, lwp, lz, b)) { for (int i = 0; i < f->n; ++i) e[i] = 0.0; return 1e300; }
    return fit_err(f, b, e);
}

/* The design. The analog poles mapped exactly and a numerator matching three magnitudes (DC, Nyquist, w0)
   is the starting point, and the answer low in the band, where it is already within thousandths of a dB.
   Higher up those poles leave the skirts off by up to a few dB on wide or high bands; there the poles'
   frequency and damping and the numerator's Nyquist magnitude are fitted to the analog magnitude on the
   grid (Gauss-Newton on the poles, the numerator in closed form for each), DC and w0 staying exact: a
   bell's peak, a cut's -3 dB and a notch's zero do not move. What remains is the one thing no digital
   filter can follow: its magnitude is flat at Nyquist, the analog one is not, so wide or high bands still
   part from the analog curve in the top half-octave (tools/gr_dsptest.c prints by how much). A design costs
   about 1 us low in the band and a few us near Nyquist. */
GrBiquad gr_bq_design(GrBqShape shape, double freq, double q, double gain_db, double rate) {
    return gr_bq_design_warm(shape, freq, q, gain_db, rate, NULL);
}

GrBiquad gr_bq_design_warm(GrBqShape shape, double freq, double q, double gain_db, double rate, double* hint) {
    const double w0 = 2.0 * GR_DSP_PI * clamp_freq(freq, rate) / rate;
    q = GR_CLAMP(q, 0.05, 100.0);
    const Proto p = proto(shape, w0, q, gain_db);
    const double wp = sqrt(p.d0), z0 = p.d1 / (2.0 * wp);
    Fit f;
    f.n = 0;
    const double wa = 0.25 * w0, wb = 0.995 * GR_DSP_PI, step = pow(wb / wa, 1.0 / (FIT_N - 1.0));
    double wg = wa;
    for (int i = 0; i < FIT_N; ++i, wg *= step) fit_add(&f, &p, wg, 1.0);
    fit_add(&f, &p, 0.0, 1.0);
    fit_add(&f, &p, w0, 1.0);
    fit_add(&f, &p, GR_DSP_PI, 1.0);
    /* Errors count less where the curve is far down: 0.9 at its top, 0.5 20 dB below, 0.1 40 dB below */
    double tmax = 0.0;
    for (int i = 0; i < f.n; ++i) tmax = fmax(tmax, f.t[i]);
    for (int i = 0; i < f.n; ++i) if (f.t[i] > 0.0) f.wt[i] = 1.0 / (1.0 + 0.1 * sqrt(tmax / f.t[i]));
    GrBiquad b3, best, t;
    double e[FIT_MAX], ea[FIT_MAX], eb[FIT_MAX], en[FIT_MAX];
    solve(&p, w0, wp, z0, &b3);
    const double E3 = fit_err(&f, &b3, e);
    double M3 = 0.0;
    for (int i = 0; i < f.n; ++i) M3 = fmax(M3, fabs(e[i]));
    if (M3 < 5e-4) { if (hint) hint[0] = hint[1] = 0.0; return b3; }      /* within 0.004 dB everywhere */
    const double ax0 = log(wp), ax1 = log(z0);
    double x0 = ax0, x1 = ax1;
    double E = fit_eval(&f, x0, x1, e, &best);
    bool warm_start = false;
    if (hint && (hint[0] != 0.0 || hint[1] != 0.0)) {  /* where the last design of a glide ended: a step or two away */
        const double Eh = fit_eval(&f, ax0 + hint[0], ax1 + hint[1], en, &t);
        if (Eh < E) { x0 = ax0 + hint[0]; x1 = ax1 + hint[1]; E = Eh; best = t; memcpy(e, en, sizeof e); warm_start = true; }
    }
    if (E >= 1e300) { if (hint) hint[0] = hint[1] = 0.0; return b3; }
    for (int it = 0; it < (warm_start ? 3 : 8); ++it) {
        const double h = 1e-5;
        fit_eval(&f, x0 + h, x1, ea, &t);
        fit_eval(&f, x0, x1 + h, eb, &t);
        double a00 = 0, a01 = 0, a11 = 0, g0 = 0, g1 = 0;
        for (int i = 0; i < f.n; ++i) {
            const double j0 = (ea[i] - e[i]) / h, j1 = (eb[i] - e[i]) / h;
            a00 += j0 * j0; a01 += j0 * j1; a11 += j1 * j1; g0 += j0 * e[i]; g1 += j1 * e[i];
        }
        const double det = a00 * a11 - a01 * a01;
        if (!(fabs(det) > 1e-18)) break;
        double d0 = -(a11 * g0 - a01 * g1) / det, d1 = -(-a01 * g0 + a00 * g1) / det;
        const double big = fmax(fabs(d0), fabs(d1));
        if (big > 0.5) { d0 *= 0.5 / big; d1 *= 0.5 / big; }
        bool took = false;
        for (double lam = 1.0; lam > 0.05; lam *= 0.5) {
            const double En = fit_eval(&f, x0 + lam * d0, x1 + lam * d1, en, &t);
            if (En < E) {
                x0 += lam * d0; x1 += lam * d1;
                took = E - En > 1e-3 * E;               /* keep going only while it pays */
                E = En; best = t;
                memcpy(e, en, sizeof e);
                break;
            }
        }
        if (!took) break;
    }
    double M = 0.0;                                     /* the fit wins only if its worst point is better too */
    for (int i = 0; i < f.n; ++i) M = fmax(M, fabs(e[i]));
    const bool fitted = E < E3 && M < M3;
    if (hint) { hint[0] = fitted ? x0 - ax0 : 0.0; hint[1] = fitted ? x1 - ax1 : 0.0; }
    return fitted ? best : b3;
}

void gr_butter_q(int order, double* q) {
    for (int k = 1; k <= order / 2; ++k) q[k - 1] = 1.0 / (2.0 * sin((2 * k - 1) * GR_DSP_PI / (2.0 * order)));
}

/* ---- True peak ---- */

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 50; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

void gr_tp_design(GrTpFilter* f) {
    const double beta = 4.5, i0b = bessel_i0(beta);
    for (int k = 1; k < 4; ++k) {
        double sum = 0.0, h[GR_TP_TAPS];
        for (int j = 0; j < GR_TP_TAPS; ++j) {
            const int i = 4 * j + k;                    /* tap of the 4x filter, centred on 24 */
            const double t = (i - 24) / 4.0, r = (i - 24) / 24.0;
            const double sinc = sin(GR_DSP_PI * t) / (GR_DSP_PI * t);
            h[j] = sinc * bessel_i0(beta * sqrt(fmax(0.0, 1.0 - r * r))) / i0b;
            sum += h[j];
        }
        for (int j = 0; j < GR_TP_TAPS; ++j) f->h[k - 1][j] = (float)(h[j] / sum);
    }
}
