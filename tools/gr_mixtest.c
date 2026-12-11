/* The mixer's checks against what it must do, and its cost: no device, every clock simulated
   (engine/gr_mixer). */

#include "engine/gr_mixer.h"
#include "dsp/gr_dsp.h"
#include "base/gr_clock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int checks, failures;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)
#define PI 3.14159265358979323846
enum { RATE = 48000, BLK = 480 };

static double db(double x) { return x > 1e-30 ? 20.0 * log10(x) : -600.0; }
static double pdb(double x) { return x > 1e-30 ? 10.0 * log10(x) : -600.0; }

static float L[RATE * 4], R[RATE * 4], ML[RATE * 4], MR[RATE * 4];

static void run(GrMixer* m, int frames, int at) {
    for (int done = 0; done < frames; done += BLK) {
        float* p[2] = { L + at + done, R + at + done };
        float* o[2] = { ML + at + done, MR + at + done };
        gr_mix_process(m, p, o, GR_MIN(BLK, frames - done), 0);
    }
}

static double peak(const float* x, int n) { double p = 0; for (int i = 0; i < n; ++i) p = fmax(p, fabs(x[i])); return p; }
static double bend(const float* x, int n) { double b = 0; for (int i = 1; i < n - 1; ++i) b = fmax(b, fabs((double)x[i + 1] - 2.0 * x[i] + x[i - 1])); return b; }

/* What is left after the best sine at f (cycles a sample) is taken out, against it */
static double thdn_db(const float* x, int n, double f) {
    double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0;
    for (int i = 0; i < n; ++i) { const double s = sin(2 * PI * f * i), c = cos(2 * PI * f * i); ss += s * s; sc += s * c; cc += c * c; xs += x[i] * s; xc += x[i] * c; }
    const double d = ss * cc - sc * sc, a = (xs * cc - xc * sc) / d, b = (xc * ss - xs * sc) / d;
    double e = 0;
    for (int i = 0; i < n; ++i) { const double r = x[i] - (a * sin(2 * PI * f * i) + b * cos(2 * PI * f * i)); e += r * r; }
    return pdb(e / (0.5 * (a * a + b * b) * n));
}

/* The same, at the frequency near f that fits best (a clock off by a few hundred ppm moves the tone) */
static double thdn_near_db(const float* x, int n, double f, double* found) {
    double lo = f * 0.995, hi = f * 1.005;
    for (int it = 0; it < 80; ++it) {
        const double a = lo + (hi - lo) * 0.382, b = lo + (hi - lo) * 0.618;
        if (thdn_db(x, n, a) < thdn_db(x, n, b)) hi = b; else lo = a;
    }
    *found = (lo + hi) * 0.5;
    return thdn_db(x, n, *found);
}

static GrStripParams flat(void) { GrStripParams s; gr_strip_defaults(&s); return s; }

/* A clip of a sine (mono or stereo), amplitude a */
static float* sine_clip(int ch, double f, double a, double rate, int64_t frames) {
    float* x = (float*)malloc(sizeof(float) * (size_t)(frames * ch));
    for (int64_t i = 0; i < frames; ++i) for (int c = 0; c < ch; ++c) x[i * ch + c] = (float)(a * sin(2 * PI * f * (double)i / rate));
    return x;
}

