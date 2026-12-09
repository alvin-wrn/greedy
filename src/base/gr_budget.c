#include "base/gr_budget.h"
#include "base/gr_events.h"
#include "base/gr_incident.h"
#include <windows.h>
#include <string.h>

/* A table that never moves, so real-time threads report without a lock */
#define MAX_BUDGETS 256
#define READERS     4

typedef struct Budget {
    char            name[40];
    int             comp;
    volatile LONG64 period, allowed;
    volatile LONG64 cycles, overruns, misses, worst, work_sum;
    volatile LONG64 bins[GR_BUDGET_BINS];
    volatile LONG64 miss_second;            /* the second of the last miss reported */
    uint64_t        seen_cycles[READERS], seen_misses[READERS];
    char            pad[64];
} Budget;

static Budget        g_b[MAX_BUDGETS];
static volatile LONG g_count;
static SRWLOCK       g_lock = SRWLOCK_INIT;

int gr_budget_add(const char* name, GrTime period, GrTime allowed, int comp) {
    AcquireSRWLockExclusive(&g_lock);
    int id = -1;
    for (int i = 0; i < (int)g_count; ++i) if (!strcmp(g_b[i].name, name)) { id = i; break; }
    if (id < 0 && g_count < MAX_BUDGETS) {
        id = (int)g_count;
        memset(&g_b[id], 0, sizeof g_b[id]);
        strncpy(g_b[id].name, name, sizeof g_b[id].name - 1u);
        g_b[id].comp = comp;
        g_b[id].miss_second = -1;
        InterlockedIncrement(&g_count);
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (id >= 0) gr_budget_set_period(id, period, allowed);
    return id;
}

void gr_budget_set_period(int id, GrTime period, GrTime allowed) {
    if (id < 0 || id >= (int)g_count) return;
    InterlockedExchange64(&g_b[id].period, period);
    InterlockedExchange64(&g_b[id].allowed, allowed > 0 ? allowed : period);
}

void gr_budget_report(int id, GrTime start, GrTime end, GrTime deadline) {
    if (id < 0 || id >= (int)g_count) return;
    Budget* b = &g_b[id];
    const GrTime period = (GrTime)b->period;
    const GrTime work = end - start;
    if (period <= 0 || work < 0) return;
    if (!deadline) deadline = start + period;
    InterlockedIncrement64(&b->cycles);
    InterlockedExchangeAdd64(&b->work_sum, work);
    int bin = (int)(work * 20 / period);
    if (bin >= GR_BUDGET_BINS) bin = GR_BUDGET_BINS - 1;
    InterlockedIncrement64(&b->bins[bin]);
    for (LONG64 w = b->worst; work > w;) {
        const LONG64 was = InterlockedCompareExchange64(&b->worst, work, w);
        if (was == w) break;
        w = was;
    }
    if (work > (GrTime)b->allowed) InterlockedIncrement64(&b->overruns);
    if (end > deadline) {
        const LONG64 n = InterlockedIncrement64(&b->misses);
        /* One incident and one event per second at most; the count says how many */
        const LONG64 sec = end / GR_TIME_SECOND, last = b->miss_second;
        if (sec != last && InterlockedCompareExchange64(&b->miss_second, sec, last) == last) {
            gr_incident(GR_INC_WARN, b->comp, "budget.miss", "%s missed its deadline: %.3f ms of work in a %.3f ms period (%lld misses so far)",
                        b->name, (double)work / 1e6, (double)period / 1e6, (long long)n);
            gr_event_post(GR_EV_BUDGET_MISS, (uint64_t)id, (uint64_t)n, NULL);
        }
    }
}

int gr_budget_count(void) { return (int)g_count; }

bool gr_budget_read(int id, GrBudgetStats* o, int reader) {
    if (id < 0 || id >= (int)g_count) return false;
    Budget* b = &g_b[id];
    memset(o, 0, sizeof *o);
    memcpy(o->name, b->name, sizeof o->name);
    o->period = (GrTime)b->period;
    o->allowed = (GrTime)b->allowed;
    o->cycles = (uint64_t)b->cycles;
    o->overruns = (uint64_t)b->overruns;
    o->misses = (uint64_t)b->misses;
    o->worst = (GrTime)b->worst;
    o->load_avg = o->cycles && o->period ? (double)b->work_sum / (double)o->cycles / (double)o->period : 0.0;
    /* p99 from the histogram: the upper edge of the bin where 99% of the cycles are reached */
    uint64_t total = 0, acc = 0;
    for (int i = 0; i < GR_BUDGET_BINS; ++i) total += (uint64_t)b->bins[i];
    for (int i = 0; i < GR_BUDGET_BINS && total; ++i) {
        acc += (uint64_t)b->bins[i];
        if (acc * 100u >= total * 99u) { o->load_p99 = (double)(i + 1) * 0.05; break; }
    }
    if (reader >= 0 && reader < READERS) {
        o->cycles_recent = o->cycles - b->seen_cycles[reader];
        o->misses_recent = o->misses - b->seen_misses[reader];
        b->seen_cycles[reader] = o->cycles;
        b->seen_misses[reader] = o->misses;
    }
    return true;
}

void gr_budget_reset(int id) {
    if (id < 0 || id >= (int)g_count) return;
    Budget* b = &g_b[id];
    b->cycles = b->overruns = b->misses = b->worst = b->work_sum = 0;
    b->miss_second = -1;
    for (int i = 0; i < GR_BUDGET_BINS; ++i) b->bins[i] = 0;
    memset(b->seen_cycles, 0, sizeof b->seen_cycles);
    memset(b->seen_misses, 0, sizeof b->seen_misses);
}
