/* gr_dsptest: the audio processors (src/dsp) checked against theory and timed at 48 kHz stereo.
   The equaliser against its analog prototypes; the compressor's static curve and times; the limiter on
   signals built to make peaks between samples, measured 4x as BS.1770-4 does and 16x besides; the gate's
   thresholds and hysteresis; noise reduction on synthetic speech in white and pink noise and on mains hum;
   loudness against EBU Tech 3341 and 3342; then every processor on 256-sample blocks. */

#include "dsp/gr_eq.h"
#include "dsp/gr_dyn.h"
#include "dsp/gr_limiter.h"
#include "dsp/gr_denoise.h"
#include "dsp/gr_loudness.h"
#include "dsp/gr_fft.h"
#include "dsp/gr_strip.h"
#include "media/gr_fxmon.h"
#include "dsp/gr_asrc.h"
#include "base/gr_clock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)

#define FS 48000.0
#define PI 3.14159265358979323846

static uint32_t rng = 0x12345678u;
static float urand(void) {                              /* uniform in [-1, 1) */
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (float)((double)rng / 2147483648.0 - 1.0);
}

static double db(double x) { return x > 1e-30 ? 20.0 * log10(x) : -600.0; }
static double pdb(double x) { return x > 1e-30 ? 10.0 * log10(x) : -600.0; }

static double rms(const float* x, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
    return n ? sqrt(s / n) : 0.0;
}

/* The amplitude of the f Hz component of x (a whole number of cycles is best) */
static double tone_amp(const float* x, int n, double f, double fs) {
    double c = 0.0, s = 0.0;
    for (int i = 0; i < n; ++i) { const double ph = 2.0 * PI * f * i / fs; c += x[i] * cos(ph); s += x[i] * sin(ph); }
    return 2.0 * sqrt(c * c + s * s) / n;
}

static float* buf(int n) { return (float*)calloc((size_t)n, sizeof(float)); }

/* Pink-ish noise: octave-spaced one-pole low-passes of independent white noise, each weighted for equal
   power per octave; within about 1 dB of 1/f from 20 Hz to 20 kHz */
static void pink(float* x, int n, double fs) {
    enum { K = 12 };
    double a[K], w[K], st[K] = { 0 };
    for (int k = 0; k < K; ++k) { const double fc = 10.0 * pow(2.0, k); a[k] = exp(-2.0 * PI * fc / fs); w[k] = 1.0 / sqrt(fc); }
    for (int i = 0; i < n; ++i) {
        double s = 0.0;
        for (int k = 0; k < K; ++k) { st[k] = st[k] * a[k] + (1.0 - a[k]) * urand(); s += st[k] * w[k]; }
        x[i] = (float)s;
    }
}

static void white(float* x, int n) { for (int i = 0; i < n; ++i) x[i] = urand(); }

static void scale_to_rms(float* x, int n, double target_db) {
    const double k = pow(10.0, target_db / 20.0) / rms(x, n);
    for (int i = 0; i < n; ++i) x[i] = (float)(x[i] * k);
}

/* ------------------------------------------------------------------------------------------------ */
/* Equaliser */

static float eq_at(const GrEq* q, float f) { float d; gr_eq_response(q, &f, &d, 1); return d; }
static double analog_db(GrBqShape s, double f0, double q, double g, double f) { return pdb(gr_bq_analog_mag2(s, f0, q, g, f)); }

/* The cookbook bell by the bilinear transform, only to show what matching avoids */
static double bilinear_bell_db(double f0, double q, double g, double fs, double f) {
    const double A = pow(10.0, g / 40.0), w0 = 2.0 * PI * f0 / fs, al = sin(w0) / (2.0 * q);
    const double a0 = 1.0 + al / A;
    GrBiquad b = { (1.0 + al * A) / a0, -2.0 * cos(w0) / a0, (1.0 - al * A) / a0, -2.0 * cos(w0) / a0, (1.0 - al / A) / a0 };
    return pdb(gr_bq_mag2(&b, 2.0 * PI * f / fs));
}

static void set_band(GrEq* q, int i, int on, int type, float f, float g, float qq, int slope) {
    const GrEqBand b = { on, type, f, g, qq, slope };
    gr_eq_set_band(q, i, &b);
}

/* Largest |digital - analog| in dB from 20 Hz to top, for one band alone */
static double band_dev(double fs, int type, GrBqShape shape, float f0, float g, float qq, double top) {
    GrEq* q = gr_eq_create(fs, 1);
    set_band(q, 0, 1, type, f0, g, qq, 12);
    double worst = 0.0;
    for (double f = 20.0; f <= top; f *= 1.01) {
        const double d = eq_at(q, (float)f) - analog_db(shape, f0, qq, g, f);
        worst = fmax(worst, fabs(d));
    }
    gr_eq_free(q);
    return worst;
}

/* Switching the strip or a stage on and off, live: never a dropout, never a click. Every stage set so it lets a
   -6 dBFS tone through untouched, so what comes out must stay one unbroken sine through every switch */
static void strip_switch_checks(void) {
    enum { RATE = 48000, BLK = 256 };
    GrStrip* s = gr_strip_create(RATE, 2);
    GrStripParams p;
    gr_strip_defaults(&p);
    p.comp_threshold_db = 0.0f;                         /* a -6 dBFS tone stays under it, knee included */
    p.comp_knee_db = 0.0f;
    p.comp_lookahead_ms = 0.0f;
    p.comp_auto_makeup = false;
    p.comp_makeup_db = 0.0f;
    p.lim_ceiling_dbtp = 0.0f;
    static float a[BLK], b[BLK], o1[BLK], o2[BLK];
    const float* in[2] = { a, b };
    float* out[2] = { o1, o2 };
    float prev = 0.0f, worst_jump = 0.0f, lowest = 0.0f;
    int switches = 0;
    for (int k = 0; k < 2000; ++k) {
        /* Something switches every 30 ms or so: the whole strip, the limiter, the EQ, the compressor */
        if (k % 6 == 3) {
            switch ((k / 6) % 4) {
                case 0: p.on = !p.on; break;
                case 1: p.lim_on = !p.lim_on; break;
                case 2: p.eq_on = !p.eq_on; break;
                default: p.comp_on = !p.comp_on; break;
            }
            switches++;
        }
        gr_strip_set(s, &p);
        for (int i = 0; i < BLK; ++i) a[i] = b[i] = 0.5f * (float)sin(2.0 * PI * 1000.0 * (k * BLK + i) / RATE);
        gr_strip_process(s, in, out, BLK);
        if (k < 10) { prev = o1[BLK - 1]; continue; }   /* the strip's first 12 ms: its delay filling */
        float pk = 0.0f;
        for (int i = 0; i < BLK; ++i) { worst_jump = fmaxf(worst_jump, fabsf(o1[i] - prev)); prev = o1[i]; pk = fmaxf(pk, fabsf(o1[i])); }
        lowest = k == 10 ? pk : fminf(lowest, pk);
    }
    const float sine_step = 0.5f * (float)(2.0 * PI * 1000.0 / RATE);       /* the steepest a sample of this sine moves */
    printf("  switching %d times: lowest block peak %.2f dBFS, largest step between samples %.4f (the sine's own: %.4f)\n", switches,
           gr_gain_to_db(lowest), worst_jump, sine_step);
    CHECK(gr_gain_to_db(lowest) > -6.2f, "switching never drops the sound out");
    CHECK(worst_jump < sine_step * 1.05f, "and never clicks: the output moves no faster than the sine itself");
    gr_strip_free(s);
}

static void strip_checks(void) {
    strip_switch_checks();
    printf("Channel strip:\n");
    enum { N = 48000 * 2, B = 480 };
    GrStrip* s = gr_strip_create(FS, 2);
    CHECK(s != NULL, "made");
    if (!s) return;
    const int lat = gr_strip_latency(s);
    float* L = (float*)malloc(N * sizeof(float)), *R = (float*)malloc(N * sizeof(float)), *oL = (float*)malloc(N * sizeof(float)), *oR = (float*)malloc(N * sizeof(float));
    for (int i = 0; i < N; ++i) { L[i] = 0.5f * (float)sin(2.0 * PI * 1000.0 * i / FS); R[i] = 0.25f * (float)sin(2.0 * PI * 440.0 * i / FS); }
    /* Off: untouched, only delayed by the strip's fixed latency */
    GrStripParams p;
    gr_strip_defaults(&p);
    p.on = false;
    gr_strip_set(s, &p);
    for (int i = 0; i < N; i += B) { const float* in[2] = { L + i, R + i }; float* out[2] = { oL + i, oR + i }; gr_strip_process(s, in, out, B); }
    double err = 0.0;
    for (int i = lat; i < N; ++i) err = fmax(err, fmax(fabs(oL[i] - L[i - lat]), fabs(oR[i] - R[i - lat])));
    CHECK(err < 1e-7, "off: the sound as it came, delayed by the latency");
    /* On with every stage off: the same */
    p.on = true;
    gr_strip_set(s, &p);
    gr_strip_reset(s);
    for (int i = 0; i < N; i += B) { const float* in[2] = { L + i, R + i }; float* out[2] = { oL + i, oR + i }; gr_strip_process(s, in, out, B); }
    err = 0.0;
    for (int i = lat; i < N; ++i) err = fmax(err, fmax(fabs(oL[i] - L[i - lat]), fabs(oR[i] - R[i - lat])));
    CHECK(err < 1e-6 && gr_strip_latency(s) == lat, "every stage off: untouched, the same latency (switching a stage never moves the sound)");
    /* Trim +12 dB and the limiter at -1 dBTP: a -6 dBFS tone would be +6 dBFS, it is held at the ceiling */
    p.trim_db = 12.0f;
    p.lim_on = true;
    gr_strip_set(s, &p);
    for (int i = 0; i < N; i += B) { const float* in[2] = { L + i, R + i }; float* out[2] = { oL + i, oR + i }; gr_strip_process(s, in, out, B); }
    float pk = 0.0f;
    for (int i = N / 2; i < N; ++i) pk = fmaxf(pk, fabsf(oL[i]));
    GrStripMeters m;
    gr_strip_meters(s, &m);
    printf("  limiter: peak %.3f dBFS, reduction %.2f dB\n", 20.0 * log10(pk), m.lim_db);
    CHECK(20.0 * log10(pk) <= -0.95 && 20.0 * log10(pk) > -1.6 && m.lim_db > 6.0f && m.lim_db < 8.0f, "trim into the limiter: held under the ceiling, its reduction metered");
    /* The compressor at -18 dB 3:1 on a -6 dBFS tone: about 8 dB less */
    p.trim_db = 0.0f;
    p.lim_on = false;
    p.comp_on = true;
    p.comp_knee_db = 0.0f;
    p.comp_auto_release = false;
    p.comp_rms = true;                      /* a steady level for a steady tone (AES17: a sine reads its peak) */
    gr_strip_set(s, &p);
    for (int i = 0; i < N; i += B) { const float* in[2] = { L + i, R + i }; float* out[2] = { oL + i, oR + i }; gr_strip_process(s, in, out, B); }
    pk = 0.0f;
    for (int i = N / 2; i < N; ++i) pk = fmaxf(pk, fabsf(oL[i]));
    gr_strip_meters(s, &m);
    printf("  compressor: peak %.3f dBFS, reduction %.2f dB\n", 20.0 * log10(pk), m.comp_db);
    CHECK(fabs(20.0 * log10(pk) - (-6.02 - 8.01)) < 0.6 && fabs(m.comp_db - 8.0f) < 0.6f, "the compressor's curve, and its reduction metered");
    /* An EQ band: +6 dB at 1 kHz lifts the 1 kHz channel, barely the 440 Hz one */
    p.comp_on = false;
    p.eq_on = true;
    p.eq[3] = (GrStripBand){ true, GR_EQ_BELL, 1000.0f, 6.0f, 4.0f, 24 };
    gr_strip_set(s, &p);
    for (int i = 0; i < N; i += B) { const float* in[2] = { L + i, R + i }; float* out[2] = { oL + i, oR + i }; gr_strip_process(s, in, out, B); }
    float pl = 0.0f, pr = 0.0f;
    for (int i = N / 2; i < N; ++i) { pl = fmaxf(pl, fabsf(oL[i])); pr = fmaxf(pr, fabsf(oR[i])); }
    CHECK(fabs(20.0 * log10(pl / 0.5) - 6.0) < 0.1 && fabs(20.0 * log10(pr / 0.25)) < 0.5, "an EQ band where it was set");
    /* Bench: every stage on, 48 kHz stereo in 256-sample blocks */
    p.nr_on = p.gate_on = p.comp_on = p.lim_on = true;
    p.gate_threshold_db = -70.0f;
    gr_strip_set(s, &p);
    const int64_t t0 = gr_clock_ticks();
    int blocks = 0;
    for (int rep = 0; rep < 5; ++rep)
        for (int i = 0; i + 256 <= N; i += 256, ++blocks) { const float* in[2] = { L + i, R + i }; float* out[2] = { oL + i, oR + i }; gr_strip_process(s, in, out, 256); }
    const double secs = gr_clock_ticks_ms(gr_clock_ticks() - t0) / 1000.0, audio = blocks * 256.0 / FS;
    printf("  bench: whole strip, stereo 48 kHz: %.1f ns a stereo sample, %.2f%% of a core, latency %d samples (%.2f ms)\n",
           secs / (blocks * 256.0) * 1e9, 100.0 * secs / audio, gr_strip_latency(s), gr_strip_latency(s) / FS * 1000.0);
    CHECK(secs / audio < 0.05, "the whole strip in under 5% of a core");
    free(L); free(R); free(oL); free(oR);
    gr_strip_free(s);
}