/* ---- Two clocks: a card running off by ppm, delivering in bursts, for a long time ---- */
static void drift_case(double in_rate, double ppm, int burst, double seconds) {
    GrMixer* m = gr_mix_create(RATE);
    const int s = gr_mix_open_live(m, 2, in_rate);
    GrMixChParams p = { 0.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, s, &p);
    /* The card's real rate is off by ppm; it hands over a burst whenever one is due by its clock (with jitter) */
    const double real = in_rate * (1.0 + ppm * 1e-6);
    double due = 0.0;
    int64_t made = 0;
    static float buf[8192 * 2];
    uint32_t seed = 7;
    int64_t t_out = 0;
    float worst_q = 0.0f, best_q = 1e9f;
    uint32_t under0 = 0;
    double settle_ppm = 0.0;
    const int64_t total = (int64_t)(seconds * RATE);
    while (t_out < total) {
        /* Time of the mixer's clock, in seconds, at the end of this block */
        const double now = (double)(t_out + BLK) / RATE;
        due = now * real;
        while ((double)made + burst <= due) {
            seed = seed * 1664525u + 1013904223u;
            int n = burst;
            if ((seed >> 28) == 0) n = burst * 2;                       /* sometimes two at once, after a late wake */
            if ((double)made + n > due + burst) n = burst;
            for (int i = 0; i < n; ++i) { const float v = (float)(0.5 * sin(2 * PI * 1000.0 * (double)(made + i) / in_rate)); buf[2 * i] = buf[2 * i + 1] = v; }
            made += n;
            gr_mix_push(m, s, buf, n, (GrTime)((double)made / real * 1e9));
        }
        float* pp[2] = { L, R }, *mm[2] = { ML, MR };
        gr_mix_process(m, pp, mm, BLK, (GrTime)((double)t_out / RATE * 1e9));
        t_out += BLK;
        GrMixChMeters cm;
        gr_mix_ch_meters(m, s, &cm);
        if (t_out == RATE * 2) under0 = cm.underruns;                   /* after the first prime */
        if (t_out > RATE * 20) { worst_q = fmaxf(worst_q, cm.queue_ms); best_q = fminf(best_q, cm.queue_ms); }
        if (t_out >= total - RATE) settle_ppm = cm.ppm;
        if (getenv("MIXTRACE") && t_out % (RATE * 5) == 0) printf("    t %5.1f s  queue %6.2f ms  ppm %+8.1f  state %d\n", (double)t_out / RATE, cm.queue_ms, cm.ppm, cm.state);
    }
    /* The last block's tone: clean, at the card's real frequency as heard on the mixer's clock */
    {
        static float last[RATE];
        float* pp[2] = { last, R }, *mm[2] = { ML, MR };
        for (int k = 0; k < RATE / BLK; ++k) {
            const double now = (double)(t_out + BLK) / RATE;
            due = now * real;
            while ((double)made + burst <= due) {
                for (int i = 0; i < burst; ++i) { const float v = (float)(0.5 * sin(2 * PI * 1000.0 * (double)(made + i) / in_rate)); buf[2 * i] = buf[2 * i + 1] = v; }
                made += burst;
                gr_mix_push(m, s, buf, burst, (GrTime)((double)made / real * 1e9));
            }
            pp[0] = last + k * BLK;
            gr_mix_process(m, pp, mm, BLK, (GrTime)((double)t_out / RATE * 1e9));
            t_out += BLK;
        }
        GrMixChMeters cm;
        gr_mix_ch_meters(m, s, &cm);
        /* Mono at the centre: each side -3 dB; the tone's frequency on the mixer's clock: 1 kHz x (1 + ppm) */
        /* Purity in windows of 4096 (its pitch, steered, moves a little over a second), and clicks */
        double d = -600.0, fq;
        for (int at = 0; at + 4096 <= RATE; at += 4096) d = fmax(d, thdn_near_db(last + at, 4096, 1000.0 / RATE, &fq));
        const double bk = bend(last, RATE), own = 0.5 * pow(2 * PI * 1000.0 / RATE, 2.0);
        printf("  %5.1f kHz card %+6.0f ppm, bursts of %d, %3.0f s: queue %.1f..%.1f ms, steered to %+.0f ppm, faults after start %u, THD+N %.1f dB, bend %.5f (the sine's %.5f)\n",
               in_rate / 1000, ppm, burst, seconds, best_q, worst_q, settle_ppm, cm.underruns + cm.overruns - under0, d, bk, own);
        CHECK(cm.underruns + cm.overruns == under0, "two clocks never drift apart: no fault after the start");
        CHECK(fabs(settle_ppm - ppm) < 2.0, "the steering measures the card's real rate");
        CHECK(d < -95.0 && bk < own * 1.02, "and the sound stays clean while it steers: no click");
        CHECK(worst_q - best_q < 40.0f, "the queue holds steady");
    }
    gr_mix_close(m, s);
    gr_mix_free(m);
}

