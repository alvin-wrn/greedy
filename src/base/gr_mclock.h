#ifndef GR_MCLOCK_H
#define GR_MCLOCK_H

/* The master clock: the one timeline audio, video and events are placed on, in nanoseconds.

   It runs from the performance counter until a reference takes it over: typically the audio device
   that drives the session, whose sample clock drifts from the counter by a few parts per million. The
   reference reports now and then "at counter value q the master time is t, and I run at this rate";
   from then on the master follows that line. Readers on any thread (real-time ones included) get a
   consistent value without locks: the line is published with a sequence counter.

   Conversions to samples and frames are exact integer arithmetic at any length (no drift after hours),
   frame rates are rational (30000/1001), and timecode handles drop frame. */

#include "base/gr_base.h"

typedef int64_t GrTime;                     /* nanoseconds on the master timeline */
#define GR_TIME_SECOND ((GrTime)1000000000)

typedef struct GrRate { uint32_t num, den; } GrRate;    /* frames per second, as a fraction */

void   gr_mclock_init(void);                /* after gr_clock_init; the master starts at 0 */
GrTime gr_now(void);                        /* any thread, no lock */
GrTime gr_mclock_at(int64_t qpc_ticks);     /* the master time at a counter value */
/* A reference takes the timeline over: at counter value `qpc` it is `t`, and it advances `rate` master
   seconds per counter second (1.0 = no drift). `source` names it for the log. */
void   gr_mclock_discipline(int64_t qpc, GrTime t, double rate, const char* source);
double gr_mclock_rate(void);
const char* gr_mclock_source(void);

/* Exact conversions; negative times work too */
int64_t gr_time_to_samples(GrTime t, uint32_t sample_rate);     /* rounded down */
GrTime  gr_samples_to_time(int64_t samples, uint32_t sample_rate);
int64_t gr_time_to_frames(GrTime t, GrRate r);
GrTime  gr_frames_to_time(int64_t frames, GrRate r);
/* SMPTE timecode HH:MM:SS:FF (drop frame: HH:MM:SS;FF, only for 29.97 and 59.94) */
void    gr_timecode(GrTime t, GrRate r, bool drop, char out[24]);

#endif
