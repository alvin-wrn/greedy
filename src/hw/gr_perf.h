#ifndef GR_PERF_H
#define GR_PERF_H

/* Live use of the machine, sampled on a thread of its own and only while someone is looking:
   processor (each logical processor, as Task Manager measures it), memory, every graphics card (its
   busiest engine and its memory), disks, and Greedy's own share of each. The counters are Windows'
   own (Performance Data Helper), so the numbers match Task Manager's. */

#include "hw/gr_gpu.h"

#define GR_PERF_HISTORY 120             /* samples kept for the graphs: two minutes at one a second */

enum {                                  /* series kept in the history; each "self" is Greedy's part of the one before */
    GR_PERF_S_CPU,                      /* % of the whole processor */
    GR_PERF_S_CPU_SELF,
    GR_PERF_S_MEM,                      /* % of memory in use */
    GR_PERF_S_MEM_SELF,                 /* Greedy's working set, % of memory */
    GR_PERF_S_DISK,                     /* bytes/s read and written by every disk */
    GR_PERF_S_DISK_SELF,                /* Greedy's input and output, bytes/s */
    GR_PERF_S_GPU0                      /* then two per card: % of its busiest engine, and Greedy's */
};
#define GR_PERF_S_GPU(g)       (GR_PERF_S_GPU0 + (g) * 2)
#define GR_PERF_S_GPU_SELF(g)  (GR_PERF_S_GPU0 + (g) * 2 + 1)
typedef struct GrPerfGpu {
    float    util;                      /* busiest engine, % */
    float    util_self;                 /* Greedy's use of its busiest engine, % */
    uint64_t dedicated, shared;         /* bytes in use by everyone */
    uint64_t self_dedicated;            /* bytes Greedy uses */
} GrPerfGpu;

typedef struct GrPerfView {
    /* the latest sample */
    uint64_t   samples;                 /* 0: nothing measured yet */
    float      cpu, cpu_self;
    int        core_count;
    float*     cores;                   /* % of each logical processor */
    float*     cores_self;              /* the part of it Greedy's own threads used */
    float      self_seen;               /* share of Greedy's processor time its own threads account for, 0..1 */
    uint64_t   mem_used, mem_total, commit_used, commit_limit;
    uint64_t   self_working_set, self_private;
    uint32_t   self_handles;
    double     disk_read, disk_write;   /* bytes/s, every disk */
    double     self_read, self_write;   /* bytes/s, Greedy's input and output */
    int        gpu_count;               /* the same cards, in the same order, as the GrGpuList given */
    GrPerfGpu* gpus;
    double     cost_ms;                 /* what taking the sample cost */
    /* history: series × GR_PERF_HISTORY values, oldest first */
    int        series;
    int        history;                 /* valid values in each series */
    float*     hist;
} GrPerfView;

typedef struct GrPerf GrPerf;

/* Starts sampling every `interval_ms`; after each sample `msg` is posted to `notify`, or (notify NULL)
   the event GR_EV_PERF */
GrPerf* gr_perf_start(const GrGpuList* gpus, HWND notify, UINT msg, int interval_ms);
void    gr_perf_stop(GrPerf* p);
/* Copies the latest sample and the history into `out`, reusing its memory. False: nothing yet. */
bool    gr_perf_read(GrPerf* p, GrPerfView* out);
void    gr_perf_view_free(GrPerfView* v);
static inline const float* gr_perf_series(const GrPerfView* v, int s) { return v->hist + (size_t)s * GR_PERF_HISTORY; }

#endif
