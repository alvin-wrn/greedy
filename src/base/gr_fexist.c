#include "base/gr_fexist.h"
#include "base/gr_events.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

/* Open addressing on the path's hash; entries are never removed (a production names few files) */
typedef struct Entry {
    wchar_t*  path;
    uint32_t  hash;
    int       state;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    ULONGLONG checked;          /* tick of the last answer; 0: never */
    bool      queued;
} Entry;

#define QUEUE_CAP 1024

static SRWLOCK            g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_wake = CONDITION_VARIABLE_INIT;
static Entry*             g_tab;
static size_t             g_cap, g_count;
static size_t             g_queue[QUEUE_CAP];      /* indices into g_tab, waiting for the disk */
static size_t             g_qhead, g_qcount;
static HANDLE             g_thread;
static bool               g_stop;
static uint32_t           g_topic;

static uint32_t hash_of(const wchar_t* s) {
    uint32_t h = 2166136261u;
    for (; *s; ++s) { wchar_t c = *s; if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32); h = (h ^ (uint32_t)c) * 16777619u; }
    return h ? h : 1u;
}

static bool grow(void) {
    const size_t cap = g_cap ? g_cap * 2 : 256;
    Entry* t = (Entry*)calloc(cap, sizeof(Entry));
    if (!t) return false;
    /* Queued indices refer to the old table: they are mapped across */
    size_t* map = g_cap ? (size_t*)malloc(g_cap * sizeof(size_t)) : NULL;
    if (g_cap && !map) { free(t); return false; }
    for (size_t i = 0; i < g_cap; ++i) {
        if (!g_tab[i].path) continue;
        size_t k = g_tab[i].hash & (cap - 1);
        while (t[k].path) k = (k + 1) & (cap - 1);
        t[k] = g_tab[i];
        map[i] = k;
    }
    for (size_t q = 0; q < g_qcount; ++q) { size_t* at = &g_queue[(g_qhead + q) % QUEUE_CAP]; *at = map[*at]; }
    free(map);
    free(g_tab);
    g_tab = t;
    g_cap = cap;
    return true;
}

static Entry* find_or_add(const wchar_t* path) {
    if ((g_count + 1) * 2 > g_cap && !grow()) return NULL;
    const uint32_t h = hash_of(path);
    size_t k = h & (g_cap - 1);
    while (g_tab[k].path) {
        if (g_tab[k].hash == h && !_wcsicmp(g_tab[k].path, path)) return &g_tab[k];
        k = (k + 1) & (g_cap - 1);
    }
    wchar_t* copy = _wcsdup(path);
    if (!copy) return NULL;
    g_tab[k].path = copy;
    g_tab[k].hash = h;
    g_tab[k].state = GR_FEXIST_UNKNOWN;
    g_count++;
    return &g_tab[k];
}

static DWORD WINAPI checker(void* arg) {
    (void)arg;
    wchar_t path[1024];
    for (;;) {
        AcquireSRWLockExclusive(&g_lock);
        while (!g_qcount && !g_stop) SleepConditionVariableSRW(&g_wake, &g_lock, INFINITE, 0);
        if (g_stop) { ReleaseSRWLockExclusive(&g_lock); break; }
        const size_t at = g_queue[g_qhead];
        g_qhead = (g_qhead + 1) % QUEUE_CAP;
        g_qcount--;
        wcsncpy(path, g_tab[at].path, 1023);
        path[1023] = 0;
        const uint32_t h = g_tab[at].hash;
        ReleaseSRWLockExclusive(&g_lock);

        WIN32_FILE_ATTRIBUTE_DATA fa;
        memset(&fa, 0, sizeof fa);
        const int now = GetFileAttributesExW(path, GetFileExInfoStandard, &fa) ? GR_FEXIST_YES : GR_FEXIST_NO;
        if (now == GR_FEXIST_NO) memset(&fa, 0, sizeof fa);

        bool changed = false;
        AcquireSRWLockExclusive(&g_lock);
        /* Found again by hash: the table may have grown meanwhile */
        for (size_t k = h & (g_cap - 1); g_tab[k].path; k = (k + 1) & (g_cap - 1))
            if (g_tab[k].hash == h && !_wcsicmp(g_tab[k].path, path)) {
                changed = g_tab[k].state != now || memcmp(&g_tab[k].fa, &fa, sizeof fa) != 0;
                g_tab[k].state = now;
                g_tab[k].fa = fa;
                g_tab[k].checked = GetTickCount64();
                g_tab[k].queued = false;
                break;
            }
        const bool more = g_qcount > 0;
        ReleaseSRWLockExclusive(&g_lock);
        /* One event for a batch of answers: the last of a run of changes posts it */
        static bool pending;
        pending = pending || changed;
        if (pending && !more) { gr_event_post(g_topic, 0, 0, NULL); pending = false; }
    }
    return 0;
}

bool gr_fexist_start(void) {
    if (g_thread) return true;
    g_topic = gr_event_topic("file presence");
    g_stop = false;
    g_thread = CreateThread(NULL, 0, checker, NULL, 0, NULL);
    if (g_thread) SetThreadDescription(g_thread, L"Greedy file presence");
    return g_thread != NULL;
}

void gr_fexist_stop(void) {
    if (!g_thread) return;
    AcquireSRWLockExclusive(&g_lock);
    g_stop = true;
    ReleaseSRWLockExclusive(&g_lock);
    WakeAllConditionVariable(&g_wake);
    /* A disk call that never returns keeps the thread: it is left behind, the process is ending */
    if (WaitForSingleObject(g_thread, 2000) == WAIT_OBJECT_0) {
        CloseHandle(g_thread);
        g_thread = NULL;
        for (size_t i = 0; i < g_cap; ++i) free(g_tab[i].path);
        free(g_tab);
        g_tab = NULL;
        g_cap = g_count = g_qcount = g_qhead = 0;
    }
}

int gr_fexist(const wchar_t* path, unsigned max_age_ms) { return gr_fexist_attr(path, max_age_ms, NULL); }

int gr_fexist_attr(const wchar_t* path, unsigned max_age_ms, WIN32_FILE_ATTRIBUTE_DATA* out) {
    WIN32_FILE_ATTRIBUTE_DATA none;
    if (!out) out = &none;
    memset(out, 0, sizeof *out);
    if (!path || !path[0]) return GR_FEXIST_NO;
    if (!g_thread) return GetFileAttributesExW(path, GetFileExInfoStandard, out) ? GR_FEXIST_YES : GR_FEXIST_NO;
    AcquireSRWLockExclusive(&g_lock);
    Entry* e = find_or_add(path);
    int state = GR_FEXIST_UNKNOWN;
    bool wake = false;
    if (e) {
        state = e->state;
        *out = e->fa;
        if (!e->queued && (!e->checked || GetTickCount64() - e->checked > max_age_ms) && g_qcount < QUEUE_CAP) {
            g_queue[(g_qhead + g_qcount) % QUEUE_CAP] = (size_t)(e - g_tab);
            g_qcount++;
            e->queued = true;
            wake = true;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (wake) WakeConditionVariable(&g_wake);
    return state;
}

uint32_t gr_fexist_topic(void) { return g_topic; }
