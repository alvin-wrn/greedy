#include "app/gr_framestat.h"
#include "base/gr_log.h"
#include <stdlib.h>
#include <string.h>
#include <windows.h>

bool g_framestat_on;
static bool         g_checked;
static GrFrameStat* g_list[128];
static int          g_count;
static double       g_busy_max;
static uint32_t     g_busy_over;        /* messages over 8 ms this second */

bool gr_framestat_on(void) {
    if (!g_checked) {
        wchar_t v[8] = { 0 };
        g_framestat_on = GetEnvironmentVariableW(L"GREEDY_FRAMESTATS", v, 8) && v[0] == L'1';
        g_checked = true;
    }
    return g_framestat_on;
}

void gr_framestat_add(GrFrameStat* s, const char* name) {
    memset(s, 0, sizeof *s);
    s->name = name;
    if (!gr_framestat_on() || g_count >= (int)GR_COUNT(g_list)) return;
    g_list[g_count++] = s;
}

void gr_framestat_remove(GrFrameStat* s) {
    for (int i = 0; i < g_count; ++i) if (g_list[i] == s) { g_list[i] = g_list[--g_count]; return; }
}

void gr_framestat_frame(GrFrameStat* s, double cpu_ms) {
    if (!g_framestat_on) return;
    s->frames++;
    s->cpu_sum += cpu_ms;
    if (cpu_ms > s->cpu_max) s->cpu_max = cpu_ms;
    if (s->pending_since) {
        const double w = gr_clock_ticks_ms(gr_clock_ticks() - s->pending_since);
        if (w > s->wait_max) s->wait_max = w;
        s->pending_since = 0;
    }
}

int g_framestat_fetching;
static uint32_t g_msgs, g_coalesced;
static double   g_fetch_max;
static int64_t  g_thread_t0;

static void thread_line(void) {
    gr_log("Stats    thread: longest message %.2f ms, %u over 8 ms; %u messages, %u moves merged, longest fetch %.2f ms",
           g_busy_max, g_busy_over, g_msgs, g_coalesced, g_fetch_max);
    g_busy_max = 0.0;
    g_busy_over = 0;
    g_msgs = g_coalesced = 0;
    g_fetch_max = 0.0;
    g_thread_t0 = gr_clock_ticks();
}

void gr_framestat_fetch(double ms) { if (g_framestat_on && ms > g_fetch_max) g_fetch_max = ms; }
void gr_framestat_merged(void) { if (g_framestat_on) g_coalesced++; }

void gr_framestat_busy(double ms, unsigned msg) {
    if (!g_framestat_on) return;
    g_msgs++;
    /* The timer's line can't come while the queue is never empty: written from here then */
    if (g_thread_t0 && gr_clock_ticks_ms(gr_clock_ticks() - g_thread_t0) > 1500.0) thread_line();
    if (ms > 16.0) gr_log("Stats    slow message 0x%04X: %.1f ms", msg, ms);
    if (msg & 0x10000u) { static double acc; static unsigned cnt; acc += ms; cnt++; if (acc > 500.0) { gr_log("Stats    inside GetMessage: %u calls, %.0f ms (last 0x%04X)", cnt, acc, msg & 0xFFFFu); acc = 0; cnt = 0; } }
    if (ms > g_busy_max) g_busy_max = ms;
    if (ms > 8.0) g_busy_over++;
}

void gr_framestat_report(void) {
    if (!g_framestat_on) return;
    const int64_t now = gr_clock_ticks();
    thread_line();
    for (int i = 0; i < g_count; ++i) {
        GrFrameStat* s = g_list[i];
        /* Still waiting now counts too: a window that stopped drawing must show it */
        double w = s->wait_max;
        if (s->pending_since) { const double p = gr_clock_ticks_ms(now - s->pending_since); if (p > w) w = p; }
        gr_log("Stats    %-10s %3u frames, CPU %.2f avg %.2f max ms, lag max %.1f ms%s", s->name ? s->name : "?", s->frames,
               s->frames ? s->cpu_sum / s->frames : 0.0, s->cpu_max, w, s->pending_since ? " (waiting)" : "");
        s->frames = 0;
        s->cpu_max = s->cpu_sum = s->wait_max = 0.0;
    }
}