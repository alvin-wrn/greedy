#include "base/gr_log.h"
#include "base/gr_clock.h"
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>

static HANDLE           g_file = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_lock;
static bool             g_lock_ready;

void gr_log_open(const wchar_t* path) {
    if (!g_lock_ready) { InitializeCriticalSection(&g_lock); g_lock_ready = true; }
    g_file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

void gr_log_close(void) {
    if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
    g_file = INVALID_HANDLE_VALUE;
}

void gr_log(const char* fmt, ...) {
    char line[1024];
    int n = snprintf(line, sizeof line, "%9.1f  ", gr_clock_ms());
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 3u, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    n += m;
    if (n > (int)sizeof line - 3) n = (int)sizeof line - 3;
    line[n++] = '\r'; line[n++] = '\n'; line[n] = 0;
    OutputDebugStringA(line);
    if (!g_lock_ready || g_file == INVALID_HANDLE_VALUE) return;
    EnterCriticalSection(&g_lock);
    DWORD w;
    WriteFile(g_file, line, (DWORD)n, &w, NULL);
    LeaveCriticalSection(&g_lock);
}

const char* gr_utf8(const wchar_t* s, char* buf, int cap) {
    if (cap <= 0) return "";
    buf[0] = 0;
    if (s && !WideCharToMultiByte(CP_UTF8, 0, s, -1, buf, cap, NULL, NULL)) buf[0] = 0;
    buf[cap - 1] = 0;
    return buf;
}
