#include "base/gr_incident.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_log.h"
#include "base/gr_mpmc.h"
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define RECENT    256
#define FOLD_KEYS 64
#define FOLD_NS   GR_TIME_SECOND
#define ROTATE_AT (64ull << 20)          /* a file past 64 MB at start is kept as incidents.1.jsonl */

static GrMpmc         g_q;
static HANDLE         g_file = INVALID_HANDLE_VALUE;
static HANDLE         g_thread, g_wake;
static volatile LONG  g_stop;
static volatile LONG  g_seq;
static volatile LONG64 g_total[GR_INC_LEVELS], g_dropped;
static char           g_session[20];
static SRWLOCK        g_recent_lock = SRWLOCK_INIT;
static GrIncident     g_recent[RECENT];
static int            g_recent_head, g_recent_count;

/* Repeats being folded: one entry per component and code seen lately (the writer's own) */
typedef struct Fold { uint16_t comp; char code[40]; GrTime last; uint32_t pending; GrIncident sample; } Fold;
static Fold g_fold[FOLD_KEYS];

static const char* level_name(int l) {
    static const char* const n[GR_INC_LEVELS] = { "info", "warn", "error", "fault" };
    return l >= 0 && l < GR_INC_LEVELS ? n[l] : "?";
}

static void json_str(char* out, size_t cap, size_t* n, const char* s) {
    if (*n < cap) out[(*n)++] = '"';
    for (; *s && *n + 7 < cap; ++s) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[(*n)++] = '\\'; out[(*n)++] = (char)c; }
        else if (c < 0x20) *n += (size_t)snprintf(out + *n, cap - *n, "\\u%04x", c);
        else out[(*n)++] = (char)c;
    }
    if (*n < cap) out[(*n)++] = '"';
}

static void write_one(const GrIncident* e) {
    char line[1400];
    size_t n = 0;
    FILETIME ft = { (DWORD)(uint64_t)e->wall, (DWORD)((uint64_t)e->wall >> 32) };
    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);
    const GrCompInfo ci = gr_comp_info(e->comp);
    n += (size_t)snprintf(line + n, sizeof line - n,
                          "{\"session\":\"%s\",\"seq\":%u,\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\"t\":%lld,\"level\":\"%s\",\"comp\":",
                          g_session, e->seq, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                          (long long)e->time, level_name(e->level));
    json_str(line, sizeof line, &n, ci.name);
    n += (size_t)snprintf(line + n, sizeof line - n, ",\"code\":");
    json_str(line, sizeof line, &n, e->code);
    if (e->repeats > 1) n += (size_t)snprintf(line + n, sizeof line - n, ",\"repeats\":%u", e->repeats);
    n += (size_t)snprintf(line + n, sizeof line - n, ",\"msg\":");
    json_str(line, sizeof line, &n, e->text);
    if (n + 3 > sizeof line) n = sizeof line - 3;
    line[n++] = '}'; line[n++] = '\n';
    if (g_file != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(g_file, line, (DWORD)n, &w, NULL); }
    if (e->repeats > 1) gr_log("%-5s    %s %s: %s (%u times)", level_name(e->level), ci.name, e->code, e->text, e->repeats);
    else                gr_log("%-5s    %s %s: %s", level_name(e->level), ci.name, e->code, e->text);
    AcquireSRWLockExclusive(&g_recent_lock);
    g_recent[g_recent_head] = *e;
    g_recent_head = (g_recent_head + 1) % RECENT;
    if (g_recent_count < RECENT) g_recent_count++;
    ReleaseSRWLockExclusive(&g_recent_lock);
    gr_event_post(GR_EV_INCIDENT, e->level, e->comp, NULL);
}

static void flush_fold(Fold* f) {
    if (!f->pending) return;
    GrIncident e = f->sample;
    e.repeats = f->pending;
    f->pending = 0;
    write_one(&e);
}

static void take(const GrIncident* e) {
    /* Folded if the same component and code were written less than a second ago */
    Fold* slot = NULL;
    Fold* oldest = &g_fold[0];
    for (int i = 0; i < FOLD_KEYS; ++i) {
        Fold* f = &g_fold[i];
        if (f->last && f->comp == e->comp && !strcmp(f->code, e->code)) { slot = f; break; }
        if (f->last < oldest->last) oldest = f;
    }
    if (slot && e->time - slot->last < FOLD_NS) {
        slot->pending++;
        slot->sample = *e;
        return;
    }
    if (slot) flush_fold(slot);
    else { flush_fold(oldest); slot = oldest; slot->comp = e->comp; memcpy(slot->code, e->code, sizeof slot->code); }
    slot->last = e->time;
    write_one(e);
}

