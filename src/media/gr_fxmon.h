#ifndef GR_FXMON_H
#define GR_FXMON_H

/* The sound processing heard on what the Preview listens to: what arrives in its history (media/gr_scope) is
   run through a channel strip (dsp/gr_strip) with a source's settings, and measured before and after
   (EBU R128 loudness, peaks, what each stage takes away). It monitors and measures; nothing is played. Called
   from the window that shows it, as often as it draws; it catches up at most a second at a time. */

#include "media/gr_scope.h"
#include "dsp/gr_strip.h"

typedef struct GrFxMon GrFxMon;

typedef struct GrFxMonRead {
    bool          live;             /* something was processed in the last half second */
    int           channels;
    double        rate;
    GrStripMeters strip;
    float         in_peak_db, out_peak_db;     /* the loudest sample since the last read, before and after */
    GrMeterRead   in, out;          /* loudness and peaks, before and after, since the last reset */
    int           latency;          /* samples */
} GrFxMonRead;

GrFxMon* gr_fxmon_create(void);
void     gr_fxmon_free(GrFxMon* m);
/* What arrived in sc since the last call, through the strip set to p. false: nothing new */
bool     gr_fxmon_run(GrFxMon* m, const GrScope* sc, const GrStripParams* p);
void     gr_fxmon_read(GrFxMon* m, GrFxMonRead* out);                 /* clears the peaks since the last read */
void     gr_fxmon_reset(GrFxMon* m);                                  /* the loudness measured from now */
void     gr_fxmon_learn(GrFxMon* m, float seconds);                   /* the noise reduction learns from now */
GrStrip* gr_fxmon_strip(GrFxMon* m);                                  /* NULL until it has sound */

#endif
