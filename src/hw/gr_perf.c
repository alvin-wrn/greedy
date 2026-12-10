#include "hw/gr_perf.h"
#include "base/gr_clock.h"
#include "base/gr_cpuacct.h"
#include "base/gr_log.h"
#include <pdh.h>
#include <pdhmsg.h>
#include "base/gr_events.h"
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct GrPerf {
    HANDLE      thread, stop;
    HWND        notify;
    UINT        msg;
    int         interval_ms;
    int         gpu_count;
    LUID*       luids;
    SRWLOCK     lock;
    GrPerfView  cur;                      /* guarded by lock */

    PDH_HQUERY   q;
    PDH_HCOUNTER c_cpu, c_engine, c_mem_ded, c_mem_shared, c_proc_mem, c_disk_r, c_disk_w;
    void*        buf;                     /* for PdhGetFormattedCounterArray, grows */
    DWORD        buf_size;
    float*       engine_sum;              /* per card × engine: summed over processes */
    float*       engine_self;
    int          engines;                 /* engine slots per card */

    uint64_t     last_cpu_100ns, last_wall_100ns;
    uint64_t     last_read, last_write;
    int          logical;
    uint64_t*    cyc_now;                 /* cycles of Greedy's own threads per processor */
    uint64_t*    cyc_last;
    uint64_t     last_proc_cycles;        /* the whole process's */
    GrCpuMark    mark;
};

/* ---- PDH helpers --------------------------------------------------------------------------------- */

static PDH_HCOUNTER add(GrPerf* p, const wchar_t* path) {
    PDH_HCOUNTER c = NULL;
    if (PdhAddEnglishCounterW(p->q, path, 0, &c) != ERROR_SUCCESS) return NULL;
    return c;
}

static PDH_FMT_COUNTERVALUE_ITEM_W* items(GrPerf* p, PDH_HCOUNTER c, DWORD* n) {
    *n = 0;
    if (!c) return NULL;
    DWORD size = 0;
    const DWORD fmt = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100;
    PDH_STATUS s = PdhGetFormattedCounterArrayW(c, fmt, &size, n, NULL);
    if (s != (PDH_STATUS)PDH_MORE_DATA) return NULL;
    if (size > p->buf_size) {
        void* b = realloc(p->buf, size);
        if (!b) return NULL;
        p->buf = b;
        p->buf_size = size;
    }
    if (PdhGetFormattedCounterArrayW(c, fmt, &size, n, (PDH_FMT_COUNTERVALUE_ITEM_W*)p->buf) != ERROR_SUCCESS) { *n = 0; return NULL; }
    return (PDH_FMT_COUNTERVALUE_ITEM_W*)p->buf;
}

static double single(PDH_HCOUNTER c) {
    PDH_FMT_COUNTERVALUE v;
    if (!c || PdhGetFormattedCounterValue(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, NULL, &v) != ERROR_SUCCESS) return 0.0;
    return v.CStatus == ERROR_SUCCESS || v.CStatus == PDH_CSTATUS_NEW_DATA ? v.doubleValue : 0.0;
}

/* "...luid_0x00000000_0x0000C3A1..." -> the card's index, -1 if not ours */
static int gpu_of(const GrPerf* p, const wchar_t* name) {
    const wchar_t* l = wcsstr(name, L"luid_0x");
    if (!l) return -1;
    unsigned long hi = 0, lo = 0;
    if (swscanf(l, L"luid_0x%lx_0x%lx", &hi, &lo) != 2) return -1;
    for (int k = 0; k < p->gpu_count; ++k)
        if (p->luids[k].HighPart == (LONG)hi && p->luids[k].LowPart == (DWORD)lo) return k;
    return -1;
}

static long field(const wchar_t* name, const wchar_t* key) {      /* the number after "key" */
    const wchar_t* s = wcsstr(name, key);
    return s ? wcstol(s + wcslen(key), NULL, 10) : -1;
}

/* ---- One sample ---------------------------------------------------------------------------------- */

typedef struct CoreVal { long order; float v; } CoreVal;
static int cmp_core(const void* a, const void* b) {
    long d = ((const CoreVal*)a)->order - ((const CoreVal*)b)->order;
    return (d > 0) - (d < 0);
}

