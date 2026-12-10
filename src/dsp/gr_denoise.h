#ifndef GR_DENOISE_H
#define GR_DENOISE_H

/* Noise reduction for live speech: a hum comb, then a spectral suppressor.

   The comb is one notch per harmonic of the mains (50 or 60 Hz, or fine-tuned), up to `harmonics` of them
   below 0.45 of the rate, each width_hz wide at -3 dB. No latency; switching it crossfades.

   The suppressor works on an STFT: frames of N samples (512 at 44.1/48 kHz, more at higher rates, so
   always about 10.7 ms; twice that in quality mode), hop N/4, square-root Hann windows in and out. The
   latency is N samples. Each bin's gain is the Wiener gain of a decision-directed a priori SNR (Ephraim and
   Malah's estimator: the SNR follows last frame's clean estimate, which is what keeps residual noise from
   twinkling, "musical noise"), never below -reduction_db, then held up quickly and let down slowly in time
   and averaged over neighbouring bins in proportion to frequency (both by `smoothing`). The noise it
   compares against, per bin and per channel, comes from one of:
   - LEARNED: gr_nr_learn(seconds) averages the noise-only signal it hears for that long;
   - PRESET: a shape (hiss, pink room tone, HVAC rumble, computer fan), its level set in dBFS RMS or, when
     preset_level_db <= -150, fitted continuously to the noise floor the adaptive tracker sees; the two hum
     presets switch on the comb (50 or 60 Hz) and leave the spectrum alone;
   - ADAPTIVE: minimum statistics (after R. Martin, 2001): the minimum of the smoothed power over the last
     1.5 s in 8 sub-windows, scaled by the bias of a minimum. Follows a changing floor in about 2 s.
   sensitivity_db scales the noise estimate (+ removes more, - protects more). */

#include "dsp/gr_dsp.h"

typedef enum GrNrMode { GR_NR_LEARNED, GR_NR_PRESET, GR_NR_ADAPTIVE } GrNrMode;
typedef enum GrNrPreset { GR_NR_HISS, GR_NR_PINK, GR_NR_HVAC, GR_NR_FAN, GR_NR_HUM50, GR_NR_HUM60 } GrNrPreset;

typedef struct GrNrParams {
    int   mode;             /* GrNrMode */
    int   preset;           /* GrNrPreset */
    float preset_level_db;  /* the preset noise's RMS, dBFS; <= -150: fitted to the signal */
    float reduction_db;     /* 0..40: the most a bin is pulled down */
    float sensitivity_db;   /* -12..+12 */
    float smoothing;        /* 0..1 */
    int   hum_on;           /* the comb, besides what a hum preset does */
    float hum_hz;           /* 40..70 */
    int   hum_harmonics;    /* 1..40 */
    float hum_width_hz;     /* 0.5..20 */
} GrNrParams;

typedef struct GrNr GrNr;

void  gr_nr_defaults(GrNrParams* p);
/* quality 0: frames of ~10.7 ms (live); 1: ~21.3 ms (finer in frequency, twice the latency) */
GrNr* gr_nr_create(double rate, int channels, int quality);
void  gr_nr_free(GrNr* r);
void  gr_nr_reset(GrNr* r);                         /* keeps learned profiles */
void  gr_nr_set(GrNr* r, const GrNrParams* p);
int   gr_nr_latency(const GrNr* r);                 /* N samples */
void  gr_nr_process(GrNr* r, const float* const* in, float* const* out, int n);

/* Learning: starts averaging the next `seconds` (0.2..30) as the noise; progress 0..1, 1 when the profile
   is in. Profiles are per channel, in the STFT's power units (gr_nr_bins values) to save and load. */
void  gr_nr_learn(GrNr* r, float seconds);
float gr_nr_learn_progress(const GrNr* r);
int   gr_nr_bins(const GrNr* r);
bool  gr_nr_profile_get(const GrNr* r, int ch, float* power);
void  gr_nr_profile_set(GrNr* r, int ch, const float* power);  /* any thread; taken at the next frame */
/* The noise estimate in use, as the dBFS RMS a white noise of that density would read, at n frequencies */
void  gr_nr_noise_db(const GrNr* r, int ch, const float* freqs, float* db, int n);
float gr_nr_reduction_db(const GrNr* r, int ch);    /* energy removed in the last frame, dB >= 0 */

#endif