static void drift_checks(void) {
    printf("Clocks:\n");
    drift_case(48000, 200, 480, 120);
    drift_case(48000, -300, 441, 120);
    drift_case(44100, 150, 441, 60);
    drift_case(96000, -1000, 960, 60);
}

static void mix_checks(void) {
    printf("Mixing:\n");
    GrMixer* m = gr_mix_create(RATE);
    /* Pan law: mono in the middle -3.01 dB each side; hard left all left */
    const int a = gr_mix_open_clip(m, sine_clip(1, 1000, 0.5, RATE, RATE * 4), RATE * 4, 1, RATE, true);
    GrMixChParams p = { 0.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, a, &p);
    gr_mix_clip_play(m, a, true, true);
    run(m, RATE, 0);
    const double l0 = db(peak(L + RATE / 2, RATE / 2) / 0.5), r0 = db(peak(R + RATE / 2, RATE / 2) / 0.5);
    p.pan = -1.0f;
    gr_mix_set(m, a, &p);
    run(m, RATE, 0);
    const double l1 = db(peak(L + RATE / 2, RATE / 2) / 0.5), r1 = db(peak(R + RATE / 2, RATE / 2) / 0.5);
    printf("  pan: centre %.2f / %.2f dB, hard left %.2f / %.1f dB\n", l0, r0, l1, r1);
    CHECK(fabs(l0 + 3.01) < 0.02 && fabs(r0 + 3.01) < 0.02 && fabs(l1) < 0.02 && r1 < -100, "pan: constant power, -3 dB in the middle");
    /* Fader and how much is on air */
    p.pan = 0.0f;
    p.air = 0.5f;
    gr_mix_set(m, a, &p);
    run(m, RATE, 0);
    const double half = db(peak(L + RATE / 2, RATE / 2) / 0.5);
    p.air = 1.0f;
    p.fader_db = -20.0f;
    gr_mix_set(m, a, &p);
    run(m, RATE, 0);
    const double f20 = db(peak(L + RATE / 2, RATE / 2) / 0.5);
    printf("  on air half: %.2f dB; fader -20: %.2f dB\n", half, f20);
    CHECK(fabs(half - (-3.01 - 6.02)) < 0.03 && fabs(f20 - (-23.01)) < 0.03, "fader and on-air amount land where they should");
    /* A fader thrown from -20 to +6 and the mute: they glide, nothing clicks */
    p.fader_db = 6.0f;
    gr_mix_set(m, a, &p);
    run(m, BLK * 4, 0);
    p.mute = true;
    gr_mix_set(m, a, &p);
    run(m, BLK * 4, BLK * 4);
    const double bmax = bend(L, BLK * 8), sine = 0.5 * 2.0 * 0.7071 * pow(2 * PI * 1000.0 / RATE, 2.0);
    printf("  fader thrown 26 dB, then muted: sharpest bend %.5f, the loudest sine's own %.5f\n", bmax, sine);
    CHECK(bmax < sine * 1.3, "gains glide: no zipper, no click");
    CHECK(peak(L + BLK * 6, BLK * 2) < 1e-6, "muted is silent");
    /* Solo: the monitor takes the soloed channel before its fader; the programme goes on as it was */
    const int b = gr_mix_open_clip(m, sine_clip(1, 440, 0.25, RATE, RATE * 4), RATE * 4, 1, RATE, true);
    GrMixChParams pa = { -20.0f, 0.0f, false, true, 1.0f }, pb = { 0.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, a, &pa);
    gr_mix_set(m, b, &pb);
    gr_mix_clip_play(m, b, true, true);
    run(m, RATE, 0);
    const double mon_1k = thdn_db(ML + RATE / 2, RATE / 2, 1000.0 / RATE), mon_pk = db(peak(ML + RATE / 2, RATE / 2) / 0.5);
    GrMixMeters mm;
    gr_mix_meters(m, &mm);
    printf("  solo: monitor %.2f dB (pre-fader, the other channel %.1f dB under it)\n", mon_pk, mon_1k);
    CHECK(mm.pfl && fabs(mon_pk + 3.01) < 0.05 && mon_1k < -90.0, "solo: the monitor hears that channel alone, before its fader");
    pa.solo = false;
    gr_mix_set(m, a, &pa);
    gr_mix_close(m, b);
    /* The safety limiter: two loud channels summed stay under the ceiling */
    const int c2 = gr_mix_open_clip(m, sine_clip(2, 997, 0.9, RATE, RATE * 4), RATE * 4, 2, RATE, true);
    GrMixChParams loud = { 6.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, c2, &loud);
    pa.fader_db = 6.0f;
    gr_mix_set(m, a, &pa);
    gr_mix_clip_play(m, c2, true, true);
    gr_mix_reset_loudness(m);
    run(m, RATE * 2, 0);
    gr_mix_meters(m, &mm);
    printf("  two channels summed far over full scale: programme %.2f dBTP, the limiter takes %.1f dB\n", mm.loud.tp_max_db, mm.lim_db);
    CHECK(mm.loud.tp_max_db <= -0.99f, "the programme never passes the -1 dBTP ceiling");
    gr_mix_close(m, c2);
    gr_mix_close(m, a);
    gr_mix_free(m);
}

