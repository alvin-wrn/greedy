#ifndef GR_DYN_H
#define GR_DYN_H

/* Dynamics: the compressor, and the gate that is also a downward expander and a ducker.

   The compressor computes its gain in decibels from the level (peak, or RMS over rms_ms) through the
   static curve (threshold, ratio, a soft knee of knee_db centred on the threshold), then smooths the gain
   itself with attack and release: the "smooth decoupled" order of Giannoulis, Massberg and Reiss (2012),
   which keeps the static curve exact whatever the times. Auto release is program dependent: a fast
   envelope (release/5) and a slow one (attack 2 x release, release as set) run together and the deeper
   wins, so a lone transient lets go quickly and a long squeeze lets go slowly. RMS reads as AES17 does:
   a sine reads its peak level, so peak and RMS agree on a sine. Stereo link 0..1 moves every channel's
   level towards the loudest one's (1: one gain for all). Lookahead delays the audio (its latency) while
   the detector sees it early. The detector may listen to an external sidechain, through a high-pass.

   The gate opens above threshold and closes below threshold - hysteresis, after hold; attack opens, release
   closes, towards range_db (the floor, e.g. -80). Its detector holds peaks 10 ms, so low notes do not
   chatter. As an expander, the gain below threshold falls ratio:1 (e.g. 2: 1 dB under gives 2 dB under),
   no deeper than range_db. As a ducker it is keyed by the sidechain (external, usually) and pulls the
   program down by range_db while the key is above threshold: attack ducks, release returns. The key goes
   through a high-pass and a low-pass (0 = off). Gains glide one-pole in their own domain: no clicks.

   Both take their parameters at the start of a block (from any thread) and smooth threshold, ratio, knee
   and makeup per sample. Sidechain pointers are per channel and may be NULL (then the input is the key);
   for a mono key give the same pointer for every channel. */

#include "dsp/gr_dsp.h"

typedef struct GrCompParams {
    float threshold_db;     /* -60..0 */
    float ratio;            /* 1..100 (100 is a limiter's slope) */
    float knee_db;          /* 0..24 */
    float attack_ms;        /* 0.01..500 */
    float release_ms;       /* 1..5000 */
    int   auto_release;
    float makeup_db;        /* -24..+40, added to the auto makeup when on */
    int   auto_makeup;      /* half the reduction a 0 dBFS level gets */
    int   rms;              /* else peak */
    float rms_ms;           /* RMS window, 1..300 */
    float link;             /* 0..1 */
    float lookahead_ms;     /* 0..20: adds this latency */
    int   external_sc;
    float sc_hpf_hz;        /* 0 = off, 20..2000 */
} GrCompParams;

typedef struct GrComp GrComp;

void    gr_comp_defaults(GrCompParams* p);
GrComp* gr_comp_create(double rate, int channels);
void    gr_comp_free(GrComp* c);
void    gr_comp_reset(GrComp* c);
void    gr_comp_set(GrComp* c, const GrCompParams* p);
int     gr_comp_latency(const GrComp* c);                  /* the lookahead, in samples */
void    gr_comp_process(GrComp* c, const float* const* in, float* const* out, const float* const* sc, int n);
float   gr_comp_gr_db(const GrComp* c, int ch);              /* deepest reduction of the last block, dB >= 0 */
/* The static curve: the output level for an input level (dB), makeup included; for drawing and checking */
float   gr_comp_curve(const GrCompParams* p, float in_db);

typedef enum GrGateMode { GR_GATE_GATE, GR_GATE_EXPANDER, GR_GATE_DUCKER } GrGateMode;

typedef struct GrGateParams {
    int   mode;             /* GrGateMode */
    float threshold_db;     /* -90..0 */
    float hysteresis_db;    /* 0..30: closes this far below the threshold (gate, ducker) */
    float range_db;         /* -120..0: the floor; the ducker's depth */
    float ratio;            /* expander, 1..20 */
    float attack_ms;        /* 0.05..500 */
    float hold_ms;          /* 0..5000 */
    float release_ms;       /* 1..5000 */
    float lookahead_ms;     /* 0..20 */
    int   link;             /* one gain for every channel, from the loudest */
    int   external_sc;
    float sc_hpf_hz, sc_lpf_hz;     /* 0 = off */
} GrGateParams;

typedef struct GrGate GrGate;

void    gr_gate_defaults(GrGateParams* p);
GrGate* gr_gate_create(double rate, int channels);
void    gr_gate_free(GrGate* g);
void    gr_gate_reset(GrGate* g);
void    gr_gate_set(GrGate* g, const GrGateParams* p);
int     gr_gate_latency(const GrGate* g);
void    gr_gate_process(GrGate* g, const float* const* in, float* const* out, const float* const* sc, int n);
float   gr_gate_gain_db(const GrGate* g, int ch);           /* gain at the end of the last block, dB <= 0 */
int     gr_gate_open(const GrGate* g, int ch);              /* the detector's state (gate, ducker) */

#endif
