#ifndef GR_STRIP_H
#define GR_STRIP_H

/* A source's sound processing as one broadcast channel strip, in the order a console runs it:
   trim -> noise reduction -> gate (or expander, ducker) -> EQ -> compressor -> limiter.
   GrStripParams is plain settings (kept by the production with its source, so they are saved, edited and moved
   by tasks like any property); GrStrip runs them on audio. Each stage can be off; off costs nothing, and the
   strip's latency is that of the stages that are on (the limiter's look-ahead is fixed when it is made).
   Settings change from any thread: the audio thread takes them at its next block without waiting. */

#include "dsp/gr_eq.h"
#include "dsp/gr_dyn.h"
#include "dsp/gr_limiter.h"
#include "dsp/gr_denoise.h"
#include "dsp/gr_loudness.h"
#include <stdbool.h>

#define GR_STRIP_BANDS 8

typedef struct GrStripBand { bool on; int type; float freq, gain_db, q; int slope; } GrStripBand;

typedef struct GrStripParams {
    bool  on;                       /* the whole strip; off: the sound passes untouched (with the same delay) */
    float trim_db;                  /* -24..+24, before everything */
    /* Noise reduction */
    bool  nr_on;
    int   nr_mode, nr_preset;       /* GrNrMode, GrNrPreset */
    float nr_level_db;              /* the preset noise's level; <= -150: fitted to the signal */
    float nr_reduction_db, nr_sensitivity_db, nr_smoothing;
    bool  nr_hum;
    float nr_hum_hz;
    int   nr_hum_harmonics;
    /* Gate, expander or ducker */
    bool  gate_on;
    int   gate_mode;                /* GrGateMode */
    float gate_threshold_db, gate_hysteresis_db, gate_range_db, gate_ratio, gate_attack_ms, gate_hold_ms, gate_release_ms, gate_sc_hpf_hz;
    /* EQ */
    bool  eq_on;
    GrStripBand eq[GR_STRIP_BANDS];
    /* Compressor */
    bool  comp_on;
    float comp_threshold_db, comp_ratio, comp_knee_db, comp_attack_ms, comp_release_ms, comp_makeup_db, comp_lookahead_ms, comp_sc_hpf_hz;
    bool  comp_auto_release, comp_auto_makeup, comp_rms;
    /* Limiter */
    bool  lim_on;
    float lim_ceiling_dbtp, lim_release_ms;
} GrStripParams;

/* Off, with each stage set as a starting point a broadcast engineer would recognise: NR adaptive 12 dB, gate
   -50 dB with 6 dB hysteresis, EQ bands spread as low cut / shelves / bells (all off), compressor -18 dB 3:1
   soft knee with auto release, limiter -1 dBTP */
void gr_strip_defaults(GrStripParams* p);
/* The same params a stage's own module takes */
void gr_strip_eq_band(const GrStripParams* p, int band, GrEqBand* out);
void gr_strip_comp(const GrStripParams* p, GrCompParams* out);
void gr_strip_gate(const GrStripParams* p, GrGateParams* out);
void gr_strip_nr(const GrStripParams* p, GrNrParams* out);

typedef struct GrStripMeters {
    float in_peak_db, out_peak_db;  /* the last block, loudest channel */
    float nr_db, gate_db, comp_db, lim_db;      /* what each stage takes away now, dB >= 0 */
    bool  gate_open;
    float learn;                    /* noise learning: 0..1 while it listens, -1 otherwise */
} GrStripMeters;

typedef struct GrStrip GrStrip;

GrStrip* gr_strip_create(double rate, int channels);
void     gr_strip_free(GrStrip* s);
void     gr_strip_set(GrStrip* s, const GrStripParams* p);     /* any thread */
void     gr_strip_reset(GrStrip* s);
int      gr_strip_latency(const GrStrip* s);                    /* samples, for the stages on now */
void     gr_strip_process(GrStrip* s, const float* const* in, float* const* out, int n);   /* in == out is fine */
void     gr_strip_meters(const GrStrip* s, GrStripMeters* out);
void     gr_strip_learn(GrStrip* s, float seconds);             /* the noise reduction learns the noise from now */
GrNr*    gr_strip_nr_of(GrStrip* s);                             /* for its profile and noise floor */
GrEq*    gr_strip_eq_of(GrStrip* s);                             /* for its response */

#endif
