#ifndef GR_LOUDNESS_H
#define GR_LOUDNESS_H

/* Meters: sample peak, RMS, true peak per channel, and loudness as EBU R128 reads it (ITU-R BS.1770-4,
   EBU Tech 3341 and 3342): momentary (400 ms), short-term (3 s), integrated (gated: -70 LUFS absolute,
   -10 LU relative) and loudness range (short-term values gated -70 absolute, -20 relative, 10th to 95th
   percentile).

   K-weighting is BS.1770's two sections. The standard gives them at 48 kHz only; the analog filter they are
   the bilinear image of is recovered exactly from those coefficients and mapped again at the meter's rate,
   so 48 kHz gives the published coefficients and other rates their faithful equivalent. The mean squares
   are summed in exact 100 ms steps: momentary and short-term are the last 4 and 30 steps, the gating
   blocks (400 ms, 75% overlap) are every 4 consecutive steps. Integrated loudness and LRA come from
   histograms of 0.01 LU (block energies summed exactly per bin), so a programme of any length costs fixed
   memory and fixed time.

   RMS follows AES17 (a sine reads its peak level) over rms_ms (one-pole, default 300 ms). Readings are
   dB; nothing measured reads GR_DSP_FLOOR_DB. Read from any thread: values are single floats. */

#include "dsp/gr_dsp.h"

#define GR_LUFS_BINS 10000          /* -70..+30 LUFS in 0.01 LU */

typedef struct GrMeterRead {
    float peak_db[GR_DSP_MAX_CH];   /* largest sample of the last block */
    float tp_db[GR_DSP_MAX_CH];     /* largest true peak of the last block, dBTP */
    float rms_db[GR_DSP_MAX_CH];
    float peak_max_db, tp_max_db;   /* since reset, over all channels */
    float momentary, short_term, integrated, lra;   /* LUFS; LU */
    float momentary_max, short_term_max;
    double seconds;                 /* measured since reset */
} GrMeterRead;

typedef struct GrMeter GrMeter;

GrMeter* gr_meter_create(double rate, int channels);
void     gr_meter_free(GrMeter* m);
void     gr_meter_reset(GrMeter* m);                   /* starts the programme again */
/* BS.1770 channel weights: 1 for L, R, C; 1.41 for surrounds; 0 for LFE. Default 1. */
void     gr_meter_set_weight(GrMeter* m, int ch, float w);
void     gr_meter_set_rms_ms(GrMeter* m, float ms);
void     gr_meter_process(GrMeter* m, const float* const* in, int n);
void     gr_meter_read(const GrMeter* m, GrMeterRead* r);

/* The K-weighting of BS.1770 at a rate, as two sections (exposed for checking) */
void     gr_kweight_design(double rate, GrBiquad* shelf, GrBiquad* hpf);

#endif
