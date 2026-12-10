#include "base/gr_writer.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

typedef struct Job { struct Job* next; wchar_t path[MAX_PATH + 1]; char* data; size_t n; } Job;

static SRWLOCK            g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_wake = CONDITION_VARIABLE_INIT;
static CONDITION_VARIABLE g_idle = CONDITION_VARIABLE_INIT;
static Job*               g_head;
static Job*               g_tail;
static bool               g_busy, g_stop;
static HANDLE             g_thread;
static volatile LONG      g_failures;

static bool write_whole(const wchar_t* path, const char* data, size_t n) {
    wchar_t tmp[MAX_PATH + 8];
    if (wcslen(path) >= MAX_PATH) return false;
    wcscpy(tmp, path);
    wcscat(tmp, L".tmp");
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    for (size_t at = 0; ok && at < n;) {
        DWORD put = 0;
        const DWORD want = (DWORD)(n - at > ((size_t)1 << 30) ? ((size_t)1 << 30) : n - at);
        ok = WriteFile(h, data + at, want, &put, NULL) && put == want;
        at += put;
    }
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(tmp); return false; }
    return true;
}

static DWORD WINAPI writer_main(void* arg) {
    (void)arg;
    for (;;) {
        AcquireSRWLockExclusive(&g_lock);
        while (!g_head && !g_stop) SleepConditionVariableSRW(&g_wake, &g_lock, INFINITE, 0);
        Job* j = g_head;
        if (!j) { ReleaseSRWLockExclusive(&g_lock); break; }       /* stopping, nothing left */
        g_head = j->next;
        if (!g_head) g_tail = NULL;
        g_busy = true;
        ReleaseSRWLockExclusive(&g_lock);
        if (!write_whole(j->path, j->data, j->n)) {
            InterlockedIncrement(&g_failures);
            char p8[MAX_PATH * 3];
            gr_incident(GR_INC_ERROR, 0, "file.write", "could not write %s (error %lu)", gr_utf8(j->path, p8, (int)sizeof p8), GetLastError());
        }
        free(j->data);
        free(j);
        AcquireSRWLockExclusive(&g_lock);
        g_busy = false;
        const bool idle = !g_head;
        ReleaseSRWLockExclusive(&g_lock);
        if (idle) WakeAllConditionVariable(&g_idle);
    }
    WakeAllConditionVariable(&g_idle);
    return 0;
}

bool gr_writer_start(void) {
    if (g_thread) return true;
    g_stop = false;
    g_thread = CreateThread(NULL, 0, writer_main, NULL, 0, NULL);
    if (g_thread) SetThreadDescription(g_thread, L"Greedy file writer");
    return g_thread != NULL;
}

bool gr_writer_put(const wchar_t* path, char* data, size_t n) {
    if (!g_thread || !path || wcslen(path) >= MAX_PATH) { free(data); return false; }
    AcquireSRWLockExclusive(&g_lock);
    /* Still waiting for its turn: only its contents change */
    for (Job* j = g_head; j; j = j->next)
        if (!_wcsicmp(j->path, path)) {
            free(j->data);
            j->data = data;
            j->n = n;
            ReleaseSRWLockExclusive(&g_lock);
            return true;
        }
    Job* j = (Job*)calloc(1, sizeof *j);
    if (!j) { ReleaseSRWLockExclusive(&g_lock); free(data); return false; }
    wcscpy(j->path, path);
    j->data = data;
    j->n = n;
    if (g_tail) g_tail->next = j; else g_head = j;
    g_tail = j;
    ReleaseSRWLockExclusive(&g_lock);
    WakeConditionVariable(&g_wake);
    return true;
}

bool gr_writer_flush(unsigned timeout_ms) {
    if (!g_thread) return true;
    const ULONGLONG until = GetTickCount64() + timeout_ms;
    AcquireSRWLockExclusive(&g_lock);
    while (g_head || g_busy) {
        const ULONGLONG now = GetTickCount64();
        if (now >= until) break;
        SleepConditionVariableSRW(&g_idle, &g_lock, (DWORD)(until - now), 0);
    }
    const bool empty = !g_head && !g_busy;
    ReleaseSRWLockExclusive(&g_lock);
    return empty;
}

void gr_writer_stop(unsigned timeout_ms) {
    if (!g_thread) return;
    gr_writer_flush(timeout_ms);
    AcquireSRWLockExclusive(&g_lock);
    g_stop = true;
    ReleaseSRWLockExclusive(&g_lock);
    WakeAllConditionVariable(&g_wake);
    if (WaitForSingleObject(g_thread, timeout_ms) == WAIT_OBJECT_0) {
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    /* A writer stuck on a disk that never answers is left behind: the process is ending */
}

unsigned gr_writer_failures(void) { return (unsigned)g_failures; }
