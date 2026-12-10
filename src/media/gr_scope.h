#ifndef GR_SCOPE_H
#define GR_SCOPE_H

/* The recent history of an audio source, for looking at it as a waveform at any zoom: the samples
   themselves for the last seconds, and summaries (lowest, highest, power) of blocks of 64 and 4096
   samples for the last minutes. One thread writes, others read, without locks: a reader only trusts
   what is older than the published count and not about to be overwritten. Nothing is kept on disk. */

#include "base/gr_base.h"

#define GR_SCOPE_CH 32

typedef struct GrScope GrScope;

typedef struct GrScopeSpan {
    float lo, hi;          /* the lowest and highest value (-1..1 is full scale) */
    float rms;             /* the power, as an RMS level */
} GrScopeSpan;

/* Memory is sized for ch channels at this rate (a budget, so many channels keep less history) */
GrScope* gr_scope_make(int ch, double rate);
/* For a file this long: all its samples when they fit in 192 MB (otherwise its last part), summaries of all of it */
GrScope* gr_scope_make_for(int ch, double rate, double secs);
void     gr_scope_free(GrScope* s);
/* Writer: interleaved frames (NULL: that much silence) */
void     gr_scope_push(GrScope* s, const float* frames, int64_t count);

int      gr_scope_channels(const GrScope* s);
double   gr_scope_rate(const GrScope* s);
int64_t  gr_scope_written(const GrScope* s);      /* samples per channel written so far */
int64_t  gr_scope_oldest(const GrScope* s);       /* the oldest sample still readable */
double   gr_scope_seconds(const GrScope* s);      /* how far back it reaches */
/* Channel c between sample positions a and b (fractional; between samples it is the straight line). false:
   nothing readable there. */
bool     gr_scope_span(const GrScope* s, int c, double a, double b, GrScopeSpan* out);
/* The samples themselves of channel c from position rom, up to n of them: how many were copied (0 when
   that part is gone or not written yet). For processing what arrived since the last read. */
int      gr_scope_read(const GrScope* s, int c, int64_t from, float* out, int n);

#endif
