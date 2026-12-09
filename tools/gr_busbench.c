/* gr_busbench: Greedy's buses measured end to end, with no audio device anywhere.

   The bus service runs as in Greedy; the ASIO driver (bin\GreedyAsio64.dll) is loaded straight from its
   DllGetClassObject, so nothing needs listing among the system's drivers. N fake programs open the bus,
   each playing its inputs back to its outputs (the commonest real load: a program that records and plays
   every channel). A mixer hook fills the other send channels and fires an impulse once a second on channel 1;
   where it comes back in the summed returns is the round trip, send to mix.

   gr_busbench [in] [out] [buffer] [programs] [seconds] [timing 0|1|2] [mix 0|1] [rate] [channels with sound]
               [the programs' rate] [format 0 int32|1 float|2 int24]
   Prints one line: CPU (% of one core, whole process: service and every program's engine), the
   service's work per pass, its worst gap, dropouts, round trip.

   The bench's bus is test data: it is removed at the end, and the ExePath it overwrites is put back. */

#include "asio/gr_asio_abi.h"
#include "asio/gr_buses.h"
#include "base/gr_clock.h"
#include "base/gr_mclock.h"
#include "base/gr_res.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <tlhelp32.h>
#include <intrin.h>

#define MAX_PROGS 8

typedef struct Prog {
    IASIO*         a;
    ASIOBufferInfo info[2 * GR_BUS_CH_MAX];
    long           n_in, n_out, buf;
} Prog;

static Prog g_prog[MAX_PROGS];
static uint32_t g_active = GR_BUS_CH_MAX;      /* channels carrying sound; the rest are silent */
static size_t g_bytes = 4;                     /* per sample, in the programs' buffers */

static void loopback(int p, long idx) {
    Prog* g = &g_prog[p];
    long n = g->n_in < g->n_out ? g->n_in : g->n_out;
    if (n > (long)g_active) n = (long)g_active;
    for (long c = 0; c < n; ++c) memcpy(g->info[g->n_in + c].buffers[idx], g->info[c].buffers[idx], (size_t)g->buf * g_bytes);
}
#define CB(p) \
    static void cb##p(long idx, ASIOBool d) { (void)d; loopback(p, idx); } \
    static ASIOTime* cbt##p(ASIOTime* t, long idx, ASIOBool d) { (void)d; loopback(p, idx); return t; }
CB(0) CB(1) CB(2) CB(3) CB(4) CB(5) CB(6) CB(7)
static void (*const kCb[MAX_PROGS])(long, ASIOBool) = { cb0, cb1, cb2, cb3, cb4, cb5, cb6, cb7 };
static ASIOTime* (*const kCbt[MAX_PROGS])(ASIOTime*, long, ASIOBool) = { cbt0, cbt1, cbt2, cbt3, cbt4, cbt5, cbt6, cbt7 };
static long msg(long sel, long val, void* m, double* o) { (void)m; (void)o; return sel == kAsioSelectorSupported ? (val == kAsioSupportsTimeInfo || val == kAsioEngineVersion) : sel == kAsioEngineVersion ? 2 : sel == kAsioSupportsTimeInfo; }
static void rate_changed(ASIOSampleRate r) { (void)r; }

/* ---- The mixer hook: a signal on every send channel, an impulse a second on the first ------------ */

static struct { uint32_t rate; int64_t fired, seen_from; double rt_sum, rt_max; int rt_n; float table[4096]; } M;

static void process(void* ctx, uint32_t bus, int64_t frame, float* const* send, uint32_t send_ch, const float* const* ret, uint32_t ret_ch, uint32_t frames) {
    (void)ctx; (void)bus;
    for (uint32_t c = 1; c < send_ch; ++c) if (c < g_active) memcpy(send[c], M.table + ((frame + c * 37) & 2047), frames * sizeof(float));
    /* the impulse: channel 1 carries nothing but 1.0 at the first frame of every second (after a rate
       conversion it spreads, but its loudest sample stays well above the threshold) */
    const int64_t at = (frame + frames - 1) / M.rate * M.rate;
    if (at >= frame && at > M.fired) { send[0][at - frame] = 1.0f; M.fired = at; M.seen_from = at; }
    if (ret_ch && M.seen_from)
        for (uint32_t i = 0; i < frames; ++i)
            if (ret[0][i] > 0.2f) {
                const double rt = (double)(frame + i - M.seen_from);
                M.rt_sum += rt; if (rt > M.rt_max) M.rt_max = rt; M.rt_n++;
                M.seen_from = 0;
                break;
            }
}

