#include "base/gr_events.h"
#include "base/gr_mpmc.h"
#include "base/gr_vec.h"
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

bool gr_event_post(uint32_t topic, uint64_t a, uint64_t b, void* ptr) {
    GrEvent e = { topic, (uint32_t)InterlockedIncrement(&g_seq), gr_now(), a, b, ptr };
    if (!gr_mpmc_push(&g_q, &e)) { InterlockedIncrement64(&g_dropped); return false; }
    InterlockedIncrement64(&g_posted);
    if (g_hwnd && !InterlockedExchange(&g_signalled, 1)) PostMessageW(g_hwnd, g_msg, 0, 0);
    return true;
}

void gr_events_dispatch(void) {
    InterlockedExchange(&g_signalled, 0);       /* first: what is posted from now on posts again */
    GrEvent e;
    while (gr_mpmc_pop(&g_q, &e)) {
        const size_t n = g_subs.count;          /* subscribers added meanwhile wait for the next event */
        for (size_t i = 0; i < n; ++i) {
            const Sub s = g_subs.items[i];
            if (s.fn && (s.topic == GR_EV_ANY || s.topic == e.topic)) s.fn(s.ctx, &e);
        }
    }
    size_t w = 0;
    for (size_t i = 0; i < g_subs.count; ++i) if (g_subs.items[i].fn) g_subs.items[w++] = g_subs.items[i];
    g_subs.count = w;
}

uint64_t gr_events_posted(void)  { return (uint64_t)g_posted; }
uint64_t gr_events_dropped(void) { return (uint64_t)g_dropped; }
