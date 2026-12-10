#include "base/gr_log.h"
#include "base/gr_clock.h"
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Lines are only copied into memory by whoever logs; a thread of the log's own writes them to the file.
   A disk that stalls (a synced folder, a sleeping drive, antivirus) never stalls the caller: past
   LOG_CAP waiting bytes, lines are counted as lost and the count is written when there is room again. */
#define LOG_CAP (1u << 20)

static HANDLE           g_file = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_lock;                 /* guards the buffer only, never held across a write */
static CRITICAL_SECTION g_io;                   /* one writer to the file at a time */
static bool             g_lock_ready;
static char*            g_buf;
static size_t           g_len;
static unsigned         g_lost;
static HANDLE           g_wake, g_thread;
static volatile LONG    g_stop;

static char* g_out;                             /* touched only under g_io */

static void drain_locked(void) {
    if (!g_out) g_out = (char*)malloc(LOG_CAP);
    char* out = g_out;
    if (!out) return;
    EnterCriticalSection(&g_lock);
    size_t n = g_len;
    memcpy(out, g_buf, n);
    g_len = 0;
    const unsigned lost = g_lost;
    g_lost = 0;
    LeaveCriticalSection(&g_lock);
    DWORD w;
    if (g_file != INVALID_HANDLE_VALUE) {
        if (lost) {
            char note[96];
            const int k = snprintf(note, sizeof note, "%9.1f  Log      %u lines lost (the disk was too slow)\r\n", gr_clock_ms(), lost);
            if (k > 0) WriteFile(g_file, note, (DWORD)k, &w, NULL);
        }
        if (n) WriteFile(g_file, out, (DWORD)n, &w, NULL);
    }
}

static void drain(void) {
    EnterCriticalSection(&g_io);
    drain_locked();
    LeaveCriticalSection(&g_io);
}

static DWORD WINAPI writer(void* arg) {
    (void)arg;
    SetThreadDescription(GetCurrentThread(), L"greedy log");
    while (!g_stop) {
        WaitForSingleObject(g_wake, 250);
        drain();
    }
    return 0;
}

void gr_log_open(const wchar_t* path) {
    if (!g_lock_ready) {
        InitializeCriticalSection(&g_lock);
        InitializeCriticalSection(&g_io);
        g_buf = (char*)malloc(LOG_CAP);
        g_lock_ready = true;
    }
    g_file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_file != INVALID_HANDLE_VALUE && g_buf && !g_thread) {
        g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        g_thread = g_wake ? CreateThread(NULL, 0, writer, NULL, 0, NULL) : NULL;
    }
}

/* Also from a crash: the writer may be stuck (or be the thread that crashed), so it only tries for a while */
void gr_log_flush(void) {
    if (!g_lock_ready) return;
    for (int i = 0; i < 200; ++i) {
        if (TryEnterCriticalSection(&g_io)) { drain_locked(); LeaveCriticalSection(&g_io); return; }
        Sleep(5);
    }
}

void gr_log_close(void) {
    if (g_thread) {
        InterlockedExchange(&g_stop, 1);
        SetEvent(g_wake);
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    gr_log_flush();
    if (g_wake) { CloseHandle(g_wake); g_wake = NULL; }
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
    if (!g_thread || !g_buf) {                  /* no writer: straight to the file */
        EnterCriticalSection(&g_io);
        DWORD w;
        WriteFile(g_file, line, (DWORD)n, &w, NULL);
        LeaveCriticalSection(&g_io);
        return;
    }
    EnterCriticalSection(&g_lock);
    if (g_len + (size_t)n <= LOG_CAP) { memcpy(g_buf + g_len, line, (size_t)n); g_len += (size_t)n; }
    else g_lost++;
    LeaveCriticalSection(&g_lock);
    SetEvent(g_wake);
}

const char* gr_utf8(const wchar_t* s, char* buf, int cap) {
    if (cap <= 0) return "";
    buf[0] = 0;
    if (s && !WideCharToMultiByte(CP_UTF8, 0, s, -1, buf, cap, NULL, NULL)) buf[0] = 0;
    buf[cap - 1] = 0;
    return buf;
}