static void eq_checks(void) {
    printf("Equaliser (matched second-order sections):\n");
    GrEq* q = gr_eq_create(FS, 2);
    set_band(q, 0, 1, GR_EQ_BELL, 1000.0f, 12.0f, 1.0f, 12);
    CHECK(fabs(eq_at(q, 1000.0f) - 12.0) < 0.01, "a +12 dB bell peaks at +12 dB at its frequency");
    set_band(q, 0, 1, GR_EQ_BELL, 16000.0f, 12.0f, 2.0f, 12);
    const double b16 = eq_at(q, 16000.0f), b20 = eq_at(q, 20000.0f), a20 = analog_db(GR_BQ_BELL, 16000, 2, 12, 20000);
    const double bl20 = bilinear_bell_db(16000, 2, 12, FS, 20000);
    printf("  bell 16 kHz +12 dB Q2 at 48 kHz: %.3f dB at 16 kHz; at 20 kHz %.2f dB (analog %.2f, bilinear %.2f)\n", b16, b20, a20, bl20);
    CHECK(fabs(b16 - 12.0) < 0.01 && fabs(b20 - a20) < 0.6, "a bell near Nyquist keeps its centre and follows its analog skirt");
    set_band(q, 0, 1, GR_EQ_LOWSHELF, 100.0f, 6.0f, 0.7071f, 12);
    CHECK(fabs(eq_at(q, 100.0f) - 3.0) < 0.01 && fabs(eq_at(q, 10.0f) - 6.0) < 0.05 && fabs(eq_at(q, 20000.0f)) < 0.01,
          "a +6 dB low shelf: +6 below, +3 at its frequency, 0 above");
    set_band(q, 0, 1, GR_EQ_HIGHSHELF, 10000.0f, -6.0f, 0.7071f, 12);
    const double hs22 = eq_at(q, 22000.0f), ahs22 = analog_db(GR_BQ_HIGHSHELF, 10000, 0.7071, -6, 22000);
    CHECK(fabs(eq_at(q, 10000.0f) + 3.0) < 0.01 && fabs(eq_at(q, 50.0f)) < 0.01 && fabs(hs22 - ahs22) < 0.1,
          "a -6 dB high shelf at 10 kHz: -3 there, 0 below, the analog plateau near Nyquist");
    printf("  high shelf 10 kHz -6 dB: %.3f dB at 22 kHz (analog %.3f)\n", hs22, ahs22);
    for (int s = 12; s <= 48; s *= 2) {
        set_band(q, 0, 1, GR_EQ_LOWCUT, 100.0f, 0.0f, 0.7f, s);
        const double c = eq_at(q, 100.0f), o = eq_at(q, 50.0f), ideal = -10.0 * log10(1.0 + pow(2.0, s / 3.0));
        printf("  low cut 100 Hz %d dB/oct: %.3f dB at 100 Hz, %.2f dB at 50 Hz (Butterworth %.2f)\n", s, c, o, ideal);
        CHECK(fabs(c + 3.0103) < 0.01 && fabs(o - ideal) < 0.05, "a low cut is -3 dB at its corner and Butterworth an octave down");
    }
    set_band(q, 0, 1, GR_EQ_HIGHCUT, 10000.0f, 0.0f, 0.7f, 24);
    const double hc20 = eq_at(q, 20000.0f), ihc20 = -10.0 * log10(1.0 + pow(2.0, 8.0));
    printf("  high cut 10 kHz 24 dB/oct: %.3f dB at 10 kHz, %.2f dB at 20 kHz (Butterworth %.2f)\n", eq_at(q, 10000.0f), hc20, ihc20);
    CHECK(fabs(eq_at(q, 10000.0f) + 3.0103) < 0.01 && fabs(hc20 - ihc20) < 1.25, "a high cut is -3 dB at its corner and within 1.25 dB of analog an octave up");
    set_band(q, 0, 1, GR_EQ_NOTCH, 1000.0f, 0.0f, 10.0f, 12);
    const double n0 = eq_at(q, 1000.0f), n1 = eq_at(q, 1050.0f), an1 = analog_db(GR_BQ_NOTCH, 1000, 10, 0, 1050);
    printf("  notch 1 kHz Q10: %.1f dB at 1 kHz, %.3f dB at 1050 Hz (analog %.3f)\n", n0, n1, an1);
    CHECK(n0 < -80.0 && fabs(n1 - an1) < 0.01, "a notch is deep at its frequency and analog beside it");
    set_band(q, 0, 1, GR_EQ_BANDPASS, 1000.0f, 0.0f, 2.0f, 12);
    CHECK(fabs(eq_at(q, 1000.0f)) < 0.01 && fabs(eq_at(q, 500.0f) - analog_db(GR_BQ_BANDPASS, 1000, 2, 0, 500)) < 0.05, "a band-pass is 0 dB at its centre and analog an octave down");

    /* How close to analog the whole curve stays, at 48 and 44.1 kHz */
    const double d1 = band_dev(48000, GR_EQ_BELL, GR_BQ_BELL, 1000, 12, 1, 20000), d2 = band_dev(48000, GR_EQ_BELL, GR_BQ_BELL, 12000, 9, 1.5, 22000);
    const double d3 = band_dev(44100, GR_EQ_BELL, GR_BQ_BELL, 15000, -12, 3, 20000), d4 = band_dev(48000, GR_EQ_HIGHSHELF, GR_BQ_HIGHSHELF, 8000, 6, 0.7071f, 22000);
    printf("  worst deviation from analog to 20-22 kHz: bell 1k %.3f, bell 12k@48k %.2f, bell 15k Q3@44.1k %.2f, shelf 8k %.3f dB\n", d1, d2, d3, d4);
    CHECK(d1 < 0.05 && d2 < 1.0 && d3 < 1.0 && d4 < 0.3, "the curves follow the analog prototype up to Nyquist");
    /* Every bell of a grid (centre 1-18 kHz, Q 0.5-8, +-12 dB), at 44.1 and 48 kHz, up to 20 kHz: matched against bilinear */
    double wm[2] = { 0, 0 }, wb[2] = { 0, 0 };
    for (int r = 0; r < 2; ++r) {
        const double fs = r ? 48000.0 : 44100.0;
        for (double f0 = 1000.0; f0 <= 18000.0; f0 *= 1.25)
            for (double qq = 0.5; qq <= 8.0; qq *= 2.0)
                for (double g = -12.0; g <= 12.0; g += 24.0) {
                    const GrBiquad b = gr_bq_design(GR_BQ_BELL, f0, qq, g, fs);
                    for (double f = 20.0; f <= 20000.0; f *= 1.02) {
                        const double a = analog_db(GR_BQ_BELL, f0, qq, g, f);
                        wm[r] = fmax(wm[r], fabs(pdb(gr_bq_mag2(&b, 2.0 * PI * f / fs)) - a));
                        wb[r] = fmax(wb[r], fabs(bilinear_bell_db(f0, qq, g, fs, f) - a));
                    }
                }
    }
    printf("  bells 1-18 kHz, Q 0.5-8, +-12 dB, worst error to 20 kHz: matched %.2f / %.2f dB, bilinear %.2f / %.2f dB (44.1 / 48 kHz)\n",
           wm[0], wm[1], wb[0], wb[1]);
    CHECK(wm[1] < 0.25 * wb[1] && wm[0] < 0.25 * wb[0], "matching keeps bells near Nyquist at least four times closer to analog than the bilinear transform");

    /* Through the audio: a 1 kHz sine and a +12 dB bell */
    enum { N = 48000 };
    float* x0 = buf(N), *x1 = buf(N), *y0 = buf(N), *y1 = buf(N);
    for (int i = 0; i < N; ++i) x0[i] = x1[i] = (float)(0.1 * sin(2.0 * PI * 1000.0 * i / FS));
    set_band(q, 0, 1, GR_EQ_BELL, 1000.0f, 12.0f, 1.0f, 12);
    set_band(q, 1, 1, GR_EQ_LOWCUT, 30.0f, 0.0f, 0.7f, 48);
    set_band(q, 2, 1, GR_EQ_HIGHSHELF, 12000.0f, -4.0f, 0.7f, 12);
    gr_eq_reset(q);
    const float* in[2] = { x0, x1 };
    float* out[2] = { y0, y1 };
    for (int at = 0; at < N; at += 256) {
        const float* ii[2] = { in[0] + at, in[1] + at };
        float* oo[2] = { out[0] + at, out[1] + at };
        gr_eq_process(q, ii, oo, GR_MIN(256, N - at));
    }
    const double want = eq_at(q, 1000.0f), got = db(tone_amp(y0 + N / 2, N / 2, 1000.0, FS) / 0.1);
    printf("  a 1 kHz sine through three bands: %.4f dB (response says %.4f)\n", got, want);
    CHECK(fabs(got - want) < 0.01, "the audio gets the gain the response promises");

    /* Gliding and crossfading: no step in the output, measured as its second difference */
    gr_eq_reset(q);
    for (int b = 0; b < GR_EQ_BANDS; ++b) set_band(q, b, 0, GR_EQ_BELL, 1000.0f, 0.0f, 1.0f, 12);
    gr_eq_reset(q);
    const double amp = 0.25, k2 = pow(2.0 * sin(PI * 1000.0 / FS), 2.0);
    double worst = 0.0, top = 0.0, p1 = 0.0, p2 = 0.0;
    int t = 0;
    for (int blk = 0; blk < 400; ++blk) {
        if (blk == 20) set_band(q, 0, 1, GR_EQ_BELL, 1000.0f, 12.0f, 1.0f, 12);       /* switched on at +12 */
        if (blk == 80) set_band(q, 0, 1, GR_EQ_BELL, 1000.0f, -12.0f, 1.0f, 12);      /* gain jumps 24 dB */
        if (blk == 140) set_band(q, 0, 1, GR_EQ_BELL, 3000.0f, -12.0f, 4.0f, 12);     /* frequency and Q jump */
        if (blk == 200) set_band(q, 0, 1, GR_EQ_HIGHCUT, 600.0f, 0.0f, 1.0f, 48);     /* type changes */
        if (blk == 260) set_band(q, 0, 1, GR_EQ_LOWCUT, 300.0f, 0.0f, 1.0f, 24);
        if (blk == 320) set_band(q, 0, 0, GR_EQ_LOWCUT, 300.0f, 0.0f, 1.0f, 24);      /* off */
        float a[256], y[256];
        for (int i = 0; i < 256; ++i, ++t) a[i] = (float)(amp * sin(2.0 * PI * 1000.0 * t / FS));
        float y2[256];
        const float* ii[2] = { a, a };
        float* oo[2] = { y, y2 };
        gr_eq_process(q, ii, oo, 256);
        for (int i = 0; i < 256; ++i) {
            if (t - 256 + i > 2) worst = fmax(worst, fabs(y[i] - 2.0 * p1 + p2));
            top = fmax(top, fabs(y[i]));
            p2 = p1; p1 = y[i];
        }
    }
    printf("  gliding and crossfading: second difference at most %.4f (a sine at the peak level gives %.4f)\n", worst, top * k2);
    CHECK(worst < 1.3 * top * k2, "jumps in gain, frequency, type and on/off glide without steps");

    /* A storm of random settings on every block of every size: always finite, never runaway */
    bool sane = true;
    for (int blk = 0; blk < 3000; ++blk) {
        const int n = 1 + (int)((urand() * 0.5f + 0.5f) * 700.0f);
        for (int b = 0; b < GR_EQ_BANDS; ++b)
            set_band(q, b, urand() > -0.5f, (int)((urand() * 0.5f + 0.5f) * 7.0f), 20.0f * powf(1000.0f, urand() * 0.5f + 0.5f),
                     urand() * 24.0f, 0.2f * powf(50.0f, urand() * 0.5f + 0.5f), 12 << (int)((urand() * 0.5f + 0.5f) * 3.0f));
        float a[1024], b2[1024], y[1024], z[1024];
        for (int i = 0; i < n; ++i) { a[i] = urand() * 0.5f; b2[i] = urand() * 0.5f; }
        const float* ii[2] = { a, b2 };
        float* oo[2] = { y, z };
        gr_eq_process(q, ii, oo, n);
        for (int i = 0; i < n; ++i) if (!(fabsf(y[i]) < 1000.0f) || !(fabsf(z[i]) < 1000.0f)) sane = false;
    }
    CHECK(sane, "random settings at random block sizes stay finite and bounded");
    free(x0); free(x1); free(y0); free(y1);
    gr_eq_free(q);
}