/* Two channels of one sound, one with a compressor looking 10 ms ahead: they still meet sample for sample */
static void align_checks(void) {
    GrMixer* m = gr_mix_create(RATE);
    const int a = gr_mix_open_clip(m, sine_clip(1, 1000, 0.25, RATE, RATE * 4), RATE * 4, 1, RATE, false);
    const int b = gr_mix_open_clip(m, sine_clip(1, 1000, 0.25, RATE, RATE * 4), RATE * 4, 1, RATE, false);
    GrStripParams fx = flat();
    fx.comp_on = true;
    fx.comp_threshold_db = 0.0f;
    fx.comp_knee_db = 0.0f;
    fx.comp_lookahead_ms = 10.0f;
    fx.comp_auto_makeup = false;
    fx.comp_makeup_db = 0.0f;
    gr_mix_set_fx(m, a, &fx);
    GrMixChParams p = { 0.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, a, &p);
    gr_mix_set(m, b, &p);
    gr_mix_clip_play(m, a, true, true);
    gr_mix_clip_play(m, b, true, true);
    run(m, RATE, 0);
    /* In line, the two add up to twice one: 0.25 x 2 x -3 dB */
    const double sum = db(peak(L + RATE / 2, RATE / 2) / 0.5);
    GrMixMeters mm;
    gr_mix_meters(m, &mm);
    printf("  a compressor looking 10 ms ahead on one of two copies: the sum is %.3f dB (in line: %.3f), latency %d frames\n", sum, -3.01, mm.latency);
    CHECK(fabs(sum + 3.01) < 0.02, "channels with different look-ahead come out in line");
    /* A clip that isn't looped plays out and says so */
    run(m, RATE * 3 + BLK * 4, 0);
    GrMixChMeters cm;
    gr_mix_ch_meters(m, b, &cm);
    CHECK(cm.state == GR_MIX_ENDED, "a clip that plays out says it ended");
    gr_mix_free(m);
}

