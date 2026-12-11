#include "base/gr_fault.h"
#include "base/gr_events.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* Components: a table that never moves (states are read from any thread without a lock), filled under
   a lock. 1024 is far more components than Greedy has kinds of things; instances of a kind share one. */
#define MAX_COMPS 1024

typedef struct Comp { char name[32]; volatile LONG state; volatile LONG faults, dumped; DWORD code; uintptr_t addr; } Comp;

static Comp     g_comps[MAX_COMPS];
static volatile LONG g_count;
static SRWLOCK  g_lock = SRWLOCK_INIT;
static volatile LONG g_contained;
static DWORD    g_tls = TLS_OUT_OF_INDEXES;
static wchar_t  g_dump_dir[MAX_PATH];

/* A guard on the thread's stack. jb is what __builtin_setjmp keeps (five words). */
typedef struct Frame {
    void*         jb[5];
    struct Frame* prev;
    int           comp;
    DWORD         code;
    uintptr_t     addr;
} Frame;

int gr_comp_register(const char* name) {
    AcquireSRWLockExclusive(&g_lock);
    int id = -1;
    for (int i = 0; i < (int)g_count; ++i) if (!strcmp(g_comps[i].name, name)) { id = i; break; }
    if (id < 0 && g_count < MAX_COMPS) {
        id = (int)g_count;
        strncpy(g_comps[id].name, name, sizeof g_comps[id].name - 1u);
        g_comps[id].state = GR_COMP_OK;
        InterlockedIncrement(&g_count);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return id < 0 ? GR_COMP_CORE : id;
}

bool gr_comp_ok(int c) { return c <= GR_COMP_CORE || c >= (int)g_count || g_comps[c].state == GR_COMP_OK; }

void gr_comp_restart(int c) {
    if (c <= GR_COMP_CORE || c >= (int)g_count) return;
    InterlockedExchange(&g_comps[c].state, GR_COMP_OK);
    gr_incident(GR_INC_INFO, c, "comp.restart", "%s restarted", g_comps[c].name);
    gr_event_post(GR_EV_COMPONENT, (uint64_t)c, GR_COMP_OK, NULL);
}

void gr_comp_stop(int c) {
    if (c <= GR_COMP_CORE || c >= (int)g_count) return;
    InterlockedExchange(&g_comps[c].state, GR_COMP_STOPPED);
    gr_event_post(GR_EV_COMPONENT, (uint64_t)c, GR_COMP_STOPPED, NULL);
}

int gr_fault_contained(void) { return (int)g_contained; }
int gr_comp_count(void) { return (int)g_count; }

GrCompInfo gr_comp_info(int c) {
    GrCompInfo o;
    memset(&o, 0, sizeof o);
    if (c < 0 || c >= (int)g_count) { strcpy(o.name, "?"); return o; }
    memcpy(o.name, g_comps[c].name, sizeof o.name);
    o.state = (GrCompState)g_comps[c].state;
    o.faults = (uint32_t)g_comps[c].faults;
    o.code = g_comps[c].code;
    o.address = g_comps[c].addr;
    return o;
}

static const char* code_name(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      return "access violation";
        case EXCEPTION_IN_PAGE_ERROR:         return "page error";
        case EXCEPTION_ILLEGAL_INSTRUCTION:   return "illegal instruction";
        case EXCEPTION_PRIV_INSTRUCTION:      return "privileged instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "division by zero";
        case EXCEPTION_INT_OVERFLOW:          return "integer overflow";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "bounds exceeded";
        case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data";
        case EXCEPTION_STACK_OVERFLOW:        return "stack overflow";
        case 0xC0000409:                      return "stack buffer overrun";
        default:                              return "exception";
    }
}

static bool recoverable(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION: case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_INT_OVERFLOW:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: case EXCEPTION_DATATYPE_MISALIGNMENT:
            return true;
        default:
            return false;                    /* a stack overflow can't run the way out on its own stack */
    }
}

/* Inside Windows' core: the heap, the loader, the locks. Going on from there is never safe. */
static bool in_core(uintptr_t addr) {
    HMODULE m = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &m) || !m) return false;
    return m == GetModuleHandleW(L"ntdll.dll") || m == GetModuleHandleW(L"kernelbase.dll");
}

/* "greedy.exe+0x1a2b3" */
static void where(uintptr_t addr, char* out, int cap) {
    HMODULE m = NULL;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &m) && m)
        GetModuleFileNameW(m, path, MAX_PATH);
    const wchar_t* base = wcsrchr(path, L'\\');
    char name[MAX_PATH];
    gr_utf8(base ? base + 1 : path, name, sizeof name);
    snprintf(out, (size_t)cap, "%s+0x%llx", name, (unsigned long long)(addr - (uintptr_t)m));
}

/* Where a guarded thread goes after a crash: back to its guard, as if the work had returned */
static void recover(void) {
    Frame* f = (Frame*)TlsGetValue(g_tls);
    TlsSetValue(g_tls, f->prev);
    __builtin_longjmp(f->jb, 1);
}