/* ------------------------------------------------------------------------------------------------ */
/* Compressor */

static void comp_run(GrComp* c, float** x, float** y, float** sc, int nch, int n) {
    for (int at = 0; at < n; at += 256) {
        const float* ii[GR_DSP_MAX_CH], *ss[GR_DSP_MAX_CH];
        float* oo[GR_DSP_MAX_CH];
        for (int k = 0; k < nch; ++k) { ii[k] = x[k] + at; oo[k] = y[k] + at; ss[k] = sc ? sc[k] + at : NULL; }
        gr_comp_process(c, ii, oo, sc ? ss : NULL, GR_MIN(256, n - at));
    }
}

static void comp_checks(void) {
    printf("Compressor:\n");
    enum { N = 24000 };
    float* x = buf(N), *y = buf(N), *x2 = buf(N), *y2 = buf(N);
    float* xs[2] = { x, x2 }, *ys[2] = { y, y2 };
    GrComp* c = gr_comp_create(FS, 1);
    GrCompParams p;
    gr_comp_defaults(&p);
    p.threshold_db = -20.0f; p.ratio = 4.0f; p.knee_db = 0.0f; p.attack_ms = 1.0f; p.release_ms = 50.0f;
    /* The static curve on steady levels (DC: the peak detector sees the level exactly) */
    double worst = 0.0;
    for (int knee = 0; knee <= 1; ++knee) {
        p.knee_db = knee ? 10.0f : 0.0f;
        for (float L = -40.0f; L <= 0.01f; L += 2.5f) {
            gr_comp_set(c, &p);
            gr_comp_reset(c);
            const float a = powf(10.0f, L / 20.0f);
            for (int i = 0; i < N; ++i) x[i] = a;
            comp_run(c, xs, ys, NULL, 1, N);
            const double o = db(y[N - 1]);
            double th;                                  /* the curve worked out here, not taken from the code */
            const double d = L + 20.0, W = p.knee_db;
            if (W > 0 && fabs(d) <= W / 2) th = L + (1.0 / 4.0 - 1.0) * (d + W / 2) * (d + W / 2) / (2 * W);
            else th = d > 0 ? -20.0 + d / 4.0 : L;
            worst = fmax(worst, fabs(o - th));
            if (knee && L == -20.0f) printf("  soft knee 10 dB at the threshold: %.3f dB out (theory %.3f)\n", o, th);
        }
    }
    printf("  static curve, -20 dB 4:1, hard and 10 dB knee, -40..0 dBFS: worst error %.4f dB\n", worst);
    CHECK(worst < 0.02, "the output level follows threshold, ratio and knee");
    p.knee_db = 0.0f; p.ratio = 100.0f;
    gr_comp_set(c, &p); gr_comp_reset(c);
    for (int i = 0; i < N; ++i) x[i] = 1.0f;
    comp_run(c, xs, ys, NULL, 1, N);
    CHECK(fabs(db(y[N - 1]) - (-20.0 + 20.0 / 100.0)) < 0.02, "100:1 holds 0 dBFS at the threshold");

    /* RMS on a sine, AES17: a -10 dBFS sine reads -10 */
    p.ratio = 4.0f; p.rms = 1; p.rms_ms = 10.0f; p.release_ms = 300.0f;
    gr_comp_set(c, &p); gr_comp_reset(c);
    for (int i = 0; i < N; ++i) x[i] = (float)(pow(10.0, -0.5) * sin(2.0 * PI * 1000.0 * i / FS));
    comp_run(c, xs, ys, NULL, 1, N);
    const double rms_out = db(tone_amp(y + N - 4800, 4800, 1000.0, FS));
    printf("  RMS detection, -10 dBFS sine, -20 dB 4:1: %.3f dBFS out (theory -17.5)\n", rms_out);
    CHECK(fabs(rms_out + 17.5) < 0.1, "RMS detection reads a sine at its level");
    p.rms = 0;

    /* Attack and release: 63% of the gain change in one time constant */
    p.attack_ms = 10.0f; p.release_ms = 100.0f;
    gr_comp_set(c, &p); gr_comp_reset(c);
    for (int i = 0; i < N; ++i) x[i] = i < 4800 ? 0.01f : i < 14400 ? 1.0f : 0.01f;
    comp_run(c, xs, ys, NULL, 1, N);
    const double ga = db(y[4800 + 480] / 1.0), gr_ = db(y[14400 + 4800] / 0.01);
    printf("  attack 10 ms: %.2f dB after 10 ms (theory %.2f); release 100 ms: %.2f dB after 100 ms (theory %.2f)\n",
           ga, -15.0 * (1.0 - exp(-1.0)), gr_, -15.0 * exp(-1.0));
    CHECK(fabs(ga + 15.0 * (1.0 - exp(-1.0))) < 0.2 && fabs(gr_ + 15.0 * exp(-1.0)) < 0.2, "attack and release are the time constants set");

    /* Auto release: a short burst lets go faster than a long one */
    enum { NL = 48000 * 6 };
    float* xl = buf(NL), *yl = buf(NL);
    float* xls[1] = { xl }, *yls[1] = { yl };
    double rec[2][2];
    for (int mode = 0; mode < 2; ++mode) {
        for (int len = 0; len < 2; ++len) {
            p.threshold_db = -30.0f; p.ratio = 10.0f; p.attack_ms = 1.0f; p.release_ms = 400.0f; p.auto_release = mode;
            gr_comp_set(c, &p); gr_comp_reset(c);
            const int burst = len ? 48000 * 3 : 2400;
            for (int i = 0; i < NL; ++i) xl[i] = i < burst ? 1.0f : 0.001f;
            comp_run(c, xls, yls, NULL, 1, NL);
            int i = burst;
            while (i < NL && db(yl[i] / 0.001) < -1.0) ++i;
            rec[mode][len] = (i - burst) / 48.0;
        }
    }
    printf("  recovery to -1 dB after 50 ms / 3 s at 0 dBFS (-30 dB 10:1, release 400): manual %.0f / %.0f ms, auto %.0f / %.0f ms\n",
           rec[0][0], rec[0][1], rec[1][0], rec[1][1]);
    CHECK(rec[1][1] > 3.0 * rec[1][0] && fabs(rec[0][1] - rec[0][0]) < 0.2 * rec[0][0], "auto release depends on the programme, manual does not");
    free(xl); free(yl);
    p.auto_release = 0;
    gr_comp_free(c);

    /* Stereo link, lookahead, sidechain */
    c = gr_comp_create(FS, 2);
    gr_comp_defaults(&p);
    p.threshold_db = -20.0f; p.ratio = 4.0f; p.knee_db = 0.0f; p.attack_ms = 1.0f; p.release_ms = 50.0f;
    for (int i = 0; i < N; ++i) { x[i] = 1.0f; x2[i] = 0.01f; }
    p.link = 1.0f; gr_comp_set(c, &p); gr_comp_reset(c);
    comp_run(c, xs, ys, NULL, 2, N);
    const double l1 = db(y2[N - 1] / 0.01);
    p.link = 0.0f; gr_comp_set(c, &p); gr_comp_reset(c);
    comp_run(c, xs, ys, NULL, 2, N);
    const double l0 = db(y2[N - 1] / 0.01);
    printf("  quiet channel beside a loud one: linked %.2f dB, unlinked %.2f dB; GR meter %.2f dB\n", l1, l0, gr_comp_gr_db(c, 0));
    CHECK(fabs(l1 + 15.0) < 0.02 && fabs(l0) < 0.001 && fabs(gr_comp_gr_db(c, 0) - 15.0) < 0.05, "link carries the reduction across, unlinked keeps channels apart, the meter reads it");
    p.link = 1.0f; p.lookahead_ms = 5.0f;
    gr_comp_set(c, &p); gr_comp_reset(c);
    memset(x, 0, sizeof(float) * N); memset(x2, 0, sizeof(float) * N);
    x[1000] = 0.01f;
    comp_run(c, xs, ys, NULL, 2, N);
    int at = 0;
    for (int i = 0; i < N; ++i) if (fabsf(y[i]) > fabsf(y[at])) at = i;
    CHECK(gr_comp_latency(c) == 240 && at == 1240 && fabsf(y[at] - 0.01f) < 1e-6f, "lookahead 5 ms delays by its reported 240 samples");
    p.lookahead_ms = 0.0f; p.external_sc = 1;
    gr_comp_set(c, &p); gr_comp_reset(c);
    float* k1 = buf(N), *k2 = buf(N);
    float* ks[2] = { k1, k2 };
    for (int i = 0; i < N; ++i) { x[i] = x2[i] = 0.03f; k1[i] = k2[i] = 1.0f; }
    comp_run(c, xs, ys, ks, 2, N);
    CHECK(fabs(db(y[N - 1] / 0.03) + 15.0) < 0.02, "an external key compresses a quiet programme");
    for (int i = 0; i < N; ++i) k1[i] = k2[i] = (float)sin(2.0 * PI * 40.0 * i / FS);
    gr_comp_set(c, &p); gr_comp_reset(c);
    comp_run(c, xs, ys, ks, 2, N);
    const double nohp = gr_comp_gr_db(c, 0);
    p.sc_hpf_hz = 400.0f;
    gr_comp_set(c, &p); gr_comp_reset(c);
    comp_run(c, xs, ys, ks, 2, N);
    printf("  a 40 Hz 0 dBFS key: %.1f dB of reduction, %.2f dB through a 400 Hz sidechain high-pass\n", nohp, gr_comp_gr_db(c, 0));
    CHECK(nohp > 10.0 && gr_comp_gr_db(c, 0) < 0.5, "the sidechain high-pass keeps bass out of the detector");
    p.external_sc = 0; p.sc_hpf_hz = 0.0f; p.auto_makeup = 1;
    CHECK(fabs(gr_comp_curve(&p, 0.0f) + 7.5f) < 1e-4f, "auto makeup gives back half the reduction at 0 dBFS");
    free(k1); free(k2);
    gr_comp_free(c);
    free(x); free(y); free(x2); free(y2);
}

