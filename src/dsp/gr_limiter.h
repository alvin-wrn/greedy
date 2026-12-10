#ifndef GR_LIMITER_H
#define GR_LIMITER_H

/* The broadcast limiter: no true peak above the ceiling (dBTP), measured as BS.1770-4 does (4x oversampled).

   Every input sample's true peak (gr_dsp.h's interpolator, the interval to the next sample) asks for a
   gain r = ceiling / peak. The 12 samples that interpolate an interval must all carry at most its r, so r
   is first spread by a running minimum over those 12 plus the lookahead W, then smoothed by a W-sample
   moving average: that average of minima is never above any r it covers (each minimum in it saw that
   sample), so the gain arrives as a ramp exactly as long as the lookahead and is flat over the whole
   interpolation window of every peak. Release lets the gain back up exponentially and never above the
   running minimum. Channels share one gain (the image holds). A sample clamp at the ceiling stays behind
   as a last guard and in practice never acts.

   Latency is W + 10 samples (6 of interpolator, 4 of window, W of lookahead); W comes from lookahead_ms
   at creation and stays, so the latency the host compensates never changes. */

#include "dsp/gr_dsp.h"

typedef struct GrLimParams {
    float ceiling_dbtp;     /* -20..0 */
    float release_ms;       /* 1..2000 */
} GrLimParams;

typedef struct GrLimiter GrLimiter;

/* lookahead_ms 0.5..20 (1.5 is plenty for speech and music) */
GrLimiter* gr_lim_create(double rate, int channels, float lookahead_ms);
void       gr_lim_free(GrLimiter* l);
void       gr_lim_reset(GrLimiter* l);
void       gr_lim_set(GrLimiter* l, const GrLimParams* p);
int        gr_lim_latency(const GrLimiter* l);
void       gr_lim_process(GrLimiter* l, const float* const* in, float* const* out, int n);
float      gr_lim_gr_db(const GrLimiter* l);               /* deepest reduction of the last block, dB >= 0 */

#endif
