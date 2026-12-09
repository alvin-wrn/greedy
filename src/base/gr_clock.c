#include "base/gr_clock.h"
#include <windows.h>

static LARGE_INTEGER g_freq, g_start;

void gr_clock_init(void) {
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_start);
}

int64_t gr_clock_ticks(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

double gr_clock_ticks_ms(int64_t ticks) {
    return (double)ticks * 1000.0 / (double)g_freq.QuadPart;
}

double gr_clock_ms(void) {
    return gr_clock_ticks_ms(gr_clock_ticks() - g_start.QuadPart);
}

double gr_clock_process_ms(void) {
    FILETIME created, exited, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0.0;
    GetSystemTimePreciseAsFileTime(&now);
    ULARGE_INTEGER a, b;
    a.LowPart = created.dwLowDateTime; a.HighPart = created.dwHighDateTime;
    b.LowPart = now.dwLowDateTime;     b.HighPart = now.dwHighDateTime;
    return (double)(b.QuadPart - a.QuadPart) / 10000.0;       /* 100 ns units */
}