/* ------------------------------------------------------------------------------------------------ */
/* Limiter */

/* A reference true peak, much finer than the meter's: 16 points per sample from a 64-tap Kaiser sinc */
static double tp16(const float* x, int n) {
    enum { P = 16, T = 64 };
    static double h[P][T];
    static bool made;
    if (!made) {
        for (int p = 1; p < P; ++p) {
            double s = 0.0;
            for (int j = 0; j < T; ++j) {
                const double t = (j - (T / 2 - 1)) - (double)p / P, r = t / (T / 2);
                double w = 0.0;
                if (fabs(r) < 1.0) { /* Kaiser beta 9 by series */
                    const double a = 9.0 * sqrt(1.0 - r * r);
                    double s0 = 1.0, tt = 1.0, s9 = 1.0, t9 = 1.0;
                    for (int k = 1; k < 40; ++k) { tt *= (a / (2.0 * k)) * (a / (2.0 * k)); s0 += tt; t9 *= (9.0 / (2.0 * k)) * (9.0 / (2.0 * k)); s9 += t9; }
                    w = s0 / s9;
                }
                h[p][j] = sin(PI * t) / (PI * t) * w;
                s += h[p][j];
            }
            for (int j = 0; j < T; ++j) h[p][j] /= s;
        }
        made = true;
    }
    double m = 0.0;
    for (int i = 0; i < n; ++i) {
        m = fmax(m, fabs(x[i]));
        if (i < T / 2 || i + T / 2 >= n) continue;
        const float* b = x + i - (T / 2 - 1);
        for (int p = 1; p < P; ++p) {
            double s = 0.0;
            for (int j = 0; j < T; ++j) s += h[p][j] * b[j];
            m = fmax(m, fabs(s));
        }
    }
    return m;
}

static void lim_checks(void) {
    printf("True-peak limiter (ceiling -1 dBTP, lookahead 1.5 ms, release 50 ms):\n");
    const float ceiling = -1.0f;
    enum { N = 48000 * 4, NSIG = 8 };
    float* x[2] = { buf(N), buf(N) }, *y[2] = { buf(N), buf(N) };
    static const char* names[NSIG] = { "fs/4 sine at 45 deg, +6 dBTP", "white noise, +10 dBFS RMS", "sweep 20 Hz-20 kHz, +12 dBFS",
                                       "naive square 1 kHz, +6 dBFS", "spikes on a quiet tone", "bursts near 0.45 fs, random phase",
                                       "fs/6 at 60 deg and fs/8 at 67.5 deg, +9 dBTP", "drums and tones, +15 dB" };
    double worst4 = -100.0, worst16 = -100.0;
    for (int sig = 0; sig < NSIG; ++sig) {
        for (int i = 0; i < N; ++i) {
            const double t = i / FS;
            double a = 0.0, b = 0.0;
            switch (sig) {
            case 0: a = 2.0 * sin(PI / 2.0 * i + PI / 4.0); b = a; break;
            case 1: a = urand() * 3.16 * 1.732; b = urand() * 3.16 * 1.732; break;
            case 2: { const double ph = 2.0 * PI * 20.0 * 4.0 / log(1000.0) * (exp(t / 4.0 * log(1000.0)) - 1.0); a = 4.0 * sin(ph); b = 4.0 * cos(ph); } break;
            case 3: a = (fmod(t * 1000.0, 1.0) < 0.5 ? 2.0 : -2.0); b = -a; break;
            case 4: a = 0.1 * sin(2.0 * PI * 440.0 * t) + ((i % 4801) == 100 ? 4.0 : 0.0) - ((i % 7919) == 50 ? 3.0 : 0.0); b = a * 0.5; break;
            case 5: { const int burst = i / 2400; const double f = 0.45 * FS * (0.9 + 0.1 * ((burst * 7) % 10) / 10.0);
                      a = 2.5 * sin(2.0 * PI * f * t + burst * 1.3); b = 2.5 * sin(2.0 * PI * f * t + burst * 2.1); } break;
            case 6: a = 2.82 * sin(PI / 3.0 * i + PI / 3.0); b = 2.82 * sin(PI / 4.0 * i + 3.0 * PI / 8.0); break;
            case 7: { const double beat = fmod(t, 0.5), env = exp(-beat * 30.0);
                      a = 5.6 * (env * urand() + 0.3 * sin(2.0 * PI * 110.0 * t) + 0.2 * sin(2.0 * PI * 3520.0 * t));
                      b = 5.6 * (env * urand() + 0.3 * sin(2.0 * PI * 165.0 * t) + 0.2 * sin(2.0 * PI * 7040.0 * t)); } break;
            }
            x[0][i] = (float)a; x[1][i] = (float)b;
        }
        GrLimiter* l = gr_lim_create(FS, 2, 1.5f);
        const GrLimParams lp = { ceiling, 50.0f };
        gr_lim_set(l, &lp);
        GrMeter* m = gr_meter_create(FS, 2);
        for (int at = 0; at < N;) {                     /* blocks of random sizes, 1..4096 */
            const int want = 1 + (int)((urand() * 0.5f + 0.5f) * 4095.0f), n = GR_MIN(N - at, want);
            const float* ii[2] = { x[0] + at, x[1] + at };
            float* oo[2] = { y[0] + at, y[1] + at };
            gr_lim_process(l, ii, oo, n);
            const float* mm[2] = { y[0] + at, y[1] + at };
            gr_meter_process(m, mm, n);
            at += n;
        }
        GrMeterRead r;
        gr_meter_read(m, &r);
        const double t16 = db(fmax(tp16(y[0], N), tp16(y[1], N)));
        printf("  %-44s in %+6.2f dBTP, out %+.4f dBTP (4x, BS.1770), %+.3f (16x)\n", names[sig],
               db(fmax(tp16(x[0], N), tp16(x[1], N))), r.tp_max_db, t16);
        worst4 = fmax(worst4, r.tp_max_db);
        worst16 = fmax(worst16, t16);
        gr_meter_free(m);
        gr_lim_free(l);
    }
    CHECK(worst4 <= ceiling + 0.001, "no true peak over the ceiling, measured 4x as BS.1770-4 does");
    printf("  worst: %+.4f dBTP at 4x; the finer 16x reference finds %+.3f\n", worst4, worst16);

    /* Under the ceiling: untouched, only delayed by the reported latency */
    GrLimiter* l = gr_lim_create(FS, 2, 1.5f);
    const GrLimParams lp = { ceiling, 50.0f };
    gr_lim_set(l, &lp);
    for (int i = 0; i < N; ++i) { x[0][i] = (float)(0.5 * sin(2.0 * PI * 997.0 * i / FS)); x[1][i] = i == 1000 ? 0.7f : 0.0f; }
    const float* ii[2] = { x[0], x[1] };
    float* oo[2] = { y[0], y[1] };
    gr_lim_process(l, ii, oo, N);
    const int D = gr_lim_latency(l);
    bool exact = true;
    for (int i = D; i < N; ++i) if (y[0][i] != x[0][i - D] || y[1][i] != x[1][i - D]) exact = false;
    printf("  latency %d samples (%.3f ms); gain reduction readout on a +6 dB hit: ", D, D / 48.0);
    CHECK(exact && D == 72 + 10, "below the ceiling the audio passes bit for bit, delayed by the reported latency");
    for (int i = 0; i < 4800; ++i) x[0][i] = x[1][i] = (float)(2.0 * sin(2.0 * PI * 1000.0 * i / FS));
    gr_lim_reset(l);
    gr_lim_process(l, ii, oo, 4800);
    printf("%.2f dB\n", gr_lim_gr_db(l));
    CHECK(fabs(gr_lim_gr_db(l) - 7.02) < 0.1, "the readout shows the reduction");
    gr_lim_free(l);
    for (int k = 0; k < 2; ++k) { free(x[k]); free(y[k]); }
}

/* ------------------------------------------------------------------------------------------------ */
/* Gate, expander, ducker */

