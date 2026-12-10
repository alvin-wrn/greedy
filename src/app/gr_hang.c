#include "app/gr_hang.h"
#include "base/gr_log.h"
#include "base/gr_incident.h"
#include "base/gr_fault.h"
#include <stdio.h>
#include <string.h>

/* A thread of its own asks the window a question every quarter of a second (a message sent with a
   time limit: answered only when the window's thread gets round to its messages). No answer within
   a second is a stall: the window's thread is stopped for an instant, where it is (its call stack, as
   module+offset, which tools/addr2line turn into functions) goes to the log and the incidents, and it
   goes on. One report per stall, and a line when it ends saying how long it lasted. */

static HANDLE        g_thread, g_stop, g_ui;
static HWND          g_hwnd;

static void frame_name(uintptr_t addr, char* out, int cap) {
    HMODULE m = NULL;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &m) && m)
        GetModuleFileNameW(m, path, MAX_PATH);
    const wchar_t* base = wcsrchr(path, L'\\');
    char name[MAX_PATH];
    gr_utf8(base ? base + 1 : path, name, sizeof name);
    snprintf(out, (size_t)cap, "%s+0x%llx", name, (unsigned long long)(addr - (uintptr_t)m));
}

/* The stopped thread's stack, walked with the unwind tables every x64 module carries */
static void capture(char* out, size_t cap) {
    size_t n = 0;
    out[0] = 0;
    if (SuspendThread(g_ui) == (DWORD)-1) { snprintf(out, cap, "(could not stop the thread: %lu)", GetLastError()); return; }
    CONTEXT c;
    memset(&c, 0, sizeof c);
    c.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(g_ui, &c)) {
        for (int depth = 0; depth < 24 && c.Rip && n + 64 < cap; ++depth) {
            char f[MAX_PATH + 32];
            frame_name((uintptr_t)c.Rip, f, sizeof f);
            n += (size_t)snprintf(out + n, cap - n, "%s%s", depth ? " < " : "", f);
            DWORD64 image = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c.Rip, &image, NULL);
            if (!fn) {                                      /* a leaf function: the return address is on top */
                c.Rip = *(DWORD64*)(uintptr_t)c.Rsp;
                c.Rsp += 8;
                continue;
            }
            PVOID data = NULL;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, fn, &c, &data, &frame, NULL);
        }
    }
    ResumeThread(g_ui);
}

static DWORD WINAPI watcher(void* arg) {
    (void)arg;
    SetThreadDescription(GetCurrentThread(), L"greedy hang watch");
    bool stalled = false;
    ULONGLONG since = 0;
    while (WaitForSingleObject(g_stop, 250) == WAIT_TIMEOUT) {
        DWORD_PTR r;
        const ULONGLONG t0 = GetTickCount64();
        const bool answered = SendMessageTimeoutW(g_hwnd, WM_NULL, 0, 0, SMTO_NORMAL, 1000, &r) != 0;
        if (WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0) break;
        if (answered) {
            if (stalled) gr_log("Hang     the window's thread answers again after %llu ms", (unsigned long long)(GetTickCount64() - since));
            stalled = false;
            continue;
        }
        if (GetLastError() != ERROR_TIMEOUT && GetLastError() != 0) continue;   /* the window is going */
        if (stalled) continue;
        stalled = true;
        since = t0;
        static char stack[4096];
        capture(stack, sizeof stack);
        gr_log("Hang     the window's thread has not answered for a second; it is at: %s", stack);
        gr_incident(GR_INC_WARN, GR_COMP_CORE, "ui.stall", "the window's thread stopped answering for over a second at %s", stack);
    }
    return 0;
}

void gr_hang_start(HWND hwnd) {
    if (g_thread) return;
    g_hwnd = hwnd;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_ui, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) return;
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_thread = g_stop ? CreateThread(NULL, 0, watcher, NULL, 0, NULL) : NULL;
}

void gr_hang_stop(void) {
    if (!g_thread) return;
    SetEvent(g_stop);
    /* The watcher may be waiting for an answer from this very thread: it gives up within a second */
    WaitForSingleObject(g_thread, 2000);
    CloseHandle(g_thread);
    CloseHandle(g_stop);
    CloseHandle(g_ui);
    g_thread = g_stop = g_ui = NULL;
}
