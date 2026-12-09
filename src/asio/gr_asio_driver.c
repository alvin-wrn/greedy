/* GreedyAsio64.dll / GreedyAsio32.dll: every Greedy bus as an ASIO driver.

   One DLL serves every bus: each bus has its own CLSID (a fixed base with the bus number in its last two
   bytes), registered under its own name, so a program sees "Greedy Bus 1", "Greedy Bus 2"... as separate
   drivers. The driver is a thin client of the bus's shared memory (asio/gr_bus_shm.h): it times its
   program's callbacks on the bus's clock line, moves audio between the program's buffers and the bus's
   rings (converting the rate exactly when the program's differs), and says when its sound is.

   C99, no runtime beyond the system's. Built twice: x86-64 and x86 (thiscall methods). */

#include "asio/gr_asio_abi.h"
#include "asio/gr_bus_shm.h"
#include "asio/gr_resample.h"
#include <math.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <xmmintrin.h>

#define DRIVER_VERSION  1
#define PREF_BUFFER     256
#define HALF            (GR_BUS_RING / 2)       /* the most a cycle may move, in bus frames */

static HMODULE g_module;
static volatile LONG g_objects, g_locks;
static const GUID kBase = GR_BUS_CLSID_INIT(0);

static bool bus_of(REFCLSID id, uint32_t* bus) {
    if (memcmp(id, &kBase, offsetof(GUID, Data4) + 6)) return false;
    *bus = ((uint32_t)id->Data4[6] << 8) | id->Data4[7];
    return *bus < GR_BUS_MAX;
}