static void gate_run(GrGate* g, float* x, float* y, float* key, int n, int block, float* gain_trace, int* open_trace) {
    for (int at = 0; at < n; at += block) {
        const float* ii[1] = { x + at }, *kk[1] = { key ? key + at : NULL };
        float* oo[1] = { y + at };
        gr_gate_process(g, ii, oo, key ? kk : NULL, GR_MIN(block, n - at));
        if (gain_trace) gain_trace[at / block] = gr_gate_gain_db(g, 0);
        if (open_trace) open_trace[at / block] = gr_gate_open(g, 0);
    }
}

static void gate_checks(void) {
    printf("Gate, expander, ducker:\n");
    enum { N = 48000 * 2, B = 48 };
    float* x = buf(N), *y = buf(N), *k = buf(N);
    float gt[N / B];
    int ot[N / B];
    GrGate* g = gr_gate_create(FS, 1);
    GrGateParams p;
    gr_gate_defaults(&p);
    p.threshold_db = -40.0f; p.hysteresis_db = 6.0f; p.range_db = -80.0f; p.attack_ms = 1.0f; p.hold_ms = 20.0f; p.release_ms = 50.0f;
    gr_gate_set(g, &p); gr_gate_reset(g);
    /* -43 (between the thresholds), -35 (over), -43 again, -50 (under the closing one): 0.5 s each */
    static const float lv[4] = { -43.0f, -35.0f, -43.0f, -50.0f };
    for (int i = 0; i < N; ++i) x[i] = (float)(pow(10.0, lv[i / 24000] / 20.0) * sin(2.0 * PI * 1000.0 * i / FS));
    gate_run(g, x, y, NULL, N, B, gt, ot);
    const int q = 24000 / B;
    int opened = -1, closed = -1;
    for (int i = q; i < 2 * q; ++i) if (ot[i] && opened < 0) opened = i;
    for (int i = 3 * q; i < 4 * q; ++i) if (!ot[i] && closed < 0) closed = i;
    printf("  between thresholds: %.1f dB; over: %.2f dB (opened after %.1f ms); back between: %.2f dB; under: %.1f dB (closed %.1f ms after)\n",
           gt[q - 1], gt[2 * q - 1], (opened - q + 1) * 1.0, gt[3 * q - 1], gt[4 * q - 1], (closed - 3 * q + 1) * 1.0);
    CHECK(gt[q - 1] < -79.0f && !ot[q - 1], "a level between the thresholds does not open a closed gate");
    CHECK(gt[2 * q - 1] > -0.05f && ot[2 * q - 1] && opened >= q && opened <= q + 2, "over the threshold it opens within a millisecond");
    CHECK(gt[3 * q - 1] > -0.05f && ot[3 * q - 1], "between the thresholds an open gate stays open (hysteresis)");
    CHECK(gt[4 * q - 1] < -70.0f && closed >= 3 * q + 25 && closed <= 3 * q + 40, "under the closing threshold it closes after hold, and falls to the floor");

    /* Click-free: with a DC programme the output is the gain; its steps stay within the attack's slope */
    p.external_sc = 1;
    gr_gate_set(g, &p); gr_gate_reset(g);
    for (int i = 0; i < N; ++i) { x[i] = 1.0f; k[i] = (i / 4800) % 2 ? 0.1f : 0.0f; }
    gate_run(g, x, y, k, N, 256, NULL, NULL);
    double step = 0.0;
    for (int i = 1; i < N; ++i) step = fmax(step, fabs(y[i] - y[i - 1]));
    printf("  largest step of the gain, attack 1 ms: %.4f per sample (a one-pole of 1 ms allows %.4f)\n", step, 1.0 - exp(-1.0 / 48.0));
    CHECK(step <= (1.0 - exp(-1.0 / 48.0)) * 1.001, "the gain moves smoothly: no clicks");

    /* Sidechain filters: 60 Hz hum at -30 dBFS opens the gate, not through a 300 Hz high-pass */
    for (int i = 0; i < N; ++i) k[i] = (float)(pow(10.0, -1.5) * sin(2.0 * PI * 60.0 * i / FS));
    gr_gate_reset(g);
    gate_run(g, x, y, k, N, 256, NULL, NULL);
    const int open_hum = gr_gate_open(g, 0);
    p.sc_hpf_hz = 300.0f;
    gr_gate_set(g, &p); gr_gate_reset(g);
    gate_run(g, x, y, k, N, 256, NULL, NULL);
    CHECK(open_hum && !gr_gate_open(g, 0), "the key's high-pass keeps hum from opening the gate");
    p.sc_hpf_hz = 0.0f; p.sc_lpf_hz = 1000.0f;
    for (int i = 0; i < N; ++i) k[i] = (float)(pow(10.0, -1.5) * sin(2.0 * PI * 8000.0 * i / FS));
    gr_gate_set(g, &p); gr_gate_reset(g);
    gate_run(g, x, y, k, N, 256, NULL, NULL);
    CHECK(!gr_gate_open(g, 0), "the key's low-pass keeps hiss from opening it");

    /* Expander: 2:1 below -40, no deeper than -60 */
    gr_gate_defaults(&p);
    p.mode = GR_GATE_EXPANDER; p.threshold_db = -40.0f; p.ratio = 2.0f; p.range_db = -60.0f; p.hold_ms = 0.0f; p.attack_ms = 1.0f; p.release_ms = 20.0f;
    static const float el[3] = { -50.0f, -70.0f, -110.0f }, ew[3] = { -10.0f, -30.0f, -60.0f };
    double ewst = 0.0;
    for (int j = 0; j < 3; ++j) {
        gr_gate_set(g, &p); gr_gate_reset(g);
        for (int i = 0; i < N; ++i) x[i] = powf(10.0f, el[j] / 20.0f);
        gate_run(g, x, y, NULL, N, 256, NULL, NULL);
        ewst = fmax(ewst, fabs(db(y[N - 1] / x[N - 1]) - ew[j]));
    }
    printf("  expander 2:1 under -40 dB, range -60: worst error %.3f dB at -50, -70, -110 dBFS\n", ewst);
    CHECK(ewst < 0.05, "the expander's gain is (level - threshold) x (ratio - 1), floored at its range");

    /* Ducker: a key over -30 dBFS pulls the programme down 15 dB, and lets it back */
    gr_gate_defaults(&p);
    p.mode = GR_GATE_DUCKER; p.external_sc = 1; p.threshold_db = -30.0f; p.hysteresis_db = 3.0f; p.range_db = -15.0f;
    p.attack_ms = 10.0f; p.hold_ms = 100.0f; p.release_ms = 200.0f;
    gr_gate_set(g, &p); gr_gate_reset(g);
    for (int i = 0; i < N; ++i) { x[i] = 1.0f; k[i] = i >= 24000 && i < 48000 ? (float)(0.1 * sin(2.0 * PI * 500.0 * i / FS)) : 0.0f; }
    gate_run(g, x, y, k, N, B, gt, ot);
    printf("  ducker: %.2f dB before the key, %.2f dB under it, %.2f dB 1 s after\n", db(y[23999]), db(y[47999]), db(y[N - 1]));
    CHECK(fabs(db(y[23999])) < 0.01 && fabs(db(y[47999]) + 15.0) < 0.05 && fabs(db(y[N - 1])) < 0.2, "the ducker dips by its depth while keyed and returns");
    gr_gate_free(g);
    free(x); free(y); free(k);
}

/* ------------------------------------------------------------------------------------------------ */
/* Noise reduction */

/* Speech-like: a 181 Hz harmonic voice to 4 kHz (1/k), on in 400 ms syllables with 10 ms ramps, off as long
   between, from 2 s on; RMS -20 dBFS while on */
static void voice(float* s, int n, double fs, bool* on_mask) {
    const double f0 = 181.0;
    double ph[32];
    for (int k = 0; k < 32; ++k) ph[k] = k * 1.7;
    for (int i = 0; i < n; ++i) {
        const double t = i / fs;
        double env = 0.0;
        if (t >= 2.0) {
            const double u = fmod(t - 2.0, 0.8);
            env = u < 0.4 ? fmin(1.0, fmin(u / 0.01, (0.4 - u) / 0.01)) : 0.0;
        }
        double v = 0.0;
        for (int k = 1; k * f0 < 4000.0 && k < 32; ++k) v += sin(2.0 * PI * k * f0 * t + ph[k]) / k;
        s[i] = (float)(v * env);
        if (on_mask) on_mask[i] = env > 0.0;
    }
    double e = 0.0;
    int m = 0;
    for (int i = 0; i < n; ++i) if (on_mask[i]) { e += (double)s[i] * s[i]; ++m; }
    const double k = pow(10.0, -1.0) / sqrt(e / m);
    for (int i = 0; i < n; ++i) s[i] = (float)(s[i] * k);
}

typedef struct NrResult { double noise_red, voice_db; } NrResult;

/* Runs x = s + noise through r and measures, against the input delayed by the latency: noise removed in the
   gaps (from 2.5 s on, 100 ms clear of each syllable: the gains' release tail is the smoothing's business) and the voice kept (projection on the clean voice) */
static NrResult nr_measure(GrNr* r, const float* s, const float* noise, const bool* on, int n) {
    float* x = buf(n), *y = buf(n);
    for (int i = 0; i < n; ++i) x[i] = s[i] + noise[i];
    for (int at = 0; at < n; at += 256) {
        const float* ii[1] = { x + at };
        float* oo[1] = { y + at };
        gr_nr_process(r, ii, oo, GR_MIN(256, n - at));
    }
    const int L = gr_nr_latency(r), margin = (int)(0.1 * FS);
    double pin = 0.0, pout = 0.0, ss = 0.0, sy = 0.0;
    for (int i = (int)(2.5 * FS); i + L < n; ++i) {
        bool gap = true, inside = true;
        for (int d = -margin; d <= margin; d += margin / 4) {
            const int j = GR_CLAMP(i + d, 0, n - 1);
            if (on[j]) gap = false; else inside = false;
        }
        if (gap) { pin += (double)noise[i] * noise[i]; pout += (double)y[i + L] * y[i + L]; }
        if (inside) { ss += (double)s[i] * s[i]; sy += (double)s[i] * y[i + L]; }
    }
    NrResult res = { pdb(pin / pout), db(sy / ss) };
    free(x); free(y);
    return res;
}

