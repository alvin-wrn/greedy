#include "hw/gr_cpu.h"
#include <windows.h>
#include <cpuid.h>
#include <stdlib.h>
#include <string.h>

#define BIT(v, n) ((((v) >> (n)) & 1u) != 0)

static void cpuid(uint32_t leaf, uint32_t sub, uint32_t r[4]) {
    __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]);
}

/* Which register states the system saves (XCR0) */
static uint64_t xcr0(void) {
    uint32_t lo, hi;
    __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((uint64_t)hi << 32) | lo;
}

static void trim(char* s) {
    char* p = s;
    while (*p == ' ') p++;
    memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ') s[--n] = 0;
}

static void topology(GrCpu* c) {
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationAll, NULL, &len);
    if (!len) return;
    BYTE* buf = (BYTE*)malloc(len);
    if (!buf) return;
    if (!GetLogicalProcessorInformationEx(RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len)) {
        free(buf);
        return;
    }
    int max_class = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (DWORD off = 0; off < len;) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX p = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
            off += p->Size;
            if (p->Relationship == RelationProcessorCore) {
                int cls = p->Processor.EfficiencyClass, threads = 0;
                for (WORD g = 0; g < p->Processor.GroupCount; ++g) threads += __builtin_popcountll(p->Processor.GroupMask[g].Mask);
                if (pass == 0) {
                    c->cores++;
                    c->logical += threads;
                    if (cls > max_class) max_class = cls;
                } else {
                    uint64_t m = p->Processor.GroupMask[0].Group == 0 ? (uint64_t)p->Processor.GroupMask[0].Mask : 0u;
                    if (cls == max_class) { c->perf_cores++; c->perf_threads += threads; c->perf_mask |= m; }
                    else                  { c->eff_cores++;  c->eff_mask |= m; }
                }
            } else if (pass == 0 && p->Relationship == RelationCache) {
                const CACHE_RELATIONSHIP* k = &p->Cache;
                if (k->Level == 1 && (k->Type == CacheData || k->Type == CacheUnified)) c->l1d_kb = k->CacheSize / 1024u;
                else if (k->Level == 2) c->l2_kb = k->CacheSize / 1024u;
                else if (k->Level == 3) c->l3_kb += k->CacheSize / 1024u;
                if (k->LineSize) c->line = k->LineSize;
            } else if (pass == 0 && p->Relationship == RelationNumaNode) {
                c->numa_nodes++;
            } else if (pass == 0 && p->Relationship == RelationProcessorPackage) {
                c->packages++;
            } else if (pass == 0 && p->Relationship == RelationGroup) {
                c->groups = p->Group.ActiveGroupCount;
            }
        }
    }
    free(buf);
}

void gr_cpu_detect(GrCpu* c) {
    memset(c, 0, sizeof(*c));
    uint32_t r[4];

    cpuid(0, 0, r);
    const uint32_t max_leaf = r[0];
    memcpy(c->vendor, &r[1], 4); memcpy(c->vendor + 4, &r[3], 4); memcpy(c->vendor + 8, &r[2], 4);

    cpuid(0x80000000u, 0, r);
    if (r[0] >= 0x80000004u) {
        for (uint32_t i = 0; i < 3; ++i) { cpuid(0x80000002u + i, 0, r); memcpy(c->brand + 16 * i, r, 16); }
        trim(c->brand);
    }

    bool osxsave = false, avx_cpu = false, fma_cpu = false, f16c_cpu = false;
    if (max_leaf >= 1) {
        cpuid(1, 0, r);
        const uint32_t a = r[0], ecx = r[2];
        c->stepping = a & 0xFu;
        c->model    = (a >> 4) & 0xFu;
        c->family   = (a >> 8) & 0xFu;
        if (c->family == 0xFu) c->family += (a >> 20) & 0xFFu;
        if (c->family == 6u || c->family >= 0xFu) c->model += ((a >> 16) & 0xFu) << 4;
        c->sse3 = BIT(ecx, 0);  c->pclmul = BIT(ecx, 1); c->ssse3 = BIT(ecx, 9);  fma_cpu = BIT(ecx, 12);
        c->sse41 = BIT(ecx, 19); c->sse42 = BIT(ecx, 20); c->popcnt = BIT(ecx, 23); c->aes = BIT(ecx, 25);
        osxsave = BIT(ecx, 27); avx_cpu = BIT(ecx, 28); f16c_cpu = BIT(ecx, 29);
    }
    const uint64_t x = osxsave ? xcr0() : 0u;
    const bool os_avx    = (x & 0x6u) == 0x6u;          /* SSE and AVX registers */
    const bool os_avx512 = (x & 0xE6u) == 0xE6u;        /* and the AVX-512 ones */
    c->avx  = avx_cpu && os_avx;
    c->fma  = fma_cpu && os_avx;
    c->f16c = f16c_cpu && os_avx;

    if (max_leaf >= 7) {
        cpuid(7, 0, r);
        const uint32_t ebx = r[1], ecx = r[2];
        c->bmi1 = BIT(ebx, 3);
        c->avx2 = BIT(ebx, 5) && os_avx;
        c->bmi2 = BIT(ebx, 8);
        c->sha  = BIT(ebx, 29);
        c->avx512f    = BIT(ebx, 16) && os_avx512;
        c->avx512dq   = BIT(ebx, 17) && os_avx512;
        c->avx512bw   = BIT(ebx, 30) && os_avx512;
        c->avx512vl   = BIT(ebx, 31) && os_avx512;
        c->avx512vnni = BIT(ecx, 11) && os_avx512;
        cpuid(7, 1, r);
        c->avxvnni = BIT(r[0], 4) && os_avx;
    }

    c->simd = GR_SIMD_SSE2;
    if (c->sse42 && c->popcnt) c->simd = GR_SIMD_SSE42;
    if (c->avx2 && c->fma && c->bmi2) c->simd = GR_SIMD_AVX2;
    if (c->avx512f && c->avx512bw && c->avx512vl && c->avx512dq) c->simd = GR_SIMD_AVX512;

    topology(c);
    if (!c->logical) {                         /* the topology call failed: at least the count */
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        c->logical = c->cores = c->perf_cores = c->perf_threads = (int)si.dwNumberOfProcessors;
    }
}

const char* gr_simd_name(GrSimd s) {
    switch (s) {
        case GR_SIMD_AVX512: return "AVX-512";
        case GR_SIMD_AVX2:   return "AVX2";
        case GR_SIMD_SSE42:  return "SSE4.2";
        default:             return "SSE2";
    }
}
