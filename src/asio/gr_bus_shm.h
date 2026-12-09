#ifndef GR_BUS_SHM_H
#define GR_BUS_SHM_H

/* A Greedy bus as Greedy and the programs using it share it.

   Sections (named, in the session's namespace):
   - "Local\Greedy.Bus.<n>"            the bus: settings, clock, latencies, a slot per program (small);
   - "Local\Greedy.Bus.<n>.S<g>"       the send ring: what Greedy sends, which every program on the bus
                                       records (their inputs); made by Greedy, sized for the bus's inputs;
   - "Local\Greedy.Bus.<n>.R<c>.<g>"   a return ring per program: what it plays (its outputs), which
                                       Greedy mixes; made by the program's driver, sized for the outputs.
   Each is exactly as big as its channels need (1 024 channels each way at most), so a 32-bit program
   maps only its own few megabytes, and a bus nobody uses costs nothing.

   Audio is float, channel by channel, in rings indexed by bus frame (frame & (GR_BUS_RING - 1)).

   One timeline for every medium: the bus frame is the master clock's time times the bus's rate. Greedy
   publishes that line ("at counter value q the bus was at frame f, and advances r frames per counter
   tick", made consistent with a sequence counter), each driver times its program's callbacks on it, so
   a program runs on the bus's clock exactly: no drift, and a fixed rational conversion when its rate
   differs. Every slot says exactly when its sound is, in bus frames: which bus frame a callback is, how
   far behind it the program's inputs are, how far ahead its outputs; the coordination of latencies
   between media works from these numbers, and programs get them through getLatencies to compensate.

   Without Greedy running, a driver keeps its own line (the counter, at the program's rate) and gives
   silence, so a program can open a bus before Greedy starts. Settings live in
   HKCU\Software\Greedy\Buses\<n> too, so a driver knows its channels without Greedy. Only listing a bus
   among the system's ASIO drivers needs an administrator, once per change. */

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <emmintrin.h>

#define GR_BUS_MAX        1024                  /* the CLSID has room for 65 536 */
#define GR_BUS_CH_MAX     1024
#define GR_BUS_CLIENTS    64
#define GR_BUS_RING       16384u                /* frames per channel, a power of two */
#define GR_BUS_MAGIC      0x53554247u           /* "GBUS" */
#define GR_BUS_VERSION    4u                    /* 4: rings carry block peaks */
#define GR_BUS_APPS       32                    /* programs named in a bus's access list */
#define GR_BUS_BUF_MIN    16
#define GR_BUS_BUF_MAX    4096
#define GR_BUS_KEY        L"Software\\Greedy\\Buses"
#define GR_BUS_APP_KEY    L"Software\\Greedy"
#define GR_BUS_SHOW_MSG   L"Greedy.ShowBus"     /* registered window message: wParam = the bus */
#define GR_BUS_RING_BYTES ((size_t)GR_BUS_RING * sizeof(float))

/* {7A3C5E10-9B2D-4F61-8C4A-D1E2F3A40000} + the bus number in the last two bytes */
#define GR_BUS_CLSID_INIT(n) { 0x7A3C5E10, 0x9B2D, 0x4F61, { 0x8C, 0x4A, 0xD1, 0xE2, 0xF3, 0xA4, (BYTE)((n) >> 8), (BYTE)(n) } }

enum { GR_BUS_FMT_INT32, GR_BUS_FMT_FLOAT32, GR_BUS_FMT_INT24, GR_BUS_FMTS };
enum { GR_BUS_RATE_ANY, GR_BUS_RATE_BUS };        /* programs at any rate (converted), or only the bus's */
enum { GR_BUS_NAMES_NUMBERS, GR_BUS_NAMES_ROUTING };
/* How a bus takes part in the coordination of latencies between media. One timeline is always the
   reference (so everything can be measured and aligned), but taking part is a choice per medium:
   - COORDINATED: its margins are set by the coordinator, to line up with the other media;
   - FAST: as early as it can be, smallest margins, highest priority; left out of the compensation;
   - DELAYED: coordinated, then held back on purpose by delay_us. */