static void nr_checks(void) {
    printf("Noise reduction (reduction 12 dB, smoothing 0.5, live frames):\n");
    enum { N = 48000 * 8 };
    float* s = buf(N), *wn = buf(N), *pn = buf(N);
    bool* on = (bool*)calloc(N, sizeof(bool));
    voice(s, N, FS, on);
    white(wn, N); scale_to_rms(wn, N, -45.0);
    pink(pn, N, FS); scale_to_rms(pn, N, -45.0);
    GrNr* r = gr_nr_create(FS, 1, 0);
    printf("  frame %d, hop %d: latency %d samples (%.2f ms)\n", gr_nr_bins(r) * 2 - 2, (gr_nr_bins(r) * 2 - 2) / 4, gr_nr_latency(r), gr_nr_latency(r) / 48.0);
    CHECK(gr_nr_latency(r) == 512, "live frames are 512 samples at 48 kHz");

    /* With nothing to remove it is the identity, delayed */
    GrNrParams p;
    gr_nr_defaults(&p);
    p.reduction_db = 0.0f;
    gr_nr_set(r, &p);
    {
        float* x = buf(N), *y = buf(N);
        for (int i = 0; i < N; ++i) x[i] = s[i] + wn[i];
        for (int at = 0; at < N; at += 333) {
            const float* ii[1] = { x + at };
            float* oo[1] = { y + at };
            gr_nr_process(r, ii, oo, GR_MIN(333, N - at));
        }
        double err = 0.0;
        for (int i = 1024; i < N; ++i) err = fmax(err, fabs(y[i] - x[i - 512]));
        printf("  at 0 dB reduction the output is the input %d samples later, within %.1e\n", gr_nr_latency(r), err);
        CHECK(err < 1e-5, "the STFT reconstructs perfectly");
        free(x); free(y);
    }
    gr_nr_defaults(&p);
    struct { const char* name; int mode, preset; float level; const float* noise; } cases[] = {
        { "learned (1.9 s), white noise", GR_NR_LEARNED, 0, -200.0f, wn },
        { "learned (1.9 s), pink noise", GR_NR_LEARNED, 0, -200.0f, pn },
        { "preset hiss, level fitted, white", GR_NR_PRESET, GR_NR_HISS, -200.0f, wn },
        { "preset hiss, level -45 dBFS set, white", GR_NR_PRESET, GR_NR_HISS, -45.0f, wn },
        { "preset pink, level fitted, pink", GR_NR_PRESET, GR_NR_PINK, -200.0f, pn },
        { "adaptive, white noise", GR_NR_ADAPTIVE, 0, -200.0f, wn },
        { "adaptive, pink noise", GR_NR_ADAPTIVE, 0, -200.0f, pn },
    };
    for (size_t c = 0; c < GR_COUNT(cases); ++c) {
        gr_nr_reset(r);
        p.mode = cases[c].mode; p.preset = cases[c].preset; p.preset_level_db = cases[c].level;
        gr_nr_set(r, &p);
        if (p.mode == GR_NR_LEARNED) gr_nr_learn(r, 1.9f);     /* the voice starts at 2 s */
        const NrResult m = nr_measure(r, s, cases[c].noise, on, N);
        printf("  %-40s noise %5.2f dB down, voice %+.2f dB\n", cases[c].name, m.noise_red, m.voice_db);
        CHECK(m.noise_red > 10.0 && m.noise_red < 12.5 && fabs(m.voice_db) < 1.0, "noise down by about the reduction set, the voice kept within 1 dB");
        if (p.mode == GR_NR_LEARNED) CHECK(gr_nr_learn_progress(r) == 1.0f, "learning reports it is done");
    }
    /* The adaptive floor against the truth: a -45 dBFS white noise should read -45 */
    {
        gr_nr_reset(r);
        p.mode = GR_NR_ADAPTIVE;
        gr_nr_set(r, &p);
        float* y = buf(N);
        for (int at = 0; at < N; at += 256) {
            const float* ii[1] = { wn + at };
            float* oo[1] = { y + at };
            gr_nr_process(r, ii, oo, GR_MIN(256, N - at));
        }
        const float fr[5] = { 500, 1000, 2000, 4000, 8000 };
        float d[5];
        gr_nr_noise_db(r, 0, fr, d, 5);
        double avg = 0.0;
        for (int i = 0; i < 5; ++i) avg += d[i] / 5.0;
        printf("  the adaptive floor of a -45.0 dBFS white noise reads %.2f dBFS\n", avg);
        CHECK(fabs(avg + 45.0) < 1.0, "minimum statistics finds the noise floor's level");
        free(y);
    }
    /* Profiles saved and loaded */
    {
        float* prof = buf(gr_nr_bins(r));
        GrNr* r2 = gr_nr_create(FS, 1, 0);
        gr_nr_reset(r);
        p.mode = GR_NR_LEARNED;
        gr_nr_set(r, &p);
        gr_nr_learn(r, 1.0f);
        nr_measure(r, s, wn, on, N);
        const bool got = gr_nr_profile_get(r, 0, prof);
        gr_nr_set(r2, &p);
        gr_nr_profile_set(r2, 0, prof);
        const NrResult m = nr_measure(r2, s, wn, on, N);
        CHECK(got && m.noise_red > 10.0, "a learned profile saved and loaded into another one works there");
        gr_nr_free(r2);
        free(prof);
    }

    /* Hum: 50 Hz and 9 harmonics at -30 dBFS each under the voice */
    {
        float* h = buf(N), *x = buf(N), *y = buf(N);
        for (int i = 0; i < N; ++i) {
            double v = 0.0;
            for (int k = 1; k <= 10; ++k) v += sin(2.0 * PI * 50.0 * k * i / FS + k);
            h[i] = (float)(pow(10.0, -1.5) * v);
        }
        GrNr* rh = gr_nr_create(FS, 1, 0);
        gr_nr_defaults(&p);
        p.mode = GR_NR_PRESET; p.preset = GR_NR_HUM50;
        gr_nr_set(rh, &p);
        for (int i = 0; i < N; ++i) x[i] = h[i] + s[i];
        for (int at = 0; at < N; at += 256) {
            const float* ii[1] = { x + at };
            float* oo[1] = { y + at };
            gr_nr_process(rh, ii, oo, GR_MIN(256, N - at));
        }
        const int L = gr_nr_latency(rh), a0 = 48000, len = 48000;     /* 1 s from 1 s on (voice off until 2 s) */
        double worst = 1000.0;
        printf("  hum preset 50 Hz (12 notches, 4 Hz wide), removed per harmonic:");
        for (int k = 1; k <= 10; ++k) {
            const double red = db(tone_amp(h + a0, len, 50.0 * k, FS) / tone_amp(y + a0 + L, len, 50.0 * k, FS));
            printf(" %.0f", red);
            worst = fmin(worst, red);
        }
        printf(" dB\n");
        CHECK(worst > 30.0, "the hum preset removes 50 Hz and its harmonics by more than 30 dB");
        double ss = 0.0, sy = 0.0;
        for (int i = (int)(2.0 * FS); i + L < N; ++i) { ss += (double)s[i] * s[i]; sy += (double)s[i] * y[i + L]; }
        printf("  the voice through the comb: %+.2f dB\n", db(sy / ss));
        CHECK(fabs(db(sy / ss)) < 0.5, "the comb leaves the voice");
        /* Mains a little off: 50.1 Hz */
        for (int i = 0; i < N; ++i) x[i] = (float)(pow(10.0, -1.5) * sin(2.0 * PI * 50.1 * i / FS));
        gr_nr_reset(rh);
        for (int at = 0; at < N; at += 256) {
            const float* ii[1] = { x + at };
            float* oo[1] = { y + at };
            gr_nr_process(rh, ii, oo, GR_MIN(256, N - at));
        }
        printf("  mains at 50.1 Hz instead: fundamental %.1f dB down\n", db(rms(x + a0, len) / rms(y + a0 + L, len)));
        gr_nr_free(rh);
        free(h); free(x); free(y);
    }
    gr_nr_free(r);
    free(s); free(wn); free(pn); free(on);
}

/* ------------------------------------------------------------------------------------------------ */
/* Loudness */

typedef struct Seg { double secs, dbfs; } Seg;

static GrMeterRead lufs_run(int nch, const double* ch_db_offset, const Seg* seg, int nseg, double rate) {
    GrMeter* m = gr_meter_create(rate, nch);
    if (nch == 5) { gr_meter_set_weight(m, 3, 1.41f); gr_meter_set_weight(m, 4, 1.41f); }
    enum { B = 1000 };
    float b[5][B];
    const float* pp[5] = { b[0], b[1], b[2], b[3], b[4] };
    int64_t t = 0;
    for (int s = 0; s < nseg; ++s) {
        const int64_t n = (int64_t)llround(seg[s].secs * rate);
        for (int64_t at = 0; at < n; at += B) {
            const int k = (int)GR_MIN((int64_t)B, n - at);
            for (int i = 0; i < k; ++i, ++t)
                for (int c = 0; c < nch; ++c) b[c][i] = (float)(pow(10.0, (seg[s].dbfs + (ch_db_offset ? ch_db_offset[c] : 0.0)) / 20.0) * sin(2.0 * PI * 1000.0 * t / rate));
            gr_meter_process(m, pp, k);
        }
    }
    GrMeterRead r;
    gr_meter_read(m, &r);
    gr_meter_free(m);
    return r;
}

static void tp_case(double f_frac, double phase_deg, double* got) {
    GrMeter* m = gr_meter_create(FS, 1);
    float x[48000];
    for (int i = 0; i < 48000; ++i) {                   /* faded in over 10 ms: an abrupt start has its own overshoot */
        const double fade = i < 480 ? 0.5 - 0.5 * cos(PI * i / 480.0) : 1.0;
        x[i] = (float)(fade * 0.5 * sin(2.0 * PI * f_frac * i + phase_deg * PI / 180.0));
    }
    const float* pp[1] = { x };
    gr_meter_process(m, pp, 48000);
    GrMeterRead r;
    gr_meter_read(m, &r);
    *got = r.tp_max_db;
    gr_meter_free(m);
}

