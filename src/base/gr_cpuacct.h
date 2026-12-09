#ifndef GR_CPUACCT_H
#define GR_CPUACCT_H

/* Which logical processors Greedy's own threads ran on, and for how many cycles. Windows reports a
   process's time only as a whole, so each of Greedy's threads notes it itself: around every job, every
   turn of the window's loop and every sample, it adds the cycles it used to the processor it is on.
   Reading a thread's cycle counter and the processor number costs well under a microsecond.

   Threads Greedy didn't make (the graphics driver's, Windows' thread pool) aren't seen: what part of
   the process they take is known from the process's own cycle counter. */

#include "base/gr_base.h"

typedef struct GrCpuMark { uint64_t cycles; } GrCpuMark;

void gr_cpuacct_begin(GrCpuMark* m);            /* from now on this thread is counted */
void gr_cpuacct_note(GrCpuMark* m);             /* adds what it used since the mark to its current processor */
int  gr_cpuacct_processors(void);
/* Copies the cycles counted per logical processor (in the order Windows numbers them: group by group)
   into out[0..n); returns their sum */
uint64_t gr_cpuacct_read(uint64_t* out, int n);

#endif
