#include "base/gr_cpuacct.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

typedef struct Slot { volatile LONG64 cycles; char pad[56]; } Slot;   /* one cache line each: no sharing */

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static Slot*     g_slots;
static int       g_count;
static int       g_group_first[64];        /* index of each group's first processor */

static BOOL CALLBACK init(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    const WORD groups = GetActiveProcessorGroupCount();
    int n = 0;
    for (WORD g = 0; g < groups && g < 64; ++g) { g_group_first[g] = n; n += (int)GetActiveProcessorCount(g); }
    g_slots = (Slot*)_aligned_malloc((size_t)(n ? n : 1) * sizeof(Slot), 64);
    if (g_slots) { memset((void*)g_slots, 0, (size_t)(n ? n : 1) * sizeof(Slot)); g_count = n; }
    return TRUE;
}

static void ready(void) { InitOnceExecuteOnce(&g_once, init, NULL, NULL); }

void gr_cpuacct_begin(GrCpuMark* m) {
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    m->cycles = c;
}

void gr_cpuacct_note(GrCpuMark* m) {
    ready();
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    const uint64_t used = c - m->cycles;
    m->cycles = c;
    if (!g_count || !used) return;
    PROCESSOR_NUMBER pn;
    GetCurrentProcessorNumberEx(&pn);
    const int i = (pn.Group < 64 ? g_group_first[pn.Group] : 0) + pn.Number;
    if (i < g_count) InterlockedExchangeAdd64(&g_slots[i].cycles, (LONG64)used);
}

int gr_cpuacct_processors(void) { ready(); return g_count; }

uint64_t gr_cpuacct_read(uint64_t* out, int n) {
    ready();
    uint64_t sum = 0;
    for (int i = 0; i < n; ++i) {
        out[i] = i < g_count ? (uint64_t)InterlockedCompareExchange64(&g_slots[i].cycles, 0, 0) : 0;
        sum += out[i];
    }
    return sum;
}