static void lufs_checks(void) {
    printf("Loudness (EBU R128, BS.1770-4, Tech 3341/3342):\n");
    GrBiquad s, h;
    gr_kweight_design(48000.0, &s, &h);
    CHECK(fabs(s.b0 - 1.53512485958697) < 1e-12 && fabs(s.a1 + 1.69065929318241) < 1e-12 && fabs(h.a2 - 0.99007225036621) < 1e-12,
          "K-weighting at 48 kHz is BS.1770's coefficients");
    double kw = 0.0;
    for (double f = 20.0; f < 20000.0; f *= 1.05) {
        GrBiquad s2, h2;
        gr_kweight_design(44100.0, &s2, &h2);
        const double w48 = 2.0 * PI * f / 48000.0, w44 = 2.0 * PI * f / 44100.0;
        const double d = pdb(gr_bq_mag2(&s, w48) * gr_bq_mag2(&h, w48)) - pdb(gr_bq_mag2(&s2, w44) * gr_bq_mag2(&h2, w44));
        kw = fmax(kw, fabs(d));
    }
    printf("  K-weighting at 44.1 kHz against 48 kHz, 20 Hz-20 kHz: within %.3f dB\n", kw);
    CHECK(kw < 0.05, "K-weighting is the same curve at 44.1 kHz");
    const Seg c1[] = { { 20, -23 } }, c2[] = { { 20, -33 } };
    const Seg c3[] = { { 10, -36 }, { 60, -23 }, { 10, -36 } };
    const Seg c4[] = { { 10, -72 }, { 10, -36 }, { 60, -23 }, { 10, -36 }, { 10, -72 } };
    const Seg c5[] = { { 20, -26 }, { 20.1, -20 }, { 20, -26 } };
    GrMeterRead r = lufs_run(2, NULL, c1, 1, FS);
    printf("  case 1, -23 dBFS 1 kHz stereo: M %.2f, S %.2f, I %.2f LUFS\n", r.momentary, r.short_term, r.integrated);
    CHECK(fabs(r.momentary + 23.0) < 0.1 && fabs(r.short_term + 23.0) < 0.1 && fabs(r.integrated + 23.0) < 0.1, "Tech 3341 case 1: -23.0 LUFS");
    r = lufs_run(2, NULL, c1, 1, 44100.0);
    const float i441 = r.integrated;
    r = lufs_run(2, NULL, c1, 1, 96000.0);
    printf("  the same at 44.1 and 96 kHz: %.2f, %.2f LUFS\n", i441, r.integrated);
    CHECK(fabs(i441 + 23.0) < 0.1 && fabs(r.integrated + 23.0) < 0.1, "-23.0 LUFS at other rates too");
    r = lufs_run(2, NULL, c2, 1, FS);
    const float i2 = r.integrated;
    r = lufs_run(2, NULL, c3, 3, FS);
    const float i3 = r.integrated;
    r = lufs_run(2, NULL, c4, 5, FS);
    const float i4 = r.integrated;
    r = lufs_run(2, NULL, c5, 3, FS);
    const float i5 = r.integrated;
    const double off6[5] = { -28 + 23, -28 + 23, -24 + 23, -30 + 23, -30 + 23 };
    r = lufs_run(5, off6, c1, 1, FS);
    printf("  cases 2-6 (-33; gated -36/-23/-36; -72/-36/-23/-36/-72; -26/-20/-26; 5.0): %.2f %.2f %.2f %.2f %.2f LUFS\n", i2, i3, i4, i5, r.integrated);
    CHECK(fabs(i2 + 33.0) < 0.1 && fabs(i3 + 23.0) < 0.1 && fabs(i4 + 23.0) < 0.1 && fabs(i5 + 23.0) < 0.1 && fabs(r.integrated + 23.0) < 0.1,
          "Tech 3341 cases 2 to 6");
    const Seg l1[] = { { 20, -20 }, { 20, -30 } }, l2[] = { { 20, -20 }, { 20, -15 } }, l3[] = { { 20, -40 }, { 20, -20 } };
    const Seg l4[] = { { 20, -50 }, { 20, -35 }, { 20, -20 }, { 20, -35 }, { 20, -50 } };
    const float a1 = lufs_run(2, NULL, l1, 2, FS).lra, a2 = lufs_run(2, NULL, l2, 2, FS).lra;
    const float a3 = lufs_run(2, NULL, l3, 2, FS).lra, a4 = lufs_run(2, NULL, l4, 5, FS).lra;
    printf("  LRA, Tech 3342 cases 1-4: %.2f %.2f %.2f %.2f LU (10, 5, 20, 15 expected)\n", a1, a2, a3, a4);
    CHECK(fabs(a1 - 10.0) < 1.0 && fabs(a2 - 5.0) < 1.0 && fabs(a3 - 20.0) < 1.0 && fabs(a4 - 15.0) < 1.0, "Tech 3342 cases 1 to 4");
    double t4, t6, t8;
    tp_case(0.25, 45.0, &t4); tp_case(1.0 / 6.0, 60.0, &t6); tp_case(0.125, 67.5, &t8);
    printf("  true peak of -6.02 dBFS sines whose peaks fall between samples: fs/4 %.3f, fs/6 %.3f, fs/8 %.3f dBTP\n", t4, t6, t8);
    CHECK(t4 > -6.42 && t4 < -5.82 && t6 > -6.42 && t6 < -5.82 && t8 > -6.42 && t8 < -5.82, "true peak within +0.2/-0.4 dB (Tech 3341)");
}

/* ------------------------------------------------------------------------------------------------ */
/* Timing: 48 kHz stereo, 256-sample blocks, 20 s of programme */

typedef void (*Proc)(void* o, const float* const* in, float* const* out, int n);
static void p_eq(void* o, const float* const* in, float* const* out, int n) { gr_eq_process((GrEq*)o, in, out, n); }
static void p_eq_glide(void* o, const float* const* in, float* const* out, int n) {
    static int blk;                                     /* every band's frequency moved every block: glides never end */
    ++blk;
    for (int b = 0; b < 8; ++b) set_band((GrEq*)o, b, 1, GR_EQ_BELL, 60.0f * powf(2.0f, (float)b) * (blk % 2 ? 1.3f : 1.0f), 6.0f, 1.0f, 12);
    gr_eq_process((GrEq*)o, in, out, n);
}
static void p_comp(void* o, const float* const* in, float* const* out, int n) { gr_comp_process((GrComp*)o, in, out, NULL, n); }
static void p_lim(void* o, const float* const* in, float* const* out, int n) { gr_lim_process((GrLimiter*)o, in, out, n); }
static void p_gate(void* o, const float* const* in, float* const* out, int n) { gr_gate_process((GrGate*)o, in, out, NULL, n); }
static void p_nr(void* o, const float* const* in, float* const* out, int n) { gr_nr_process((GrNr*)o, in, out, n); }
static void p_meter(void* o, const float* const* in, float* const* out, int n) { (void)out; gr_meter_process((GrMeter*)o, in, n); }

static float* g_bx[2], *g_by[2];
enum { BN = 48000 * 20 };

static void bench(const char* name, Proc f, void* o) {
    const int B = 256;
    for (int at = 0; at + B <= 48000; at += B) {        /* a second to warm up */
        const float* ii[2] = { g_bx[0] + at, g_bx[1] + at };
        float* oo[2] = { g_by[0] + at, g_by[1] + at };
        f(o, ii, oo, B);
    }
    const int64_t t0 = gr_clock_ticks();
    for (int at = 0; at + B <= BN; at += B) {
        const float* ii[2] = { g_bx[0] + at, g_bx[1] + at };
        float* oo[2] = { g_by[0] + at, g_by[1] + at };
        f(o, ii, oo, B);
    }
    const double ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
    printf("  %-44s %7.1f ns per stereo sample  %6.3f%% of a core\n", name, ms * 1e6 / BN, ms / (BN / 48.0) * 100.0);
}

static void benches(void) {
    printf("Timing, 48 kHz stereo, 256-sample blocks:\n");
    for (int k = 0; k < 2; ++k) { g_bx[k] = buf(BN); g_by[k] = buf(BN); }
    for (int i = 0; i < BN; ++i) {                      /* programme: noise with a loud/quiet envelope */
        const double env = (i / 24000) % 2 ? 0.5 : 0.02;
        g_bx[0][i] = (float)(env * urand()); g_bx[1][i] = (float)(env * urand());
    }
    GrEq* q = gr_eq_create(FS, 2);
    for (int b = 0; b < 8; ++b) set_band(q, b, 1, GR_EQ_BELL, 60.0f * powf(2.0f, (float)b), b % 2 ? 3.0f : -3.0f, 1.0f, 12);
    gr_eq_reset(q);
    bench("EQ, 8 bells", p_eq, q);
    set_band(q, 0, 1, GR_EQ_LOWCUT, 40.0f, 0, 0.7f, 48); set_band(q, 7, 1, GR_EQ_HIGHCUT, 15000.0f, 0, 0.7f, 48);
    gr_eq_reset(q);
    bench("EQ, 6 bells + two 48 dB/oct cuts (14 sections)", p_eq, q);
    bench("EQ, 8 bells all gliding (redesign every 64)", p_eq_glide, q);
    gr_eq_free(q);
    GrComp* c = gr_comp_create(FS, 2);
    GrCompParams cp;
    gr_comp_defaults(&cp);
    gr_comp_set(c, &cp);
    bench("compressor, peak", p_comp, c);
    cp.rms = 1; cp.auto_release = 1; cp.lookahead_ms = 5.0f; cp.sc_hpf_hz = 100.0f; cp.auto_makeup = 1;
    gr_comp_set(c, &cp);
    bench("compressor, RMS, auto release, lookahead, HPF", p_comp, c);
    gr_comp_free(c);
    for (int i = 0; i < BN; ++i) { g_bx[0][i] *= 8.0f; g_bx[1][i] *= 8.0f; }
    GrLimiter* l = gr_lim_create(FS, 2, 1.5f);
    bench("true-peak limiter (input up to +12 dBFS)", p_lim, l);
    gr_lim_free(l);
    for (int i = 0; i < BN; ++i) { g_bx[0][i] *= 0.125f; g_bx[1][i] *= 0.125f; }
    GrGate* g = gr_gate_create(FS, 2);
    GrGateParams gp;
    gr_gate_defaults(&gp);
    gp.threshold_db = -20.0f; gp.sc_hpf_hz = 100.0f;
    gr_gate_set(g, &gp);
    bench("gate, key HPF", p_gate, g);
    gp.mode = GR_GATE_EXPANDER;
    gr_gate_set(g, &gp);
    bench("expander", p_gate, g);
    gr_gate_free(g);
    GrNr* r = gr_nr_create(FS, 2, 0);
    GrNrParams np;
    gr_nr_defaults(&np);
    gr_nr_set(r, &np);
    bench("noise reduction, live (512), adaptive", p_nr, r);
    np.hum_on = 1;
    gr_nr_set(r, &np);
    bench("noise reduction, live, adaptive + 12-notch hum comb", p_nr, r);
    gr_nr_free(r);
    r = gr_nr_create(FS, 2, 1);
    np.hum_on = 0; np.mode = GR_NR_PRESET; np.preset = GR_NR_PINK;
    gr_nr_set(r, &np);
    bench("noise reduction, quality (1024), preset fitted", p_nr, r);
    gr_nr_free(r);
    GrMeter* m = gr_meter_create(FS, 2);
    bench("meters: peak, RMS, true peak, LUFS M/S/I, LRA", p_meter, m);
    gr_meter_free(m);
    for (int k = 0; k < 2; ++k) { free(g_bx[k]); free(g_by[k]); }
}

static void fft_checks(void) {
    GrFft f;
    gr_fft_init(&f, 512);
    float x[512], y[512], re[257], im[257];
    for (int i = 0; i < 512; ++i) x[i] = urand();
    gr_fft_forward(&f, x, re, im);
    double e = 0.0, ref = 0.0;
    for (int k = 0; k < 257; k += 37) {                 /* against a direct DFT */
        double cr = 0.0, ci = 0.0;
        for (int i = 0; i < 512; ++i) { cr += x[i] * cos(2.0 * PI * k * i / 512); ci -= x[i] * sin(2.0 * PI * k * i / 512); }
        e = fmax(e, fmax(fabs(cr - re[k]), fabs(ci - im[k])));
        ref = fmax(ref, sqrt(cr * cr + ci * ci));
    }
    gr_fft_inverse(&f, re, im, y);
    double r = 0.0;
    for (int i = 0; i < 512; ++i) r = fmax(r, fabs(y[i] - x[i]));
    CHECK(e < 1e-4 * ref + 1e-4 && r < 1e-5, "the real FFT matches a direct DFT and inverts");
    gr_fft_free(&f);
}

/* What is left of x after the best sine at f (cycles a sample) and any offset are taken out, against that
   sine: THD+N, dB */