enum { GR_BUS_TIMING_COORDINATED, GR_BUS_TIMING_FAST, GR_BUS_TIMING_DELAYED, GR_BUS_TIMINGS };
enum { GR_BUS_PRIO_CRITICAL, GR_BUS_PRIO_HIGH, GR_BUS_PRIO_NORMAL, GR_BUS_PRIOS };   /* the program's audio thread */
/* Which programs may open a bus: all, all but those listed, or only those listed (by executable name).
   Every program still sees every bus in the system's list of ASIO drivers (one list for all); a program
   that may not use it is refused when it opens it, with the reason. */
enum { GR_BUS_ACCESS_ALL, GR_BUS_ACCESS_EXCEPT, GR_BUS_ACCESS_ONLY, GR_BUS_ACCESSES };

typedef struct GrBusConfig {
    uint32_t in_ch, out_ch;                     /* as programs see them: in = Greedy's send, out = what they play */
    uint32_t max_clients;                       /* 1 = exclusive to one program; up to GR_BUS_CLIENTS */
    uint32_t format;                            /* GR_BUS_FMT_* */
    uint32_t buffer;                            /* 0: the program chooses; else fixed, in frames */
    uint32_t rate_policy;                       /* GR_BUS_RATE_* */
    uint32_t names;                             /* GR_BUS_NAMES_* */
    uint32_t rate;                              /* the bus's rate */
    uint32_t timing;                            /* GR_BUS_TIMING_* */
    uint32_t delay_us;                          /* DELAYED: held back this long */
    uint32_t priority;                          /* GR_BUS_PRIO_* */
    uint32_t access;                            /* GR_BUS_ACCESS_* */
    uint32_t app_count;
    uint32_t pad_;
    wchar_t  name[32];
    wchar_t  apps[GR_BUS_APPS][48];             /* executable names, as "reaper.exe" */
} GrBusConfig;

typedef struct GrBusClient {
    volatile LONG    state;                     /* 0 free, 1 open, 2 running */
    volatile LONG    pid;
    volatile LONG    gen;                       /* its return section's generation */
    uint32_t         ret_ch;                    /* channels in it */
    wchar_t          exe[48];
    uint32_t         rate, buffer, format;
    volatile LONG    dropouts;
    volatile LONG64  ret_start, ret_write;      /* bus frames of its return ring holding its sound */
    volatile LONG64  cb_frame;                  /* the bus frame its last callback was due at */
    volatile LONG64  beat;                      /* counter value of its last callback */
    double           lat_in, lat_out;           /* bus frames: send frame f reaches its inputs at f + lat_in;
                                                   what it plays at a callback due at d is heard at d + lat_out */
    float            peak_in, peak_out;         /* the loudest samples lately (the driver raises, Greedy lowers) */
} GrBusClient;

typedef struct GrBusShared {
    uint32_t         magic, version;
    volatile LONG    ready;                     /* the creator set it up */
    volatile LONG    config_seq;                /* changes that need programs to reset (channels, format, buffer) */
    GrBusConfig      cfg;
    /* the clock line, written by Greedy: read clock_seq, the fields, clock_seq again (even and unchanged) */
    volatile LONG    clock_seq;
    uint32_t         pad0_;
    int64_t          clock_qpc;
    int64_t          clock_frame;
    double           clock_fpt;                 /* bus frames per counter tick */
    volatile LONG    app_pid;                   /* 0: Greedy isn't running */
    volatile LONG    send_gen;                  /* the send section's generation (0: none) */
    volatile LONG64  app_beat;                  /* counter value of Greedy's last pass; stale = gone */
    volatile LONG64  send_write;                /* bus frames written to the send ring */
    uint32_t         send_ch;                   /* channels in the send section */
    uint32_t         send_margin;               /* frames programs read the send behind now (Greedy's lateness) */
    uint32_t         ret_margin;                /* frames Greedy reads returns behind now */
    uint32_t         delay;                     /* frames more, both ways, on purpose (DELAYED); set by Greedy
                                                   from the bus's timing, like the margins */
    char             names_in[GR_BUS_CH_MAX][32];    /* UTF-8, for programs that show channel names */
    char             names_out[GR_BUS_CH_MAX][32];
    GrBusClient      clients[GR_BUS_CLIENTS];
} GrBusShared;