static DWORD WINAPI writer(LPVOID p) {
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        WaitForSingleObject(g_wake, 1000);
        GrIncident e;
        while (gr_mpmc_pop(&g_q, &e)) take(&e);
        /* Folded repeats are written once their second has passed */
        const GrTime now = gr_now();
        for (int i = 0; i < FOLD_KEYS; ++i)
            if (g_fold[i].pending && now - g_fold[i].last >= FOLD_NS) { flush_fold(&g_fold[i]); g_fold[i].last = now; }
        if (g_file != INVALID_HANDLE_VALUE) FlushFileBuffers(g_file);
        if (g_stop) {
            while (gr_mpmc_pop(&g_q, &e)) take(&e);
            for (int i = 0; i < FOLD_KEYS; ++i) flush_fold(&g_fold[i]);
            return 0;
        }
    }
}

bool gr_incident_open(const wchar_t* path) {
    if (g_thread) return true;
    if (!gr_mpmc_init(&g_q, 2048, sizeof(GrIncident))) return false;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const uint64_t id = (uint64_t)q.QuadPart * 0x9E3779B97F4A7C15ull ^ ((uint64_t)ft.dwLowDateTime << 20) ^ GetCurrentProcessId();
    snprintf(g_session, sizeof g_session, "%016llx", (unsigned long long)id);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fa) && (((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow) > ROTATE_AT) {
        wchar_t old[MAX_PATH * 2];
        wcsncpy(old, path, GR_COUNT(old) - 8);
        old[GR_COUNT(old) - 8] = 0;
        wchar_t* dot = wcsrchr(old, L'.');
        if (dot) { *dot = 0; wcscat(old, L".1.jsonl"); MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING); }
    }
    g_file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    if (g_thread) SetThreadDescription(g_thread, L"greedy incidents");
    return g_thread != NULL;
}

void gr_incident_close(void) {
    if (!g_thread) return;
    InterlockedExchange(&g_stop, 1);
    SetEvent(g_wake);
    if (GetCurrentThreadId() != GetThreadId(g_thread)) WaitForSingleObject(g_thread, 3000);
    CloseHandle(g_thread);
    g_thread = NULL;
    if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
    g_file = INVALID_HANDLE_VALUE;
    CloseHandle(g_wake);
    gr_mpmc_free(&g_q);
}

void gr_incident(GrIncLevel level, int comp, const char* code, const char* fmt, ...) {
    GrIncident e;
    e.time = gr_now();
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    e.wall = (int64_t)(((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
    e.seq = (uint32_t)InterlockedIncrement(&g_seq);
    e.level = (uint8_t)level;
    e.comp = (uint16_t)(comp < 0 ? 0 : comp);
    e.repeats = 1;
    strncpy(e.code, code, sizeof e.code - 1u);
    e.code[sizeof e.code - 1u] = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e.text, sizeof e.text, fmt, ap);
    va_end(ap);
    if ((int)level >= 0 && level < GR_INC_LEVELS) InterlockedIncrement64(&g_total[level]);
    if (!g_thread) { gr_log("%-5s    %s: %s", level_name(level), e.code, e.text); return; }   /* before the log opened */
    if (!gr_mpmc_push(&g_q, &e)) { InterlockedIncrement64(&g_dropped); return; }
    if (level >= GR_INC_ERROR) SetEvent(g_wake);     /* errors are written at once; the rest within a second */
}

uint64_t gr_incident_total(GrIncLevel l) { return (int)l >= 0 && l < GR_INC_LEVELS ? (uint64_t)g_total[l] : 0; }
uint64_t gr_incident_dropped(void) { return (uint64_t)g_dropped; }

int gr_incident_recent(GrIncident* out, int n) {
    AcquireSRWLockShared(&g_recent_lock);
    int k = GR_MIN(n, g_recent_count);
    for (int i = 0; i < k; ++i) out[i] = g_recent[(g_recent_head - 1 - i + RECENT * 2) % RECENT];
    ReleaseSRWLockShared(&g_recent_lock);
    return k;
}
