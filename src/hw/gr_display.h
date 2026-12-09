#ifndef GR_DISPLAY_H
#define GR_DISPLAY_H

/* The screens: where they are, their exact refresh rate, their scale, whether they are in HDR (and with
   what brightness), and which graphics card drives each one. */

#include "hw/gr_gpu.h"

typedef struct GrDisplay {
    HMONITOR monitor;
    wchar_t  device[32];            /* \\.\DISPLAY1 */
    wchar_t  name[64];              /* as the screen calls itself */
    RECT     rect, work;            /* physical pixels */
    uint32_t dpi;
    double   refresh_hz;            /* exact: 59.94 stays 59.94 */
    bool     primary;
    bool     hdr;
    int      bits;                  /* per colour */
    float    max_nits, min_nits, full_frame_nits;
    float    sdr_white_nits;        /* the brightness Windows gives ordinary content in HDR */
    int      gpu;                   /* index in the GrGpuList, -1 = unknown */
} GrDisplay;

typedef struct GrDisplayList {
    GrDisplay* d;
    int        count;
} GrDisplayList;

void gr_display_detect(GrDisplayList* list, const GrGpuList* gpus);
void gr_display_free(GrDisplayList* list);
int  gr_display_find(const GrDisplayList* list, HMONITOR m);    /* -1 = not listed */

#endif