/* The same layout for 32- and 64-bit programs */
typedef char gr_bus_layout_a[(offsetof(GrBusShared, clock_qpc) % 8 == 0 && offsetof(GrBusShared, clients) % 8 == 0) ? 1 : -1];
typedef char gr_bus_layout_b[(sizeof(GrBusClient) % 8 == 0 && offsetof(GrBusClient, ret_start) % 8 == 0) ? 1 : -1];

#define GR_BUS_STALE_MS 500.0                   /* Greedy's beat older than this: Greedy is gone */

static inline void gr_bus_name(wchar_t* out, uint32_t bus, int kind, uint32_t a, uint32_t b) {
    if (kind == 0) wsprintfW(out, L"Local\\Greedy.Bus.%u", bus);
    else if (kind == 1) wsprintfW(out, L"Local\\Greedy.Bus.%u.S%u", bus, a);
    else wsprintfW(out, L"Local\\Greedy.Bus.%u.R%u.%u", bus, a, b);
}

/* A section anyone in the session may open (programs run elevated, or in an app container) */
static inline HANDLE gr_bus_section(const wchar_t* name, uint64_t size, bool create, bool* created) {
    if (!create) {
        if (created) *created = false;
        return OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    }
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, FALSE };
    typedef BOOL (WINAPI* SddlFn)(LPCWSTR, DWORD, PSECURITY_DESCRIPTOR*, PULONG);
    HMODULE adv = LoadLibraryW(L"advapi32.dll");
    SddlFn to_sd = adv ? (SddlFn)(void*)GetProcAddress(adv, "ConvertStringSecurityDescriptorToSecurityDescriptorW") : NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    /* everyone and app containers, full access; low integrity may write */
    if (to_sd && to_sd(L"D:(A;;GA;;;WD)(A;;GA;;;AC)S:(ML;;NW;;;LW)", 1, &sd, NULL)) sa.lpSecurityDescriptor = sd;
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : NULL, PAGE_READWRITE, (DWORD)(size >> 32), (DWORD)size, name);
    const DWORD err = GetLastError();
    if (sd) LocalFree(sd);
    if (adv) FreeLibrary(adv);
    if (created) *created = h && err != ERROR_ALREADY_EXISTS;
    return h;
}

/* The bus's own section, created if it isn't there. *created: this call made it and must fill it in,
   then set ready; otherwise this waits (briefly) for whoever made it to finish. */
static inline GrBusShared* gr_bus_open(uint32_t bus, HANDLE* mapping, bool* created) {
    wchar_t name[64];
    gr_bus_name(name, bus, 0, 0, 0);
    HANDLE h = gr_bus_section(name, sizeof(GrBusShared), true, created);
    if (!h) return NULL;
    GrBusShared* s = (GrBusShared*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(GrBusShared));
    if (!s) { CloseHandle(h); return NULL; }
    if (!*created) for (int i = 0; i < 500 && !s->ready; ++i) Sleep(2);
    *mapping = h;
    return s;
}

/* Rings are laid out in blocks of GR_BUS_BLOCK frames, each block holding every channel's run in turn:
   [block][channel][GR_BUS_BLOCK frames]. A pass over all channels at one moment is one sequential sweep
   (about 64 pages for 1 024 channels instead of one page per channel), which is what moving many
   channels a millisecond at a time needs. A run is contiguous up to the end of its block. */