bool gr_guard(int comp, GrGuardFn fn, void* arg) {
    if (!gr_comp_ok(comp)) return false;
    if (g_tls == TLS_OUT_OF_INDEXES) { fn(arg); return true; }
    volatile Frame f;                          /* in memory: it must survive the jump back */
    f.prev = (Frame*)TlsGetValue(g_tls);
    f.comp = comp;
    f.code = 0;
    f.addr = 0;
    if (__builtin_setjmp((void**)f.jb)) {
        /* It crashed: quarantine the component and say where */
        if (comp > GR_COMP_CORE && comp < (int)g_count) {
            Comp* c = &g_comps[comp];
            c->code = f.code;
            c->addr = f.addr;
            InterlockedIncrement(&c->faults);
            InterlockedExchange(&c->state, GR_COMP_FAULTED);
        }
        InterlockedIncrement(&g_contained);
        char at[MAX_PATH + 32];
        where(f.addr, at, sizeof at);
        gr_incident(GR_INC_FAULT, comp, "comp.fault", "%s: %s (0x%08lX) at %s; the component is stopped; the rest goes on but may not be sound: restart Greedy when you can",
                    gr_comp_info(comp).name, code_name(f.code), (unsigned long)f.code, at);
        gr_event_post(GR_EV_COMPONENT, (uint64_t)comp, GR_COMP_FAULTED, NULL);
        return false;
    }
    TlsSetValue(g_tls, (LPVOID)&f);
    fn(arg);
    TlsSetValue(g_tls, f.prev);
    return true;
}

/* ---- The process-wide handler -------------------------------------------------------------------- */

typedef struct DumpJob { EXCEPTION_POINTERS* ep; DWORD thread; } DumpJob;

static DWORD WINAPI write_dump(LPVOID p) {
    DumpJob* j = (DumpJob*)p;
    SYSTEMTIME st;
    GetSystemTime(&st);
    wchar_t path[MAX_PATH * 2];
    CreateDirectoryW(g_dump_dir, NULL);
    swprintf(path, GR_COUNT(path), L"%ls\\greedy-%04u%02u%02u-%02u%02u%02u-%03u.dmp", g_dump_dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 1;
    MINIDUMP_EXCEPTION_INFORMATION mei = { j->thread, j->ep, FALSE };
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules),
                      &mei, NULL, NULL);
    CloseHandle(f);
    char p8[MAX_PATH * 2];
    gr_log("Fault    dump written: %s", gr_utf8(path, p8, sizeof p8));
    gr_log_flush();
    return 0;
}

static LONG WINAPI top_filter(EXCEPTION_POINTERS* ep) {
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    Frame* f = g_tls != TLS_OUT_OF_INDEXES ? (Frame*)TlsGetValue(g_tls) : NULL;
    const uintptr_t pc = (uintptr_t)ep->ExceptionRecord->ExceptionAddress;
    if (f && recoverable(code) && !in_core(pc)) {
        /* The evidence first (once per component: a panel failing again says nothing new) */
        if (f->comp >= 0 && f->comp < (int)g_count && InterlockedExchange(&g_comps[f->comp].dumped, 1) == 0) {
            DumpJob dj = { ep, GetCurrentThreadId() };
            HANDLE dt = CreateThread(NULL, 0, write_dump, &dj, 0, NULL);
            if (dt) { WaitForSingleObject(dt, 5000); CloseHandle(dt); }
        }
        /* Nobody handled it and it happened inside a guard: continue at `recover` on the same stack,
           below where it was, with the stack aligned as a call would leave it */
        f->code = code;
        f->addr = (uintptr_t)ep->ExceptionRecord->ExceptionAddress;
        CONTEXT* c = ep->ContextRecord;
        c->Rsp = ((c->Rsp - 512u) & ~(DWORD64)15) - 8u;
        c->Rip = (DWORD64)(uintptr_t)recover;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    /* Fatal: evidence first. The dump is written from another thread (this stack may be exhausted). */
    char at[MAX_PATH + 32];
    where((uintptr_t)ep->ExceptionRecord->ExceptionAddress, at, sizeof at);
    gr_incident(GR_INC_FAULT, GR_COMP_CORE, "process.crash", "%s (0x%08lX) at %s outside any guard: the process ends",
                code_name(code), (unsigned long)code, at);
    gr_log("Fault    %s (0x%08lX) at %s: the process ends", code_name(code), (unsigned long)code, at);
    gr_log_flush();
    DumpJob j = { ep, GetCurrentThreadId() };
    HANDLE t = CreateThread(NULL, 0, write_dump, &j, 0, NULL);
    if (t) { WaitForSingleObject(t, 15000); CloseHandle(t); }
    gr_incident_close();
    return EXCEPTION_CONTINUE_SEARCH;
}

void gr_fault_init(const wchar_t* dump_dir) {
    if (g_tls == TLS_OUT_OF_INDEXES) g_tls = TlsAlloc();
    wcsncpy(g_dump_dir, dump_dir, MAX_PATH - 1);
    if (!g_count) gr_comp_register("core");
    SetUnhandledExceptionFilter(top_filter);
    /* Room to run the handler if the stack itself overflows */
    ULONG guarantee = 32768;
    SetThreadStackGuarantee(&guarantee);
}
