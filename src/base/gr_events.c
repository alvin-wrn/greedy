#include "base/gr_events.h"
#include "base/gr_mpmc.h"
#include "base/gr_vec.h"
#include "base/gr_clock.h"
#include <string.h>

typedef struct Sub { uint32_t topic; GrEventFn fn; void* ctx; int id; } Sub;

static GrMpmc        g_q;
static HWND          g_hwnd;
static UINT          g_msg;
static volatile LONG g_signalled;        /* a message is on its way: don't post another */
static volatile LONG g_seq;
static volatile LONG64 g_posted, g_dropped;
static GR_VEC(Sub)   g_subs;             /* touched only on the window's thread */
static int           g_next_id = 1;
static volatile LONG g_topics = GR_EV_TOPICS;

bool gr_events_start(HWND hwnd, UINT msg) {
    g_hwnd = hwnd;
    g_msg = msg;
    /* 64k events in flight: a burst far bigger than a frame's worth of anything */
    return g_q.slots || gr_mpmc_init(&g_q, 65536, sizeof(GrEvent));
}

void gr_events_stop(void) {
    g_hwnd = NULL;
    gr_mpmc_free(&g_q);
    gr_vec_free(&g_subs);
}

uint32_t gr_event_topic(const char* name) { (void)name; return (uint32_t)InterlockedIncrement(&g_topics) - 1u; }

int gr_event_subscribe(uint32_t topic, GrEventFn fn, void* ctx) {
    const Sub s = { topic, fn, ctx, g_next_id++ };
    return gr_vec_push(&g_subs, s) ? s.id : 0;
}

void gr_event_unsubscribe(int id) {
    for (size_t i = 0; i < g_subs.count; ++i)
        if (g_subs.items[i].id == id) { g_subs.items[i].fn = NULL; return; }   /* removed after dispatch */
}

/* One message on its way at a time. A full queue refuses it: then none is on its way, and the next
   post (or the window's watchdog, gr_events_pending) tries again; never a flag left set with nothing sent. */
static void signal(void) {
    if (g_hwnd && !InterlockedExchange(&g_signalled, 1) && !PostMessageW(g_hwnd, g_msg, 0, 0)) InterlockedExchange(&g_signalled, 0);
}

bool gr_events_pending(void) { return g_q.slots && g_q.tail != g_q.head; }

bool gr_event_post(uint32_t topic, uint64_t a, uint64_t b, void* ptr) {
    GrEvent e = { topic, (uint32_t)InterlockedIncrement(&g_seq), gr_now(), a, b, ptr };
    if (!gr_mpmc_push(&g_q, &e)) { InterlockedIncrement64(&g_dropped); return false; }
    InterlockedIncrement64(&g_posted);
    signal();
    return true;
}

bool gr_event_post_retry(uint32_t topic, uint64_t a, uint64_t b, void* ptr, unsigned max_ms) {
    const ULONGLONG until = GetTickCount64() + max_ms;
    for (;;) {
        GrEvent e = { topic, (uint32_t)InterlockedIncrement(&g_seq), gr_now(), a, b, ptr };
        if (gr_mpmc_push(&g_q, &e)) {
            InterlockedIncrement64(&g_posted);
            signal();
            return true;
        }
        if (!g_hwnd || GetTickCount64() >= until) { InterlockedIncrement64(&g_dropped); return false; }
        Sleep(2);                                /* the window's thread is emptying it */
    }
}

/* A slice at a time: events posted while dispatching (a handler posting again, a thread posting fast)
   wait for the next message, so input and drawing always get their turn */
#define DISPATCH_MAX     4096
#define DISPATCH_MS      4.0

static int g_depth;                             /* a handler running a modal loop dispatches inside itself */

void gr_events_dispatch(void) {
    InterlockedExchange(&g_signalled, 0);       /* first: what is posted from now on posts again */
    g_depth++;
    GrEvent e;
    const int64_t t0 = gr_clock_ticks();
    for (int done = 0;; ++done) {
        const bool spent = done >= DISPATCH_MAX || (done > 0 && (done & 63) == 0 && gr_clock_ticks_ms(gr_clock_ticks() - t0) >= DISPATCH_MS);
        if (spent) {
            /* More are waiting: they come in the next message, after what is queued before it */
            signal();
            break;
        }
        if (!gr_mpmc_pop(&g_q, &e)) break;
        const size_t n = g_subs.count;          /* subscribers added meanwhile wait for the next event */
        for (size_t i = 0; i < n; ++i) {
            const Sub s = g_subs.items[i];
            if (s.fn && (s.topic == GR_EV_ANY || s.topic == e.topic)) s.fn(s.ctx, &e);
        }
    }
    /* Removed ones go only when no dispatch is under way (an outer one walks the list by index) */
    if (--g_depth == 0) {
        size_t w = 0;
        for (size_t i = 0; i < g_subs.count; ++i) if (g_subs.items[i].fn) g_subs.items[w++] = g_subs.items[i];
        g_subs.count = w;
    }
}

uint64_t gr_events_posted(void)  { return (uint64_t)g_posted; }
uint64_t gr_events_dropped(void) { return (uint64_t)g_dropped; }
