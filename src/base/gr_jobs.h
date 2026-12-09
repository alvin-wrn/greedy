#ifndef GR_JOBS_H
#define GR_JOBS_H

/* Worker threads for work that must not stop the window. The queue grows as needed, so a burst of
   thousands of jobs only waits for a free worker. How many workers there are is decided from the
   processor (see gr_hw_workers). */

#include "base/gr_base.h"

typedef void (*GrJobFn)(void* arg);

bool gr_jobs_start(int workers);
void gr_jobs_stop(void);                    /* waits for the jobs already running; drops the rest */
bool gr_jobs_run(GrJobFn fn, void* arg);    /* false: not started or out of memory */
int  gr_jobs_workers(void);
int  gr_jobs_busy(void);                    /* workers running a job right now */
size_t gr_jobs_pending(void);               /* jobs waiting for a worker */

#endif
