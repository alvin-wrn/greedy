#ifndef GR_PERFMON_H
#define GR_PERFMON_H

/* The Performance Monitor panel (Window > Performance Monitor): how hard the machine works and how much
   of that is Greedy, with two minutes of history. Processor, memory, every graphics card, disks, and
   Greedy's own workers and renderer. */

#include "hw/gr_perf.h"
#include "ui/gr_ui.h"

typedef struct GrPerfmonExtra {     /* what the app knows itself */
    double frame_ms;                /* CPU time of the last frame */
    double redrawn;                 /* share of the window it drew, 0..1 */
    size_t shapes, culled;
    int    workers, busy;
    size_t pending;
    int    ui_gpu, compute_gpu;     /* indices in the GrGpuList, -1 = none */
    const struct GrBudgetStats* budgets;   /* read at the last sample */
    int    budget_count;
} GrPerfmonExtra;

/* Draws the body scrolled by `scroll`; returns the height of everything it holds */
float gr_perfmon_draw(GrUi* ui, GrRectF body, float scroll, const GrPerfView* v, const GrGpuList* gpus, const GrPerfmonExtra* x);

#endif
