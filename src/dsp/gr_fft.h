#ifndef GR_FFT_H
#define GR_FFT_H

/* A real FFT of a power-of-two size (16..8192), for the spectral processors. The n real samples are
   packed as n/2 complex ones, transformed by an iterative radix-2 FFT with tables made at init, and split
   back into the n/2+1 bins of a real signal. inverse(forward(x)) == x: the 1/n is in the inverse.
   Tables and the work area are the object's own, so one object belongs to one thread. */

#include "base/gr_base.h"

typedef struct GrFft {
    int    n, m;            /* real size, complex size n/2 */
    float* cs;              /* m/2 cosines and sines of the complex FFT */
    float* rc;              /* m/2+1 cosines and sines of the real split */
    int*   rev;             /* m: bit reversal */
    float* wr, *wi;         /* m: work */
} GrFft;

bool gr_fft_init(GrFft* f, int n);
void gr_fft_free(GrFft* f);
/* in: n samples; re, im: n/2+1 bins (im[0] and im[n/2] come out 0) */
void gr_fft_forward(GrFft* f, const float* in, float* re, float* im);
/* re, im: n/2+1 bins; out: n samples */
void gr_fft_inverse(GrFft* f, const float* re, const float* im, float* out);

#endif
