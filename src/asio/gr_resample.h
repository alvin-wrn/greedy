#ifndef GR_RESAMPLE_H
#define GR_RESAMPLE_H

/* Sample rate conversion by an exact ratio (out/in = L/M in lowest terms), for programs on a bus at
   another rate than the bus's. Both sides run on one clock, so the ratio never drifts and a fixed
   polyphase filter does: L phases of a Kaiser-windowed sinc, cut off just below the lower Nyquist:
   flat to 91% of it, about -90 dB from it up. 128 taps, times the ratio when converting down, so the
   transition is the same part of the lower Nyquist at any ratio. One output costs one dot product per
   channel, vectorised; equal rates are a copy.

   Streaming, in two directions:
   - so many outputs wanted (a program's input buffer): gr_rs_plan_out() says how many inputs to read;
   - so many inputs given (a program's output buffer): gr_rs_plan_in() says how many outputs they make.
   A plan is the same for every channel; gr_rs_run() then does one channel. */

#include <stdbool.h>
#include <stdint.h>

#define GR_RS_TAPS 128                 /* at least; more when converting down */

typedef struct GrRs {
    uint32_t L, M;                  /* out/in */
    uint32_t taps;
    uint32_t phase, need;           /* where the next output falls; inputs to take in before it */
    bool     bypass;
    float*   h;                     /* L x TAPS */
    uint32_t channels;
    float*   hist;                  /* per channel: 2 x taps (the window, written twice for one contiguous read) */
    uint32_t pos;                   /* in each channel's window */
} GrRs;

typedef struct GrRsPlan {
    uint32_t outputs, inputs;       /* made, taken */
    uint32_t tail;                  /* inputs taken in after the last output (plan_in) */
    uint16_t* adv;                  /* per output: inputs taken in before it */
    uint16_t* ph;                   /* per output: its phase */
} GrRsPlan;

bool gr_rs_init(GrRs* r, uint32_t in_rate, uint32_t out_rate, uint32_t channels);
void gr_rs_free(GrRs* r);
void gr_rs_reset(GrRs* r);                                  /* silence in the window */
uint32_t gr_rs_delay_in(const GrRs* r);                      /* the filter's delay, in input samples */

/* plan arrays must hold max_out entries */
void gr_rs_plan_out(GrRs* r, uint32_t outputs, GrRsPlan* p);
void gr_rs_plan_in(GrRs* r, uint32_t inputs, uint32_t max_out, GrRsPlan* p);
/* One channel through a plan: in has p->inputs samples, out gets p->outputs */
void gr_rs_run(GrRs* r, uint32_t ch, const GrRsPlan* p, const float* in, float* out);
/* Advances every channel's window position after all channels ran a plan */
void gr_rs_commit(GrRs* r, const GrRsPlan* p);

#endif
