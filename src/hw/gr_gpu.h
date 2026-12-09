#ifndef GR_GPU_H
#define GR_GPU_H

/* The graphics cards: name, memory, Direct3D level, and which is the fast one and which the frugal
   one, as Windows ranks them (it also follows the user's per-app graphics setting). */

#include "base/gr_base.h"
#include <windows.h>

typedef enum GrGpuKind { GR_GPU_DISCRETE, GR_GPU_INTEGRATED } GrGpuKind;

typedef struct GrGpu {
    wchar_t   name[128];
    uint32_t  vendor, device;
    LUID      luid;
    uint64_t  vram, shared;         /* bytes */
    GrGpuKind kind;
    uint32_t  level;                /* D3D_FEATURE_LEVEL; 0 = not known yet (it comes with the video hardware) */
    int       perf_rank;            /* 0 = fastest */
    int       power_rank;           /* 0 = uses least power */
} GrGpu;

typedef struct GrGpuList {
    GrGpu* gpu;
    int    count;
    int    high_perf, low_power;    /* indices, -1 = none */
} GrGpuList;

void        gr_gpu_detect(GrGpuList* list);
void        gr_gpu_free(GrGpuList* list);
int         gr_gpu_find(const GrGpuList* list, LUID luid);    /* -1 = not listed */
const char* gr_gpu_vendor(uint32_t vendor);
const char* gr_gpu_level(uint32_t level);                    /* "12_1" */

#endif
