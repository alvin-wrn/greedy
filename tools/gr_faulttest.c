/* What a contained fault does and doesn't do (base/gr_fault): our own crash is contained, with a dump, and its
   component is quarantined; a crash inside Windows' heap ends the process (run as a child: "heap"). */

#include "base/gr_clock.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include "base/gr_mclock.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int checks, failures;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)

static int ran;
static void fine(void* p) { (void)p; ran++; }
static volatile uintptr_t s_bad = 8;
static void null_write(void* p) { (void)p; ran++; *(volatile int*)s_bad = 1; }
static void divide(void* p) { volatile int z = *(int*)p; ran = 7 / z; }
/* A block freed twice, its neighbours trampled: the heap finds out, inside ntdll */
static void heap(void* p) {
    (void)p;
    char* volatile a = (char*)malloc(64);
    memset(a - 64, 0xEE, 192);
    free(a);
    free(a);
    for (int i = 0; i < 1000; ++i) { char* volatile b = (char*)malloc(64); free(b); }
}

static int dumps(const wchar_t* dir) {
    wchar_t pat[MAX_PATH];
    swprintf(pat, MAX_PATH, L"%ls\\*.dmp", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    int n = 0;
    if (h != INVALID_HANDLE_VALUE) { do { wchar_t f[MAX_PATH]; swprintf(f, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName); DeleteFileW(f); n++; } while (FindNextFileW(h, &fd)); FindClose(h); }
    return n;
}

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    gr_clock_init();
    gr_mclock_init();
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    wcscat(dir, L"gr_faulttest");
    CreateDirectoryW(dir, NULL);
    gr_fault_init(dir);
    const int a = gr_comp_register("one"), b = gr_comp_register("two");
    if (argc > 1 && !strcmp(argv[1], "heap")) return gr_guard(a, heap, NULL) ? 10 : 11;     /* neither: it ends first */

    CHECK(gr_guard(a, fine, NULL) && ran == 1 && gr_fault_contained() == 0, "work that doesn't fail runs");
    CHECK(!gr_guard(a, null_write, NULL) && ran == 2, "an access violation is contained");
    CHECK(!gr_comp_ok(a) && gr_comp_ok(b) && gr_fault_contained() == 1, "its component is quarantined, no other");
    CHECK(!gr_guard(a, fine, NULL) && ran == 2, "a quarantined component doesn't run");
    int z = 0;
    CHECK(!gr_guard(b, divide, &z) && gr_fault_contained() == 2, "a division by zero is contained");
    gr_comp_restart(a);
    CHECK(gr_guard(a, fine, NULL) && ran == 3, "restarted, it runs again");
    CHECK(!gr_guard(a, null_write, NULL) && gr_fault_contained() == 3, "and can fail again");
    const int n = dumps(dir);
    printf("  %d faults contained, %d dumps\n", gr_fault_contained(), n);
    CHECK(n == 2, "one dump for each component that failed");

    char exe[MAX_PATH], cmd[MAX_PATH + 16];
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    snprintf(cmd, sizeof cmd, "\"%s\" heap", exe);
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 0;
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 30000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    printf("  heap corruption: the process ended with 0x%08lX\n", (unsigned long)code);
    CHECK(code >= 0xC0000000u, "a crash inside the heap is never contained");
    dumps(dir);
    RemoveDirectoryW(dir);
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
