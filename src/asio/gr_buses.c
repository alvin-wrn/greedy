#include "asio/gr_buses.h"
#include "base/gr_base.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include "base/gr_mclock.h"
#include "base/gr_res.h"
#include <math.h>
#include <objbase.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <xmmintrin.h>

#define TICK_US          1000                 /* the service's pass */
#define HOUSE_EVERY      50                   /* passes between looks at programs that came or went */
#define MAX_TICK_FRAMES  (GR_BUS_RING / 4)    /* a pass moves at most this much (after a stall: skips) */

static const GUID kBase = GR_BUS_CLSID_INIT(0);
static float kZeros[GR_BUS_BLOCK] __attribute__((aligned(64)));     /* what a silent return reads as */

typedef struct Cli { LONG gen; HANDLE map; float* ring; uint32_t ch; int64_t rd; } Cli;

typedef struct Bus {
    uint32_t     n;
    GrBusConfig  cfg;
    HANDLE       map;
    GrBusShared* sh;
    HANDLE       send_map;
    float*       send;
    LONG         send_gen;
    uint32_t     send_ch;
    int64_t      send_blk;                    /* the last send block whose peaks were written (the first run of a block sets them) */
    int64_t      send_dirty;                  /* frames of the send still to silence after the mixer left */
    Cli          cli[GR_BUS_CLIENTS];
    float*       meter_in;                    /* GR_BUS_CH_MAX each, raised by the service, read and cleared by views */
    float*       meter_out;
    float* volatile wire;                     /* (GR_BUS_CLIENTS + 1) x GR_BUS_CH_MAX: what each program plays into each output, then the send; made when first asked for */
    float*       mix;                         /* out_ch x MAX_TICK_FRAMES, blocked like the rings: returns summed, for the mixer */
    uint32_t     mix_ch;
    uint8_t*     live;                        /* (MAX_TICK_FRAMES / GR_BUS_BLOCK) x out_ch: a channel of a mix block holds sound
                                                 this pass (else it is silence, and isn't even cleared) */
    float*       send_scratch;                /* send_ch x GR_BUS_BLOCK: the mixer writes here, cleared and in cache; only
                                                 channels with sound go on to the ring */
    uint8_t*     sounding;                    /* send_ch: the channel sounded in the last run (the mixer writes it in place) */
    uint32_t     set_send, set_ret, set_delay;    /* the coordinator's, or UINT32_MAX */
    bool         registered;
    int          clients;
} Bus;

static struct {
    SRWLOCK      lock;
    Bus*         bus[GR_BUS_MAX];
    HANDLE       thread, timer;
    volatile LONG quit;
    int          comp;
    volatile LONG64 worst_gap;              /* counter ticks */
    volatile LONG64 pass_sum, pass_max, passes, late;   /* the service's own work per pass, counter ticks (gr_buses_load) */
    volatile LONG watchers;
    volatile LONG republish;                /* programs came or went: the listing is out of date */
    uint32_t     topic;
    GrBusProcess process;
    void*        process_ctx;
    volatile LONG registering;
    LONG         gen;
    bool         started;
} B;

