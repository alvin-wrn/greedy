#ifndef GR_BUDGET_H
#define GR_BUDGET_H

/* Processing budgets: whether work that must finish on time does, not just how much processor it uses.
   A periodic task (the audio callback, a video frame, the interface's frame) declares its period and
   how much of it its work may take. Every cycle it reports when the work started and ended; the budget
   counts cycles, overruns (work longer than its share) and missed deadlines (work that ended after the
   period was over: a glitch someone can hear or see), keeps the worst, and a histogram of the load
   (work / period) to give percentiles. 50% average load with one miss a minute is a problem a CPU
   graph never shows; this shows it.

   Reporting is a handful of atomic adds: real-time threads report every cycle. A miss also raises an
   incident and an event, folded per second so a task that keeps missing can't flood either. */

#include "base/gr_mclock.h"

#define GR_BUDGET_BINS 24               /* load histogram: 5% steps up to 115%, then everything above */

typedef struct GrBudgetStats {
    char     name[40];
    GrTime   period, allowed;           /* ns */
    uint64_t cycles, overruns, misses;
    GrTime   worst;                     /* longest work, ns */
    double   load_avg;                  /* mean work / period */
    double   load_p99;                  /* 99th percentile of work / period (from the histogram) */
    uint64_t misses_recent;             /* in the last read interval */
    uint64_t cycles_recent;
} GrBudgetStats;

/* allowed: the part of the period the work may use (ns); 0 = all of it */
int  gr_budget_add(const char* name, GrTime period, GrTime allowed, int comp);
void gr_budget_set_period(int id, GrTime period, GrTime allowed);
/* One cycle's work ran from start to end (master clock). deadline 0: start + period. */
void gr_budget_report(int id, GrTime start, GrTime end, GrTime deadline);
int  gr_budget_count(void);
/* Totals since the start; the "recent" fields cover the time since the previous read by the same reader slot */
bool gr_budget_read(int id, GrBudgetStats* out, int reader);
void gr_budget_reset(int id);

#endif
