#include "base/gr_jobs.h"
#include "base/gr_cpuacct.h"
#include <windows.h>
#include <stdlib.h>

typedef struct Job { GrJobFn fn; void* arg; } Job;

static SRWLOCK            g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_wake = CONDITION_VARIABLE_INIT;
static Job*               g_ring;          /* circular queue, power-of-two capacity */
static size_t             g_cap, g_head, g_count;
static HANDLE*            g_threads;
static int                g_workers;
static bool               g_stop;
static volatile LONG      g_busy;          /* jobs running now */

static DWORD WINAPI worker(LPVOID p) {
    (void)p;
    GrCpuMark mark;
    gr_cpuacct_begin(&mark);
    for (;;) {
        AcquireSRWLockExclusive(&g_lock);
        while (!g_count && !g_stop) SleepConditionVariableSRW(&g_wake, &g_lock, INFINITE, 0);
        if (g_stop) { ReleaseSRWLockExclusive(&g_lock); return 0; }
        Job j = g_ring[g_head];
        g_head = (g_head + 1u) & (g_cap - 1u);
        g_count--;
        ReleaseSRWLockExclusive(&g_lock);
        InterlockedIncrement(&g_busy);
        j.fn(j.arg);
        InterlockedDecrement(&g_busy);
        gr_cpuacct_note(&mark);
    }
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
    free(g_threads); free(g_ring);
    g_threads = NULL; g_ring = NULL;
    g_cap = g_head = g_count = 0;
    g_workers = 0;
}

bool gr_jobs_run(GrJobFn fn, void* arg) {
    if (!g_workers || !fn) return false;
    AcquireSRWLockExclusive(&g_lock);
    if (g_count == g_cap) {
        size_t nc = g_cap ? g_cap * 2u : 64u;
        Job* r = (Job*)malloc(nc * sizeof(Job));
        if (!r) { ReleaseSRWLockExclusive(&g_lock); return false; }
        for (size_t i = 0; i < g_count; ++i) r[i] = g_ring[(g_head + i) & (g_cap - 1u)];
        free(g_ring);
        g_ring = r; g_cap = nc; g_head = 0;
    }
    g_ring[(g_head + g_count) & (g_cap - 1u)] = (Job){ fn, arg };
    g_count++;
    ReleaseSRWLockExclusive(&g_lock);
    WakeConditionVariable(&g_wake);
    return true;
}

int gr_jobs_workers(void) { return g_workers; }
int gr_jobs_busy(void)    { return (int)g_busy; }

size_t gr_jobs_pending(void) {
    AcquireSRWLockShared(&g_lock);
    size_t n = g_count;
    ReleaseSRWLockShared(&g_lock);
    return n;
}
