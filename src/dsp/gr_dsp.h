#ifndef GR_DSP_H
#define GR_DSP_H

/* What the audio processors share: decibels, fast logarithms for per-sample gain sums, one-pole time
   constants, the denormal guard, second-order filters designed against their analog prototype, and the
   4x interpolator that finds the peaks between samples (true peak, ITU-R BS.1770-4 Annex 2).

   Every processor works on float32 blocks of 1..GR_DSP_MAX_BLOCK samples, one pointer per channel (not
   interleaved), and never allocates, locks or calls the system while processing: memory is taken when it
   is created. Parameters are plain structs the UI fills and hands over; each field is one aligned 32-bit
   store, and the processor takes them at the start of a block and glides to them, so a control thread may
   set them while audio runs. */

#include "base/gr_base.h"
#include <math.h>

#define GR_DSP_MAX_CH     8
#define GR_DSP_MAX_BLOCK  4096
#define GR_DSP_MIN_RATE   8000.0
#define GR_DSP_MAX_RATE   384000.0
#define GR_DSP_PI         3.14159265358979323846
#define GR_DSP_FLOOR_DB   (-200.0f)          /* what silence reads, instead of minus infinity */
#define GR_DB_PER_LOG2    6.02059991f        /* 20 log10(2) */

static inline float gr_db_to_gain(float db) { return powf(10.0f, db * 0.05f); }
static inline float gr_gain_to_db(float g)  { return g > 1e-10f ? 20.0f * log10f(g) : GR_DSP_FLOOR_DB; }

/* log2 for positive normal floats, within 1e-6 (6e-6 dB): an exponent and an odd series in (m-1)/(m+1)
   with the mantissa folded into [0.71, 1.41). Gain computers take one per sample; logf is several times dearer. */
static inline float gr_log2_fast(float x) {
    union { float f; uint32_t u; } v;
    v.f = x;
    int e = (int)((v.u >> 23) & 0xFFu) - 127;
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;
    float m = v.f;
    if (m > 1.41421356f) { m *= 0.5f; e += 1; }
    const float t = (m - 1.0f) / (m + 1.0f), t2 = t * t;
    return (float)e + t * (2.88539008f + t2 * (0.961796694f + t2 * (0.577078016f + t2 * 0.412198583f)));
}

/* 2^x to about 2e-7 relative: the nearest integer into the exponent, a short Taylor series for the rest */
static inline float gr_exp2_fast(float x) {
    x = GR_CLAMP(x, -126.0f, 126.0f);
    const float fi = floorf(x + 0.5f), y = (x - fi) * 0.693147181f;
    const float p = 1.0f + y * (1.0f + y * (0.5f + y * (0.166666667f + y * (0.0416666667f + y * (0.00833333333f + y * 0.00138888889f)))));
    union { uint32_t u; float f; } v;
    v.u = (uint32_t)((int)fi + 127) << 23;
    return p * v.f;
}

static inline float gr_db_fast(float g)      { return GR_DB_PER_LOG2 * gr_log2_fast(g + 1e-30f); }
static inline float gr_gain_fast(float db)   { return gr_exp2_fast(db * (1.0f / GR_DB_PER_LOG2)); }

/* The per-sample factor of a one-pole smoother with time constant ms (63% of a step in ms); 0 when ms <= 0 */
float gr_dsp_coef(float ms, double rate);
/* The same for a smoother stepped once every `every` samples */
float gr_dsp_coef_every(float ms, double rate, int every);

/* Flush-to-zero and denormals-are-zero for the length of a process call, restored after: recursive filters
   decaying into denormals would otherwise cost a hundred times more per sample */
unsigned gr_dsp_flush_begin(void);
void     gr_dsp_flush_end(unsigned saved);