#define GR_BUS_BLOCK 64u
static inline float* gr_blk(float* base, uint32_t frames, uint32_t channels, uint32_t ch, int64_t f) {
    const uint64_t b = ((uint64_t)f >> 6) & (frames / GR_BUS_BLOCK - 1u);
    return base + ((size_t)b * channels + ch) * GR_BUS_BLOCK + ((uint32_t)f & (GR_BUS_BLOCK - 1u));
}
static inline uint32_t gr_blk_left(int64_t f) { return GR_BUS_BLOCK - ((uint32_t)f & (GR_BUS_BLOCK - 1u)); }

/* A ring section: channels x GR_BUS_RING floats, then its block peaks: [block][channel], the loudest
   sample of each channel's run of each block, written by the ring's writer as it copies (the data is in
   its cache then). A reader takes a block's peak after the writer's frame counter (send_write,
   ret_write) says the block's frames are there: every frame below the counter is covered by the peak.
   So meters read one number per 64 frames instead of 64, and a mixer skips silent runs outright: with
   hundreds of channels, most of them are silent at any moment. A zero peak IS silence, whatever the run's
   samples hold: writers don't write silent runs, readers don't read them. */
#define GR_BUS_BLOCKS (GR_BUS_RING / GR_BUS_BLOCK)
static inline float* gr_bus_peaks(float* ring, uint32_t channels) { return ring + (size_t)channels * GR_BUS_RING; }
static inline float* gr_bus_peak_row(float* peaks, uint32_t channels, int64_t f) {
    return peaks + (size_t)(((uint64_t)f >> 6) & (GR_BUS_BLOCKS - 1u)) * channels;
}

/* An audio thread is never slowed to save power: Windows 11 runs background processes' threads "efficiently"
   (lower clocks, efficiency cores), and both Greedy and the programs on a bus are often in the background.
   (Windows 10 1709 and later; harmless where it isn't known.) */
static inline void gr_bus_thread_full_speed(void) {
    typedef struct { ULONG Version, ControlMask, StateMask; } Throttle;
    typedef BOOL (WINAPI* SetInfoFn)(HANDLE, int, LPVOID, DWORD);
    SetInfoFn set = (SetInfoFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadInformation");
    Throttle t = { 1, 1, 0 };                   /* version 1; execution speed: governed by us, not throttled */
    if (set) set(GetCurrentThread(), 3 /* ThreadPowerThrottling */, &t, sizeof t);
}

/* The transport's kernels (SSE2: both drivers and Greedy have it). Runs are at most a block long. */
static inline float gr_k_hmax(__m128 m) {
    m = _mm_max_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(1, 0, 3, 2)));
    m = _mm_max_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1)));
    return _mm_cvtss_f32(m);
}
/* The loudest sample of x */
static inline float gr_k_peak(const float* x, uint32_t n) {
    const __m128 abs = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
    __m128 m = _mm_setzero_ps();
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8)
        m = _mm_max_ps(m, _mm_max_ps(_mm_and_ps(_mm_loadu_ps(x + i), abs), _mm_and_ps(_mm_loadu_ps(x + i + 4), abs)));
    for (; i + 4 <= n; i += 4) m = _mm_max_ps(m, _mm_and_ps(_mm_loadu_ps(x + i), abs));
    float r = gr_k_hmax(m);
    for (; i < n; ++i) { const float a = x[i] < 0.0f ? -x[i] : x[i]; if (a > r) r = a; }
    return r;
}
/* dst = src, returning src's loudest sample: one pass */
static inline float gr_k_copy_peak(float* dst, const float* src, uint32_t n) {
    const __m128 abs = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
    __m128 m = _mm_setzero_ps();
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const __m128 a = _mm_loadu_ps(src + i), b = _mm_loadu_ps(src + i + 4);
        _mm_storeu_ps(dst + i, a); _mm_storeu_ps(dst + i + 4, b);
        m = _mm_max_ps(m, _mm_max_ps(_mm_and_ps(a, abs), _mm_and_ps(b, abs)));
    }
    for (; i + 4 <= n; i += 4) { const __m128 a = _mm_loadu_ps(src + i); _mm_storeu_ps(dst + i, a); m = _mm_max_ps(m, _mm_and_ps(a, abs)); }
    float r = gr_k_hmax(m);
    for (; i < n; ++i) { dst[i] = src[i]; const float a = src[i] < 0.0f ? -src[i] : src[i]; if (a > r) r = a; }
    return r;
}
/* dst += src */
static inline void gr_k_add(float* dst, const float* src, uint32_t n) {
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        _mm_storeu_ps(dst + i, _mm_add_ps(_mm_loadu_ps(dst + i), _mm_loadu_ps(src + i)));
        _mm_storeu_ps(dst + i + 4, _mm_add_ps(_mm_loadu_ps(dst + i + 4), _mm_loadu_ps(src + i + 4)));
    }
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(dst + i, _mm_add_ps(_mm_loadu_ps(dst + i), _mm_loadu_ps(src + i)));
    for (; i < n; ++i) dst[i] += src[i];
}
/* m[i] = max(m[i], x[i]): a block's peaks into meters */
static inline void gr_k_max_into(float* m, const float* x, uint32_t n) {
    uint32_t i = 0;
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(m + i, _mm_max_ps(_mm_loadu_ps(m + i), _mm_loadu_ps(x + i)));
    for (; i < n; ++i) if (x[i] > m[i]) m[i] = x[i];
}

