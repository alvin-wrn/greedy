#ifndef GR_CPU_H
#define GR_CPU_H

/* The processor: what it is, how its cores are arranged (hybrid processors included), its caches, and
   which instruction sets both it and Windows allow (AVX also needs the system to save its registers). */

#include "base/gr_base.h"

typedef enum GrSimd { GR_SIMD_SSE2, GR_SIMD_SSE42, GR_SIMD_AVX2, GR_SIMD_AVX512 } GrSimd;

typedef struct GrCpu {
    char     vendor[13];
    char     brand[49];
    uint32_t family, model, stepping;
    int      logical;                 /* hardware threads */
    int      cores;                   /* physical cores */
    int      perf_cores, eff_cores;   /* hybrid: performance and efficiency cores; otherwise all count as performance */
    int      perf_threads;            /* hardware threads of the performance cores */
    int      packages, numa_nodes, groups;
    uint64_t perf_mask, eff_mask;     /* processor group 0 */
    uint32_t l1d_kb, l2_kb, l3_kb;    /* L1 data and L2 of one core; all of L3 */
    uint32_t line;                    /* cache line, bytes */
    bool     sse3, ssse3, sse41, sse42, popcnt, aes, pclmul;
    bool     avx, avx2, fma, f16c, bmi1, bmi2, sha;
    bool     avx512f, avx512dq, avx512bw, avx512vl, avx512vnni, avxvnni;
    GrSimd   simd;                    /* the widest one that can be used */
} GrCpu;

void        gr_cpu_detect(GrCpu* cpu);
const char* gr_simd_name(GrSimd s);

#endif
