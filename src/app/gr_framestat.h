#ifndef GR_FRAMESTAT_H
#define GR_FRAMESTAT_H

/* How each window keeps up, measured where it happens: frames drawn, the CPU each took, and the wait
   between something needing a redraw and its frame being shown (what an operator feels as lag).
   Off unless the environment has GREEDY_FRAMESTATS=1: then a line per window and second goes to the
   log, and the window thread's longest time away from its message loop. Used by the stress tests. */

#include "base/gr_base.h"
#include "base/gr_clock.h"

typedef struct GrFrameStat {
    const char* name;
    int64_t     pending_since;      /* ticks; 0: nothing waiting */
    uint32_t    frames;
    double      cpu_max, wait_max, cpu_sum;
} GrFrameStat;

bool gr_framestat_on(void);
void gr_framestat_add(GrFrameStat* s, const char* name);       /* no-op when off */
void gr_framestat_remove(GrFrameStat* s);
static inline void gr_framestat_damage(GrFrameStat* s);
void gr_framestat_frame(GrFrameStat* s, double cpu_ms);
/* A message took this long to handle (the loop measures it) */
void gr_framestat_busy(double ms, unsigned msg);
/* Getting a message took this long while one was waiting (GetMessage/PeekMessage themselves) */
void gr_framestat_fetch(double ms);
void gr_framestat_merged(void);              /* a mouse move dropped for a newer one */
/* Once a second, from the window's timer: the lines are written and the numbers start again */
void gr_framestat_report(void);

extern bool g_framestat_on;
extern int  g_framestat_fetching;            /* inside GetMessage: whatever runs then is timed too */
static inline void gr_framestat_damage(GrFrameStat* s) {
    if (g_framestat_on && !s->pending_since) s->pending_since = gr_clock_ticks();
}

#endif