/* A ring section: channels x GR_BUS_RING floats, and its block peaks */
static inline float* gr_bus_ring_map(const wchar_t* name, uint32_t channels, bool create, HANDLE* mapping) {
    const uint64_t size = (uint64_t)(channels ? channels : 1) * (GR_BUS_RING_BYTES + GR_BUS_BLOCKS * sizeof(float));
    bool made = false;
    HANDLE h = gr_bus_section(name, size, create, &made);
    if (!h) return NULL;
    float* p = (float*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, (SIZE_T)size);
    if (!p) { CloseHandle(h); return NULL; }
    *mapping = h;
    return p;
}

static inline void gr_bus_unmap(void* view, HANDLE mapping) {
    if (view) UnmapViewOfFile(view);
    if (mapping) CloseHandle(mapping);
}

/* The bus frame line, consistent */
static inline bool gr_bus_clock(const GrBusShared* s, int64_t* qpc, int64_t* frame, double* fpt) {
    for (int tries = 0; tries < 64; ++tries) {
        const LONG a = s->clock_seq;
        if (a & 1) { YieldProcessor(); continue; }
        MemoryBarrier();
        *qpc = s->clock_qpc; *frame = s->clock_frame; *fpt = s->clock_fpt;
        MemoryBarrier();
        if (s->clock_seq == a) return *fpt > 0.0;
    }
    return false;
}

/* Settings from the registry (the defaults if the bus has none) */
static inline void gr_bus_config_defaults(GrBusConfig* c, uint32_t bus) {
    memset(c, 0, sizeof *c);
    c->in_ch = 2; c->out_ch = 2;
    c->max_clients = GR_BUS_CLIENTS;
    c->format = GR_BUS_FMT_FLOAT32;
    c->rate_policy = GR_BUS_RATE_ANY;
    c->names = GR_BUS_NAMES_ROUTING;
    c->rate = 48000;
    wsprintfW(c->name, L"Greedy Bus %u", bus + 1);
}