/* ---- Second-order sections --------------------------------------------------------------------------

   Designed against the analog prototype's magnitude instead of by the bilinear transform, which squeezes
   every curve towards Nyquist (a 16 kHz +12 dB bell at 48 kHz reads +1.2 dB at 20 kHz where the analog one
   reads +6.6). The start is the analog poles mapped exactly (z = e^sT) with the numerator solved so the
   magnitude equals the analog one at DC, Nyquist and the design frequency (the idea of M. Vicanek's
   "matched second order digital filters", 2016, derived again here); high in the band the poles and the
   Nyquist magnitude are then fitted to the analog curve, DC and the design frequency kept exact (see
   gr_dsp.c). No oversampling, no latency, the cost of one biquad per sample. Coefficients are double: a
   20 Hz section at 192 kHz has poles within 1e-3 of the unit circle, and runs in double too. */

typedef enum GrBqShape {
    GR_BQ_BELL, GR_BQ_LOWSHELF, GR_BQ_HIGHSHELF, GR_BQ_LOWPASS, GR_BQ_HIGHPASS, GR_BQ_NOTCH, GR_BQ_BANDPASS
} GrBqShape;

typedef struct GrBiquad { double b0, b1, b2, a1, a2; } GrBiquad;     /* a0 = 1 */

/* freq in Hz (kept within 1 Hz..0.49 rate), q as RBJ's (0.7071 = Butterworth; shelves: 0.7071 = no bump),
   gain in dB for bells and shelves (the bell's peak; a shelf's plateau, half of it at freq) */
GrBiquad gr_bq_design(GrBqShape shape, double freq, double q, double gain_db, double rate);
/* The same, starting the fit where the last one ended: hint (two doubles, zeros at first) is read and
   updated; a glide redesigning every few ms then costs a fraction of a cold design */
GrBiquad gr_bq_design_warm(GrBqShape shape, double freq, double q, double gain_db, double rate, double* hint);
/* The analog prototype's magnitude squared at f Hz, for checking the design */
double   gr_bq_analog_mag2(GrBqShape shape, double freq, double q, double gain_db, double f);
/* A section's magnitude squared at w radians per sample */
double   gr_bq_mag2(const GrBiquad* b, double w);
/* The Q of each section of an even-order Butterworth filter (order/2 values) */
void     gr_butter_q(int order, double* q);
static inline GrBiquad gr_bq_identity(void) { GrBiquad b = { 1.0, 0.0, 0.0, 0.0, 0.0 }; return b; }

/* Transposed direct form II, the state two doubles */
static inline double gr_bq_run(const GrBiquad* b, double* s, double x) {
    const double y = b->b0 * x + s[0];
    s[0] = b->b1 * x - b->a1 * y + s[1];
    s[1] = b->b2 * x - b->a2 * y;
    return y;
}

/* ---- True peak --------------------------------------------------------------------------------------

   BS.1770-4's way: oversample 4x with a low-pass interpolator and take the largest magnitude. Ours is
   48 taps (12 per phase) of a Kaiser-windowed sinc (beta 4.5) cut at the original Nyquist, a Nyquist filter
   so phase 0 is the sample itself; each phase sums to exactly 1. Flat within 0.03 dB to 0.75 of Nyquist.
   Pushing sample n returns the peak of the interval [n-6, n-5): the interpolator delays by 6 samples. */

#define GR_TP_TAPS   12
#define GR_TP_DELAY  6

typedef struct GrTpFilter { float h[3][GR_TP_TAPS]; } GrTpFilter;    /* phases 1..3 (phase 0 is the sample) */
typedef struct GrTpState  { float x[2 * GR_TP_TAPS]; int pos; } GrTpState;

void gr_tp_design(GrTpFilter* f);

static inline float gr_tp_push(const GrTpFilter* f, GrTpState* s, float in) {
    s->pos = s->pos ? s->pos - 1 : GR_TP_TAPS - 1;
    s->x[s->pos] = s->x[s->pos + GR_TP_TAPS] = in;
    const float* x = s->x + s->pos;                     /* x[j] is sample n-j */
    float p1 = 0.0f, p2 = 0.0f, p3 = 0.0f;
    for (int j = 0; j < GR_TP_TAPS; ++j) { p1 += f->h[0][j] * x[j]; p2 += f->h[1][j] * x[j]; p3 += f->h[2][j] * x[j]; }
    return fmaxf(fmaxf(fabsf(x[GR_TP_DELAY]), fabsf(p1)), fmaxf(fabsf(p2), fabsf(p3)));
}

#endif