static void push_hist(GrPerfView* v, int s, float x) {
    float* h = v->hist + (size_t)s * GR_PERF_HISTORY;
    if (v->history < GR_PERF_HISTORY) h[v->history] = x;
    else { memmove(h, h + 1, (GR_PERF_HISTORY - 1) * sizeof(float)); h[GR_PERF_HISTORY - 1] = x; }
}

static uint64_t ft64(FILETIME f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

static void sample(GrPerf* p) {
    const int64_t t0 = gr_clock_ticks();
    if (PdhCollectQueryData(p->q) != ERROR_SUCCESS) return;

    /* Processor: every logical processor and the whole */
    DWORD n;
    float cpu = 0.0f;
    CoreVal* cores = NULL;
    int core_count = 0;
    PDH_FMT_COUNTERVALUE_ITEM_W* it = items(p, p->c_cpu, &n);
    if (it && (cores = (CoreVal*)malloc((n ? n : 1) * sizeof(CoreVal)))) {
        for (DWORD i = 0; i < n; ++i) {
            const wchar_t* nm = it[i].szName;
            float v = (float)GR_CLAMP(it[i].FmtValue.doubleValue, 0.0, 100.0);
            if (!wcscmp(nm, L"_Total")) { cpu = v; continue; }
            if (wcsstr(nm, L"_Total")) continue;                      /* a group's total */
            long g = 0, k = 0;
            if (swscanf(nm, L"%ld,%ld", &g, &k) != 2) continue;
            cores[core_count].order = g * 4096 + k;
            cores[core_count].v = v;
            core_count++;
        }
        qsort(cores, (size_t)core_count, sizeof(CoreVal), cmp_core);
    }

    /* Cards: Task Manager's measure, the busiest engine type summed over every process */
    const int slots = p->gpu_count * p->engines;
    if (slots) {
        memset(p->engine_sum, 0, (size_t)slots * sizeof(float));
        memset(p->engine_self, 0, (size_t)slots * sizeof(float));
    }
    const long self_pid = (long)GetCurrentProcessId();
    it = items(p, p->c_engine, &n);
    for (DWORD i = 0; it && i < n; ++i) {
        int g = gpu_of(p, it[i].szName);
        long e = field(it[i].szName, L"_eng_");
        if (g < 0 || e < 0 || e >= p->engines) continue;
        float v = (float)it[i].FmtValue.doubleValue;
        p->engine_sum[g * p->engines + e] += v;
        if (field(it[i].szName, L"pid_") == self_pid) p->engine_self[g * p->engines + e] += v;
    }
    GrPerfGpu* gpus = (GrPerfGpu*)calloc(p->gpu_count ? (size_t)p->gpu_count : 1u, sizeof(GrPerfGpu));
    for (int g = 0; gpus && g < p->gpu_count; ++g)
        for (int e = 0; e < p->engines; ++e) {
            gpus[g].util = GR_MAX(gpus[g].util, GR_MIN(p->engine_sum[g * p->engines + e], 100.0f));
            gpus[g].util_self = GR_MAX(gpus[g].util_self, GR_MIN(p->engine_self[g * p->engines + e], 100.0f));
        }
    it = items(p, p->c_mem_ded, &n);
    for (DWORD i = 0; it && gpus && i < n; ++i) { int g = gpu_of(p, it[i].szName); if (g >= 0) gpus[g].dedicated = (uint64_t)it[i].FmtValue.doubleValue; }
    it = items(p, p->c_mem_shared, &n);
    for (DWORD i = 0; it && gpus && i < n; ++i) { int g = gpu_of(p, it[i].szName); if (g >= 0) gpus[g].shared = (uint64_t)it[i].FmtValue.doubleValue; }
    it = items(p, p->c_proc_mem, &n);
    for (DWORD i = 0; it && gpus && i < n; ++i) {
        int g = gpu_of(p, it[i].szName);
        if (g >= 0 && field(it[i].szName, L"pid_") == self_pid) gpus[g].self_dedicated += (uint64_t)it[i].FmtValue.doubleValue;
    }

    /* Greedy itself */
    FILETIME c0, e0, k0, u0, now;
    GetProcessTimes(GetCurrentProcess(), &c0, &e0, &k0, &u0);
    GetSystemTimeAsFileTime(&now);
    const uint64_t cpu_t = ft64(k0) + ft64(u0), wall = ft64(now);
    float self = 0.0f;
    if (p->last_wall_100ns && wall > p->last_wall_100ns)
        self = (float)((double)(cpu_t - p->last_cpu_100ns) * 100.0 / ((double)(wall - p->last_wall_100ns) * (double)p->logical));
    const double secs = p->last_wall_100ns ? (double)(wall - p->last_wall_100ns) / 1e7 : 0.0;
    /* Greedy per logical processor: the process's time, split as its own threads' cycles were */
    float* cores_self = (float*)calloc((size_t)(p->logical ? p->logical : 1), sizeof(float));
    float seen = 0.0f;
    ULONG64 proc_cycles = 0;
    QueryProcessCycleTime(GetCurrentProcess(), &proc_cycles);
    gr_cpuacct_read(p->cyc_now, p->logical);
    if (cores_self && p->last_wall_100ns && wall > p->last_wall_100ns && proc_cycles > p->last_proc_cycles) {
        const double cycles = (double)(proc_cycles - p->last_proc_cycles);
        const double busy = (double)(cpu_t - p->last_cpu_100ns), span = (double)(wall - p->last_wall_100ns);
        double counted = 0.0;
        for (int i = 0; i < p->logical; ++i) {
            const double d = (double)(p->cyc_now[i] - p->cyc_last[i]);
            counted += d;
            cores_self[i] = (float)GR_CLAMP(busy * (d / cycles) * 100.0 / span, 0.0, 100.0);
        }
        seen = (float)GR_CLAMP(counted / cycles, 0.0, 1.0);
    }
    memcpy(p->cyc_last, p->cyc_now, (size_t)p->logical * sizeof(uint64_t));
    p->last_proc_cycles = proc_cycles;
    p->last_cpu_100ns = cpu_t;
    p->last_wall_100ns = wall;
    IO_COUNTERS io;
    memset(&io, 0, sizeof io);
    GetProcessIoCounters(GetCurrentProcess(), &io);
    const double rd = secs > 0.0 ? (double)(io.ReadTransferCount - p->last_read) / secs : 0.0;
    const double wr = secs > 0.0 ? (double)(io.WriteTransferCount - p->last_write) / secs : 0.0;
    p->last_read = io.ReadTransferCount;
    p->last_write = io.WriteTransferCount;
    PROCESS_MEMORY_COUNTERS_EX pm;
    memset(&pm, 0, sizeof pm);
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm);
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    MEMORYSTATUSEX ms = { sizeof ms, 0, 0, 0, 0, 0, 0, 0, 0 };
    GlobalMemoryStatusEx(&ms);
    const double disk_r = single(p->c_disk_r), disk_w = single(p->c_disk_w);
    const double cost = gr_clock_ticks_ms(gr_clock_ticks() - t0);

    /* Publish */
    AcquireSRWLockExclusive(&p->lock);
    GrPerfView* v = &p->cur;
    if (v->core_count != core_count || !v->cores_self) {
        float* c = (float*)realloc(v->cores, (size_t)(core_count ? core_count : 1) * sizeof(float));
        if (c) v->cores = c;
        float* s = (float*)realloc(v->cores_self, (size_t)(core_count ? core_count : 1) * sizeof(float));
        if (s) v->cores_self = s;
        v->core_count = c && s ? core_count : 0;
    }
    for (int i = 0; i < v->core_count && cores; ++i) {
        v->cores[i] = cores[i].v;
        /* Greedy's part can't be more than the processor's use (the two are measured apart) */
        v->cores_self[i] = cores_self && i < p->logical ? GR_MIN(cores_self[i], cores[i].v) : 0.0f;
    }
    v->self_seen = seen;
    if (gpus) { free(v->gpus); v->gpus = gpus; gpus = NULL; v->gpu_count = p->gpu_count; }
    v->cpu = cpu;
    v->cpu_self = GR_CLAMP(self, 0.0f, 100.0f);
    v->mem_total = ms.ullTotalPhys;
    v->mem_used = ms.ullTotalPhys - ms.ullAvailPhys;
    v->commit_limit = ms.ullTotalPageFile;
    v->commit_used = ms.ullTotalPageFile - ms.ullAvailPageFile;
    v->self_working_set = pm.WorkingSetSize;
    v->self_private = pm.PrivateUsage;
    v->self_handles = handles;
    v->disk_read = disk_r;
    v->disk_write = disk_w;
    v->self_read = rd;
    v->self_write = wr;
    v->cost_ms = cost;
    push_hist(v, GR_PERF_S_CPU, cpu);
    push_hist(v, GR_PERF_S_CPU_SELF, v->cpu_self);
    push_hist(v, GR_PERF_S_MEM, v->mem_total ? (float)((double)v->mem_used * 100.0 / (double)v->mem_total) : 0.0f);
    push_hist(v, GR_PERF_S_MEM_SELF, v->mem_total ? (float)((double)v->self_working_set * 100.0 / (double)v->mem_total) : 0.0f);
    push_hist(v, GR_PERF_S_DISK, (float)(disk_r + disk_w));
    /* Greedy's counters include reads served from the cache, which never reach a disk */
    push_hist(v, GR_PERF_S_DISK_SELF, (float)GR_MIN(rd + wr, disk_r + disk_w));
    for (int g = 0; g < v->gpu_count; ++g) {
        push_hist(v, GR_PERF_S_GPU(g), v->gpus[g].util);
        push_hist(v, GR_PERF_S_GPU_SELF(g), GR_MIN(v->gpus[g].util_self, v->gpus[g].util));
    }
    if (v->history < GR_PERF_HISTORY) v->history++;
    v->samples++;
    ReleaseSRWLockExclusive(&p->lock);
    free(gpus);
    free(cores);
    free(cores_self);
    gr_cpuacct_note(&p->mark);                /* the sampler's own share, like every Greedy thread */
}