static inline void gr_bus_config_sane(GrBusConfig* c) {
    if (c->in_ch < 1) c->in_ch = 1;
    if (c->in_ch > GR_BUS_CH_MAX) c->in_ch = GR_BUS_CH_MAX;
    if (c->out_ch < 1) c->out_ch = 1;
    if (c->out_ch > GR_BUS_CH_MAX) c->out_ch = GR_BUS_CH_MAX;
    if (c->max_clients < 1) c->max_clients = 1;
    if (c->max_clients > GR_BUS_CLIENTS) c->max_clients = GR_BUS_CLIENTS;
    if (c->format >= GR_BUS_FMTS) c->format = GR_BUS_FMT_FLOAT32;
    if (c->buffer && (c->buffer < GR_BUS_BUF_MIN || c->buffer > GR_BUS_BUF_MAX)) c->buffer = 0;
    if (c->rate < 8000 || c->rate > 768000) c->rate = 48000;
    if (c->rate_policy > GR_BUS_RATE_BUS) c->rate_policy = GR_BUS_RATE_ANY;
    if (c->names > GR_BUS_NAMES_ROUTING) c->names = GR_BUS_NAMES_ROUTING;
    if (c->timing >= GR_BUS_TIMINGS) c->timing = GR_BUS_TIMING_COORDINATED;
    if (c->delay_us > 10000000u) c->delay_us = 10000000u;
    if (c->priority >= GR_BUS_PRIOS) c->priority = GR_BUS_PRIO_CRITICAL;
    if (c->access >= GR_BUS_ACCESSES) c->access = GR_BUS_ACCESS_ALL;
    if (c->app_count > GR_BUS_APPS) c->app_count = GR_BUS_APPS;
    for (uint32_t i = 0; i < GR_BUS_APPS; ++i) c->apps[i][47] = 0;
    c->name[31] = 0;
}

static const wchar_t* const gr_bus_reg_names[] = { L"Inputs", L"Outputs", L"Programs", L"Format", L"Buffer", L"RatePolicy", L"Names", L"Rate", L"Timing", L"DelayUs", L"Priority", L"Access" };
#define GR_BUS_REG_FIELDS 12

static inline bool gr_bus_allows(const GrBusConfig* c, const wchar_t* exe) {
    if (c->access == GR_BUS_ACCESS_ALL) return true;
    bool listed = false;
    for (uint32_t i = 0; i < c->app_count && !listed; ++i) listed = lstrcmpiW(c->apps[i], exe) == 0;
    return c->access == GR_BUS_ACCESS_ONLY ? listed : !listed;
}

static inline bool gr_bus_config_load(GrBusConfig* c, uint32_t bus) {
    gr_bus_config_defaults(c, bus);
    wchar_t path[96];
    wsprintfW(path, GR_BUS_KEY L"\\%u", bus);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    uint32_t* const fields[GR_BUS_REG_FIELDS] = { &c->in_ch, &c->out_ch, &c->max_clients, &c->format, &c->buffer, &c->rate_policy, &c->names, &c->rate, &c->timing, &c->delay_us, &c->priority, &c->access };
    for (int i = 0; i < GR_BUS_REG_FIELDS; ++i) {
        DWORD v, n = sizeof v, type;
        if (RegQueryValueExW(k, gr_bus_reg_names[i], NULL, &type, (BYTE*)&v, &n) == ERROR_SUCCESS && type == REG_DWORD) *fields[i] = v;
    }
    wchar_t nm[33] = L"";
    DWORD n = sizeof nm - sizeof(wchar_t), type;
    if (RegQueryValueExW(k, L"Name", NULL, &type, (BYTE*)nm, &n) == ERROR_SUCCESS && type == REG_SZ && nm[0]) lstrcpynW(c->name, nm, 32);
    /* Apps: one name after another, each ended by a nul (REG_MULTI_SZ) */
    wchar_t list[GR_BUS_APPS * 48 + 2];
    n = sizeof list - 2 * sizeof(wchar_t);
    memset(list, 0, sizeof list);
    if (RegQueryValueExW(k, L"Apps", NULL, &type, (BYTE*)list, &n) == ERROR_SUCCESS && type == REG_MULTI_SZ)
        for (const wchar_t* s = list; *s && c->app_count < GR_BUS_APPS; s += lstrlenW(s) + 1) lstrcpynW(c->apps[c->app_count++], s, 48);
    RegCloseKey(k);
    gr_bus_config_sane(c);
    return true;
}

#endif