static double cpu_s(void) {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    return ((double)(((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (double)(((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime)) * 1e-7;
}

/* Each thread's CPU, to say where the time goes */
typedef struct Th { DWORD id; double s; } Th;
static int threads(Th* out, int cap) {
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { sizeof te };
    for (BOOL ok = Thread32First(snap, &te); ok && n < cap; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
        HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!t) continue;
        ULONG64 cyc = 0;                     /* cycles while scheduled: exact, unlike the tick-sampled thread times */
        QueryThreadCycleTime(t, &cyc);
        CloseHandle(t);
        out[n].id = te.th32ThreadID;
        out[n++].s = (double)cyc;
    }
    CloseHandle(snap);
    return n;
}
static void thread_name(DWORD id, char* out, int cap) {
    out[0] = 0;
    HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    PWSTR d = NULL;
    if (t && SUCCEEDED(GetThreadDescription(t, &d)) && d) { WideCharToMultiByte(CP_UTF8, 0, d, -1, out, cap, NULL, NULL); LocalFree(d); }
    if (t) CloseHandle(t);
    if (!out[0]) snprintf(out, cap, "thread %lu", id);
}

int main(int argc, char** argv) {
    const uint32_t in = argc > 1 ? (uint32_t)atoi(argv[1]) : 2, out = argc > 2 ? (uint32_t)atoi(argv[2]) : 2;
    const long buf = argc > 3 ? atol(argv[3]) : 128;
    int progs = argc > 4 ? atoi(argv[4]) : 1;
    const double secs = argc > 5 ? atof(argv[5]) : 8.0;
    const uint32_t timing = argc > 6 ? (uint32_t)atoi(argv[6]) : GR_BUS_TIMING_COORDINATED;
    const bool mix = argc > 7 ? atoi(argv[7]) != 0 : true;
    const uint32_t rate = argc > 8 ? (uint32_t)atoi(argv[8]) : 48000;
    if (argc > 9) g_active = (uint32_t)atoi(argv[9]);
    const uint32_t prog_rate = argc > 10 ? (uint32_t)atoi(argv[10]) : rate;
    const uint32_t format = argc > 11 ? (uint32_t)atoi(argv[11]) : GR_BUS_FMT_FLOAT32;
    g_bytes = format == GR_BUS_FMT_INT24 ? 3 : 4;
    if (progs < 1) progs = 1;
    if (progs > MAX_PROGS) progs = MAX_PROGS;

    /* what the bench overwrites, to put back */
    wchar_t exe_path[MAX_PATH] = L"";
    DWORD sz = sizeof exe_path - sizeof(wchar_t), type;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GR_BUS_APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"ExePath", NULL, &type, (BYTE*)exe_path, &sz) != ERROR_SUCCESS) exe_path[0] = 0;
        RegCloseKey(k);
    }

    gr_clock_init();
    gr_mclock_init();
    gr_res_init();
    M.rate = rate;
    for (int i = 0; i < 4096; ++i) M.table[i] = 0.25f * (float)sin(i * 2.0 * 3.14159265358979 / 2048.0);
    if (!gr_buses_start()) { fprintf(stderr, "the bus service didn't start\n"); return 1; }
    GrBusConfig c;
    gr_bus_config_defaults(&c, 0);
    c.in_ch = in; c.out_ch = out; c.rate = rate; c.timing = timing; c.format = format; c.priority = GR_BUS_PRIO_CRITICAL;
    swprintf(c.name, 32, L"Greedy Bench");
    const int bus = gr_bus_add(&c);
    if (bus < 0) { fprintf(stderr, "no bus\n"); return 1; }
    if (mix) gr_buses_set_process(process, NULL);
    Sleep(50);

    /* the driver, as a program would get it, without the registry */
    wchar_t dll[MAX_PATH];
    GetModuleFileNameW(NULL, dll, MAX_PATH);
    wchar_t* slash = wcsrchr(dll, L'\\');
    wcscpy(slash ? slash + 1 : dll, L"..\\bin\\GreedyAsio64.dll");
    HMODULE h = LoadLibraryW(dll);
    typedef HRESULT (WINAPI* GetFn)(REFCLSID, REFIID, void**);
    GetFn get = h ? (GetFn)(void*)GetProcAddress(h, "DllGetClassObject") : NULL;
    if (!get) { fprintf(stderr, "driver not found next to the bench (..\\bin\\GreedyAsio64.dll)\n"); return 1; }
    const GUID id = GR_BUS_CLSID_INIT(bus);
    ASIOCallbacks cbs[MAX_PROGS];
    int opened = 0;
    for (int p = 0; p < progs; ++p) {
        IClassFactory* f = NULL;
        if (FAILED(get(&id, &IID_IClassFactory, (void**)&f))) break;
        Prog* g = &g_prog[p];
        const HRESULT hr = f->lpVtbl->CreateInstance(f, NULL, &id, (void**)&g->a);
        f->lpVtbl->Release(f);
        if (FAILED(hr)) break;
        if (!g->a->lpVtbl->init(g->a, NULL)) { char e[124]; g->a->lpVtbl->getErrorMessage(g->a, e); fprintf(stderr, "init: %s\n", e); break; }
        if (prog_rate != rate && g->a->lpVtbl->setSampleRate(g->a, prog_rate) != ASE_OK) { fprintf(stderr, "rate %u refused\n", prog_rate); break; }
        g->n_in = (long)in; g->n_out = (long)out; g->buf = buf;
        for (long i = 0; i < g->n_in + g->n_out; ++i) { g->info[i].isInput = i < g->n_in; g->info[i].channelNum = i < g->n_in ? i : i - g->n_in; }
        cbs[p].bufferSwitch = kCb[p]; cbs[p].bufferSwitchTimeInfo = kCbt[p]; cbs[p].asioMessage = msg; cbs[p].sampleRateDidChange = rate_changed;
        const ASIOError e = g->a->lpVtbl->createBuffers(g->a, g->info, g->n_in + g->n_out, buf, &cbs[p]);
        if (e != ASE_OK) { char t[124]; g->a->lpVtbl->getErrorMessage(g->a, t); fprintf(stderr, "createBuffers %ld: %s\n", (long)e, t); break; }
        opened++;
    }
    long lin = 0, lout = 0;
    if (opened) g_prog[0].a->lpVtbl->getLatencies(g_prog[0].a, &lin, &lout);
    for (int p = 0; p < opened; ++p) g_prog[p].a->lpVtbl->start(g_prog[p].a);

    /* warm up, then measure */
    Sleep(1000);
    GrBusLoad load;
    gr_buses_load(&load);
    GrBusClientInfo ci[GR_BUS_CLIENTS];
    int n = gr_bus_clients((uint32_t)bus, ci, GR_BUS_CLIENTS);
    uint32_t drops0 = 0;
    for (int i = 0; i < n; ++i) drops0 += ci[i].dropouts;
    M.rt_sum = M.rt_max = 0; M.rt_n = 0;
    static Th th0[256], th1[256];
    const int nth0 = threads(th0, 256);
    const double c0 = cpu_s();
    const uint64_t tsc0 = __rdtsc();
    Sleep((DWORD)(secs * 1000));
    const double c1 = cpu_s();
    const double tsc = (double)(__rdtsc() - tsc0);      /* the cycle counter's ticks over the run: one core's worth */
    const int nth1 = threads(th1, 256);
    gr_buses_load(&load);
    n = gr_bus_clients((uint32_t)bus, ci, GR_BUS_CLIENTS);
    uint32_t drops = 0;
    for (int i = 0; i < n; ++i) drops += ci[i].dropouts;
    drops -= drops0;

    const double ms = 1000.0 / rate;
    double cyc = 0, cyc_service = 0, cyc_engines = 0;
    for (int i = 0; i < nth1; ++i)
        for (int j = 0; j < nth0; ++j)
            if (th1[i].id == th0[j].id) {
                const double d = th1[i].s - th0[j].s;
                char nm[64];
                thread_name(th1[i].id, nm, 64);
                cyc += d;
                if (!strcmp(nm, "Greedy buses")) cyc_service += d;
                else if (!strcmp(nm, "Greedy bus engine")) cyc_engines += d;
            }
    (void)c0; (void)c1;
    printf("%4ux%-4u %s %6u buf %4ld x%d %-5s %s | CPU %5.1f%% (service %4.1f engines %4.1f) | pass %6.1f us mean %7.1f max | gap %5.2f ms late %llu/%llu | drops %u | latency in %.2f out %.2f ms | round trip %s",
           in, out, format == GR_BUS_FMT_INT32 ? "i32" : format == GR_BUS_FMT_INT24 ? "i24" : "f32", prog_rate, buf, opened, timing == GR_BUS_TIMING_FAST ? "fast" : timing == GR_BUS_TIMING_DELAYED ? "delay" : "coord", mix ? "mix " : "meter",
           cyc / tsc * 100.0, cyc_service / tsc * 100.0, cyc_engines / tsc * 100.0, load.pass_mean_us, load.pass_max_us, load.gap_max_ms, (unsigned long long)load.late, (unsigned long long)load.passes, drops, lin * 1000.0 / rate, lout * 1000.0 / rate,
           mix && M.rt_n ? "" : "-");
    if (mix && M.rt_n) printf("%.2f ms (max %.2f, %d)", M.rt_sum / M.rt_n * ms, M.rt_max * ms, M.rt_n);
    printf("\n");
    if (getenv("BENCH_THREADS"))
        for (int i = 0; i < nth1; ++i)
            for (int j = 0; j < nth0; ++j)
                if (th1[i].id == th0[j].id && th1[i].s - th0[j].s > 0.001 * tsc) {
                    char nm[64];
                    thread_name(th1[i].id, nm, 64);
                    printf("    %-24s %5.1f%%\n", nm, (th1[i].s - th0[j].s) / tsc * 100.0);
                }

    for (int p = 0; p < opened; ++p) { g_prog[p].a->lpVtbl->stop(g_prog[p].a); g_prog[p].a->lpVtbl->disposeBuffers(g_prog[p].a); g_prog[p].a->lpVtbl->Release(g_prog[p].a); }
    gr_buses_set_process(NULL, NULL);
    gr_bus_remove((uint32_t)bus);
    gr_buses_stop();
    if (exe_path[0] && RegCreateKeyExW(HKEY_CURRENT_USER, GR_BUS_APP_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"ExePath", 0, REG_SZ, (const BYTE*)exe_path, (DWORD)((wcslen(exe_path) + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
    }
    return 0;
}