static int64_t qpc_now(void) { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
static double qpc_freq(void) { static double f; if (!f) { LARGE_INTEGER q; QueryPerformanceFrequency(&q); f = (double)q.QuadPart; } return f; }

/* ---- The driver object ---------------------------------------------------------------------------- */

typedef struct Chan { uint32_t ch; uint8_t* buf[2]; } Chan;

typedef struct Driver {
    IASIO          iasio;                   /* first: the object hosts hold */
    volatile LONG  refs;
    uint32_t       bus;
    char           err[124];
    /* the bus */
    HANDLE         map;
    GrBusShared*   sh;
    int            slot;
    GrBusConfig    cfg;
    LONG           config_seq;
    bool           reset_asked;
    HANDLE         send_map;
    float*         send;
    LONG           send_gen;
    uint32_t       send_ch;
    HANDLE         ret_map;
    float*         ret;
    uint32_t       ret_ch;
    int64_t        ret_blk;                 /* the last return block whose peaks were written */
    float*         stage_in;                /* n_in x stage_len: each channel's stretch, contiguous */
    float*         stage_out;
    uint32_t       stage_len;
    /* the program's side */
    uint32_t       rate;                    /* the program's */
    uint32_t       buf;                     /* frames per buffer */
    uint32_t       sample_bytes;
    bool           made, time_info;
    ASIOCallbacks* cb;
    Chan*          ins;
    Chan*          outs;
    uint32_t       n_in, n_out;
    uint8_t*       block;
    /* the engine */
    HANDLE         thread, timer, wake;
    volatile LONG  quit, running;
    GrRs           rs_in, rs_out;           /* bus -> program, program -> bus */
    uint16_t*      plan_mem;
    float*         scratch;                 /* HALF floats x 3 */
    volatile LONG  pos_seq;                 /* getSamplePosition's: samples and the time of the last cycle */
    int64_t        pos_samples, pos_ns;
} Driver;

static Driver* of(IASIO* p) { return (Driver*)p; }

static void set_err(Driver* d, const char* s) { lstrcpynA(d->err, s, (int)sizeof d->err); }

static bool pid_alive(LONG pid) {
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;          /* there, but not ours to look at */
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

static bool app_alive(const GrBusShared* s) {
    if (!s->app_pid || !s->ready) return false;
    return (double)(qpc_now() - s->app_beat) / qpc_freq() * 1000.0 < GR_BUS_STALE_MS;
}

/* ---- Rates, sizes, names -------------------------------------------------------------------------- */

static const uint32_t kRates[] = { 8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000,
                                   176400, 192000, 352800, 384000, 705600, 768000 };

static uint32_t bus_rate(const Driver* d) { return app_alive(d->sh) ? d->sh->cfg.rate : d->rate; }

static bool rate_ok(const Driver* d, double r) {
    const uint32_t ri = (uint32_t)(r + 0.5);
    if (fabs(r - ri) > 1e-6) return false;
    const bool app = app_alive(d->sh);
    if (app && d->cfg.rate_policy == GR_BUS_RATE_BUS) return ri == d->sh->cfg.rate;
    for (size_t i = 0; i < sizeof kRates / sizeof kRates[0]; ++i)
        if (kRates[i] == ri) {
            if (!app) return true;
            const double ratio = (double)d->sh->cfg.rate / ri;               /* bus frames per program frame */
            return ratio <= 8.0 && ratio >= 0.125;
        }
    return false;
}

static ASIOSampleType sample_type(const Driver* d) {
    return d->cfg.format == GR_BUS_FMT_INT32 ? ASIOSTInt32LSB : d->cfg.format == GR_BUS_FMT_INT24 ? ASIOSTInt24LSB : ASIOSTFloat32LSB;
}

static void channel_name(const Driver* d, bool input, long ch, char* out) {
    const char* routed = NULL;
    if (d->cfg.names == GR_BUS_NAMES_ROUTING && app_alive(d->sh)) {
        routed = input ? d->sh->names_in[ch] : d->sh->names_out[ch];
        if (!routed[0]) routed = NULL;
    }
    if (routed) lstrcpynA(out, routed, 32);
    else wsprintfA(out, "%s %ld", input ? "In" : "Out", ch + 1);
}

/* ---- Samples ------------------------------------------------------------------------------------- */

static void to_program(const Driver* d, const float* x, uint8_t* out, uint32_t n) {
    switch (d->cfg.format) {
        case GR_BUS_FMT_FLOAT32: memcpy(out, x, n * sizeof(float)); break;
        case GR_BUS_FMT_INT32: {
            /* rounded to nearest; the top clamps to the largest float below 2^31 (the bottom saturates by itself) */
            int32_t* o = (int32_t*)out;
            const __m128 scale = _mm_set1_ps(2147483648.0f), top = _mm_set1_ps(2147483520.0f);
            uint32_t i = 0;
            for (; i + 4 <= n; i += 4) _mm_storeu_si128((__m128i*)(o + i), _mm_cvtps_epi32(_mm_min_ps(_mm_mul_ps(_mm_loadu_ps(x + i), scale), top)));
            for (; i < n; ++i) o[i] = _mm_cvtss_si32(_mm_min_ss(_mm_mul_ss(_mm_set_ss(x[i]), scale), top));
            break;
        }
        case GR_BUS_FMT_INT24:
            for (uint32_t i = 0; i < n; ++i) {
                float v = x[i] * 8388608.0f;
                const int32_t s = v >= 8388607.0f ? 8388607 : v <= -8388608.0f ? -8388608 : (int32_t)v;
                out[3 * i] = (uint8_t)s; out[3 * i + 1] = (uint8_t)(s >> 8); out[3 * i + 2] = (uint8_t)(s >> 16);
            }
            break;
    }
}

static void from_program(const Driver* d, const uint8_t* in, float* x, uint32_t n) {
    switch (d->cfg.format) {
        case GR_BUS_FMT_FLOAT32: memcpy(x, in, n * sizeof(float)); break;
        case GR_BUS_FMT_INT32: {
            const int32_t* s = (const int32_t*)in;
            const __m128 scale = _mm_set1_ps(1.0f / 2147483648.0f);
            uint32_t i = 0;
            for (; i + 4 <= n; i += 4) _mm_storeu_ps(x + i, _mm_mul_ps(_mm_cvtepi32_ps(_mm_loadu_si128((const __m128i*)(s + i))), scale));
            for (; i < n; ++i) x[i] = (float)s[i] * (1.0f / 2147483648.0f);
            break;
        }
        case GR_BUS_FMT_INT24:
            for (uint32_t i = 0; i < n; ++i) {
                const int32_t s = (int32_t)((uint32_t)in[3 * i] << 8 | (uint32_t)in[3 * i + 1] << 16 | (uint32_t)in[3 * i + 2] << 24) >> 8;
                x[i] = (float)s * (1.0f / 8388608.0f);
            }
            break;
    }
}

/* ---- The engine ---------------------------------------------------------------------------------- */

typedef struct Line {
    bool     app;
    uint32_t bus_rate;
    int64_t  qpc0, frame0;
    double   fpt;
    LONG     send_gen;
} Line;

static void line_now(Driver* d, Line* l, const Line* own) {
    l->app = app_alive(d->sh);
    l->send_gen = 0;
    if (l->app && gr_bus_clock(d->sh, &l->qpc0, &l->frame0, &l->fpt)) {
        l->bus_rate = d->sh->cfg.rate;
        l->send_gen = d->sh->send_gen;
        return;
    }
    *l = *own;
    l->app = false;
}

static void map_send(Driver* d, LONG gen) {
    if (d->send_gen == gen && (d->send || !gen)) return;
    gr_bus_unmap(d->send, d->send_map);
    d->send = NULL; d->send_map = NULL; d->send_ch = 0;
    d->send_gen = gen;
    if (!gen) return;
    wchar_t name[80];
    gr_bus_name(name, d->bus, 1, (uint32_t)gen, 0);
    const uint32_t ch = d->sh->send_ch;
    d->send = gr_bus_ring_map(name, ch, false, &d->send_map);
    if (d->send) d->send_ch = ch;
}

static void publish_pos(Driver* d, int64_t samples, int64_t ns) {
    InterlockedIncrement(&d->pos_seq);
    MemoryBarrier();
    d->pos_samples = samples;
    d->pos_ns = ns;
    MemoryBarrier();
    InterlockedIncrement(&d->pos_seq);
}

static DWORD WINAPI engine(void* arg) {
    Driver* d = (Driver*)arg;
    /* The scheduler's audio class, if there is one */
    HANDLE av = NULL;
    HMODULE avrt = LoadLibraryW(L"avrt.dll");
    if (avrt) {
        typedef HANDLE (WINAPI* AvSetFn)(LPCWSTR, LPDWORD);
        AvSetFn set = (AvSetFn)(void*)GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW");
        DWORD task = 0;
        if (set) av = set(L"Pro Audio", &task);
    }
    if (av && avrt) {                        /* how much the bus asks for */
        typedef BOOL (WINAPI* AvPrioFn)(HANDLE, int);
        AvPrioFn prio = (AvPrioFn)(void*)GetProcAddress(avrt, "AvSetMmThreadPriority");
        const int level = d->cfg.priority == GR_BUS_PRIO_CRITICAL ? 2 : d->cfg.priority == GR_BUS_PRIO_HIGH ? 1 : 0;   /* AVRT_PRIORITY_* */
        if (prio) prio(av, level);
    }
    if (!av) SetThreadPriority(GetCurrentThread(), d->cfg.priority == GR_BUS_PRIO_NORMAL ? THREAD_PRIORITY_ABOVE_NORMAL :
                                                   d->cfg.priority == GR_BUS_PRIO_HIGH ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_TIME_CRITICAL);

    gr_bus_thread_full_speed();
    GrBusClient* me = &d->sh->clients[d->slot];
    const double f = qpc_freq();
    Line own = { false, d->rate, qpc_now(), 0, d->rate / f, 0 };
    Line cur = { 0 };
    uint32_t rs_bus = 0;
    int64_t base_num = 0, k = 0, in_cur = 0, ret_cur = 0, samples = 0;
    float* f1 = d->scratch + HALF;
    GrRsPlan pin = { 0, 0, 0, d->plan_mem, d->plan_mem + HALF };
    GrRsPlan pout = { 0, 0, 0, d->plan_mem + 2 * HALF, d->plan_mem + 3 * HALF };
    long idx = 0;
    bool sync = true;
    InterlockedExchange(&me->state, 2);

    while (!d->quit) {
        /* Which clock: the bus's while Greedy runs, the program's own otherwise; a change starts over */
        Line l;
        line_now(d, &l, &own);
        if (l.app != cur.app || l.bus_rate != cur.bus_rate || l.send_gen != cur.send_gen) sync = true;
        else if (l.app && !sync) {
            /* The line may be steered (the master clock follows a device by a few parts per million): frames
               keep counting, only their times move. A jump of more than a cycle is a new start. */
            const int64_t q = qpc_now();
            const double a = (double)cur.frame0 + (double)(q - cur.qpc0) * cur.fpt, b = (double)l.frame0 + (double)(q - l.qpc0) * l.fpt;
            if (fabs(a - b) > (double)d->buf * l.bus_rate / d->rate) sync = true;
            else { cur.qpc0 = l.qpc0; cur.frame0 = l.frame0; cur.fpt = l.fpt; }
        }
        if (sync) {
            cur = l;
            if (cur.bus_rate != rs_bus) {
                gr_rs_free(&d->rs_in); gr_rs_free(&d->rs_out);
                if (!gr_rs_init(&d->rs_in, cur.bus_rate, d->rate, d->n_in ? d->n_in : 1) ||
                    !gr_rs_init(&d->rs_out, d->rate, cur.bus_rate, d->n_out ? d->n_out : 1)) {
                    /* a ratio we can't convert (Greedy's rate changed under us): silence until a reset */
                    cur.app = false;
                    gr_rs_init(&d->rs_in, d->rate, d->rate, d->n_in ? d->n_in : 1);
                    gr_rs_init(&d->rs_out, d->rate, d->rate, d->n_out ? d->n_out : 1);
                    if (!d->reset_asked && d->cb && d->cb->asioMessage) { d->reset_asked = true; d->cb->asioMessage(kAsioResetRequest, 0, NULL, NULL); }
                }
                rs_bus = cur.bus_rate;
            } else { gr_rs_reset(&d->rs_in); gr_rs_reset(&d->rs_out); }
            if (cur.app) map_send(d, cur.send_gen);
            {   /* the stretches: the most one cycle moves either way at this ratio */
                const uint32_t need = (uint32_t)ceil((double)d->buf * (cur.bus_rate > d->rate ? (double)cur.bus_rate / d->rate : 1.0)) + 8u;
                if (need > d->stage_len) {
                    if (d->stage_in) _mm_free(d->stage_in);
                    if (d->stage_out) _mm_free(d->stage_out);
                    d->stage_in = (float*)_mm_malloc((size_t)(d->n_in ? d->n_in : 1) * need * sizeof(float), 64);
                    d->stage_out = (float*)_mm_malloc((size_t)(d->n_out ? d->n_out : 1) * need * sizeof(float), 64);
                    d->stage_len = d->stage_in && d->stage_out ? need : 0;
                }
                if (!d->stage_len) { InterlockedIncrement(&me->dropouts); Sleep(10); continue; }
            }
            /* Start a little ahead, on a whole frame of the line */
            const int64_t now_frame = cur.frame0 + (int64_t)((double)(qpc_now() - cur.qpc0) * cur.fpt);
            const int64_t d0 = now_frame + (int64_t)(cur.bus_rate / 1000u) + 1;
            base_num = d0 * (int64_t)d->rate;
            k = 0;
            const double p_bus = (double)d->buf * cur.bus_rate / d->rate;
            /* Margins and the deliberate delay come from Greedy, per the bus's timing (coordinated, fast,
               delayed); the driver applies them and says what came of it */
            const uint32_t send_margin = cur.app ? d->sh->send_margin + d->sh->delay : 0;
            const uint32_t ret_margin = cur.app ? d->sh->ret_margin + d->sh->delay : 0;
            in_cur = d0 - send_margin - (int64_t)ceil(p_bus);
            ret_cur = d0 + (int64_t)ceil(p_bus) + (cur.app ? d->sh->delay : 0);
            d->ret_blk = -1;
            me->ret_start = ret_cur;
            me->ret_write = ret_cur;
            /* When its sound is, in bus frames (the latency coordination works from these) */
            me->lat_in = p_bus + send_margin + gr_rs_delay_in(&d->rs_in);
            me->lat_out = p_bus + ret_margin + (double)gr_rs_delay_in(&d->rs_out) * cur.bus_rate / d->rate;
            sync = false;
        }
        /* Wait for this cycle's frame on the line */
        const int64_t due = (base_num + k * (int64_t)d->buf * cur.bus_rate) / d->rate;
        const int64_t due_q = cur.qpc0 + (int64_t)((double)(due - cur.frame0) / cur.fpt);
        int64_t now = qpc_now();
        if (due_q > now) {
            LARGE_INTEGER rel;
            rel.QuadPart = -(LONGLONG)((double)(due_q - now) / f * 1e7);
            if (rel.QuadPart < 0 && SetWaitableTimerEx(d->timer, &rel, 0, NULL, NULL, NULL, 0))
                WaitForSingleObject(d->timer, 1000);
            if (d->quit) break;
            now = qpc_now();
        }
        /* Late is not lost: the margins hold the sound, and a late cycle is followed by the next at once
           until the line is caught. Only a real stall starts over; losses are counted where they happen. */
        if ((double)(now - due_q) > 0.25 * f) {
            InterlockedIncrement(&me->dropouts);
            sync = true;
            continue;
        }

        /* Into the program: the send, converted to its rate */
        gr_rs_plan_out(&d->rs_in, d->buf, &pin);
        const bool have_send = cur.app && d->send && in_cur + (int64_t)pin.inputs <= d->sh->send_write &&
                               in_cur + (int64_t)GR_BUS_RING > d->sh->send_write;
        if (cur.app && d->send && !have_send && d->n_in) InterlockedIncrement(&me->dropouts);
        /* Gathered block by block (every channel's run of a block in turn: one sweep of the ring), into
           a contiguous stretch per channel, then converted to the program's rate and format */
        /* Float at the bus's rate: straight into the program's buffers, no stretch, no conversion */
        const bool direct = d->rs_in.bypass && d->cfg.format == GR_BUS_FMT_FLOAT32;
        if (have_send) {
            float* const peaks = gr_bus_peaks(d->send, d->send_ch);
            for (uint32_t done = 0; done < pin.inputs;) {
                const int64_t fr = in_cur + done;
                const uint32_t len = gr_blk_left(fr) < pin.inputs - done ? gr_blk_left(fr) : pin.inputs - done;
                const float* row = gr_bus_peak_row(peaks, d->send_ch, fr);
                for (uint32_t i = 0; i < d->n_in; ++i) {
                    const uint32_t ch = d->ins[i].ch;
                    float* dst = direct ? (float*)d->ins[i].buf[idx] + done : d->stage_in + (size_t)i * d->stage_len + done;
                    /* a silent run (zero peak) is written, not read */
                    if (ch < d->send_ch && row[ch] > 0.0f) memcpy(dst, gr_blk(d->send, GR_BUS_RING, d->send_ch, ch, fr), len * sizeof(float));
                    else memset(dst, 0, len * sizeof(float));
                }
                done += len;
            }
        }
        if (direct && !have_send) for (uint32_t i = 0; i < d->n_in; ++i) memset(d->ins[i].buf[idx], 0, d->buf * sizeof(float));
        if (!direct) for (uint32_t i = 0; i < d->n_in; ++i) {
            const Chan* c = &d->ins[i];
            float* src = d->stage_in + (size_t)i * d->stage_len;
            if (!have_send) memset(src, 0, pin.inputs * sizeof(float));
            const float* out = src;
            if (!d->rs_in.bypass) { gr_rs_run(&d->rs_in, i, &pin, src, f1); out = f1; }
            to_program(d, out, c->buf[idx], d->buf);
        }        gr_rs_commit(&d->rs_in, &pin);
        in_cur += pin.inputs;

        /* The program */
        const int64_t ns = (int64_t)((double)due_q / f * 1e9);
        publish_pos(d, samples, ns);
        me->cb_frame = due;
        me->beat = now;
        if (d->time_info && d->cb->bufferSwitchTimeInfo) {
            ASIOTime t;
            memset(&t, 0, sizeof t);
            t.timeInfo.speed = 1.0;
            t.timeInfo.systemTime.hi = (unsigned long)((uint64_t)ns >> 32);
            t.timeInfo.systemTime.lo = (unsigned long)((uint64_t)ns & 0xffffffffu);
            t.timeInfo.samplePosition.hi = (unsigned long)((uint64_t)samples >> 32);
            t.timeInfo.samplePosition.lo = (unsigned long)((uint64_t)samples & 0xffffffffu);
            t.timeInfo.sampleRate = d->rate;
            t.timeInfo.flags = kSystemTimeValid | kSamplePositionValid | kSampleRateValid | kSpeedValid;
            d->cb->bufferSwitchTimeInfo(&t, idx, ASIOTrue);
        } else d->cb->bufferSwitch(idx, ASIOTrue);

        /* Out of the program: what it played, converted to the bus's rate, into its return ring */
        gr_rs_plan_in(&d->rs_out, d->buf, HALF, &pout);
        const bool direct_out = d->rs_out.bypass && d->cfg.format == GR_BUS_FMT_FLOAT32;
        if (!direct_out) for (uint32_t i = 0; i < d->n_out; ++i) {
            const Chan* c = &d->outs[i];
            /* (meters are Greedy's: it reads these rings anyway) */
            float* dst = d->stage_out + (size_t)i * d->stage_len;
            if (d->rs_out.bypass) {
                if (d->cfg.format == GR_BUS_FMT_FLOAT32) memcpy(dst, c->buf[idx], d->buf * sizeof(float));
                else from_program(d, c->buf[idx], dst, d->buf);
            } else {
                const float* res = (const float*)c->buf[idx];
                if (d->cfg.format != GR_BUS_FMT_FLOAT32) { from_program(d, c->buf[idx], f1, d->buf); res = f1; }
                gr_rs_run(&d->rs_out, i, &pout, res, dst);
            }
        }
        if (d->ret) {                                 /* spread block by block into its return ring, with its peaks */
            float* const peaks = gr_bus_peaks(d->ret, d->ret_ch);
            for (uint32_t done = 0; done < pout.outputs;) {
                const int64_t fr = ret_cur + done;
                const uint32_t len = gr_blk_left(fr) < pout.outputs - done ? gr_blk_left(fr) : pout.outputs - done;
                float* row = gr_bus_peak_row(peaks, d->ret_ch, fr);
                const bool first = (fr >> 6) != d->ret_blk;  /* a block's first run sets its peaks, later ones raise them */
                d->ret_blk = fr >> 6;
                for (uint32_t i = 0; i < d->n_out; ++i) {
                    const uint32_t ch = d->outs[i].ch;
                    if (ch >= d->ret_ch) continue;
                    const float* src = direct_out ? (const float*)d->outs[i].buf[idx] + done : d->stage_out + (size_t)i * d->stage_len + done;
                    /* silence isn't written: its zero peak says it (the program's buffer is in cache, the ring isn't) */
                    const float pk = gr_k_peak(src, len);
                    if (pk > 0.0f) memcpy(gr_blk(d->ret, GR_BUS_RING, d->ret_ch, ch, fr), src, len * sizeof(float));
                    row[ch] = first || pk > row[ch] ? pk : row[ch];
                }
                done += len;
            }
        }        gr_rs_commit(&d->rs_out, &pout);
        if (cur.app && d->n_out) {
            /* Greedy already took those frames: what it played came too late to be heard */
            const int64_t reading = cur.frame0 + (int64_t)((double)(qpc_now() - cur.qpc0) * cur.fpt) -
                                    (int64_t)d->sh->ret_margin - (int64_t)d->sh->delay;
            if (ret_cur < reading) InterlockedIncrement(&me->dropouts);
        }
        ret_cur += pout.outputs;
        MemoryBarrier();
        me->ret_write = ret_cur;

        /* Settings changed in a way the program must reopen for: ask it, once */
        if (d->sh->config_seq != d->config_seq && !d->reset_asked && d->cb->asioMessage) {
            d->reset_asked = true;
            if (d->cb->asioMessage(kAsioSelectorSupported, kAsioResetRequest, NULL, NULL))
                d->cb->asioMessage(kAsioResetRequest, 0, NULL, NULL);
        }
        idx ^= 1;
        samples += d->buf;
        k++;
    }
    InterlockedExchange(&me->state, 1);
    if (av && avrt) {
        typedef BOOL (WINAPI* AvRevertFn)(HANDLE);
        AvRevertFn rev = (AvRevertFn)(void*)GetProcAddress(avrt, "AvRevertMmThreadCharacteristics");
        if (rev) rev(av);
    }
    if (avrt) FreeLibrary(avrt);
    return 0;
}

/* ---- IASIO --------------------------------------------------------------------------------------- */

static void stop_engine(Driver* d) {
    if (!d->thread) return;
    InterlockedExchange(&d->quit, 1);
    if (d->timer) { LARGE_INTEGER z = { .QuadPart = -1 }; SetWaitableTimer(d->timer, &z, 0, NULL, NULL, FALSE); }
    WaitForSingleObject(d->thread, 5000);
    CloseHandle(d->thread);
    d->thread = NULL;
    d->running = 0;
}

static void free_buffers(Driver* d) {
    stop_engine(d);
    free(d->block); d->block = NULL;
    free(d->ins); d->ins = NULL;
    free(d->outs); d->outs = NULL;
    free(d->plan_mem); d->plan_mem = NULL;
    if (d->scratch) _mm_free(d->scratch);
    d->scratch = NULL;
    if (d->stage_in) _mm_free(d->stage_in);
    if (d->stage_out) _mm_free(d->stage_out);
    d->stage_in = d->stage_out = NULL;
    d->stage_len = 0;
    gr_rs_free(&d->rs_in); gr_rs_free(&d->rs_out);
    gr_bus_unmap(d->ret, d->ret_map); d->ret = NULL; d->ret_map = NULL;
    gr_bus_unmap(d->send, d->send_map); d->send = NULL; d->send_map = NULL; d->send_gen = 0;
    d->n_in = d->n_out = 0;
    d->made = false;
    d->cb = NULL;
}

static void destroy(Driver* d) {
    free_buffers(d);
    if (d->sh && d->slot >= 0) {
        GrBusClient* c = &d->sh->clients[d->slot];
        c->pid = 0;
        InterlockedExchange(&c->state, 0);
    }
    gr_bus_unmap(d->sh, d->map);
    if (d->timer) CloseHandle(d->timer);
    free(d);
    InterlockedDecrement(&g_objects);
}

static HRESULT STDMETHODCALLTYPE qi(IASIO* p, REFIID riid, void** out) {
    uint32_t bus;
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || (bus_of(riid, &bus) && bus == of(p)->bus)) {
        *out = p;
        InterlockedIncrement(&of(p)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE add_ref(IASIO* p) { return (ULONG)InterlockedIncrement(&of(p)->refs); }
static ULONG STDMETHODCALLTYPE release(IASIO* p) {
    const LONG r = InterlockedDecrement(&of(p)->refs);
    if (r == 0) destroy(of(p));
    return (ULONG)r;
}

static ASIOBool ASIO_CALL a_init(IASIO* p, void* sys) {
    (void)sys;
    Driver* d = of(p);
    if (d->sh) return ASIOTrue;
    bool created = false;
    d->sh = gr_bus_open(d->bus, &d->map, &created);
    if (!d->sh) { set_err(d, "Greedy: the bus's shared memory could not be opened"); return ASIOFalse; }
    if (created || !d->sh->ready || d->sh->magic != GR_BUS_MAGIC) {
        /* First here, before Greedy: the settings from the registry */
        if (created) {
            d->sh->magic = GR_BUS_MAGIC;
            d->sh->version = GR_BUS_VERSION;
            gr_bus_config_load(&d->sh->cfg, d->bus);
            InterlockedExchange(&d->sh->ready, 1);
        } else if (d->sh->magic != GR_BUS_MAGIC || d->sh->version != GR_BUS_VERSION) {
            set_err(d, "Greedy: this bus belongs to another version of Greedy");
            return ASIOFalse;
        }
    }
    if (app_alive(d->sh)) d->cfg = d->sh->cfg;
    else gr_bus_config_load(&d->cfg, d->bus);
    d->config_seq = d->sh->config_seq;
    /* May this program use it? */
    {
        wchar_t path[MAX_PATH] = L"";
        GetModuleFileNameW(NULL, path, MAX_PATH);
        const wchar_t* exe = wcsrchr(path, L'\\');
        exe = exe ? exe + 1 : path;
        if (!gr_bus_allows(&d->cfg, exe)) {
            char m[124], e8[64];
            WideCharToMultiByte(CP_UTF8, 0, exe, -1, e8, (int)sizeof e8, NULL, NULL);
            wsprintfA(m, "Greedy: %s may not use this bus (its access is set in Greedy)", e8);
            set_err(d, m);
            return ASIOFalse;
        }
    }
    /* A slot, if the bus takes another program */
    int active = 0;
    char who[64] = "";
    for (int c = 0; c < GR_BUS_CLIENTS; ++c) {
        GrBusClient* s = &d->sh->clients[c];
        if (s->state && pid_alive(s->pid)) { active++; WideCharToMultiByte(CP_UTF8, 0, s->exe, -1, who, (int)sizeof who, NULL, NULL); }
    }
    if (active >= (int)d->cfg.max_clients) {
        char m[124];
        if (d->cfg.max_clients == 1) wsprintfA(m, "Greedy: this bus is used only by one program at a time, now %s", who);
        else wsprintfA(m, "Greedy: this bus already has its %u programs", d->cfg.max_clients);
        set_err(d, m);
        return ASIOFalse;
    }
    for (int c = 0; c < GR_BUS_CLIENTS && d->slot < 0; ++c) {
        GrBusClient* s = &d->sh->clients[c];
        const LONG st = s->state;
        if ((st == 0 || !pid_alive(s->pid)) && InterlockedCompareExchange(&s->state, 1, st) == st) {
            d->slot = c;
            s->pid = (LONG)GetCurrentProcessId();
            InterlockedIncrement(&s->gen);
            s->dropouts = 0;
            s->peak_in = s->peak_out = 0.0f;
            wchar_t path[MAX_PATH] = L"";
            GetModuleFileNameW(NULL, path, MAX_PATH);
            const wchar_t* name = wcsrchr(path, L'\\');
            lstrcpynW(s->exe, name ? name + 1 : path, 48);
        }
    }
    if (d->slot < 0) { set_err(d, "Greedy: no free place on this bus"); return ASIOFalse; }
    d->rate = app_alive(d->sh) ? d->sh->cfg.rate : d->cfg.rate;
    d->timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!d->timer) d->timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    return ASIOTrue;
}

static void ASIO_CALL a_name(IASIO* p, char* name) {
    char n[64];
    WideCharToMultiByte(CP_UTF8, 0, of(p)->cfg.name[0] ? of(p)->cfg.name : L"Greedy Bus", -1, n, (int)sizeof n, NULL, NULL);
    lstrcpynA(name, n, 32);
}
static long ASIO_CALL a_version(IASIO* p) { (void)p; return DRIVER_VERSION; }
static void ASIO_CALL a_error(IASIO* p, char* text) { lstrcpynA(text, of(p)->err[0] ? of(p)->err : "No error", 124); }

static ASIOError ASIO_CALL a_start(IASIO* p) {
    Driver* d = of(p);
    if (!d->made) return ASE_InvalidMode;
    if (d->thread) return ASE_OK;
    d->quit = 0;
    d->thread = CreateThread(NULL, 256 * 1024, engine, d, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!d->thread) return ASE_HWMalfunction;
    {   /* named, for profilers and the program's own diagnostics (Windows 10 1607 and later) */
        typedef HRESULT (WINAPI* DescFn)(HANDLE, PCWSTR);
        DescFn desc = (DescFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription");
        if (desc) desc(d->thread, L"Greedy bus engine");
    }
    d->running = 1;
    return ASE_OK;
}
static ASIOError ASIO_CALL a_stop(IASIO* p) { stop_engine(of(p)); return ASE_OK; }

static ASIOError ASIO_CALL a_channels(IASIO* p, long* in, long* out) {
    Driver* d = of(p);
    if (!d->sh) return ASE_NotPresent;
    if (in) *in = (long)d->cfg.in_ch;
    if (out) *out = (long)d->cfg.out_ch;
    return ASE_OK;
}

static ASIOError ASIO_CALL a_latencies(IASIO* p, long* in, long* out) {
    Driver* d = of(p);
    if (!d->sh) return ASE_NotPresent;
    const double br = bus_rate(d), cr = d->rate;
    const double buf = d->buf ? d->buf : PREF_BUFFER;
    const double p_bus = buf * br / cr;
    const bool app = app_alive(d->sh);
    const double lin = p_bus + (app ? d->sh->send_margin + d->sh->delay : 0) + (d->made ? gr_rs_delay_in(&d->rs_in) : 0);
    const double lout = p_bus + (app ? d->sh->ret_margin + d->sh->delay : 0) + (d->made ? (double)gr_rs_delay_in(&d->rs_out) * br / cr : 0);
    if (in) *in = (long)(lin * cr / br + 0.5);
    if (out) *out = (long)(lout * cr / br + 0.5);
    return ASE_OK;
}

static ASIOError ASIO_CALL a_bufsize(IASIO* p, long* mn, long* mx, long* pref, long* gran) {
    Driver* d = of(p);
    if (d->cfg.buffer) { *mn = *mx = *pref = (long)d->cfg.buffer; *gran = 0; return ASE_OK; }
    *mn = GR_BUS_BUF_MIN; *mx = GR_BUS_BUF_MAX; *pref = PREF_BUFFER; *gran = -1;   /* powers of two; any size is taken */
    return ASE_OK;
}

static ASIOError ASIO_CALL a_can_rate(IASIO* p, ASIOSampleRate r) { return rate_ok(of(p), r) ? ASE_OK : ASE_NoClock; }
static ASIOError ASIO_CALL a_get_rate(IASIO* p, ASIOSampleRate* r) { if (!r) return ASE_InvalidParameter; *r = of(p)->rate; return ASE_OK; }
static ASIOError ASIO_CALL a_set_rate(IASIO* p, ASIOSampleRate r) {
    Driver* d = of(p);
    if (r == 0.0) return ASE_OK;                          /* "external clock": the bus is the clock anyway */
    if (!rate_ok(d, r)) return ASE_NoClock;
    const uint32_t ri = (uint32_t)(r + 0.5);
    if (ri == d->rate) return ASE_OK;
    const bool was = d->thread != NULL;
    stop_engine(d);
    d->rate = ri;
    if (d->made) {
        gr_rs_free(&d->rs_in); gr_rs_free(&d->rs_out);   /* made again on the engine's first pass */
        memset(&d->rs_in, 0, sizeof d->rs_in); memset(&d->rs_out, 0, sizeof d->rs_out);
        if (d->slot >= 0) d->sh->clients[d->slot].rate = ri;
    }
    if (was) a_start(p);
    if (d->cb && d->cb->sampleRateDidChange) d->cb->sampleRateDidChange(r);
    return ASE_OK;
}

static ASIOError ASIO_CALL a_clocks(IASIO* p, ASIOClockSource* c, long* n) {
    (void)p;
    if (!c || !n || *n < 1) return ASE_InvalidParameter;
    memset(c, 0, sizeof *c);
    c->index = 0; c->associatedChannel = -1; c->associatedGroup = -1; c->isCurrentSource = ASIOTrue;
    lstrcpynA(c->name, "Greedy bus clock", 32);
    *n = 1;
    return ASE_OK;
}
static ASIOError ASIO_CALL a_set_clock(IASIO* p, long ref) { (void)p; return ref == 0 ? ASE_OK : ASE_InvalidParameter; }

static ASIOError ASIO_CALL a_position(IASIO* p, ASIOSamples* pos, ASIOTimeStamp* stamp) {
    Driver* d = of(p);
    if (!d->thread) return ASE_SPNotAdvancing;
    int64_t s, ns;
    for (;;) {
        const LONG a = d->pos_seq;
        if (a & 1) { YieldProcessor(); continue; }
        MemoryBarrier();
        s = d->pos_samples; ns = d->pos_ns;
        MemoryBarrier();
        if (d->pos_seq == a) break;
    }
    if (pos) { pos->hi = (unsigned long)((uint64_t)s >> 32); pos->lo = (unsigned long)((uint64_t)s & 0xffffffffu); }
    if (stamp) { stamp->hi = (unsigned long)((uint64_t)ns >> 32); stamp->lo = (unsigned long)((uint64_t)ns & 0xffffffffu); }
    return ASE_OK;
}

static ASIOError ASIO_CALL a_chinfo(IASIO* p, ASIOChannelInfo* info) {
    Driver* d = of(p);
    if (!info || !d->sh) return ASE_InvalidParameter;
    const long n = (long)(info->isInput ? d->cfg.in_ch : d->cfg.out_ch);
    if (info->channel < 0 || info->channel >= n) return ASE_InvalidParameter;
    info->isActive = ASIOFalse;
    const Chan* list = info->isInput ? d->ins : d->outs;
    const uint32_t cnt = info->isInput ? d->n_in : d->n_out;
    for (uint32_t i = 0; i < cnt; ++i) if (list[i].ch == (uint32_t)info->channel) info->isActive = ASIOTrue;
    info->channelGroup = 0;
    info->type = sample_type(d);
    channel_name(d, info->isInput != 0, info->channel, info->name);
    return ASE_OK;
}

static ASIOError ASIO_CALL a_create(IASIO* p, ASIOBufferInfo* infos, long count, long size, ASIOCallbacks* cb) {
    Driver* d = of(p);
    if (!d->sh || !infos || count <= 0 || !cb || !cb->bufferSwitch) return ASE_InvalidParameter;
    if (d->made) free_buffers(d);
    if (size < GR_BUS_BUF_MIN || size > GR_BUS_BUF_MAX || (d->cfg.buffer && (uint32_t)size != d->cfg.buffer)) {
        set_err(d, "Greedy: that buffer size isn't offered on this bus");
        return ASE_InvalidMode;
    }
    const uint32_t br = bus_rate(d);
    const uint32_t margin = app_alive(d->sh) ? d->sh->send_margin + d->sh->delay : 0;
    if ((double)size * br / d->rate + margin + 2.0 * GR_RS_TAPS * 8 + 64 > HALF) {
        set_err(d, "Greedy: that buffer is too long at this sample rate");
        return ASE_InvalidMode;
    }
    long n_in = 0, n_out = 0;
    for (long i = 0; i < count; ++i) {
        const long n = (long)(infos[i].isInput ? d->cfg.in_ch : d->cfg.out_ch);
        if (infos[i].channelNum < 0 || infos[i].channelNum >= n) return ASE_InvalidParameter;
        if (infos[i].isInput) n_in++; else n_out++;
    }
    d->sample_bytes = d->cfg.format == GR_BUS_FMT_INT24 ? 3u : 4u;
    const size_t half = ((size_t)size * d->sample_bytes + 15u) & ~(size_t)15u;
    d->block = (uint8_t*)calloc((size_t)count * 2u, half);
    d->ins = (Chan*)calloc((size_t)(n_in ? n_in : 1), sizeof(Chan));
    d->outs = (Chan*)calloc((size_t)(n_out ? n_out : 1), sizeof(Chan));
    d->plan_mem = (uint16_t*)malloc((size_t)4 * HALF * sizeof(uint16_t));
    d->scratch = (float*)_mm_malloc((size_t)3 * HALF * sizeof(float), 16);
    if (!d->block || !d->ins || !d->outs || !d->plan_mem || !d->scratch) { free_buffers(d); return ASE_NoMemory; }
    for (long i = 0; i < count; ++i) {
        Chan* c = infos[i].isInput ? &d->ins[d->n_in++] : &d->outs[d->n_out++];
        c->ch = (uint32_t)infos[i].channelNum;
        c->buf[0] = d->block + (size_t)i * 2u * half;
        c->buf[1] = c->buf[0] + half;
        infos[i].buffers[0] = c->buf[0];
        infos[i].buffers[1] = c->buf[1];
    }
    /* Its return ring: what it plays, for Greedy to mix */
    GrBusClient* me = &d->sh->clients[d->slot];
    InterlockedIncrement(&me->gen);
    wchar_t name[80];
    gr_bus_name(name, d->bus, 2, (uint32_t)d->slot, (uint32_t)me->gen);
    d->ret = gr_bus_ring_map(name, d->cfg.out_ch, true, &d->ret_map);
    d->ret_ch = d->ret ? d->cfg.out_ch : 0;
    me->ret_ch = d->ret_ch;
    d->buf = (uint32_t)size;
    d->cb = cb;
    d->time_info = cb->asioMessage && cb->asioMessage(kAsioSelectorSupported, kAsioSupportsTimeInfo, NULL, NULL) &&
                   cb->asioMessage(kAsioSupportsTimeInfo, 0, NULL, NULL) == 1;
    if (cb->asioMessage && cb->asioMessage(kAsioSelectorSupported, kAsioEngineVersion, NULL, NULL)) cb->asioMessage(kAsioEngineVersion, 0, NULL, NULL);
    me->rate = d->rate;
    me->buffer = d->buf;
    me->format = d->cfg.format;
    d->made = true;
    d->reset_asked = false;
    d->config_seq = d->sh->config_seq;
    return ASE_OK;
}

static ASIOError ASIO_CALL a_dispose(IASIO* p) {
    Driver* d = of(p);
    if (!d->made) return ASE_InvalidMode;
    free_buffers(d);
    return ASE_OK;
}

/* The control panel is Greedy itself, on this bus */
static ASIOError ASIO_CALL a_panel(IASIO* p) {
    Driver* d = of(p);
    HWND w = FindWindowW(L"GreedyMain", NULL);
    if (w) {
        const UINT msg = RegisterWindowMessageW(GR_BUS_SHOW_MSG);
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(w, msg, d->bus, 0);
        return ASE_OK;
    }
    wchar_t exe[MAX_PATH] = L"";
    DWORD n = sizeof exe - sizeof(wchar_t), type;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GR_BUS_APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"ExePath", NULL, &type, (BYTE*)exe, &n) != ERROR_SUCCESS || type != REG_SZ) exe[0] = 0;
        RegCloseKey(k);
    }
    if (!exe[0]) { set_err(d, "Greedy: Greedy's location isn't known yet; start Greedy once"); return ASE_NotPresent; }
    wchar_t args[32];
    wsprintfW(args, L"--show-bus %u", d->bus);
    return (INT_PTR)ShellExecuteW(NULL, L"open", exe, args, NULL, SW_SHOWNORMAL) > 32 ? ASE_OK : ASE_NotPresent;
}

static ASIOError ASIO_CALL a_future(IASIO* p, long selector, void* opt) {
    (void)p; (void)opt;
    enum { kAsioCanTimeInfo = 10 };
    return selector == kAsioCanTimeInfo ? ASE_SUCCESS : ASE_InvalidParameter;
}
static ASIOError ASIO_CALL a_output_ready(IASIO* p) { (void)p; return ASE_NotPresent; }

static const IASIOVtbl kVtbl = {
    qi, add_ref, release, a_init, a_name, a_version, a_error, a_start, a_stop, a_channels, a_latencies,
    a_bufsize, a_can_rate, a_get_rate, a_set_rate, a_clocks, a_set_clock, a_position, a_chinfo,
    a_create, a_dispose, a_panel, a_future, a_output_ready
};

/* ---- COM ------------------------------------------------------------------------------------------ */

typedef struct Factory { IClassFactory cf; volatile LONG refs; uint32_t bus; } Factory;

static HRESULT STDMETHODCALLTYPE f_qi(IClassFactory* p, REFIID riid, void** out) {
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) {
        *out = p;
        InterlockedIncrement(&((Factory*)p)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE f_add(IClassFactory* p) { return (ULONG)InterlockedIncrement(&((Factory*)p)->refs); }
static ULONG STDMETHODCALLTYPE f_release(IClassFactory* p) {
    const LONG r = InterlockedDecrement(&((Factory*)p)->refs);
    if (r == 0) { free(p); InterlockedDecrement(&g_objects); }
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE f_create(IClassFactory* p, IUnknown* outer, REFIID riid, void** out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    Driver* d = (Driver*)calloc(1, sizeof *d);
    if (!d) return E_OUTOFMEMORY;
    d->iasio.lpVtbl = &kVtbl;
    d->refs = 1;
    d->bus = ((Factory*)p)->bus;
    d->slot = -1;
    InterlockedIncrement(&g_objects);
    const HRESULT hr = qi(&d->iasio, riid, out);
    release(&d->iasio);
    return hr;
}
static HRESULT STDMETHODCALLTYPE f_lock(IClassFactory* p, BOOL lock) {
    (void)p;
    if (lock) InterlockedIncrement(&g_locks); else InterlockedDecrement(&g_locks);
    return S_OK;
}
static IClassFactoryVtbl kFactoryVtbl = { f_qi, f_add, f_release, f_create, f_lock };

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** out) {
    uint32_t bus;
    if (!out) return E_POINTER;
    *out = NULL;
    if (!bus_of(clsid, &bus)) return CLASS_E_CLASSNOTAVAILABLE;
    Factory* f = (Factory*)calloc(1, sizeof *f);
    if (!f) return E_OUTOFMEMORY;
    f->cf.lpVtbl = &kFactoryVtbl;
    f->refs = 1;
    f->bus = bus;
    InterlockedIncrement(&g_objects);
    const HRESULT hr = f_qi(&f->cf, riid, out);
    f_release(&f->cf);
    return hr;
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void) { return g_objects == 0 && g_locks == 0 ? S_OK : S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) { g_module = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