static int64_t qpc_now(void) { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
static double qpc_freq(void) { static double f; if (!f) { LARGE_INTEGER q; QueryPerformanceFrequency(&q); f = (double)q.QuadPart; } return f; }

static void clsid_text(uint32_t n, wchar_t out[40]) {
    GUID g = kBase;
    g.Data4[6] = (BYTE)(n >> 8);
    g.Data4[7] = (BYTE)n;
    StringFromGUID2(&g, out, 40);
}

/* ---- Settings in the registry --------------------------------------------------------------------- */

/* Registry work never under the lock: the service takes it every pass */
static void save_cfg(uint32_t n, const GrBusConfig* cfg) {
    wchar_t path[96];
    swprintf(path, 96, GR_BUS_KEY L"\\%u", n);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    const uint32_t v[GR_BUS_REG_FIELDS] = { cfg->in_ch, cfg->out_ch, cfg->max_clients, cfg->format, cfg->buffer,
                                            cfg->rate_policy, cfg->names, cfg->rate, cfg->timing, cfg->delay_us, cfg->priority, cfg->access };
    for (int i = 0; i < GR_BUS_REG_FIELDS; ++i) RegSetValueExW(k, gr_bus_reg_names[i], 0, REG_DWORD, (const BYTE*)&v[i], sizeof(DWORD));
    RegSetValueExW(k, L"Name", 0, REG_SZ, (const BYTE*)cfg->name, (DWORD)((wcslen(cfg->name) + 1) * sizeof(wchar_t)));
    wchar_t list[GR_BUS_APPS * 48 + 2];
    size_t at = 0;
    for (uint32_t i = 0; i < cfg->app_count; ++i) { const size_t l = wcslen(cfg->apps[i]); if (!l) continue; memcpy(list + at, cfg->apps[i], (l + 1) * sizeof(wchar_t)); at += l + 1; }
    list[at++] = 0;
    RegSetValueExW(k, L"Apps", 0, REG_MULTI_SZ, (const BYTE*)list, (DWORD)(at * sizeof(wchar_t)));
    RegCloseKey(k);
}

static bool is_registered(const GrBusConfig* c, uint32_t n) {
    wchar_t path[128], want[40], have[64] = L"";
    swprintf(path, 128, L"SOFTWARE\\ASIO\\%ls", c->name);
    clsid_text(n, want);
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return false;
    DWORD sz = sizeof have - sizeof(wchar_t), type;
    const bool ok = RegQueryValueExW(k, L"CLSID", NULL, &type, (BYTE*)have, &sz) == ERROR_SUCCESS && type == REG_SZ && !_wcsicmp(have, want);
    RegCloseKey(k);
    return ok;
}

/* ---- Rings ---------------------------------------------------------------------------------------- */

static void make_send(Bus* b) {
    const uint32_t ch = b->cfg.in_ch;
    if (b->send && b->send_ch == ch) return;
    const LONG gen = InterlockedIncrement(&B.gen) + (LONG)(GetCurrentProcessId() << 12);
    wchar_t name[80];
    gr_bus_name(name, b->n, 1, (uint32_t)gen, 0);
    HANDLE m = NULL;
    float* r = gr_bus_ring_map(name, ch, true, &m);
    if (!r) { gr_incident(GR_INC_ERROR, B.comp, "bus.send", "bus %u: its send ring (%u channels) could not be made", b->n + 1, ch); return; }
    float* scratch = (float*)_mm_malloc((size_t)ch * GR_BUS_BLOCK * sizeof(float), 64);
    if (!scratch) { gr_bus_unmap(r, m); return; }
    uint8_t* sounding = (uint8_t*)calloc(ch, 1);
    if (!sounding) { _mm_free(scratch); gr_bus_unmap(r, m); return; }
    _mm_free(b->send_scratch);
    free(b->sounding);
    b->send_scratch = scratch;
    b->sounding = sounding;
    float* old = b->send;
    HANDLE old_map = b->send_map;
    b->sh->send_ch = ch;
    MemoryBarrier();
    b->sh->send_gen = gen;                    /* programs switch at their next pass (they also reset) */
    b->send = r; b->send_map = m; b->send_ch = ch; b->send_gen = gen; b->send_blk = -1; b->send_dirty = 0;
    gr_bus_unmap(old, old_map);
}

static void margins(Bus* b) {
    const uint32_t ms = b->cfg.rate / 1000u;
    uint32_t send = b->cfg.timing == GR_BUS_TIMING_FAST ? ms * 3 / 2 : ms * 3;
    uint32_t ret = send;
    /* A deliberate delay the rings can hold; a longer one is the mixer's (a delay line on Greedy's side) */
    uint32_t delay = b->cfg.timing == GR_BUS_TIMING_DELAYED ? (uint32_t)((uint64_t)b->cfg.delay_us * b->cfg.rate / 1000000u) : 0;
    if (delay > GR_BUS_RING / 4) delay = GR_BUS_RING / 4;
    if (b->set_send != UINT32_MAX) send = b->set_send;
    if (b->set_ret != UINT32_MAX) ret = b->set_ret;
    if (b->set_delay != UINT32_MAX) delay = b->set_delay;
    b->sh->send_margin = send;
    b->sh->ret_margin = ret;
    b->sh->delay = delay;
}

static void bus_free(Bus* b) {
    if (!b) return;
    for (int c = 0; c < GR_BUS_CLIENTS; ++c) gr_bus_unmap(b->cli[c].ring, b->cli[c].map);
    gr_bus_unmap(b->send, b->send_map);
    if (b->sh) { InterlockedExchange(&b->sh->app_pid, 0); b->sh->send_gen = 0; }
    gr_bus_unmap(b->sh, b->map);
    _mm_free(b->meter_in); _mm_free(b->meter_out); _mm_free(b->mix); _mm_free(b->live); _mm_free(b->send_scratch); free(b->sounding); _mm_free(b->wire);
    free(b);
}

static void size_mix(Bus* b);

static Bus* bus_open(uint32_t n, const GrBusConfig* cfg) {
    Bus* b = (Bus*)calloc(1, sizeof *b);
    if (!b) return NULL;
    b->n = n;
    b->cfg = *cfg;
    b->set_send = b->set_ret = b->set_delay = UINT32_MAX;
    bool created = false;
    b->sh = gr_bus_open(n, &b->map, &created);
    b->meter_in = (float*)_mm_malloc(GR_BUS_CH_MAX * sizeof(float), 16);
    b->meter_out = (float*)_mm_malloc(GR_BUS_CH_MAX * sizeof(float), 16);
    if (!b->sh || !b->meter_in || !b->meter_out) { bus_free(b); return NULL; }
    memset(b->meter_in, 0, GR_BUS_CH_MAX * sizeof(float));
    memset(b->meter_out, 0, GR_BUS_CH_MAX * sizeof(float));
    GrBusShared* s = b->sh;
    if (created || s->magic != GR_BUS_MAGIC || s->version != GR_BUS_VERSION) {
        /* a section from an older Greedy with no program in it, or new: ours to fill */
        s->magic = GR_BUS_MAGIC;
        s->version = GR_BUS_VERSION;
    }
    s->cfg = b->cfg;
    InterlockedIncrement(&s->config_seq);     /* programs that opened before Greedy reopen on its settings */
    margins(b);
    make_send(b);
    s->send_write = 0;
    InterlockedExchange(&s->ready, 1);
    b->registered = is_registered(&b->cfg, n);
    size_mix(b);
    return b;
}

/* ---- The service ---------------------------------------------------------------------------------- */


static bool pid_alive(LONG pid) {
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

/* Programs that came, reopened or went (system calls: not on every pass) */
static void housekeeping(Bus* b) {
    int clients = 0;
    for (int c = 0; c < GR_BUS_CLIENTS; ++c) {
        GrBusClient* s = &b->sh->clients[c];
        Cli* k = &b->cli[c];
        if (s->state && !pid_alive(s->pid)) {                 /* went without closing */
            s->pid = 0;
            InterlockedExchange(&s->state, 0);
        }
        if (!s->state) {
            if (k->ring) { gr_bus_unmap(k->ring, k->map); k->ring = NULL; k->map = NULL; k->gen = 0; }
            continue;
        }
        clients++;
        if (s->gen != k->gen && s->ret_ch) {
            gr_bus_unmap(k->ring, k->map);
            wchar_t name[80];
            gr_bus_name(name, b->n, 2, (uint32_t)c, (uint32_t)s->gen);
            k->ring = gr_bus_ring_map(name, s->ret_ch, false, &k->map);
            k->ch = k->ring ? s->ret_ch : 0;
            k->gen = s->gen;
            k->rd = s->ret_start;
        }
    }
    if (clients != b->clients) InterlockedExchange(&B.republish, 1);
    b->clients = clients;
}

static void pass_bus(Bus* b, int64_t q, double f, bool house) {
    GrBusShared* s = b->sh;
    const uint32_t rate = b->cfg.rate;
    /* The clock line, from the master clock: one timeline for every medium */
    const GrTime t = gr_mclock_at(q);
    const int64_t frame = gr_time_to_samples(t, rate);
    const double fpt = rate * gr_mclock_rate() / f;
    InterlockedIncrement(&s->clock_seq);
    MemoryBarrier();
    s->clock_qpc = q; s->clock_frame = frame; s->clock_fpt = fpt;
    MemoryBarrier();
    InterlockedIncrement(&s->clock_seq);
    s->app_beat = q;
    if (!s->app_pid) InterlockedExchange(&s->app_pid, (LONG)GetCurrentProcessId());
    if (house) housekeeping(b);

    /* One span per pass, the same length both ways: the send [from, frame), and what programs played
       [from - lag, frame - lag), lag being how far behind now Greedy takes it (margin plus deliberate delay) */
    int64_t from = s->send_write;
    if (from <= 0 || frame - from > MAX_TICK_FRAMES || from > frame) from = frame - 1;   /* a start, or a stall: skip ahead */
    const uint32_t n = (uint32_t)(frame - from);
    if (!n) return;
    const int64_t lag = (int64_t)s->ret_margin + (int64_t)s->delay;
    const int64_t r0 = from - lag;

    /* Returns: summed over programs (a program that hasn't written that far adds nothing), metered.
       Everything goes block by block, all channels of a block in turn: sequential sweeps. The sum is a
       small blocked ring indexed by send frame, so the mixer sees it beside the send. */
    const bool mixing = B.process && b->mix;
    /* nothing live yet in this pass's mix blocks: a channel's run is cleared when sound first reaches it */
    if (mixing)
        for (uint32_t done = 0; done < n;) {
            const int64_t fr = from + done;
            const uint32_t len = gr_blk_left(fr) < n - done ? gr_blk_left(fr) : n - done;
            memset(b->live + (size_t)(((uint64_t)fr >> 6) & (MAX_TICK_FRAMES / GR_BUS_BLOCK - 1u)) * b->mix_ch, 0, b->mix_ch);
            done += len;
        }
    for (int c = 0; c < GR_BUS_CLIENTS; ++c) {
        Cli* k = &b->cli[c];
        GrBusClient* cs = &s->clients[c];
        if (!k->ring || cs->state != 2) continue;
        const int64_t start = cs->ret_start > r0 ? cs->ret_start : r0;
        const int64_t written = cs->ret_write;
        const int64_t end = written < r0 + n ? written : r0 + n;
        if (end <= start || written - start > (int64_t)GR_BUS_RING) continue;   /* nothing there, or overwritten */
        const uint32_t chs = k->ch < b->cfg.out_ch ? k->ch : b->cfg.out_ch;
        const uint32_t mc = chs < b->mix_ch ? chs : b->mix_ch;
        float loudest = cs->peak_out;
        float* const wire = b->wire ? b->wire + (size_t)c * GR_BUS_CH_MAX : NULL;
        float* const peaks = gr_bus_peaks(k->ring, k->ch);
        /* Block by block, from the driver's block peaks: meters take one number per channel and block,
           the sum skips silent runs; the samples themselves are read only to be mixed */
        for (int64_t fr = start; fr < end;) {
            uint32_t len = gr_blk_left(fr);
            if (mixing && gr_blk_left(fr + lag) < len) len = gr_blk_left(fr + lag);
            if ((int64_t)len > end - fr) len = (uint32_t)(end - fr);
            const float* row = gr_bus_peak_row(peaks, k->ch, fr);
            if (fr == start || !(fr & (GR_BUS_BLOCK - 1))) {            /* once per block */
                gr_k_max_into(b->meter_out, row, chs);
                if (wire) gr_k_max_into(wire, row, chs);
                const float pk = gr_k_peak(row, chs);
                if (pk > loudest) loudest = pk;
            }
            if (mixing) {
                uint8_t* live = b->live + (size_t)(((uint64_t)(fr + lag) >> 6) & (MAX_TICK_FRAMES / GR_BUS_BLOCK - 1u)) * b->mix_ch;
                for (uint32_t ch = 0; ch < mc; ++ch)
                    if (row[ch] > 0.0f) {
                        float* dst = gr_blk(b->mix, MAX_TICK_FRAMES, b->mix_ch, ch, fr + lag);
                        if (!live[ch]) {              /* first sound in this block: clear what of it this pass hands on */
                            const int64_t b0 = (fr + lag) & ~(int64_t)(GR_BUS_BLOCK - 1);
                            const int64_t z0 = b0 > from ? b0 : from, z1 = b0 + GR_BUS_BLOCK < from + n ? b0 + GR_BUS_BLOCK : from + n;
                            memset(gr_blk(b->mix, MAX_TICK_FRAMES, b->mix_ch, ch, z0), 0, (size_t)(z1 - z0) * sizeof(float));
                            live[ch] = 1;
                        }
                        gr_k_add(dst, gr_blk(k->ring, GR_BUS_RING, k->ch, ch, fr), len);
                    }
            }
            fr += len;
        }
        cs->peak_out = loudest;                     /* the program's own meter (views read and lower it) */
        k->rd = end;
    }

    /* The send: the mixer fills it (otherwise it stays silent: the ring only moves on) */
    if (b->send) {
        if (mixing) {
            float* sendp[GR_BUS_CH_MAX];
            const float* retp[GR_BUS_CH_MAX];
            for (uint32_t done = 0; done < n;) {
                const int64_t fr = from + done;
                const uint32_t len = gr_blk_left(fr) < n - done ? gr_blk_left(fr) : n - done;
                /* A channel that sounded last time is written straight into the ring (it most likely sounds again);
                   a silent one goes to the scratch, in cache, and reaches the ring only if it starts to sound */
                for (uint32_t c = 0; c < b->send_ch; ++c) {
                    sendp[c] = b->sounding[c] ? gr_blk(b->send, GR_BUS_RING, b->send_ch, c, fr) : b->send_scratch + (size_t)c * GR_BUS_BLOCK;
                    memset(sendp[c], 0, len * sizeof(float));
                }
                const uint8_t* live = b->live + (size_t)(((uint64_t)fr >> 6) & (MAX_TICK_FRAMES / GR_BUS_BLOCK - 1u)) * b->mix_ch;
                for (uint32_t c = 0; c < b->mix_ch; ++c) retp[c] = live[c] ? gr_blk(b->mix, MAX_TICK_FRAMES, b->mix_ch, c, fr) : kZeros + (fr & (GR_BUS_BLOCK - 1));
                B.process(B.process_ctx, b->n, fr, sendp, b->send_ch, retp, b->mix_ch, len);
                /* onto the ring, with the block peaks: silent channels aren't written (their zero peak says it) */
                float* prow = gr_bus_peak_row(gr_bus_peaks(b->send, b->send_ch), b->send_ch, fr);
                const bool first = (fr >> 6) != b->send_blk;
                b->send_blk = fr >> 6;
                for (uint32_t c = 0; c < b->send_ch; ++c) {
                    const float pk = gr_k_peak(sendp[c], len);
                    if (pk > 0.0f && !b->sounding[c]) memcpy(gr_blk(b->send, GR_BUS_RING, b->send_ch, c, fr), sendp[c], len * sizeof(float));
                    b->sounding[c] = pk > 0.0f;
                    prow[c] = first || pk > prow[c] ? pk : prow[c];
                }
                if (!((fr + len) & (GR_BUS_BLOCK - 1)) || done + len == n) {      /* a block's end, or the span's */
                    gr_k_max_into(b->meter_in, prow, b->send_ch);
                    if (b->wire) gr_k_max_into(b->wire + (size_t)GR_BUS_CLIENTS * GR_BUS_CH_MAX, prow, b->send_ch);   /* the send's row */
                }
                done += len;
            }
            b->send_dirty = GR_BUS_RING;
        } else if (b->send_dirty > 0) {
            /* The mixer left: what it sent would come round again with every lap of the ring. A zero peak
               is silence whatever the samples hold, so one lap of zeroed peaks silences it. */
            for (uint32_t done = 0; done < n;) {
                const int64_t fr = from + done;
                const uint32_t len = gr_blk_left(fr) < n - done ? gr_blk_left(fr) : n - done;
                memset(gr_bus_peak_row(gr_bus_peaks(b->send, b->send_ch), b->send_ch, fr), 0, b->send_ch * sizeof(float));
                done += len;
            }
            b->send_dirty -= n;
            b->send_blk = -1;
        }
        MemoryBarrier();
        s->send_write = frame;
    }
}
static void publish(void);

static DWORD WINAPI service(void* arg) {
    (void)arg;
    HMODULE avrt = LoadLibraryW(L"avrt.dll");
    HANDLE av = NULL;
    if (avrt) {
        typedef HANDLE (WINAPI* AvSetFn)(LPCWSTR, LPDWORD);
        AvSetFn set = (AvSetFn)(void*)GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW");
        DWORD task = 0;
        if (set) av = set(L"Pro Audio", &task);
    }
    if (!av) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    gr_bus_thread_full_speed();
    const double f = qpc_freq();
    uint32_t tick = 0;
    /* One-shot waits on a fixed schedule (a periodic timer drifts to the system tick's mercy) */
    const int64_t step = (int64_t)(f * TICK_US / 1e6);
    int64_t next = qpc_now() + step;
    while (!B.quit) {
        const int64_t wait = next - qpc_now();
        if (wait > 0) {
            LARGE_INTEGER rel;
            rel.QuadPart = -(LONGLONG)((double)wait / f * 1e7);
            if (rel.QuadPart < 0 && SetWaitableTimerEx(B.timer, &rel, 0, NULL, NULL, NULL, 0)) WaitForSingleObject(B.timer, 100);
        }
        if (B.quit) break;
        const int64_t q = qpc_now();
        next += step;
        if (q - next > 4 * step) next = q + step;     /* behind by a lot: don't race to catch up */
        static int64_t prev;
        if (prev && q - prev > B.worst_gap) B.worst_gap = q - prev;
        if (prev && q - prev > step + step / 2) InterlockedIncrement64(&B.late);      /* half a pass late or worse */
        prev = q;
        const bool house = (tick++ % HOUSE_EVERY) == 0;
        if (B.watchers && tick % 33 == 0) gr_event_post(B.topic, 0, 0, NULL);
        AcquireSRWLockShared(&B.lock);
        for (uint32_t i = 0; i < GR_BUS_MAX; ++i) if (B.bus[i]) pass_bus(B.bus[i], q, f, house);
        ReleaseSRWLockShared(&B.lock);
        const int64_t spent = qpc_now() - q;
        InterlockedAdd64(&B.pass_sum, spent);
        InterlockedIncrement64(&B.passes);
        if (spent > B.pass_max) B.pass_max = spent;
        if (B.republish && InterlockedExchange(&B.republish, 0)) publish();   /* rare: outside the lock */
    }
    if (av && avrt) {
        typedef BOOL (WINAPI* AvRevertFn)(HANDLE);
        AvRevertFn rev = (AvRevertFn)(void*)GetProcAddress(avrt, "AvRevertMmThreadCharacteristics");
        if (rev) rev(av);
    }
    if (avrt) FreeLibrary(avrt);
    return 0;
}

/* ---- Resources (what the I/O Browser lists) -------------------------------------------------------- */

static void publish(void) {
    gr_res_begin(GR_RES_ASIO_BUS);
    AcquireSRWLockShared(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) {
        const Bus* b = B.bus[i];
        if (!b) continue;
        GrResInfo r;
        memset(&r, 0, sizeof r);
        r.kind = GR_RES_ASIO_BUS;
        r.present = true;
        r.exclusive = -1;
        r.in_ch = b->cfg.in_ch;
        r.out_ch = b->cfg.out_ch;
        r.rate = b->cfg.rate;
        r.state = (b->registered ? 1u : 0u) | ((uint32_t)b->clients << 8);
        r.ext = i;
        swprintf(r.key, GR_COUNT(r.key), L"bus:%u", i);
        wcsncpy(r.name, b->cfg.name, GR_COUNT(r.name) - 1);
        swprintf(r.detail, GR_COUNT(r.detail), L"%ls%ls%d program%ls", b->registered ? L"" : L"Not listed yet \x00B7 ",
                 b->cfg.max_clients == 1 ? L"one program \x00B7 " : L"", b->clients, b->clients == 1 ? L"" : L"s");
        gr_res_publish(&r);
    }
    ReleaseSRWLockShared(&B.lock);
    gr_res_end(GR_RES_ASIO_BUS);
}

/* ---- The API -------------------------------------------------------------------------------------- */

bool gr_buses_start(void) {
    if (B.started) return true;
    B.comp = gr_comp_register("asio.buses");
    if (!B.topic) B.topic = gr_event_topic("asio.buses.meters");
    /* Where Greedy is, for drivers whose control panel starts it */
    wchar_t exe[MAX_PATH];
    if (GetModuleFileNameW(NULL, exe, MAX_PATH)) {
        HKEY k;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, GR_BUS_APP_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(k, L"ExePath", 0, REG_SZ, (const BYTE*)exe, (DWORD)((wcslen(exe) + 1) * sizeof(wchar_t)));
            RegCloseKey(k);
        }
    }
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GR_BUS_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        wchar_t name[32];
        for (DWORD i = 0;; ++i) {
            DWORD len = GR_COUNT(name);
            if (RegEnumKeyExW(k, i, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            const unsigned long n = wcstoul(name, NULL, 10);
            if (n >= GR_BUS_MAX || B.bus[n]) continue;
            GrBusConfig c;
            gr_bus_config_load(&c, (uint32_t)n);
            B.bus[n] = bus_open((uint32_t)n, &c);
        }
        RegCloseKey(k);
    }
    B.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!B.timer) B.timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    B.quit = 0;
    B.thread = CreateThread(NULL, 256 * 1024, service, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (B.thread) SetThreadDescription(B.thread, L"Greedy buses");
    B.started = B.thread != NULL;
    publish();
    return B.started;
}

void gr_buses_stop(void) {
    if (!B.started) return;
    InterlockedExchange(&B.quit, 1);
    WaitForSingleObject(B.thread, 2000);
    CloseHandle(B.thread);
    CloseHandle(B.timer);
    B.thread = B.timer = NULL;
    AcquireSRWLockExclusive(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) { bus_free(B.bus[i]); B.bus[i] = NULL; }
    ReleaseSRWLockExclusive(&B.lock);
    B.started = false;
}

void gr_buses_set_process(GrBusProcess fn, void* ctx) {
    AcquireSRWLockExclusive(&B.lock);
    B.process = fn;
    B.process_ctx = ctx;
    ReleaseSRWLockExclusive(&B.lock);
}

int gr_buses_list(uint32_t* out, int cap) {
    int n = 0;
    AcquireSRWLockShared(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) if (B.bus[i]) { if (n < cap) out[n] = i; n++; }
    ReleaseSRWLockShared(&B.lock);
    return n;
}

bool gr_bus_get(uint32_t bus, GrBusInfo* out) {
    bool ok = false;
    AcquireSRWLockShared(&B.lock);
    const Bus* b = bus < GR_BUS_MAX ? B.bus[bus] : NULL;
    if (b) {
        out->bus = bus;
        out->cfg = b->cfg;
        out->clients = b->clients;
        out->registered = b->registered;
        out->send_margin = b->sh->send_margin;
        out->ret_margin = b->sh->ret_margin;
        out->delay = b->sh->delay;
        ok = true;
    }
    ReleaseSRWLockShared(&B.lock);
    return ok;
}

/* The mix scratch follows the outputs */
static void size_mix(Bus* b) {
    if (b->mix && b->mix_ch == b->cfg.out_ch) return;
    _mm_free(b->mix);
    _mm_free(b->live);
    b->mix = (float*)_mm_malloc((size_t)b->cfg.out_ch * MAX_TICK_FRAMES * sizeof(float), 64);
    b->live = (uint8_t*)_mm_malloc((size_t)b->cfg.out_ch * (MAX_TICK_FRAMES / GR_BUS_BLOCK), 64);
    if (!b->live) { _mm_free(b->mix); b->mix = NULL; }
    b->mix_ch = b->mix ? b->cfg.out_ch : 0;
    if (b->mix) memset(b->mix, 0, (size_t)b->cfg.out_ch * MAX_TICK_FRAMES * sizeof(float));
}

int gr_bus_add(const GrBusConfig* cfg) {
    int n = -1;
    GrBusConfig saved;
    AcquireSRWLockExclusive(&B.lock);
    for (int i = 0; i < GR_BUS_MAX; ++i) if (!B.bus[i]) { n = i; break; }
    if (n >= 0) {
        GrBusConfig c;
        if (cfg) c = *cfg; else gr_bus_config_defaults(&c, (uint32_t)n);
        /* a name of its own */
        if (!c.name[0]) swprintf(c.name, 32, L"Greedy Bus %d", n + 1);
        gr_bus_config_sane(&c);
        Bus* b = bus_open((uint32_t)n, &c);
        if (b) { B.bus[n] = b; saved = b->cfg; }
        else n = -1;
    }
    ReleaseSRWLockExclusive(&B.lock);
    if (n >= 0) { save_cfg((uint32_t)n, &saved); publish(); gr_log("Bus      %d added", n + 1); }
    return n;
}

bool gr_bus_set(uint32_t bus, const GrBusConfig* cfg) {
    bool ok = false, names = false;
    GrBusConfig saved;
    AcquireSRWLockExclusive(&B.lock);
    Bus* b = bus < GR_BUS_MAX ? B.bus[bus] : NULL;
    if (b) {
        GrBusConfig c = *cfg;
        gr_bus_config_sane(&c);
        const GrBusConfig o = b->cfg;
        /* what a program must reopen for */
        const bool reset = c.in_ch != o.in_ch || c.out_ch != o.out_ch || c.format != o.format || c.buffer != o.buffer ||
                           c.rate != o.rate || c.rate_policy != o.rate_policy || c.max_clients < o.max_clients || c.names != o.names ||
                           c.access != o.access || c.app_count != o.app_count || memcmp(c.apps, o.apps, sizeof c.apps) != 0;
        names = wcscmp(c.name, o.name) != 0;
        b->cfg = c;
        b->sh->cfg = c;
        margins(b);
        if (c.in_ch != o.in_ch) make_send(b);
        size_mix(b);
        if (reset) InterlockedIncrement(&b->sh->config_seq);
        saved = c;
        ok = true;
    }
    ReleaseSRWLockExclusive(&B.lock);
    if (!ok) return false;
    save_cfg(bus, &saved);
    if (names) {
        const bool reg = is_registered(&saved, bus);
        AcquireSRWLockExclusive(&B.lock);
        if (B.bus[bus]) B.bus[bus]->registered = reg;
        ReleaseSRWLockExclusive(&B.lock);
    }
    publish();
    return ok;
}

bool gr_bus_remove(uint32_t bus) {
    Bus* b = NULL;
    AcquireSRWLockExclusive(&B.lock);
    if (bus < GR_BUS_MAX) { b = B.bus[bus]; B.bus[bus] = NULL; }
    ReleaseSRWLockExclusive(&B.lock);
    if (!b) return false;
    InterlockedIncrement(&b->sh->config_seq);      /* programs on it reset, and find it gone */
    bus_free(b);
    wchar_t path[96];
    swprintf(path, 96, GR_BUS_KEY L"\\%u", bus);
    RegDeleteKeyW(HKEY_CURRENT_USER, path);
    publish();
    gr_log("Bus      %u removed", bus + 1);
    return true;
}

int gr_bus_clients(uint32_t bus, GrBusClientInfo* out, int cap) {
    int n = 0;
    AcquireSRWLockShared(&B.lock);
    const Bus* b = bus < GR_BUS_MAX ? B.bus[bus] : NULL;
    if (b) {
        const double ms = 1000.0 / b->cfg.rate;
        for (int c = 0; c < GR_BUS_CLIENTS; ++c) {
            GrBusClient* s = &b->sh->clients[c];
            if (!s->state) continue;
            if (n < cap) {
                GrBusClientInfo* o = &out[n];
                o->slot = (uint32_t)c;
                o->pid = (uint32_t)s->pid;
                wcsncpy(o->exe, s->exe, 47); o->exe[47] = 0;
                o->rate = s->rate; o->buffer = s->buffer; o->format = s->format;
                o->dropouts = (uint32_t)s->dropouts;
                o->running = s->state == 2;
                o->lat_in_ms = s->lat_in * ms;
                o->lat_out_ms = s->lat_out * ms;
                o->peak = s->peak_out;
                s->peak_out = 0.0f;
            }
            n++;
        }
    }
    ReleaseSRWLockShared(&B.lock);
    return n;
}

int gr_bus_client_levels(uint32_t bus, uint32_t slot, float* out, int cap) {
    int n = 0;
    AcquireSRWLockShared(&B.lock);
    Bus* b = bus < GR_BUS_MAX ? B.bus[bus] : NULL;
    if (b && slot <= GR_BUS_SEND_LEVELS) {
        float* w = b->wire;
        if (!w) {                                    /* first asked for: kept from now on, by the service */
            const size_t bytes = (size_t)(GR_BUS_CLIENTS + 1) * GR_BUS_CH_MAX * sizeof(float);
            float* fresh = (float*)_mm_malloc(bytes, 16);
            if (fresh) {
                memset(fresh, 0, bytes);
                w = (float*)InterlockedCompareExchangePointer((PVOID volatile*)&b->wire, fresh, NULL);
                if (w) _mm_free(fresh); else w = fresh;
            }
        }
        if (w) {
            float* row = w + (size_t)slot * GR_BUS_CH_MAX;
            const int chs = slot == GR_BUS_SEND_LEVELS ? (int)b->cfg.in_ch : (int)b->cfg.out_ch;
            n = chs < cap ? chs : cap;
            for (int i = 0; i < n; ++i) { out[i] = row[i]; row[i] = 0.0f; }
        }
    }
    ReleaseSRWLockShared(&B.lock);
    return n;
}

int gr_bus_meters(uint32_t bus, float* in, int in_cap, float* out, int out_cap) {
    int n = 0;
    AcquireSRWLockShared(&B.lock);
    Bus* b = bus < GR_BUS_MAX ? B.bus[bus] : NULL;
    if (b) {
        const int ni = (int)b->cfg.in_ch < in_cap ? (int)b->cfg.in_ch : in_cap;
        const int no = (int)b->cfg.out_ch < out_cap ? (int)b->cfg.out_ch : out_cap;
        for (int i = 0; i < ni; ++i) { in[i] = b->meter_in[i]; b->meter_in[i] = 0.0f; }
        for (int i = 0; i < no; ++i) { out[i] = b->meter_out[i]; b->meter_out[i] = 0.0f; }
        n = ni > no ? ni : no;
    }
    ReleaseSRWLockShared(&B.lock);
    return n;
}

void gr_bus_set_margins(uint32_t bus, uint32_t send_margin, uint32_t ret_margin, uint32_t delay) {
    AcquireSRWLockExclusive(&B.lock);
    Bus* b = bus < GR_BUS_MAX ? B.bus[bus] : NULL;
    if (b) { b->set_send = send_margin; b->set_ret = ret_margin; b->set_delay = delay; margins(b); }
    ReleaseSRWLockExclusive(&B.lock);
}

/* ---- Listing buses among the system's ASIO drivers (the one step that needs an administrator) ------- */

bool gr_buses_registration_needed(void) {
    bool need = false;
    AcquireSRWLockShared(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) if (B.bus[i] && !B.bus[i]->registered) need = true;
    ReleaseSRWLockShared(&B.lock);
    return need;
}

void gr_buses_watch(bool on) { if (on) InterlockedIncrement(&B.watchers); else InterlockedDecrement(&B.watchers); }
uint32_t gr_buses_topic(void) { if (!B.topic) B.topic = gr_event_topic("asio.buses.meters"); return B.topic; }

void gr_buses_load(GrBusLoad* out) {
    const double ms = 1000.0 / qpc_freq();
    const int64_t n = InterlockedExchange64(&B.passes, 0), sum = InterlockedExchange64(&B.pass_sum, 0), mx = InterlockedExchange64(&B.pass_max, 0);
    out->passes = (uint64_t)n;
    out->late = (uint64_t)InterlockedExchange64(&B.late, 0);
    out->pass_mean_us = n ? (double)sum / (double)n * ms * 1000.0 : 0.0;
    out->pass_max_us = (double)mx * ms * 1000.0;
    out->gap_max_ms = (double)InterlockedExchange64(&B.worst_gap, 0) * ms;
}

double gr_buses_worst_gap_ms(void) { return (double)InterlockedExchange64(&B.worst_gap, 0) / qpc_freq() * 1000.0; }

bool gr_buses_registering(void) { return B.registering != 0; }

typedef struct RegJob { wchar_t* params; wchar_t list[MAX_PATH + 64]; } RegJob;

static DWORD WINAPI reg_wait(void* arg) {
    RegJob* j = (RegJob*)arg;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = j->params;
    sei.nShow = SW_HIDE;
    DWORD code = 1;
    if (ShellExecuteExW(&sei) && sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 60000);
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
    } else {
        gr_log("Buses    listing among ASIO drivers not done (error %lu: declined or failed)", GetLastError());
    }
    DeleteFileW(j->list);
    free(j->params);
    free(j);
    /* read under no lock (a registry read per bus: the service mustn't wait on them), applied under it */
    static GrBusConfig cfgs[GR_BUS_MAX];
    static bool have[GR_BUS_MAX], reg[GR_BUS_MAX];
    AcquireSRWLockShared(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) { have[i] = B.bus[i] != NULL; if (have[i]) cfgs[i] = B.bus[i]->cfg; }
    ReleaseSRWLockShared(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) reg[i] = have[i] && is_registered(&cfgs[i], i);
    AcquireSRWLockExclusive(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) if (B.bus[i] && have[i]) B.bus[i]->registered = reg[i];
    ReleaseSRWLockExclusive(&B.lock);
    if (!code) gr_log("Buses    listed among the system's ASIO drivers");
    publish();
    InterlockedExchange(&B.registering, 0);
    return 0;
}

bool gr_buses_register(HWND owner) {
    (void)owner;
    if (InterlockedCompareExchange(&B.registering, 1, 0)) return false;
    /* The list goes in a file (1 024 names don't fit a command line): one "<n>=<name>" per line, UTF-16;
       the elevated side makes Greedy's entries exactly these */
    wchar_t dir[MAX_PATH], list[MAX_PATH + 64], tmp[MAX_PATH];
    GetModuleFileNameW(NULL, dir, MAX_PATH);
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    GetTempPathW(MAX_PATH, tmp);
    swprintf(list, GR_COUNT(list), L"%lsgreedy-asio-%lu.txt", tmp, GetCurrentProcessId());
    HANDLE f = CreateFileW(list, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (f == INVALID_HANDLE_VALUE) { InterlockedExchange(&B.registering, 0); return false; }
    AcquireSRWLockShared(&B.lock);
    for (uint32_t i = 0; i < GR_BUS_MAX; ++i) {
        const Bus* b = B.bus[i];
        if (!b) continue;
        wchar_t line[48];
        const int n = swprintf(line, GR_COUNT(line), L"%u=%ls\n", i, b->cfg.name);
        DWORD w;
        if (n > 0) WriteFile(f, line, (DWORD)n * sizeof(wchar_t), &w, NULL);
    }
    ReleaseSRWLockShared(&B.lock);
    CloseHandle(f);
    RegJob* j = (RegJob*)malloc(sizeof *j);
    wchar_t* p = (wchar_t*)malloc((2 * MAX_PATH + 128) * sizeof(wchar_t));
    if (!j || !p) { free(j); free(p); DeleteFileW(list); InterlockedExchange(&B.registering, 0); return false; }
    swprintf(p, 2 * MAX_PATH + 128, L"--asio-register \"%ls\" \"%ls\"", dir, list);
    j->params = p;
    wcscpy(j->list, list);
    HANDLE th = CreateThread(NULL, 0, reg_wait, j, 0, NULL);
    if (!th) { free(p); free(j); DeleteFileW(list); InterlockedExchange(&B.registering, 0); return false; }
    CloseHandle(th);
    return true;
}
/* The elevated side: Greedy's ASIO entries become exactly the list given, in both registry views */
static void reg_view(REGSAM view, const wchar_t* dll, const uint32_t* ids, wchar_t (*names)[32], int count) {
    HKEY asio;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, NULL, 0, KEY_ALL_ACCESS | view, NULL, &asio, NULL) != ERROR_SUCCESS) return;
    /* ours that aren't wanted any more (a removed bus, an old name) */
    wchar_t base[40];
    clsid_text(0, base);
    for (DWORD i = 0;;) {
        wchar_t name[256];
        DWORD len = GR_COUNT(name);
        if (RegEnumKeyExW(asio, i, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        HKEY k;
        wchar_t id[64] = L"";
        if (RegOpenKeyExW(asio, name, 0, KEY_READ | view, &k) == ERROR_SUCCESS) {
            DWORD sz = sizeof id - sizeof(wchar_t), type;
            RegQueryValueExW(k, L"CLSID", NULL, &type, (BYTE*)id, &sz);
            RegCloseKey(k);
        }
        bool ours = wcslen(id) == 38 && !_wcsnicmp(id, base, 34);   /* same base; the last four digits are the bus */
        if (ours) {
            bool keep = false;
            for (int c = 0; c < count; ++c) {
                wchar_t want[40];
                clsid_text(ids[c], want);
                if (!_wcsicmp(id, want) && !_wcsicmp(name, names[c])) keep = true;
            }
            if (!keep) {
                RegDeleteKeyExW(asio, name, view, 0);
                wchar_t cls[96];
                swprintf(cls, 96, L"SOFTWARE\\Classes\\CLSID\\%ls\\InprocServer32", id);
                RegDeleteKeyExW(HKEY_LOCAL_MACHINE, cls, view, 0);
                swprintf(cls, 96, L"SOFTWARE\\Classes\\CLSID\\%ls", id);
                RegDeleteKeyExW(HKEY_LOCAL_MACHINE, cls, view, 0);
                continue;                      /* the list moved up */
            }
        }
        ++i;
    }
    if (GetFileAttributesW(dll) != INVALID_FILE_ATTRIBUTES)
        for (int c = 0; c < count; ++c) {
            wchar_t id[40], path[128];
            clsid_text(ids[c], id);
            swprintf(path, 128, L"SOFTWARE\\Classes\\CLSID\\%ls\\InprocServer32", id);
            HKEY k;
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE | view, NULL, &k, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(k, NULL, 0, REG_SZ, (const BYTE*)dll, (DWORD)((wcslen(dll) + 1) * sizeof(wchar_t)));
                RegSetValueExW(k, L"ThreadingModel", 0, REG_SZ, (const BYTE*)L"Both", sizeof L"Both");
                RegCloseKey(k);
            }
            if (RegCreateKeyExW(asio, names[c], 0, NULL, 0, KEY_WRITE | view, NULL, &k, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(k, L"CLSID", 0, REG_SZ, (const BYTE*)id, (DWORD)((wcslen(id) + 1) * sizeof(wchar_t)));
                RegSetValueExW(k, L"Description", 0, REG_SZ, (const BYTE*)names[c], (DWORD)((wcslen(names[c]) + 1) * sizeof(wchar_t)));
                RegCloseKey(k);
            }
        }
    RegCloseKey(asio);
}

int gr_buses_register_main(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    static uint32_t ids[GR_BUS_MAX];
    static wchar_t names[GR_BUS_MAX][32];
    int count = 0;
    HANDLE f = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 3;
    const DWORD size = GetFileSize(f, NULL);
    wchar_t* text = (wchar_t*)calloc(size / sizeof(wchar_t) + 1, sizeof(wchar_t));
    DWORD got = 0;
    if (!text || size > 4u << 20 || !ReadFile(f, text, size, &got, NULL)) { CloseHandle(f); free(text); return 3; }
    CloseHandle(f);
    for (wchar_t* s = text; *s && count < GR_BUS_MAX;) {
        wchar_t* nl = wcschr(s, L'\n');
        if (nl) *nl = 0;
        wchar_t* eq = wcschr(s, L'=');
        if (eq) {
            *eq = 0;
            const unsigned long n = wcstoul(s, NULL, 10);
            if (n < GR_BUS_MAX && eq[1]) { ids[count] = (uint32_t)n; wcsncpy(names[count], eq + 1, 31); names[count][31] = 0; count++; }
        }
        if (!nl) break;
        s = nl + 1;
    }
    free(text);    wchar_t dll64[MAX_PATH + 32], dll32[MAX_PATH + 32];
    swprintf(dll64, GR_COUNT(dll64), L"%ls\\GreedyAsio64.dll", argv[0]);
    swprintf(dll32, GR_COUNT(dll32), L"%ls\\GreedyAsio32.dll", argv[0]);
    reg_view(KEY_WOW64_64KEY, dll64, ids, names, count);
    reg_view(KEY_WOW64_32KEY, dll32, ids, names, count);
    return 0;
}