/* A card unplugged and plugged back: silence and a count while it is gone, then it comes back by itself */
static void fault_checks(void) {
    printf("Faults:\n");
    GrMixer* m = gr_mix_create(RATE);
    const int s = gr_mix_open_live(m, 1, RATE);
    GrMixChParams p = { 0.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, s, &p);
    static float buf[480];
    int64_t made = 0;
    int states[3] = { 0 };
    double gone_pk = 0.0;
    for (int k = 0; k < 600; ++k) {                                     /* 6 s: plugged, gone from 2 s to 4 s, back */
        const bool there = k < 200 || k >= 400;
        if (there) {
            for (int i = 0; i < 480; ++i) buf[i] = (float)(0.5 * sin(2 * PI * 1000.0 * (double)(made + i) / RATE));
            made += 480;
            gr_mix_push(m, s, buf, 480, (GrTime)made * 1000000000 / RATE);
        }
        float* pp[2] = { L, R }, *mm[2] = { ML, MR };
        gr_mix_process(m, pp, mm, 480, (GrTime)k * 10000000);
        GrMixChMeters cm;
        gr_mix_ch_meters(m, s, &cm);
        if (k == 190) states[0] = cm.state;
        if (k == 300) { states[1] = cm.state; }
        if (k > 230 && k < 400) gone_pk = fmax(gone_pk, peak(L, 480));
        if (k == 599) states[2] = cm.state;
        if (k == 599) printf("  gone for 2 s: %u underrun(s), silent while gone (peak %.1f dB), running again after: %s\n", cm.underruns, db(gone_pk), cm.state == GR_MIX_RUNNING ? "yes" : "no");
        if (k == 599) CHECK(cm.underruns == 1 && cm.overruns == 0, "one fault counted, no more");
    }
    CHECK(states[0] == GR_MIX_RUNNING && states[1] == GR_MIX_PRIMING && states[2] == GR_MIX_RUNNING && gone_pk < 1e-6, "a card that goes away is silence, and comes back by itself");
    gr_mix_close(m, s);
    /* 5.1 into stereo: each speaker where it belongs, the LFE left out */
    const int six = 6;
    for (int spk = 0; spk < six; ++spk) {
        float* x = (float*)calloc((size_t)(RATE * six), sizeof(float));
        for (int i = 0; i < RATE; ++i) x[i * six + spk] = (float)(0.5 * sin(2 * PI * 1000.0 * i / RATE));
        const int c = gr_mix_open_clip(m, x, RATE, six, RATE, true);
        gr_mix_set(m, c, &p);
        gr_mix_clip_play(m, c, true, true);
        run(m, RATE / 2, 0);
        const double l = db(peak(L + RATE / 4, RATE / 4) / 0.5), r = db(peak(R + RATE / 4, RATE / 4) / 0.5);
        static const double el[6] = { 0, -600, -3.01, -600, -3.01, -600 }, er[6] = { -600, 0, -3.01, -600, -600, -3.01 };
        static const char* name[6] = { "FL", "FR", "FC", "LFE", "BL", "BR" };
        printf("  5.1 %-3s -> left %7.2f dB, right %7.2f dB\n", name[spk], l, r);
        CHECK((el[spk] < -100 ? l < -100 : fabs(l - el[spk]) < 0.02) && (er[spk] < -100 ? r < -100 : fabs(r - er[spk]) < 0.02), "an ITU downmix of 5.1");
        gr_mix_close(m, c);
        run(m, BLK * 8, 0);
    }
    gr_mix_free(m);
}

