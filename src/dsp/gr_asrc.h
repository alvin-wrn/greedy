#ifndef GR_ASRC_H
#define GR_ASRC_H

/* Sample rate conversion by a ratio that may move: between two clocks that are not the same (a microphone's
   card and the output's, each a few parts per million off), and between nominal rates (44.1 to 48 kHz).

   A windowed sinc (Kaiser) sampled at GR_ASRC_PHASES positions between two input samples, linearly
   interpolated between the two nearest, so any position can be had, not only a fixed set: the ratio can be
   corrected every block by any amount without a click. The cutoff sits just under the lower Nyquist (the
   output's when converting down). The position is kept as an exact 32.32 fixed-point count, so hours of
   running add no error. Every channel shares the interpolated filter of each output, so a second channel
   costs one dot product.

   Pull model: ask how many inputs make n outputs at the present ratio, give exactly that many. No
   allocation, no lock once made. */

#include <stdbool.h>
#include <stdint.h>

#define GR_ASRC_PHASES 1024
#define GR_ASRC_MAX_CH 8

typedef struct GrAsrc GrAsrc;

/* taps: 32 to 256, a multiple of 16 (more: flatter and cleaner, dearer). NULL: bad arguments or memory */
GrAsrc*  gr_asrc_create(double in_rate, double out_rate, int channels, int taps);
void     gr_asrc_free(GrAsrc* a);
void     gr_asrc_reset(GrAsrc* a);                      /* silence in the history, position at 0 */
/* The ratio as a correction of the nominal one: inputs taken per output = nominal * (1 + correction).
   Takes effect from the next output. */
void     gr_asrc_correct(GrAsrc* a, double correction);
double   gr_asrc_step(const GrAsrc* a);                 /* inputs per output, now */
int      gr_asrc_need(const GrAsrc* a, int n);          /* inputs that make the next n outputs */
/* n outputs per channel from exactly gr_asrc_need(a, n) inputs per channel (planar) */
void     gr_asrc_process(GrAsrc* a, const float* const* in, float* const* out, int n);
double   gr_asrc_delay(const GrAsrc* a);                /* the filter's delay, in input samples */
int      gr_asrc_taps(const GrAsrc* a);

#endif
