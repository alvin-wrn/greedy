#ifndef GR_EQ_H
#define GR_EQ_H

/* The parametric equaliser: up to 8 bands in series, each a bell, a shelf, a cut (Butterworth, 12, 24 or
   48 dB/oct), a notch or a band-pass. Every section is matched to its analog prototype (gr_dsp.h), so the
   curves keep their shape up to Nyquist with no oversampling and no latency.

   Moving a frequency, gain or Q glides there (about 15 ms, the coefficients redesigned every 64 samples and
   interpolated sample by sample in between, which cannot go unstable: the stable region of (a1, a2) is
   convex). Switching a band on or off, or changing its type or slope, crossfades the old band into the new
   one over 20 ms. Coefficients and state are double. The same curve applies to every channel. */

#include "dsp/gr_dsp.h"

#define GR_EQ_BANDS 8

typedef enum GrEqType {
    GR_EQ_BELL, GR_EQ_LOWSHELF, GR_EQ_HIGHSHELF, GR_EQ_LOWCUT, GR_EQ_HIGHCUT, GR_EQ_NOTCH, GR_EQ_BANDPASS
} GrEqType;

typedef struct GrEqBand {
    int   on;
    int   type;         /* GrEqType */
    float freq;         /* Hz, 10..0.49 of the rate */
    float gain_db;      /* bells and shelves, -30..+30 */
    float q;            /* bells, shelves, notch, band-pass: 0.1..40 (cuts are Butterworth) */
    int   slope;        /* cuts: 12, 24 or 48 dB/oct */
} GrEqBand;

typedef struct GrEq GrEq;

GrEq* gr_eq_create(double rate, int channels);
void  gr_eq_free(GrEq* q);
void  gr_eq_reset(GrEq* q);                                 /* clears the filters' memory, lands on the targets */
void  gr_eq_set_band(GrEq* q, int band, const GrEqBand* b);  /* from any thread */
void  gr_eq_get_band(const GrEq* q, int band, GrEqBand* b);
int   gr_eq_latency(const GrEq* q);                          /* 0 */
/* in and out may be the same buffers */
void  gr_eq_process(GrEq* q, const float* const* in, float* const* out, int n);

/* The magnitude the bands are set to (not where a glide is), in dB, at n frequencies in Hz: for drawing */
void  gr_eq_response(const GrEq* q, const float* freqs, float* db, int n);
void  gr_eq_band_response(const GrEq* q, int band, const float* freqs, float* db, int n);

#endif
