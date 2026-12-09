#ifndef GR_HW_H
#define GR_HW_H

/* Everything Greedy knows about the machine, and the decisions taken from it: which card draws the
   interface, which one computes, how many workers there are. */

#include "hw/gr_cpu.h"
#include "hw/gr_display.h"
#include "hw/gr_gpu.h"
#include "hw/gr_media.h"
#include "hw/gr_system.h"

typedef struct GrHw {
    GrCpu         cpu;
    GrSystem      sys;
    GrGpuList     gpus;
    GrDisplayList displays;
    GrMedia       media;            /* empty until the worker finishes */
    bool          media_ready;
    bool          media_pending;  /* asked for, the worker is on it */
    double        ms_cpu, ms_sys, ms_gpus, ms_displays;
} GrHw;

void gr_hw_detect(GrHw* hw);                /* the quick part: processor, memory, cards, screens */
void gr_hw_free(GrHw* hw);
void gr_hw_refresh_displays(GrHw* hw);
void gr_hw_refresh_power(GrHw* hw);

/* Video hardware on a worker, the first time something needs it (it opens a device on every card,
   which wakes a sleeping discrete card: not something to do at start-up). When done, `msg` is posted to
   `notify` with the result in lParam: hand it to gr_hw_take_media on the window's thread. Asking again
   while it runs or after it finished does nothing. */
bool gr_hw_need_media(GrHw* hw, HWND notify, UINT msg);
void gr_hw_take_media(GrHw* hw, LPARAM result);

/* The card that drives this screen: the interface is drawn there, so nothing crosses between cards
   to show it. -1 = none (software rendering). */
int  gr_hw_gpu_for_monitor(const GrHw* hw, HMONITOR m);
/* The card for heavy work: the fastest one */
int  gr_hw_gpu_for_compute(const GrHw* hw);
/* Worker threads: the hardware threads of the performance cores, less the window's own */
int  gr_hw_workers(const GrHw* hw);

void gr_hw_log(const GrHw* hw);
void gr_hw_log_media(const GrHw* hw);

#endif
