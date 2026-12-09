#ifndef GR_JOBS_H
#define GR_JOBS_H

/* The task scheduler: worker threads for work that must not stop the window, in three classes.

   CRITICAL   work something is waiting on right now (a device being opened, the next frame's data);
              it runs first and at a raised thread priority.
   NORMAL     interactive work (what the operator just asked for, what is on screen).
   BACKGROUND everything that can wait (scanning folders, indexing, thumbnails off screen); it runs at
              background priority for the processor, the disk and memory, and never on every worker:
              one is always kept for the other classes, so a long scan can't delay a click.

   Each job belongs to a component and runs inside its guard (see gr_fault): a job that crashes
   quarantines its component instead of the process, and the component's queued jobs are dropped
   (their `dropped` callback runs, so whoever waits for them is told). Queues grow as needed. The time
   each job waited is measured per class.

   Real-time work (audio callbacks) does not go through here: it has threads of its own. */

#include "base/gr_base.h"

typedef void (*GrJobFn)(void* arg);

typedef enum GrPrio { GR_PRIO_CRITICAL, GR_PRIO_NORMAL, GR_PRIO_BACKGROUND, GR_PRIO_COUNT } GrPrio;

typedef struct GrJob {
    GrJobFn fn;
    void*   arg;
    GrPrio  prio;
    int     comp;                   /* GR_COMP_CORE (0) if none */
    GrJobFn dropped;                /* may be NULL: called instead of fn if the component is quarantined */
} GrJob;

typedef struct GrJobStats {
    size_t   pending;
    int      running;
    uint64_t done;
    double   wait_avg_ms, wait_max_ms;  /* between being queued and starting */
} GrJobStats;

bool   gr_jobs_start(int workers);
void   gr_jobs_stop(void);                    /* waits for the jobs already running; drops the rest */
bool   gr_jobs_submit(const GrJob* j);        /* false: not started or out of memory */
bool   gr_jobs_run(GrJobFn fn, void* arg);    /* NORMAL, no component */
int    gr_jobs_workers(void);
int    gr_jobs_busy(void);                    /* workers running a job right now */
size_t gr_jobs_pending(void);                 /* jobs waiting for a worker */
void   gr_jobs_stats(GrPrio p, GrJobStats* out);

#endif
