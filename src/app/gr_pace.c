#include "app/gr_pace.h"
#include "base/gr_clock.h"
#include <string.h>

void (*g_gr_starve)(int64_t now);
int  g_gr_drawing;

void gr_pace_sent(void) {
    static int64_t last;
    if (!g_gr_starve || g_gr_drawing || !InSendMessage()) return;
    const int64_t now = gr_clock_ticks();
    if (gr_clock_ticks_ms(now - last) < 8.0) return;
    last = now;
    g_gr_starve(now);
}

/* From a pool thread: a full queue (10,000 messages, a flood of input) refuses a post. It is never
   waited out here: the window's thread may be waiting for this callback to end (gr_pace_cancel), and
   only it empties the queue. The loss is marked; the window's watchdog takes it from there. */
static bool post_once(HWND h, UINT msg, WPARAM wp, LPARAM lp, volatile LONG* lost) {
    if (PostMessageW(h, msg, wp, lp)) return true;
    InterlockedExchange(lost, 1);
    return false;
}

static VOID CALLBACK on_signal(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WAIT wait, TP_WAIT_RESULT result) {
    (void)inst; (void)wait;
    GrPace* p = (GrPace*)ctx;
    if (result != WAIT_OBJECT_0) return;
    /* The wait took the frame (the object is a semaphore): it belongs to the window from now on */
    InterlockedExchange(&p->took, 1);
    post_once(p->hwnd, WM_GR_FRAME, p->id, (LPARAM)p->gen, &p->lost);
}

static VOID CALLBACK on_retry(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WAIT wait, TP_WAIT_RESULT result) {
    (void)inst; (void)wait;
    GrPace* p = (GrPace*)ctx;
    if (result == WAIT_OBJECT_0) post_once(p->hwnd, WM_GR_RETRY, p->id, 0, &p->retry_lost);
}

bool gr_pace_init(GrPace* p, HWND hwnd, WPARAM id) {
    memset(p, 0, sizeof *p);
    p->hwnd = hwnd;
    p->id = id;
    p->wait = CreateThreadpoolWait(on_signal, p, NULL);
    p->retry = CreateThreadpoolWait(on_retry, p, NULL);
    if (!p->wait || !p->retry) { gr_pace_free(p); return false; }
    return true;
}

bool gr_pace_retry_on(GrPace* p, HANDLE event) {
    if (!p->retry || !event) return false;
    p->retry_armed = true;
    SetThreadpoolWait(p->retry, event, NULL);                /* auto-reset: one message per refusal */
    return true;
}

void gr_pace_retry_off(GrPace* p) {
    if (!p->retry || !p->retry_armed) return;
    SetThreadpoolWait(p->retry, NULL, NULL);
    WaitForThreadpoolWaitCallbacks(p->retry, FALSE);
    p->retry_armed = false;
}

bool gr_pace_cancel(GrPace* p) {
    if (!p->wait) return false;
    if (p->armed) {
        SetThreadpoolWait(p->wait, NULL, NULL);
        WaitForThreadpoolWaitCallbacks(p->wait, FALSE);      /* a callback running only posts: microseconds */
        p->armed = false;
    }
    InterlockedIncrement(&p->gen);                            /* a message already posted is stale */
    return InterlockedExchange(&p->took, 0) != 0;
}

void gr_pace_free(GrPace* p) {
    gr_pace_retry_off(p);
    if (p->retry) { CloseThreadpoolWait(p->retry); p->retry = NULL; }
    if (!p->wait) return;
    gr_pace_cancel(p);
    CloseThreadpoolWait(p->wait);
    p->wait = NULL;
}

void gr_pace_bind(GrPace* p, HANDLE object) {
    if (p->object == object) return;
    gr_pace_cancel(p);
    p->object = object;
}

bool gr_pace_arm(GrPace* p) {
    if (!p->wait || !p->object) return false;
    if (p->armed) return true;
    InterlockedExchange(&p->took, 0);
    p->armed = true;
    SetThreadpoolWait(p->wait, p->object, NULL);
    return true;
}

bool gr_pace_take(GrPace* p, LPARAM lp) {
    if ((LONG)lp != p->gen || !p->armed) return false;
    p->armed = false;
    InterlockedExchange(&p->took, 0);
    return true;
}