static double thdn_db(const float* x, int n, double f) {
    double ss = 0, sc = 0, cc = 0, s1 = 0, c1 = 0, xs = 0, xc = 0, x1 = 0;
    for (int i = 0; i < n; ++i) {
        const double s = sin(2.0 * PI * f * i), c = cos(2.0 * PI * f * i);
        ss += s * s; sc += s * c; cc += c * c; s1 += s; c1 += c; xs += x[i] * s; xc += x[i] * c; x1 += x[i];
    }
    /* Least squares for a, b, d in a sin + b cos + d (3x3, by Cramer) */
    const double A[3][3] = { { ss, sc, s1 }, { sc, cc, c1 }, { s1, c1, (double)n } }, B[3] = { xs, xc, x1 };
#define DET3(m) (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))
    const double D = DET3(A);
    double r[3];
    for (int k = 0; k < 3; ++k) {
        double M[3][3];
        memcpy(M, A, sizeof M);
        for (int i = 0; i < 3; ++i) M[i][k] = B[i];
        r[k] = DET3(M) / D;
    }
#undef DET3
    double e = 0.0;
    for (int i = 0; i < n; ++i) { const double d = x[i] - (r[0] * sin(2.0 * PI * f * i) + r[1] * cos(2.0 * PI * f * i) + r[2]); e += d * d; }
    const double sig = 0.5 * (r[0] * r[0] + r[1] * r[1]) * n;
    return pdb(e / sig);
}

/* A tone through the converter, n outputs; corrections (if any) moved every block of blk outputs */
static void asrc_run(GrAsrc* a, double fin, double in_rate, float* out, int n, int blk, double wobble) {
    static float in[2][8192];
    static float o2[8192];
    float* op[2];
    const float* ip[2] = { in[0], in[1] };
    int64_t t = 0;
    uint32_t seed = 12345;
    for (int done = 0; done < n; done += blk) {
        if (wobble > 0.0) { seed = seed * 1664525u + 1013904223u; gr_asrc_correct(a, wobble * ((double)(seed >> 8) / 8388608.0 - 1.0)); }
        const int m = GR_MIN(blk, n - done), need = gr_asrc_need(a, m);
        for (int i = 0; i < need; ++i, ++t) in[0][i] = in[1][i] = (float)(0.5 * sin(2.0 * PI * fin * (double)t / in_rate));
        op[0] = out + done;
        op[1] = o2;
        gr_asrc_process(a, ip, op, m);
    }
}

static void asrc_checks(void) {
    printf("Variable-ratio sample rate conversion:\n");
    enum { N = 48000 };
    static float y[N];
    struct { double in, out; double f; int taps; double corr; } cases[] = {
        { 48000, 48000, 1000, 64, 1e-4 }, { 48000, 48000, 10000, 64, 1e-4 }, { 44100, 48000, 1000, 64, 0 }, { 44100, 48000, 19000, 64, 0 },
        { 48000, 44100, 1000, 64, 0 }, { 48000, 44100, 19000, 64, 0 }, { 48000, 48000, 1000, 128, 1e-4 }, { 44100, 48000, 19000, 128, 0 },
    };
    double worst64 = -999, worst128 = -999;
    for (size_t k = 0; k < GR_COUNT(cases); ++k) {
        GrAsrc* a = gr_asrc_create(cases[k].in, cases[k].out, 2, cases[k].taps);
        gr_asrc_correct(a, cases[k].corr);
        asrc_run(a, cases[k].f, cases[k].in, y, N, 480, 0.0);
        const double fo = cases[k].f / cases[k].in * gr_asrc_step(a);            /* cycles per output sample */
        const double d = thdn_db(y + 4800, N - 4800, fo);
        printf("  %5.1f -> %5.1f kHz, %5.0f Hz, %3d taps%s: THD+N %.1f dB\n", cases[k].in / 1000, cases[k].out / 1000, cases[k].f, cases[k].taps,
               cases[k].corr != 0 ? ", +100 ppm" : "", d);
        if (cases[k].taps == 64) worst64 = fmax(worst64, d); else worst128 = fmax(worst128, d);
        gr_asrc_free(a);
    }
    CHECK(worst64 < -98.0, "64 taps: every tone up to 19 kHz comes through cleaner than -98 dB (-105 dB in the middle of the band)");
    CHECK(worst128 < -109.0, "128 taps: cleaner than -109 dB");
    /* The ratio corrected every 10 ms by up to 500 ppm, at random: no clicks, the tone stays clean */
    {
        GrAsrc* a = gr_asrc_create(48000, 48000, 2, 64);
        asrc_run(a, 1000, 48000, y, N, 480, 5e-4);
        /* A click is a sudden bend: the second difference of a 0.5 sine at 1 kHz is at most 0.5 (2 pi f / fs)^2 */
        double bend = 0.0;
        for (int i = 4800; i < N - 1; ++i) bend = fmax(bend, fabs((double)y[i + 1] - 2.0 * y[i] + y[i - 1]));
        const double most = 0.5 * pow(2.0 * PI * 1000.0 / 48000.0, 2.0);
        printf("  ratio moved by up to 500 ppm every 10 ms: sharpest bend %.5f, the sine's own %.5f\n", bend, most);
        const double worst = bend / most;        CHECK(worst < 1.01, "a ratio moved every block makes no click");
        gr_asrc_free(a);
    }
    /* Converting down: what is above the new Nyquist must not fold back */
    {
        GrAsrc* a = gr_asrc_create(48000, 44100, 2, 64);
        asrc_run(a, 23000, 48000, y, N, 480, 0.0);
        const double alias = db(rms(y + 4800, N - 4800) / (0.5 / sqrt(2.0)));
        gr_asrc_free(a);
        a = gr_asrc_create(48000, 44100, 2, 64);
        asrc_run(a, 18000, 48000, y, N, 480, 0.0);
        const double pass = db(rms(y + 4800, N - 4800) / (0.5 / sqrt(2.0)));
        gr_asrc_free(a);
        printf("  48 -> 44.1 kHz: 23 kHz folds back at %.1f dB, 18 kHz passes at %.3f dB\n", alias, pass);
        CHECK(alias < -80.0 && fabs(pass) < 0.1, "converting down: nothing folds back, the top of the band passes");
    }
    /* Cost */
    {
        GrAsrc* a64 = gr_asrc_create(48000, 48000, 2, 64);
        GrAsrc* a128 = gr_asrc_create(48000, 48000, 2, 128);
        gr_asrc_correct(a64, 1e-4);
        gr_asrc_correct(a128, 1e-4);
        static float big[48000 * 4];
        int64_t t0 = gr_clock_ticks();
        asrc_run(a64, 1000, 48000, big, 48000 * 4, 480, 0.0);
        const double ms64 = gr_clock_ticks_ms(gr_clock_ticks() - t0);
        t0 = gr_clock_ticks();
        asrc_run(a128, 1000, 48000, big, 48000 * 4, 480, 0.0);
        const double ms128 = gr_clock_ticks_ms(gr_clock_ticks() - t0);
        printf("  bench: stereo 48 kHz, 64 taps %.1f ns a stereo sample (%.2f%% of a core), 128 taps %.1f ns (%.2f%%)\n",
               ms64 * 1e6 / (48000 * 4), ms64 / 40.0, ms128 * 1e6 / (48000 * 4), ms128 / 40.0);
        gr_asrc_free(a64);
        gr_asrc_free(a128);
    }
}

/* The monitor: what a source's history (media/gr_scope) receives, through the strip, measured before and after */
static void fxmon_checks(void) {
    enum { RATE = 48000 };
    GrScope* sc = gr_scope_make(2, RATE);
    GrFxMon* m = gr_fxmon_create();
    float* fr = (float*)malloc(sizeof(float) * 2 * RATE * 3);
    for (int i = 0; i < RATE * 3; ++i) fr[2 * i] = fr[2 * i + 1] = 0.5f * (float)sin(2.0 * PI * 1000.0 * i / RATE);   /* -6 dBFS */
    GrStripParams p;
    gr_strip_defaults(&p);
    p.trim_db = 12.0f;
    p.lim_on = true;
    p.lim_ceiling_dbtp = -1.0f;
    CHECK(!gr_fxmon_run(m, sc, &p), "nothing to process before the source has sound");
    gr_scope_push(sc, fr, RATE);                        /* starts from what arrives after it first saw the source */
    gr_fxmon_run(m, sc, &p);
    gr_fxmon_reset(m);
    GrFxMonRead r;
    gr_fxmon_read(m, &r);
    gr_scope_push(sc, fr, RATE);
    const bool ran = gr_fxmon_run(m, sc, &p);
    for (int i = 0; i < 1000 && gr_fxmon_run(m, sc, &p); ++i) {}      /* a few milliseconds of work at a time, as frames would */
    gr_fxmon_read(m, &r);
    printf("  monitor: in %.2f dBFS, %.2f LUFS momentary; out %.2f dBFS, %.2f dBTP; limiter %.2f dB; latency %d\n", r.in_peak_db, r.in.momentary,
           r.out_peak_db, r.out.tp_max_db, r.strip.lim_db, r.latency);
    CHECK(ran && r.live && r.channels == 2 && r.rate == RATE, "it processes what arrived, and says it is live");
    CHECK(fabsf(r.in_peak_db + 6.02f) < 0.05f && fabsf(r.in.momentary + 6.02f) < 0.1f, "it measures the sound as it arrives");
    CHECK(r.out.tp_max_db <= -0.99f && r.out_peak_db > -1.6f && r.strip.lim_db > 4.0f, "and after the strip: +12 dB of trim held under a -1 dBTP ceiling");
    gr_fxmon_read(m, &r);
    CHECK(r.in_peak_db <= GR_DSP_FLOOR_DB, "the peaks since the last read are cleared by reading");
    /* Far behind: it catches up from half a second ago, never processes seconds at once */
    gr_scope_push(sc, fr, RATE * 3);
    const double t0 = gr_clock_ms();
    gr_fxmon_run(m, sc, &p);
    printf("  monitor: catching up after 3 s took %.2f ms\n", gr_clock_ms() - t0);
    p.on = false;
    gr_scope_push(sc, fr, RATE / 2);
    gr_fxmon_run(m, sc, &p);
    gr_fxmon_read(m, &r);                               /* this one crossfaded from the processed sound */
    gr_scope_push(sc, fr, RATE / 2);
    gr_fxmon_run(m, sc, &p);
    gr_fxmon_read(m, &r);
    printf("  monitor: bypassed, out %.2f dBFS (in %.2f), strip's last block out %.2f, lim %.2f\n", r.out_peak_db, r.in_peak_db, r.strip.out_peak_db, r.strip.lim_db);
    CHECK(fabsf(r.out_peak_db + 6.02f) < 0.05f, "bypassed, the sound comes out as it went in");
    gr_fxmon_free(m);
    gr_scope_free(sc);
    free(fr);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    gr_clock_init();
    fft_checks();
    eq_checks();
    comp_checks();
    lim_checks();
    gate_checks();
    nr_checks();
    lufs_checks();
    strip_checks();
    fxmon_checks();
    asrc_checks();
    benches();
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