static void bench(void) {
    printf("Cost (48 kHz, blocks of 480):\n");
    for (int heavy = 0; heavy < 2; ++heavy) {
        GrMixer* m = gr_mix_create(RATE);
        int slots[64];
        for (int i = 0; i < 64; ++i) {
            slots[i] = gr_mix_open_live(m, 2, i % 3 ? 48000 : 44100);
            GrMixChParams p = { -6.0f, (float)(i % 5) * 0.2f - 0.4f, false, false, 1.0f };
            gr_mix_set(m, slots[i], &p);
            GrStripParams fx = flat();
            if (heavy) { fx.nr_on = fx.gate_on = fx.eq_on = fx.comp_on = fx.lim_on = true; fx.eq[3].on = true; fx.eq[3].gain_db = 3.0f; }
            gr_mix_set_fx(m, slots[i], &fx);
        }
        static float buf[960 * 2];
        for (int i = 0; i < 960 * 2; ++i) buf[i] = (float)(0.3 * sin(i * 0.05));
        double acc[64] = { 0 };
        const int blocks = 1000;                                        /* 10 s of sound */
        int64_t spent = 0;
        for (int k = 0; k < blocks; ++k) {
            for (int i = 0; i < 64; ++i) {
                const double rate = i % 3 ? 48000.0 : 44100.0;
                acc[i] += rate * BLK / RATE;
                const int n = (int)acc[i];
                acc[i] -= n;
                gr_mix_push(m, slots[i], buf, n, (GrTime)k * 10000000);
            }
            float* pp[2] = { L, R }, *mm[2] = { ML, MR };
            const int64_t t0 = gr_clock_ticks();
            gr_mix_process(m, pp, mm, BLK, (GrTime)k * 10000000);
            spent += gr_clock_ticks() - t0;
        }
        const double ms = gr_clock_ticks_ms(spent);
        GrMixMeters mm;
        gr_mix_meters(m, &mm);
        printf("  64 stereo inputs (a third at 44.1 kHz), %s: a block takes %.1f%% of its length (%d threads)\n",
               heavy ? "every stage of every strip on" : "strips with nothing on", ms / 100.0, mm.hands);
        CHECK(ms / 100.0 < (heavy ? 50.0 : 25.0), "64 channels keep well inside their time");
        gr_mix_free(m);
    }
}

/* A worker that stops in the middle of a channel: the mixer goes on, on time, without it; it comes back */
static void stall_checks(void) {
    GrMixer* m = gr_mix_create(RATE);
    for (int i = 0; i < 32; ++i) {
        const int s = gr_mix_open_clip(m, sine_clip(1, 1000, 0.02, RATE, RATE), RATE, 1, RATE, true);
        GrMixChParams p = { 0.0f, 0.0f, false, false, 1.0f };
        gr_mix_set(m, s, &p);
        gr_mix_clip_play(m, s, true, true);
    }
    run(m, RATE / 2, 0);
    GrMixMeters mm;
    gr_mix_meters(m, &mm);
    const uint32_t before = mm.late;
    const double full = peak(L + RATE / 4, RATE / 4);
    double worst = 0.0;
    bool sound = true;
    /* 60 blocks at real pace, a worker stuck 300 ms from the fifth, in a channel closed meanwhile */
    for (int k = 0; k < 60; ++k) {
        if (k == 5) gr_mix_test_stall(m, 300);
        if (k == 12) for (int s = 0; s < 4; ++s) gr_mix_close(m, s);
        const int64_t t0 = gr_clock_ticks();
        run(m, BLK, 0);
        const double ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
        worst = fmax(worst, ms);
        if (k > 6 && peak(L, BLK) < full * 0.5) sound = false;
        if (ms < 10.0) Sleep((DWORD)(10.0 - ms));
    }
    gr_mix_meters(m, &mm);
    const uint32_t lost = mm.late - before;
    run(m, RATE / 2, 0);
    const double after = peak(L + RATE / 4, RATE / 4) / full;
    printf("  a worker stuck for 300 ms: worst block %.2f ms of 10, %u block(s) without its share, level after %.3f of what 28/32 channels give %.3f\n", worst, lost, after, 28.0 / 32.0);
    CHECK(mm.hands == 1 || (lost >= 1 && lost <= 2), "a stuck worker costs one block, not all of them");
    CHECK(worst < 10.0, "and never holds a block past its time");
    CHECK(sound && fabs(after - 28.0 / 32.0) < 0.01, "the rest sounds on, and its channel comes back");
    gr_mix_free(m);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    gr_clock_init();
    drift_checks();
    mix_checks();
    align_checks();
    fault_checks();
    stall_checks();
    bench();
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
