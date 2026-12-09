#ifndef GR_PERFMON_PANEL_H
#define GR_PERFMON_PANEL_H

/* The Performance Monitor as a panel: a view of the sampler (hw/gr_perf), which runs only while the
   panel can be seen, and of the deadlines, the scheduler and the incidents. */

#include "ui/gr_panel.h"
#include "ui/gr_perfmon.h"

typedef GrPerfmonExtra (*GrPerfmonExtraFn)(void* ctx);

GrPanel* gr_perfmon_panel_create(const GrGpuList* gpus, GrPerfmonExtraFn extra, void* ctx);
void     gr_perfmon_panel_destroy(GrPanel* p);

#endif
