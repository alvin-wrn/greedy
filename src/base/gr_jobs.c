#include "base/gr_jobs.h"
#include "base/gr_clock.h"
#include "base/gr_cpuacct.h"
#include "base/gr_fault.h"
#include <windows.h>
#include <stdlib.h>

typedef struct Item { GrJob j; int64_t queued; } Item;

typedef struct Queue {
    Item*    ring;                  /* circular, power-of-two capacity */
    size_t   cap, head, count;
    int      running;
    uint64_t done;
    double   wait_sum_ms, wait_max_ms;
} Queue;

static SRWLOCK            g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_wake = CONDITION_VARIABLE_INIT;
static Queue              g_q[GR_PRIO_COUNT];
static HANDLE*            g_threads;
static int                g_workers;
static bool               g_stop;
static volatile LONG      g_busy;

/* The class a free worker takes next, or -1. Background never takes the last free worker. */
static int next_class(void) {
    if (g_q[GR_PRIO_CRITICAL].count) return GR_PRIO_CRITICAL;
    if (g_q[GR_PRIO_NORMAL].count) return GR_PRIO_NORMAL;
    if (g_q[GR_PRIO_BACKGROUND].count && (g_workers == 1 || g_q[GR_PRIO_BACKGROUND].running < g_workers - 1)) return GR_PRIO_BACKGROUND;
    return -1;
}

static void set_mode(int* mode, int want) {
    if (*mode == want) return;
    if (*mode == GR_PRIO_BACKGROUND) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    if (want == GR_PRIO_BACKGROUND) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
    else SetThreadPriority(GetCurrentThread(), want == GR_PRIO_CRITICAL ? THREAD_PRIORITY_ABOVE_NORMAL : THREAD_PRIORITY_NORMAL);
    *mode = want;
}

static DWORD WINAPI worker(LPVOID p) {
    (void)p;
    ULONG guarantee = 32768;
    SetThreadStackGuarantee(&guarantee);
    GrCpuMark mark;
    gr_cpuacct_begin(&mark);
    int mode = GR_PRIO_NORMAL;
    for (;;) {
        AcquireSRWLockExclusive(&g_lock);
        int c;
        while ((c = next_class()) < 0 && !g_stop) SleepConditionVariableSRW(&g_wake, &g_lock, INFINITE, 0);
        if (g_stop) { ReleaseSRWLockExclusive(&g_lock); break; }
        Queue* q = &g_q[c];
        const Item it = q->ring[q->head];
        q->head = (q->head + 1u) & (q->cap - 1u);
        q->count--;
        q->running++;
        const double waited = gr_clock_ticks_ms(gr_clock_ticks() - it.queued);
        q->wait_sum_ms += waited;
        if (waited > q->wait_max_ms) q->wait_max_ms = waited;
        ReleaseSRWLockExclusive(&g_lock);

        set_mode(&mode, c);
        InterlockedIncrement(&g_busy);
        if (gr_comp_ok(it.j.comp)) gr_guard(it.j.comp, it.j.fn, it.j.arg);
        else if (it.j.dropped) it.j.dropped(it.j.arg);
        InterlockedDecrement(&g_busy);
        gr_cpuacct_note(&mark);

        AcquireSRWLockExclusive(&g_lock);
        q->running--;
        q->done++;
        const bool more = next_class() >= 0;
        ReleaseSRWLockExclusive(&g_lock);
        if (more && c == GR_PRIO_BACKGROUND) WakeConditionVariable(&g_wake);   /* a background slot came free */
    }
    set_mode(&mode, GR_PRIO_NORMAL);
    return 0;
}

bool gr_jobs_start(int workers) {
    if (g_workers) return true;
    if (workers < 1) workers = 1;
    g_threads = (HANDLE*)calloc((size_t)workers, sizeof(HANDLE));
    if (!g_threads) return false;
    g_stop = false;
    for (int i = 0; i < workers; ++i) {
        g_threads[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (!g_threads[i]) break;
        SetThreadDescription(g_threads[i], L"greedy worker");
        g_workers++;
    }
    return g_workers > 0;
}

void gr_jobs_stop(void) {
    if (!g_workers) return;
    AcquireSRWLockExclusive(&g_lock);
    g_stop = true;
    ReleaseSRWLockExclusive(&g_lock);
    WakeAllConditionVariable(&g_wake);
    WaitForMultipleObjects((DWORD)g_workers, g_threads, TRUE, 5000);
    for (int i = 0; i < g_workers; ++i) CloseHandle(g_threads[i]);
    free(g_threads);
    g_threads = NULL;
    for (int c = 0; c < GR_PRIO_COUNT; ++c) {
        /* Jobs that never ran: their owners are told, as for a quarantined component */
        Queue* q = &g_q[c];
        for (size_t i = 0; i < q->count; ++i) {
            const Item* it = &q->ring[(q->head + i) & (q->cap - 1u)];
            if (it->j.dropped) it->j.dropped(it->j.arg);
        }
        free(q->ring);
        q->ring = NULL;
        q->cap = q->head = q->count = 0;
    }
    g_workers = 0;
}

bool gr_jobs_submit(const GrJob* j) {
    if (!g_workers || !j || !j->fn) return false;
    const int c = (int)j->prio >= 0 && j->prio < GR_PRIO_COUNT ? (int)j->prio : GR_PRIO_NORMAL;
    AcquireSRWLockExclusive(&g_lock);
    Queue* q = &g_q[c];
    if (q->count == q->cap) {
        const size_t nc = q->cap ? q->cap * 2u : 64u;
        Item* r = (Item*)malloc(nc * sizeof(Item));
        if (!r) { ReleaseSRWLockExclusive(&g_lock); return false; }
        for (size_t i = 0; i < q->count; ++i) r[i] = q->ring[(q->head + i) & (q->cap - 1u)];
        free(q->ring);
        q->ring = r;
        q->cap = nc;
        q->head = 0;
    }
    q->ring[(q->head + q->count) & (q->cap - 1u)] = (Item){ *j, gr_clock_ticks() };
    q->count++;
    ReleaseSRWLockExclusive(&g_lock);
    WakeConditionVariable(&g_wake);
    return true;
}

bool gr_jobs_run(GrJobFn fn, void* arg) {
    const GrJob j = { fn, arg, GR_PRIO_NORMAL, GR_COMP_CORE, NULL };
    return gr_jobs_submit(&j);
}

int gr_jobs_workers(void) { return g_workers; }
int gr_jobs_busy(void)    { return (int)g_busy; }

size_t gr_jobs_pending(void) {
    AcquireSRWLockShared(&g_lock);
    size_t n = 0;
    for (int c = 0; c < GR_PRIO_COUNT; ++c) n += g_q[c].count;
    ReleaseSRWLockShared(&g_lock);
    return n;
}

void gr_jobs_stats(GrPrio p, GrJobStats* o) {
    AcquireSRWLockShared(&g_lock);
    const Queue* q = &g_q[p];
    o->pending = q->count;
    o->running = q->running;
    o->done = q->done;
    o->wait_avg_ms = q->done + (uint64_t)q->running ? q->wait_sum_ms / (double)(q->done + (uint64_t)q->running) : 0.0;
    o->wait_max_ms = q->wait_max_ms;
    ReleaseSRWLockShared(&g_lock);
}