static void free_perf(GrPerf* p) {
    if (p->stop) CloseHandle(p->stop);
    if (p->q) PdhCloseQuery(p->q);
    gr_perf_view_free(&p->cur);
    free(p->buf);
    free(p->engine_sum);
    free(p->engine_self);
    free(p->luids);
    free(p->cyc_now);
    free(p->cyc_last);
    free(p);
}

/* Opening the query and adding counters (wildcards over every process's card engines) takes from a tenth
   of a second to seconds: done here, never on the caller's thread */
static bool open_query(GrPerf* p) {
    if (PdhOpenQueryW(NULL, 0, &p->q) != ERROR_SUCCESS) { p->q = NULL; return false; }
    /* "% Processor Utility" is Task Manager's measure (it counts boost clocks); older systems lack it */
    p->c_cpu = add(p, L"\\Processor Information(*)\\% Processor Utility");
    if (!p->c_cpu) p->c_cpu = add(p, L"\\Processor Information(*)\\% Processor Time");
    p->c_engine = add(p, L"\\GPU Engine(*)\\Utilization Percentage");
    p->c_mem_ded = add(p, L"\\GPU Adapter Memory(*)\\Dedicated Usage");
    p->c_mem_shared = add(p, L"\\GPU Adapter Memory(*)\\Shared Usage");
    p->c_proc_mem = add(p, L"\\GPU Process Memory(*)\\Dedicated Usage");
    p->c_disk_r = add(p, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec");
    p->c_disk_w = add(p, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec");
    gr_log("Perf     sampling every %d ms (processor %s, cards %s)", p->interval_ms, p->c_cpu ? "yes" : "no", p->c_engine ? "yes" : "no");
    return true;
}

/* The sampler owns everything: told to stop, it frees it all itself (nobody waits for it) */
static DWORD WINAPI sampler(LPVOID arg) {
    GrPerf* p = (GrPerf*)arg;
    SetThreadDescription(GetCurrentThread(), L"greedy perf");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    gr_cpuacct_begin(&p->mark);
    if (open_query(p) && WaitForSingleObject(p->stop, 0) == WAIT_TIMEOUT) {
        PdhCollectQueryData(p->q);                      /* the base the first rates are measured from */
        sample(p);                                      /* Greedy's own counters get their base too */
        DWORD wait = 300;                               /* the first numbers soon, then the steady pace */
        while (WaitForSingleObject(p->stop, wait) == WAIT_TIMEOUT) {
            sample(p);
            if (WaitForSingleObject(p->stop, 0) != WAIT_TIMEOUT) break;
            if (p->notify) PostMessageW(p->notify, p->msg, 0, 0);
            else gr_event_post(GR_EV_PERF, 0, 0, NULL);
            wait = (DWORD)p->interval_ms;
        }
    }
    free_perf(p);
    return 0;
}

GrPerf* gr_perf_start(const GrGpuList* gpus, HWND notify, UINT msg, int interval_ms) {
    GrPerf* p = (GrPerf*)calloc(1, sizeof *p);
    if (!p) return NULL;
    InitializeSRWLock(&p->lock);
    p->notify = notify;
    p->msg = msg;
    p->interval_ms = GR_MAX(interval_ms, 100);
    p->logical = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    p->gpu_count = gpus->count;
    p->engines = 64;                                     /* engine indices seen in practice stay far below */
    p->luids = (LUID*)calloc(gpus->count ? (size_t)gpus->count : 1u, sizeof(LUID));
    const size_t slots = (size_t)(gpus->count ? gpus->count : 1) * (size_t)p->engines;
    p->engine_sum = (float*)calloc(slots, sizeof(float));
    p->engine_self = (float*)calloc(slots, sizeof(float));
    p->cur.series = GR_PERF_S_GPU0 + gpus->count * 2;
    p->cyc_now = (uint64_t*)calloc((size_t)(p->logical ? p->logical : 1), sizeof(uint64_t));
    p->cyc_last = (uint64_t*)calloc((size_t)(p->logical ? p->logical : 1), sizeof(uint64_t));
    p->cur.hist = (float*)calloc((size_t)p->cur.series * GR_PERF_HISTORY, sizeof(float));
    if (!p->cyc_now || !p->cyc_last || !p->luids || !p->engine_sum || !p->engine_self || !p->cur.hist) { free_perf(p); return NULL; }
    for (int k = 0; k < gpus->count; ++k) p->luids[k] = gpus->gpu[k].luid;
    p->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    p->thread = p->stop ? CreateThread(NULL, 0, sampler, p, 0, NULL) : NULL;
    if (!p->thread) { free_perf(p); return NULL; }
    return p;
}

/* Never waits: the sampler may be inside a counter query for a while; it frees everything when it sees this */
void gr_perf_stop(GrPerf* p) {
    if (!p) return;
    HANDLE t = p->thread;
    SetEvent(p->stop);                                   /* from here on p belongs to the sampler alone */
    CloseHandle(t);
}

bool gr_perf_read(GrPerf* p, GrPerfView* out) {
    if (!p) return false;
    AcquireSRWLockShared(&p->lock);
    const GrPerfView* v = &p->cur;
    bool ok = v->samples > 0;
    if (ok) {
        float* cores = out->cores;
        float* cself = out->cores_self;
        GrPerfGpu* gpus = out->gpus;
        float* hist = out->hist;
        if (out->core_count != v->core_count || !cores || !cself) {
            cores = (float*)realloc(cores, (size_t)(v->core_count ? v->core_count : 1) * sizeof(float));
            if (cores) out->cores = cores;
            cself = (float*)realloc(cself, (size_t)(v->core_count ? v->core_count : 1) * sizeof(float));
            if (cself) out->cores_self = cself;
        }
        if (out->gpu_count != v->gpu_count) gpus = (GrPerfGpu*)realloc(gpus, (size_t)(v->gpu_count ? v->gpu_count : 1) * sizeof(GrPerfGpu));
        if (out->series != v->series) hist = (float*)realloc(hist, (size_t)v->series * GR_PERF_HISTORY * sizeof(float));
        if (cores) out->cores = cores;          /* whatever moved belongs to out from now on */
        if (gpus) out->gpus = gpus;
        if (hist) out->hist = hist;
        if (cores && cself && gpus && hist) {
            *out = *v;
            out->cores = cores;
            out->cores_self = cself;
            out->gpus = gpus;
            out->hist = hist;
            memcpy(cores, v->cores, (size_t)v->core_count * sizeof(float));
            if (v->core_count) memcpy(cself, v->cores_self, (size_t)v->core_count * sizeof(float));
            memcpy(gpus, v->gpus, (size_t)v->gpu_count * sizeof(GrPerfGpu));
            memcpy(hist, v->hist, (size_t)v->series * GR_PERF_HISTORY * sizeof(float));
        } else {
            gr_perf_view_free(out);              /* out of memory: start over next time */
            ok = false;
        }
    }
    ReleaseSRWLockShared(&p->lock);
    return ok;
}

void gr_perf_view_free(GrPerfView* v) {
    free(v->cores);
    free(v->cores_self);
    free(v->gpus);
    free(v->hist);
    memset(v, 0, sizeof(*v));
}
