#include "media/gr_mtree.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_jobs.h"
#include "base/gr_map.h"
#include "base/gr_vec.h"
#include "io/gr_devices.h"
#include <windows.h>
#include <shlobj.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define EXT_MAX      16                      /* longer "extensions" count as none */
#define WATCH_BUF    65536                   /* the most a network share accepts */
#define WATCH_FILTER (FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE | \
                      FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES)
#define SORT_FLAGS   (NORM_IGNORECASE | SORT_DIGITSASNUMBERS)

enum { KEY_WATCH = 1, KEY_ADD, KEY_REMOVE, KEY_QUIT };
enum { MSG_SCAN, MSG_CHANGES, MSG_RESCAN, MSG_GONE, MSG_FLUSH, MSG_LOCAL };   /* LOCAL: a region's changes for one folder */

#define CRAWL_JOBS   4                       /* folders read at once for regions (disks like a few, not dozens) */
#define CRAWL_LIMIT  3000000u                /* items held before reading whole stops */
#define AGAIN_BIT    0x80000000u             /* in the crawl queue: read it again even if read */

/* FILE_NOTIFY_EXTENDED_INFORMATION, as documented; declared here so no SDK version is needed */
typedef struct NotifyEx {
    DWORD         next, action;
    LARGE_INTEGER created, modified, changed, accessed, allocated, size;
    DWORD         attrs, reparse;
    LARGE_INTEGER id, parent_id;
    DWORD         name_bytes;
    WCHAR         name[1];
} NotifyEx;

typedef BOOL (WINAPI* ReadChangesExFn)(HANDLE, LPVOID, DWORD, BOOL, DWORD, LPDWORD, LPOVERLAPPED, LPOVERLAPPED_COMPLETION_ROUTINE, int);
static ReadChangesExFn g_read_ex;

/* What the jobs and the watcher thread share with the tree; it outlives the tree until they let go */
typedef struct Core {
    volatile LONG refs;
    volatile LONG closing;
    HANDLE        port;
    int           comp;
} Core;

static void core_release(Core* c) {
    if (InterlockedDecrement(&c->refs) == 0) { CloseHandle(c->port); free(c); }
}

typedef struct Ext { wchar_t name[EXT_MAX]; uint8_t type; uint32_t files; } Ext;
typedef struct Root { uint32_t node; wchar_t* path; int drive; bool named; } Root;   /* drive: 0..25, -1 = a folder; named: its volume's own name shown */

struct Msg;
typedef struct Dir {
    uint32_t  node, gen, scan;               /* scan: the reading in flight, 0 = none */
    uint32_t* kids;                          /* sorted: folders first, then Explorer's order */
    uint32_t  count, cap;
    uint64_t  watch;                         /* the watcher's handle on it, 0 = not watched */
    bool      again;                         /* read again when the reading in flight is done */
    bool      queued;                        /* has changes waiting for the next flush */
    bool      subtree;                       /* its watch covers its whole region */
    uint32_t  match, unread, epoch;          /* filtering: files below that match; epoch != tree's: stale */
    GR_VEC(struct Msg*) pending;             /* changes that came while it was being read */
} Dir;

struct GrMtree {
    Core*            core;
    HANDLE           watcher;
    GrMap            watches;                /* the watcher thread's: Watch* -> 1 live */
    GR_VEC(GrMtNode) nodes;
    GR_VEC(uint32_t) free_nodes;
    GR_VEC(Dir)      dirs;
    GR_VEC(uint32_t) free_dirs;
    GR_VEC(wchar_t)  names;                  /* every name, NUL-terminated */
    GR_VEC(wchar_t)  folded;                 /* the same, lower case, same offsets */
    size_t           garbage;                /* characters of names no node uses any more */
    GR_VEC(Root)     roots;
    GR_VEC(Ext)      exts;                   /* [0] = none */
    GR_VEC(uint32_t) stack;
    GR_VEC(uint32_t) batch_adds, batch_gone;   /* apply_changes' scratch */
    GrMap            batch_map;
    GR_VEC(uint32_t) flush_dirs;             /* folders with changes for the flush on its way */
    bool             flush_posted;
    GrMap            ext_by_hash;
    uint32_t         gen;
    uint32_t         type_files[GR_MT_FILE_TYPES];
    uint64_t         files;
    uint64_t         changes;
    int              watching;
    GrMtFilter       filter;
    uint8_t*         filter_exts;
    int              filter_ext_cap;
    wchar_t          filter_text[260];
    GR_VEC(GrMtRow)  rows;
    bool             rows_dirty;
    uint32_t         version;
    uint32_t         shown_files;
    uint32_t         epoch;                  /* of the match counts */
    GR_VEC(uint32_t) crawl;                  /* folders to read whole, from crawl_head on */
    size_t           crawl_head;
    int              crawl_inflight;
    bool             limited;
    double           last_ms;
    uint32_t         last_entries;
    int              sub;
};

typedef struct Msg { GrMtree* t; int kind; uint32_t node, gen; uint64_t watch; } Msg;

static uint32_t g_topic;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_once(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    g_topic = gr_event_topic("media.tree");
    g_read_ex = (ReadChangesExFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "ReadDirectoryChangesExW");
    return TRUE;
}
uint32_t gr_mt_topic(void) { InitOnceExecuteOnce(&g_once, init_once, NULL, NULL); return g_topic; }

/* ---- Extensions and types ------------------------------------------------------------------------ */

static const struct { const wchar_t* ext; uint8_t type; } kKnown[] = {
    { L"mp4", GR_MT_VIDEO }, { L"mov", GR_MT_VIDEO }, { L"mkv", GR_MT_VIDEO }, { L"avi", GR_MT_VIDEO }, { L"mxf", GR_MT_VIDEO },
    { L"m4v", GR_MT_VIDEO }, { L"wmv", GR_MT_VIDEO }, { L"webm", GR_MT_VIDEO }, { L"mpg", GR_MT_VIDEO }, { L"mpeg", GR_MT_VIDEO },
    { L"m2ts", GR_MT_VIDEO }, { L"mts", GR_MT_VIDEO }, { L"ts", GR_MT_VIDEO }, { L"flv", GR_MT_VIDEO }, { L"3gp", GR_MT_VIDEO },
    { L"r3d", GR_MT_VIDEO }, { L"braw", GR_MT_VIDEO }, { L"ari", GR_MT_VIDEO }, { L"vob", GR_MT_VIDEO }, { L"ogv", GR_MT_VIDEO },
    { L"dv", GR_MT_VIDEO }, { L"f4v", GR_MT_VIDEO }, { L"h264", GR_MT_VIDEO }, { L"hevc", GR_MT_VIDEO }, { L"y4m", GR_MT_VIDEO },
    { L"wav", GR_MT_AUDIO }, { L"bwf", GR_MT_AUDIO }, { L"aif", GR_MT_AUDIO }, { L"aiff", GR_MT_AUDIO }, { L"mp3", GR_MT_AUDIO },
    { L"flac", GR_MT_AUDIO }, { L"ogg", GR_MT_AUDIO }, { L"opus", GR_MT_AUDIO }, { L"m4a", GR_MT_AUDIO }, { L"aac", GR_MT_AUDIO },
    { L"wma", GR_MT_AUDIO }, { L"ac3", GR_MT_AUDIO }, { L"eac3", GR_MT_AUDIO }, { L"dts", GR_MT_AUDIO }, { L"caf", GR_MT_AUDIO },
    { L"w64", GR_MT_AUDIO }, { L"rf64", GR_MT_AUDIO }, { L"mka", GR_MT_AUDIO }, { L"amr", GR_MT_AUDIO }, { L"mid", GR_MT_AUDIO },
    { L"png", GR_MT_IMAGE }, { L"jpg", GR_MT_IMAGE }, { L"jpeg", GR_MT_IMAGE }, { L"tif", GR_MT_IMAGE }, { L"tiff", GR_MT_IMAGE },
    { L"bmp", GR_MT_IMAGE }, { L"gif", GR_MT_IMAGE }, { L"webp", GR_MT_IMAGE }, { L"exr", GR_MT_IMAGE }, { L"dpx", GR_MT_IMAGE }, { L"jxr", GR_MT_IMAGE }, { L"wdp", GR_MT_IMAGE },
    { L"tga", GR_MT_IMAGE }, { L"psd", GR_MT_IMAGE }, { L"heic", GR_MT_IMAGE }, { L"heif", GR_MT_IMAGE }, { L"avif", GR_MT_IMAGE },
    { L"cr2", GR_MT_IMAGE }, { L"cr3", GR_MT_IMAGE }, { L"nef", GR_MT_IMAGE }, { L"arw", GR_MT_IMAGE }, { L"dng", GR_MT_IMAGE },
    { L"hdr", GR_MT_IMAGE }, { L"svg", GR_MT_IMAGE }, { L"jxl", GR_MT_IMAGE }, { L"ico", GR_MT_IMAGE },
    { L"srt", GR_MT_SUBTITLE }, { L"vtt", GR_MT_SUBTITLE }, { L"ass", GR_MT_SUBTITLE }, { L"ssa", GR_MT_SUBTITLE },
    { L"stl", GR_MT_SUBTITLE }, { L"scc", GR_MT_SUBTITLE }, { L"ttml", GR_MT_SUBTITLE }, { L"dfxp", GR_MT_SUBTITLE },
    { L"sup", GR_MT_SUBTITLE }, { L"smi", GR_MT_SUBTITLE },
    { L"greedy", GR_MT_PROJECT }, { L"edl", GR_MT_PROJECT }, { L"aaf", GR_MT_PROJECT }, { L"omf", GR_MT_PROJECT },
    { L"fcpxml", GR_MT_PROJECT }, { L"otio", GR_MT_PROJECT }, { L"prproj", GR_MT_PROJECT }, { L"drp", GR_MT_PROJECT },
    { L"cue", GR_MT_PROJECT }, { L"m3u", GR_MT_PROJECT }, { L"m3u8", GR_MT_PROJECT },
};

const wchar_t* gr_mt_type_name(GrMtType t) {
    static const wchar_t* const n[] = { L"Video", L"Audio", L"Image", L"Subtitles", L"Projects", L"Other", L"Folder", L"Drive", L"Place" };
    return (unsigned)t < GR_COUNT(n) ? n[t] : L"?";
}

GrMtType gr_mt_file_type(const wchar_t* path) {
    const wchar_t* dot = wcsrchr(path, L'.');
    for (size_t i = 0; dot && i < GR_COUNT(kKnown); ++i) if (!_wcsicmp(kKnown[i].ext, dot + 1)) return (GrMtType)kKnown[i].type;
    return GR_MT_OTHER;
}

static uint64_t hash_w(const wchar_t* s, int n) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n; ++i) { h ^= (uint64_t)s[i]; h *= 1099511628211ull; }
    return h == UINT64_MAX ? h - 1u : h;
}

/* The id of a (lower case) extension, made on first sight */
static uint16_t ext_id(GrMtree* t, const wchar_t* e, int n, uint64_t h) {
    if (n <= 0 || n >= EXT_MAX) return 0;
    uint64_t id;
    if (gr_map_get(&t->ext_by_hash, h, &id)) return (uint16_t)id;
    if (t->exts.count >= 65535) return 0;
    Ext x;
    memset(&x, 0, sizeof x);
    memcpy(x.name, e, (size_t)n * sizeof(wchar_t));
    x.type = GR_MT_OTHER;
    for (size_t i = 0; i < GR_COUNT(kKnown); ++i) if (!wcscmp(kKnown[i].ext, x.name)) { x.type = kKnown[i].type; break; }
    if (!gr_vec_push(&t->exts, x)) return 0;
    gr_map_put(&t->ext_by_hash, h, t->exts.count - 1u);
    return (uint16_t)(t->exts.count - 1u);
}

/* A file's extension and type, from its folded name */
static void classify(GrMtree* t, GrMtNode* n) {
    n->ext = 0;
    n->type = GR_MT_OTHER;
    if (n->flags & GR_MT_DIR) { n->type = GR_MT_FOLDER; return; }
    const wchar_t* f = t->folded.items + n->name;
    for (int k = n->name_len; k-- > 0;)
        if (f[k] == L'.') {
            const int len = n->name_len - k - 1;
            if (len > 0 && len < EXT_MAX) n->ext = ext_id(t, f + k + 1, len, hash_w(f + k + 1, len));
            break;
        }
    if (n->ext) n->type = t->exts.items[n->ext].type;
}

/* ---- Watching (one thread for every folder) ------------------------------------------------------ */

typedef struct Watch {
    OVERLAPPED ov;                           /* first: the completion gives it back */
    HANDLE     h;
    Core*      core;
    GrMtree*   t;
    uint32_t   node, gen;
    bool       closing, dead, lost, subtree;
    DWORD      buf[WATCH_BUF / sizeof(DWORD)];
} Watch;

typedef struct ChangeMsg { Msg m; uint32_t bytes; uint8_t data[]; } ChangeMsg;

static bool watch_arm(Watch* w) {
    memset(&w->ov, 0, sizeof w->ov);
    if (g_read_ex) return g_read_ex(w->h, w->buf, sizeof w->buf, w->subtree, WATCH_FILTER, NULL, &w->ov, NULL, 2) != 0;
    return ReadDirectoryChangesW(w->h, w->buf, sizeof w->buf, w->subtree, WATCH_FILTER, NULL, &w->ov, NULL) != 0;
}

static void watch_post(Watch* w, int kind, const void* data, DWORD bytes) {
    ChangeMsg* m = (ChangeMsg*)malloc(sizeof(ChangeMsg) + bytes);
    if (!m) { w->lost = true; return; }
    m->m = (Msg){ w->t, kind, w->node, w->gen, (uint64_t)(uintptr_t)w };
    m->bytes = bytes;
    if (bytes) memcpy(m->data, data, bytes);
    if (!gr_event_post(GR_EV_SCAN, 0, 0, m)) { free(m); w->lost = true; }
}

static void watch_completed(GrMtree* t, Watch* w, BOOL ok, DWORD bytes) {
    (void)t;
    if (w->closing) { CloseHandle(w->h); free(w); return; }
    if (!ok) {                               /* the folder went, or can't be watched any more */
        w->dead = true;
        CloseHandle(w->h);
        w->h = NULL;
        watch_post(w, MSG_GONE, NULL, 0);
        return;
    }
    /* Copy what came, ask for more at once (the system keeps collecting meanwhile), then hand it over.
       Nothing came: the system's buffer overflowed. No details (before Windows 10 1709): read it again. */
    const bool rescan = !bytes || bytes > WATCH_BUF || w->lost || !g_read_ex;
    ChangeMsg* m = (ChangeMsg*)malloc(sizeof(ChangeMsg) + (rescan ? 0 : bytes));
    if (m) {
        m->m = (Msg){ w->t, rescan ? MSG_RESCAN : MSG_CHANGES, w->node, w->gen, (uint64_t)(uintptr_t)w };
        m->bytes = rescan ? 0 : bytes;
        if (!rescan) memcpy(m->data, w->buf, bytes);
    }
    w->lost = false;
    if (!watch_arm(w)) {
        free(m);
        w->dead = true;
        CloseHandle(w->h);
        w->h = NULL;
        watch_post(w, MSG_GONE, NULL, 0);
        return;
    }
    if (!m || !gr_event_post(GR_EV_SCAN, 0, 0, m)) { free(m); w->lost = true; }
}

static DWORD WINAPI watcher_main(void* arg) {
    GrMtree* t = (GrMtree*)arg;
    HANDLE port = t->core->port;
    int pending = -1;                        /* -1: running; else closing watches still to come back */
    for (;;) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* ov = NULL;
        const BOOL ok = GetQueuedCompletionStatus(port, &bytes, &key, &ov, pending < 0 ? INFINITE : 2000);
        if (!ok && !ov) { if (pending >= 0) break; continue; }       /* timed out while closing */
        Watch* w = (Watch*)ov;
        if (key == KEY_ADD) { gr_map_put(&t->watches, (uint64_t)(uintptr_t)w, 1); continue; }
        if (key == KEY_REMOVE) {
            uint64_t live = 0;
            if (!gr_map_get(&t->watches, (uint64_t)(uintptr_t)w, &live) || !live) continue;
            gr_map_put(&t->watches, (uint64_t)(uintptr_t)w, 0);
            if (w->dead) free(w);
            else { w->closing = true; CancelIoEx(w->h, &w->ov); }
            continue;
        }
        if (key == KEY_QUIT) {
            pending = 0;
            for (size_t i = 0; i < t->watches.cap; ++i) {
                if (t->watches.keys[i] == UINT64_MAX || !t->watches.vals[i]) continue;
                Watch* x = (Watch*)(uintptr_t)t->watches.keys[i];
                t->watches.vals[i] = 0;
                if (x->dead) free(x);
                else { x->closing = true; CancelIoEx(x->h, &x->ov); pending++; }
            }
            if (!pending) break;
            continue;
        }
        if (key == KEY_WATCH) {
            const bool was_closing = w->closing;
            watch_completed(t, w, ok, bytes);
            if (was_closing && pending > 0 && --pending == 0) break;
        }
    }
    gr_map_free(&t->watches);
    return 0;
}

static void watch_remove(GrMtree* t, uint64_t watch) {
    if (watch) PostQueuedCompletionStatus(t->core->port, 0, KEY_REMOVE, (LPOVERLAPPED)(uintptr_t)watch);
}

/* ---- Reading a folder (a background job) --------------------------------------------------------- */

typedef struct Entry { uint32_t name, len, key, key_len, attrs, tag, ext_at, ext_len; uint64_t ext_hash, size; int64_t mtime; } Entry;

typedef struct Scan {
    Msg       m;                             /* m.gen: the folder's generation */
    Core*     core;
    uint32_t  scan;
    bool      arm;
    bool      subtree;                       /* the watch it arms covers the whole region */
    bool      stream;                        /* a first reading: handed over in pieces as it goes */
    bool      part;                          /* one of those pieces, not the end */
    bool      crawl;                         /* read for a region (counted in crawl_inflight) */
    DWORD     error;
    double    ms;
    uint32_t  n;
    Entry*    e;
    uint32_t* order;
    wchar_t*  names;                         /* NUL-terminated; the folded copies follow at + names_len */
    size_t    names_len;
    uint8_t*  keys;
    wchar_t   path[1];                       /* "\\?\C:\..." */
} Scan;

static void scan_free(Scan* s) { free(s->e); free(s->names); free(s->keys); free(s->order); free(s); }

static int key_cmp(const Entry* a, const Entry* b, const uint8_t* keys) {
    const bool da = (a->attrs & FILE_ATTRIBUTE_DIRECTORY) != 0, db = (b->attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (da != db) return da ? -1 : 1;
    const uint32_t n = GR_MIN(a->key_len, b->key_len);
    const int c = memcmp(keys + a->key, keys + b->key, n);
    return c ? c : (int)a->key_len - (int)b->key_len;
}

/* A stable bottom-up merge sort of indices */
static void sort_idx(uint32_t* a, uint32_t* tmp, uint32_t n, const Entry* e, const uint8_t* keys) {
    uint32_t* src = a;
    uint32_t* dst = tmp;
    for (uint32_t w = 1; w < n; w *= 2) {
        for (uint32_t lo = 0; lo < n; lo += 2 * w) {
            const uint32_t mid = GR_MIN(lo + w, n), hi = GR_MIN(lo + 2 * w, n);
            uint32_t i = lo, j = mid, k = lo;
            while (i < mid && j < hi) dst[k++] = key_cmp(&e[src[j]], &e[src[i]], keys) < 0 ? src[j++] : src[i++];
            while (i < mid) dst[k++] = src[i++];
            while (j < hi) dst[k++] = src[j++];
        }
        uint32_t* s = src; src = dst; dst = s;
    }
    if (src != a) memcpy(a, src, (size_t)n * sizeof(uint32_t));
}

/* Watch first, then read: whatever changes during the reading arrives as a change after it */
static void scan_arm(Scan* s) {
    if (!s->arm || s->core->closing) return;
    Watch* w = (Watch*)calloc(1, sizeof *w);
    if (!w) return;
    w->core = s->core;
    w->t = s->m.t;
    w->node = s->m.node;
    w->gen = s->m.gen;
    w->subtree = s->subtree;
    w->h = CreateFileW(s->path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if (w->h == INVALID_HANDLE_VALUE) { free(w); return; }
    if (!CreateIoCompletionPort(w->h, s->core->port, KEY_WATCH, 0) || !watch_arm(w)) { CloseHandle(w->h); free(w); return; }
    PostQueuedCompletionStatus(s->core->port, 0, KEY_ADD, &w->ov);
    s->m.watch = (uint64_t)(uintptr_t)w;
}

static void scan_dropped(void* arg) {
    Scan* s = (Scan*)arg;
    core_release(s->core);
    scan_free(s);
}

/* The folded copy for searching, the extensions, and sort keys (numbers by value, any case), then the order */
static void scan_prepare(Scan* s) {
    const size_t nl = s->names_len;
    wchar_t* both = (wchar_t*)realloc(s->names, (nl * 2 + 1) * sizeof(wchar_t));
    if (!both) { s->error = ERROR_NOT_ENOUGH_MEMORY; return; }
    s->names = both;
    if (nl) LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING, both, (int)nl, both + nl, (int)nl, NULL, NULL, 0);
    for (uint32_t i = 0; i < s->n; ++i) {
        Entry* e = &s->e[i];
        if (e->attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
        const wchar_t* f = both + nl + e->name;
        for (uint32_t k = e->len; k-- > 0;) if (f[k] == L'.') { e->ext_at = k + 1; e->ext_len = e->len - k - 1; break; }
        if (e->ext_len && e->ext_len < EXT_MAX) e->ext_hash = hash_w(f + e->ext_at, (int)e->ext_len);
        else e->ext_len = 0;
    }
    size_t kcap = (size_t)s->n * 48 + 64, kl = 0;
    s->keys = (uint8_t*)malloc(kcap);
    for (uint32_t i = 0; s->keys && i < s->n; ++i) {
        Entry* e = &s->e[i];
        for (;;) {
            const int r = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_SORTKEY | SORT_FLAGS, s->names + e->name, (int)e->len,
                                        (LPWSTR)(s->keys + kl), (int)(kcap - kl), NULL, NULL, 0);
            if (r > 0) { e->key = (uint32_t)kl; e->key_len = (uint32_t)r; kl += (size_t)r; break; }
            uint8_t* nk = (uint8_t*)realloc(s->keys, kcap * 2);
            if (!nk) { e->key = 0; e->key_len = 0; break; }
            s->keys = nk; kcap *= 2;
        }
    }
    s->order = (uint32_t*)malloc((size_t)(s->n ? s->n : 1) * 2 * sizeof(uint32_t));
    if (s->order) {
        for (uint32_t i = 0; i < s->n; ++i) s->order[i] = i;
        if (s->keys) sort_idx(s->order, s->order + s->n, s->n, s->e, s->keys);
    }
}

static void scan_job(void* arg) {
    Scan* s = (Scan*)arg;
    Core* core = s->core;
    const int64_t t0 = gr_clock_ticks();
    int64_t last_post = t0;
    bool posted = false;
    scan_arm(s);
    size_t cap_e = 256, cap_n = 8192, nl = 0;
    s->e = (Entry*)malloc(cap_e * sizeof(Entry));
    s->names = (wchar_t*)malloc(cap_n * sizeof(wchar_t));
    static __thread wchar_t pattern[32768];
    const size_t pl = wcslen(s->path);
    if (!s->e || !s->names || pl + 3 >= GR_COUNT(pattern)) { s->error = ERROR_NOT_ENOUGH_MEMORY; goto done; }
    memcpy(pattern, s->path, pl * sizeof(wchar_t));
    size_t at = pl;
    if (at && pattern[at - 1] != L'\\') pattern[at++] = L'\\';
    pattern[at++] = L'*';
    pattern[at] = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) { s->error = GetLastError(); goto done; }
    do {
        const wchar_t* nm = fd.cFileName;
        if (nm[0] == L'.' && (!nm[1] || (nm[1] == L'.' && !nm[2]))) continue;
        /* A first reading that takes a while is handed over in pieces: what was read shows at once */
        if (s->stream && s->n && (s->n & 511) == 0 && !core->closing &&
            gr_clock_ticks_ms(gr_clock_ticks() - last_post) > (posted ? 50.0 : 30.0)) {
            Scan* p = (Scan*)calloc(1, sizeof(Scan));
            Entry* ne = (Entry*)malloc(cap_e * sizeof(Entry));
            wchar_t* nn = (wchar_t*)malloc(cap_n * sizeof(wchar_t));
            if (p && ne && nn) {
                p->m = s->m;
                p->m.watch = 0;
                p->scan = s->scan;
                p->stream = p->part = true;
                p->e = s->e; p->n = s->n;
                p->names = s->names; p->names_len = nl;
                s->e = ne; s->names = nn; s->n = 0; nl = 0;
                scan_prepare(p);
                if (!gr_event_post_retry(GR_EV_SCAN, 0, 0, p, 10000)) scan_free(p);
                posted = true;
                last_post = gr_clock_ticks();
            } else { free(p); free(ne); free(nn); }
        }
        const size_t len = wcslen(nm);
        if (s->n == cap_e) {
            Entry* ne = (Entry*)realloc(s->e, cap_e * 2 * sizeof(Entry));
            if (!ne) { s->error = ERROR_NOT_ENOUGH_MEMORY; break; }
            s->e = ne; cap_e *= 2;
        }
        if (nl + len + 1 > cap_n) {
            while (nl + len + 1 > cap_n) cap_n *= 2;
            wchar_t* nn = (wchar_t*)realloc(s->names, cap_n * sizeof(wchar_t));
            if (!nn) { s->error = ERROR_NOT_ENOUGH_MEMORY; break; }
            s->names = nn;
        }
        Entry* e = &s->e[s->n++];
        memset(e, 0, sizeof *e);
        e->name = (uint32_t)nl;
        e->len = (uint32_t)len;
        e->attrs = fd.dwFileAttributes;
        e->tag = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ? fd.dwReserved0 : 0;
        e->size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        e->mtime = (int64_t)(((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime);
        memcpy(s->names + nl, nm, (len + 1) * sizeof(wchar_t));
        nl += len + 1;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    s->names_len = nl;
    scan_prepare(s);
done:
    s->ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
    s->core = NULL;
    if (!gr_event_post_retry(GR_EV_SCAN, 0, 0, s, 10000)) {
        if (s->m.watch) PostQueuedCompletionStatus(core->port, 0, KEY_REMOVE, (LPOVERLAPPED)(uintptr_t)s->m.watch);
        scan_free(s);
    }
    core_release(core);
}

/* ---- Nodes, names, folders ----------------------------------------------------------------------- */

static uint32_t add_name(GrMtree* t, const wchar_t* s, size_t n, const wchar_t* folded) {
    const uint32_t at = (uint32_t)t->names.count;
    if (!gr_vec_reserve(&t->names, t->names.count + n + 1) || !gr_vec_reserve(&t->folded, t->folded.count + n + 1)) return 0;
    memcpy(t->names.items + at, s, n * sizeof(wchar_t));
    t->names.items[at + n] = 0;
    t->names.count += n + 1;
    if (folded) memcpy(t->folded.items + at, folded, n * sizeof(wchar_t));
    else if (n) LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING, s, (int)n, t->folded.items + at, (int)n, NULL, NULL, 0);
    t->folded.items[at + n] = 0;
    t->folded.count += n + 1;
    return at;
}

static void count_file(GrMtree* t, const GrMtNode* n, int sign) {
    if (n->flags & GR_MT_DIR) return;
    t->files += (uint64_t)(int64_t)sign;
    if (n->type < GR_MT_FILE_TYPES) t->type_files[n->type] += (uint32_t)sign;
    if (n->ext && n->ext < t->exts.count) t->exts.items[n->ext].files += (uint32_t)sign;
}

static uint32_t new_node(GrMtree* t) {
    uint32_t id;
    if (t->free_nodes.count) id = t->free_nodes.items[--t->free_nodes.count];
    else {
        if (!gr_vec_reserve(&t->nodes, t->nodes.count + 1)) return GR_MT_NONE;
        id = (uint32_t)t->nodes.count++;
    }
    GrMtNode* n = &t->nodes.items[id];
    memset(n, 0, sizeof *n);
    n->parent = GR_MT_NONE;
    n->dir = GR_MT_NONE;
    return id;
}

static uint32_t new_dir(GrMtree* t, uint32_t node) {
    uint32_t id;
    if (t->free_dirs.count) id = t->free_dirs.items[--t->free_dirs.count];
    else {
        if (!gr_vec_reserve(&t->dirs, t->dirs.count + 1)) return GR_MT_NONE;
        id = (uint32_t)t->dirs.count++;
    }
    Dir* d = &t->dirs.items[id];
    memset(d, 0, sizeof *d);
    d->node = node;
    d->gen = ++t->gen;
    t->nodes.items[node].dir = id;
    return id;
}

static void free_dir(GrMtree* t, uint32_t id) {
    Dir* d = &t->dirs.items[id];
    if (d->watch) { watch_remove(t, d->watch); t->watching--; }
    for (size_t i = 0; i < d->pending.count; ++i) free(d->pending.items[i]);
    gr_vec_free(&d->pending);
    free(d->kids);
    memset(d, 0, sizeof *d);                 /* gen 0: anything still on its way for it is stale */
    gr_vec_push(&t->free_dirs, id);
}

/* A node and everything below it */
static void free_subtree(GrMtree* t, uint32_t id) {
    gr_vec_clear(&t->stack);
    gr_vec_push(&t->stack, id);
    while (t->stack.count) {
        const uint32_t k = t->stack.items[--t->stack.count];
        GrMtNode* n = &t->nodes.items[k];
        if (n->flags & GR_MT_DEAD) continue;
        if (n->dir != GR_MT_NONE) {
            Dir* d = &t->dirs.items[n->dir];
            if (gr_vec_reserve(&t->stack, t->stack.count + d->count)) {
                memcpy(t->stack.items + t->stack.count, d->kids, d->count * sizeof(uint32_t));
                t->stack.count += d->count;
            }
            free_dir(t, n->dir);
            n = &t->nodes.items[k];
        }
        count_file(t, n, -1);
        t->garbage += (size_t)n->name_len + 1u;
        n->flags = GR_MT_DEAD;
        n->dir = GR_MT_NONE;
        gr_vec_push(&t->free_nodes, k);
    }
}

/* The name pool, without the names of nodes that went, once those are most of it */
static void compact_names(GrMtree* t) {
    if (t->garbage < (1u << 20) || t->garbage * 2 < t->names.count) return;
    GR_VEC(wchar_t) names = { 0 };
    GR_VEC(wchar_t) folded = { 0 };
    if (!gr_vec_reserve(&names, t->names.count - t->garbage + 16) || !gr_vec_reserve(&folded, t->names.count - t->garbage + 16)) {
        gr_vec_free(&names); gr_vec_free(&folded);
        return;
    }
    for (size_t i = 0; i < t->nodes.count; ++i) {
        GrMtNode* n = &t->nodes.items[i];
        if (n->flags & GR_MT_DEAD) continue;
        const size_t len = (size_t)n->name_len + 1u;
        memcpy(names.items + names.count, t->names.items + n->name, len * sizeof(wchar_t));
        memcpy(folded.items + folded.count, t->folded.items + n->name, len * sizeof(wchar_t));
        n->name = (uint32_t)names.count;
        names.count += len;
        folded.count += len;
    }
    gr_vec_free(&t->names); gr_vec_free(&t->folded);
    t->names.items = names.items; t->names.count = names.count; t->names.cap = names.cap;
    t->folded.items = folded.items; t->folded.count = folded.count; t->folded.cap = folded.cap;
    t->garbage = 0;
}

static void changed(GrMtree* t) {
    t->rows_dirty = true;
    gr_event_post(gr_mt_topic(), (uint64_t)(uintptr_t)t, 1, NULL);
}

/* ---- Sorted children ----------------------------------------------------------------------------- */

static int cmp_node(const GrMtree* t, uint32_t id, const wchar_t* name, int len, bool is_dir) {
    const GrMtNode* n = &t->nodes.items[id];
    const bool nd = (n->flags & GR_MT_DIR) != 0;
    if (nd != is_dir) return nd ? -1 : 1;
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, SORT_FLAGS, t->names.items + n->name, n->name_len, name, len, NULL, NULL, 0) - CSTR_EQUAL;
}

/* The first place whose name doesn't sort before this one */
static uint32_t lower_bound(const GrMtree* t, const Dir* d, const wchar_t* name, int len, bool is_dir) {
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (cmp_node(t, d->kids[mid], name, len, is_dir) < 0) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static bool insert_child(GrMtree* t, Dir* d, uint32_t id) {
    const GrMtNode* n = &t->nodes.items[id];
    const uint32_t at = lower_bound(t, d, t->names.items + n->name, n->name_len, (n->flags & GR_MT_DIR) != 0);
    if (d->count == d->cap) {
        const uint32_t cap = d->cap ? d->cap + d->cap / 2 + 16 : 16;
        uint32_t* k = (uint32_t*)realloc(d->kids, cap * sizeof(uint32_t));
        if (!k) return false;
        d->kids = k;
        d->cap = cap;
    }
    memmove(d->kids + at + 1, d->kids + at, (d->count - at) * sizeof(uint32_t));
    d->kids[at] = id;
    d->count++;
    return true;
}

static void remove_child_at(Dir* d, uint32_t at) {
    memmove(d->kids + at, d->kids + at + 1, (d->count - at - 1) * sizeof(uint32_t));
    d->count--;
}

/* ---- Applying what was read, and what changed ---------------------------------------------------- */

static Dir* dir_of_msg(GrMtree* t, const Msg* m) {
    if (m->node >= t->nodes.count) return NULL;
    const GrMtNode* n = &t->nodes.items[m->node];
    if ((n->flags & GR_MT_DEAD) || n->dir == GR_MT_NONE) return NULL;
    Dir* d = &t->dirs.items[n->dir];
    return d->gen == m->gen ? d : NULL;
}

static bool start_read_ex(GrMtree* t, uint32_t node, bool crawl);
static void start_read(GrMtree* t, uint32_t node) { start_read_ex(t, node, false); }
static void crawl_pump(GrMtree* t);
static void make_region(GrMtree* t, uint32_t node);

static void set_attrs(GrMtNode* n, DWORD attrs, DWORD tag) {
    if (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) n->flags |= GR_MT_HIDDEN;
    else n->flags &= (uint16_t)~GR_MT_HIDDEN;
    /* Junctions and symbolic links: following them could loop, and a region's watch doesn't cross them.
       Other reparse points (cloud placeholders: OneDrive, Google Drive) are ordinary folders here. */
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
        (tag == IO_REPARSE_TAG_MOUNT_POINT || tag == IO_REPARSE_TAG_SYMLINK)) n->flags |= GR_MT_LINK;
}

/* What changed in a folder changes the match counts on the way up */
static void touch(GrMtree* t, uint32_t node) {
    for (int guard = 0; node < t->nodes.count && guard < 8192; ++guard) {
        const GrMtNode* n = &t->nodes.items[node];
        if (n->dir != GR_MT_NONE) t->dirs.items[n->dir].epoch = 0;
        if (n->flags & GR_MT_ROOT) break;
        node = n->parent;
    }
}

/* A folder a region reads by itself */
static bool crawlable(const GrMtree* t, const GrMtNode* c) {
    if ((c->flags & (GR_MT_DIR | GR_MT_DEEP)) != (GR_MT_DIR | GR_MT_DEEP) || (c->flags & (GR_MT_LINK | GR_MT_DEAD | GR_MT_ERROR))) return false;
    if ((c->flags & GR_MT_HIDDEN) && !t->filter.hidden) return false;
    const wchar_t* f = t->folded.items + c->name;
    return f[0] != L'.' && wcscmp(f, L"node_modules") && wcscmp(f, L"$recycle.bin") && wcscmp(f, L"system volume information");
}

static void crawl_add(GrMtree* t, uint32_t node, bool again) { gr_vec_push(&t->crawl, node | (again ? AGAIN_BIT : 0u)); }

/* After a region's folder is read: its subfolders belong to the region, and are read in turn */
static void deep_children(GrMtree* t, uint32_t node) {
    const GrMtNode* n = &t->nodes.items[node];
    if (!(n->flags & GR_MT_DEEP) || n->dir == GR_MT_NONE) return;
    const Dir* d = &t->dirs.items[n->dir];
    for (uint32_t i = 0; i < d->count; ++i) {
        GrMtNode* c = &t->nodes.items[d->kids[i]];
        if (!(c->flags & GR_MT_DIR) || (c->flags & GR_MT_LINK)) continue;
        c->flags |= GR_MT_DEEP;
        if (!(c->flags & (GR_MT_LOADED | GR_MT_LOADING)) && crawlable(t, c)) crawl_add(t, d->kids[i], false);
    }
}

/* Changes come in batches (one per completion: up to 64 KB of records). Additions and removals are
   collected and put in place once at the end, in one pass over the folder's list: a burst of thousands
   costs one pass, not one per file. Renames and edits are applied as they come. */
#define FLAG_GOING (1u << 15)                /* removed in this batch; freed at its end */

static GrMtree* g_cmp_tree;                  /* for qsort, on the window's thread only */
static int cmp_ids(const void* a, const void* b) {
    const GrMtNode* n = &g_cmp_tree->nodes.items[*(const uint32_t*)b];
    return cmp_node(g_cmp_tree, *(const uint32_t*)a, g_cmp_tree->names.items + n->name, n->name_len, (n->flags & GR_MT_DIR) != 0);
}

static uint64_t fold_hash(const wchar_t* s, int n) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n; ++i) { h ^= (uint64_t)towlower(s[i]); h *= 1099511628211ull; }
    return h == UINT64_MAX ? h - 1u : h;
}

/* A child by name: in the list (*at = its place) or added in this batch (*at = UINT32_MAX) */
static uint32_t lookup(GrMtree* t, const Dir* d, const wchar_t* name, int len, uint32_t* at) {
    *at = UINT32_MAX;
    for (int pass = 0; pass < 2; ++pass) {
        const bool is_dir = pass == 0;
        for (uint32_t i = lower_bound(t, d, name, len, is_dir); i < d->count && cmp_node(t, d->kids[i], name, len, is_dir) == 0; ++i) {
            const GrMtNode* n = &t->nodes.items[d->kids[i]];
            if (n->flags & FLAG_GOING) continue;
            if (CompareStringOrdinal(t->names.items + n->name, n->name_len, name, len, TRUE) == CSTR_EQUAL) { *at = i; return d->kids[i]; }
        }
    }
    uint64_t id;
    if (t->batch_map.count && gr_map_get(&t->batch_map, fold_hash(name, len), &id) && id != GR_MT_NONE) {
        const GrMtNode* n = &t->nodes.items[id];
        if (!(n->flags & FLAG_GOING) && CompareStringOrdinal(t->names.items + n->name, n->name_len, name, len, TRUE) == CSTR_EQUAL) return (uint32_t)id;
    }
    return GR_MT_NONE;
}

static void rename_node(GrMtree* t, uint32_t id, const wchar_t* name, int len) {
    GrMtNode* n = &t->nodes.items[id];
    count_file(t, n, -1);
    t->garbage += (size_t)n->name_len + 1u;
    const uint32_t nm = add_name(t, name, (size_t)len, NULL);
    n = &t->nodes.items[id];
    n->name = nm;
    n->name_len = (uint16_t)len;
    classify(t, n);
    count_file(t, n, +1);
}

static void update_node(GrMtNode* n, const NotifyEx* r) {
    if (r->attrs) set_attrs(n, r->attrs, r->reparse);
    if (!(n->flags & GR_MT_DIR)) n->size = (uint64_t)r->size.QuadPart;
    n->mtime = r->modified.QuadPart;
}

static void apply_changes(GrMtree* t, uint32_t dir_id, ChangeMsg* const* msgs, size_t nmsgs) {
    gr_vec_clear(&t->batch_adds);
    gr_vec_clear(&t->batch_gone);
    gr_map_clear(&t->batch_map);
    uint32_t renamed = GR_MT_NONE;           /* taken out by "old name", waiting for its new one */
    bool renamed_added = false;              /* ... and it was one of this batch's additions */
    for (size_t mi = 0; mi < nmsgs; ++mi) {
    const ChangeMsg* m = msgs[mi];
    uint32_t off = 0;
    for (;;) {
        if (off + offsetof(NotifyEx, name) > m->bytes) break;
        const NotifyEx* r = (const NotifyEx*)(m->data + off);
        if (off + offsetof(NotifyEx, name) + r->name_bytes > m->bytes) break;
        const wchar_t* name = r->name;
        const int len = (int)(r->name_bytes / sizeof(WCHAR));
        Dir* d = &t->dirs.items[dir_id];
        uint32_t at;
        const uint32_t found = len > 0 ? lookup(t, d, name, len, &at) : GR_MT_NONE;
        t->changes++;
        switch (r->action) {
            case FILE_ACTION_ADDED: {
                if (found != GR_MT_NONE) { update_node(&t->nodes.items[found], r); break; }
                const uint32_t id = new_node(t);
                if (id == GR_MT_NONE) break;
                const uint32_t nm = add_name(t, name, (size_t)len, NULL);
                GrMtNode* n = &t->nodes.items[id];
                n->parent = t->dirs.items[dir_id].node;
                n->name = nm;
                n->name_len = (uint16_t)len;
                if (r->attrs & FILE_ATTRIBUTE_DIRECTORY) n->flags |= GR_MT_DIR;
                classify(t, n);
                update_node(n, r);
                count_file(t, n, +1);
                gr_vec_push(&t->batch_adds, id);
                gr_map_put(&t->batch_map, fold_hash(name, len), id);
                break;
            }
            case FILE_ACTION_REMOVED:
                if (found != GR_MT_NONE) {
                    t->nodes.items[found].flags |= FLAG_GOING;
                    gr_vec_push(&t->batch_gone, found);
                }
                break;
            case FILE_ACTION_MODIFIED:
                if (found != GR_MT_NONE) update_node(&t->nodes.items[found], r);
                break;
            case FILE_ACTION_RENAMED_OLD_NAME:
                if (renamed != GR_MT_NONE && !renamed_added) free_subtree(t, renamed);
                renamed = found;
                renamed_added = found != GR_MT_NONE && at == UINT32_MAX;
                if (found != GR_MT_NONE && at != UINT32_MAX) remove_child_at(d, at);
                break;
            case FILE_ACTION_RENAMED_NEW_NAME:
                if (renamed == GR_MT_NONE && found != GR_MT_NONE) {    /* already here (told twice): brought up to date */
                    update_node(&t->nodes.items[found], r);
                    break;
                }
                if (found != GR_MT_NONE && found != renamed) {          /* it replaced a file of that name */
                    t->nodes.items[found].flags |= FLAG_GOING;
                    gr_vec_push(&t->batch_gone, found);
                }
                if (renamed == GR_MT_NONE) {                            /* moved in from elsewhere: new here */
                    const uint32_t id = new_node(t);
                    if (id == GR_MT_NONE) break;
                    const uint32_t nm = add_name(t, name, (size_t)len, NULL);
                    GrMtNode* n = &t->nodes.items[id];
                    n->parent = t->dirs.items[dir_id].node;
                    n->name = nm;
                    n->name_len = (uint16_t)len;
                    if (r->attrs & FILE_ATTRIBUTE_DIRECTORY) n->flags |= GR_MT_DIR;
                    classify(t, n);
                    update_node(n, r);
                    count_file(t, n, +1);
                    gr_vec_push(&t->batch_adds, id);
                    gr_map_put(&t->batch_map, fold_hash(name, len), id);
                    break;
                }
                rename_node(t, renamed, name, len);
                update_node(&t->nodes.items[renamed], r);
                if (renamed_added) gr_map_put(&t->batch_map, fold_hash(name, len), renamed);   /* placed with the rest */
                else insert_child(t, &t->dirs.items[dir_id], renamed);
                renamed = GR_MT_NONE;
                break;
        }
        if (!r->next) break;
        off += r->next;
    }
    }
    if (renamed != GR_MT_NONE) {             /* moved somewhere not watched here */
        t->nodes.items[renamed].flags |= FLAG_GOING;
        if (!renamed_added) { t->nodes.items[renamed].flags &= (uint16_t)~FLAG_GOING; free_subtree(t, renamed); }
        else gr_vec_push(&t->batch_gone, renamed);
    }
    touch(t, t->dirs.items[dir_id].node);
    /* Folders made in a region are part of it, and are read */
    if (t->nodes.items[t->dirs.items[dir_id].node].flags & GR_MT_DEEP)
        for (size_t i = 0; i < t->batch_adds.count; ++i) {
            GrMtNode* c = &t->nodes.items[t->batch_adds.items[i]];
            if (!(c->flags & GR_MT_DIR) || (c->flags & (GR_MT_LINK | FLAG_GOING))) continue;
            c->flags |= GR_MT_DEEP;
            if (crawlable(t, c)) crawl_add(t, t->batch_adds.items[i], false);
        }
    if (!t->batch_adds.count && !t->batch_gone.count) { gr_map_clear(&t->batch_map); return; }

    Dir* d = &t->dirs.items[dir_id];
    uint32_t adds = 0;
    for (size_t i = 0; i < t->batch_adds.count; ++i)
        if (!(t->nodes.items[t->batch_adds.items[i]].flags & FLAG_GOING)) t->batch_adds.items[adds++] = t->batch_adds.items[i];
    if (adds + t->batch_gone.count <= 64) {
        /* A few: each one moved into or out of its place */
        for (size_t i = 0; i < t->batch_gone.count; ++i) {
            const uint32_t id = t->batch_gone.items[i];
            const GrMtNode* n = &t->nodes.items[id];
            for (uint32_t k = lower_bound(t, d, t->names.items + n->name, n->name_len, (n->flags & GR_MT_DIR) != 0); k < d->count; ++k)
                if (d->kids[k] == id) { remove_child_at(d, k); break; }
        }
        for (uint32_t a = 0; a < adds; ++a) insert_child(t, &t->dirs.items[dir_id], t->batch_adds.items[a]);
    } else {
    /* Many: one pass, what stays with the additions merged in at their places */
    if (adds > 1) { g_cmp_tree = t; qsort(t->batch_adds.items, adds, sizeof(uint32_t), cmp_ids); }
    const uint32_t cap = d->count + adds + (d->count + adds) / 8u + 16u;
    uint32_t* kids = (uint32_t*)malloc(cap * sizeof(uint32_t));
    if (kids) {
        uint32_t k = 0, from = 0;
        for (uint32_t a = 0; a <= adds; ++a) {
            uint32_t to = d->count;
            if (a < adds) {
                const GrMtNode* n = &t->nodes.items[t->batch_adds.items[a]];
                to = GR_MAX(from, lower_bound(t, d, t->names.items + n->name, n->name_len, (n->flags & GR_MT_DIR) != 0));
            }
            for (uint32_t i = from; i < to; ++i) if (!(t->nodes.items[d->kids[i]].flags & FLAG_GOING)) kids[k++] = d->kids[i];
            from = to;
            if (a < adds) kids[k++] = t->batch_adds.items[a];
        }
        free(d->kids);
        d->kids = kids;
        d->count = k;
        d->cap = cap;
    }
    }
    for (size_t i = 0; i < t->batch_gone.count; ++i) {
        const uint32_t id = t->batch_gone.items[i];
        t->nodes.items[id].flags &= (uint16_t)~FLAG_GOING;
        free_subtree(t, id);
    }
    gr_map_clear(&t->batch_map);             /* lookups outside a batch never see its names */
}
static void handle(GrMtree* t, uint32_t dir_id, Msg* m);

/* The folder a region's change names ("a\b" below the region), if it is read; GR_MT_NONE if not */
static uint32_t resolve(GrMtree* t, uint32_t node, const wchar_t* p, int len) {
    int s = 0;
    for (;;) {
        const GrMtNode* n = &t->nodes.items[node];
        if (n->dir == GR_MT_NONE) return GR_MT_NONE;
        if (s >= len) return n->dir;
        int e = s;
        while (e < len && p[e] != L'\\') e++;
        uint32_t at;
        const uint32_t k = lookup(t, &t->dirs.items[n->dir], p + s, e - s, &at);
        if (k == GR_MT_NONE || !(t->nodes.items[k].flags & GR_MT_DIR)) return GR_MT_NONE;
        node = k;
        s = e + 1;
    }
}

static void deliver(GrMtree* t, uint32_t dir_id, const uint8_t* data, size_t bytes) {
    ChangeMsg* cm = (ChangeMsg*)malloc(sizeof(ChangeMsg) + bytes);
    if (!cm) return;
    const Dir* d = &t->dirs.items[dir_id];
    cm->m = (Msg){ t, MSG_LOCAL, d->node, d->gen, d->watch };
    cm->bytes = (uint32_t)bytes;
    memcpy(cm->data, data, bytes);
    if (d->scan) { if (!gr_vec_push(&t->dirs.items[dir_id].pending, (Msg*)cm)) free(cm); return; }
    handle(t, dir_id, (Msg*)cm);
}

/* A region's changes, split by the folder they happened in: each folder gets its own batch, in order,
   with names cut down to the last part. Changes in folders not read yet are dropped: reading them will
   find what they did. */
static void dispatch(GrMtree* t, uint32_t root_dir, const ChangeMsg* m) {
    const uint32_t root = t->dirs.items[root_dir].node;
    uint8_t* buf = NULL;
    size_t used = 0, cap = 0, last = 0;
    uint32_t cur = GR_MT_NONE;
    bool any = false;
    uint32_t off = 0;
    for (;;) {
        if (off + offsetof(NotifyEx, name) > m->bytes) break;
        const NotifyEx* r = (const NotifyEx*)(m->data + off);
        if (off + offsetof(NotifyEx, name) + r->name_bytes > m->bytes) break;
        const wchar_t* nm = r->name;
        const int len = (int)(r->name_bytes / sizeof(WCHAR));
        int cut = len;
        while (cut > 0 && nm[cut - 1] != L'\\') cut--;
        uint32_t dir = resolve(t, root, nm, cut > 0 ? cut - 1 : 0);
        if (dir != GR_MT_NONE && dir != root_dir && t->dirs.items[dir].watch) dir = GR_MT_NONE;   /* watched by itself */
        if (dir != cur && any) { deliver(t, cur, buf, used); used = 0; any = false; }
        cur = dir;
        if (dir != GR_MT_NONE && len > cut) {
            const size_t leaf = (size_t)(len - cut) * sizeof(WCHAR);
            const size_t rec = (offsetof(NotifyEx, name) + leaf + 7u) & ~(size_t)7u;
            if (used + rec > cap) {
                const size_t nc = GR_MAX(cap * 2, used + rec + 4096);
                uint8_t* nb = (uint8_t*)realloc(buf, nc);
                if (!nb) break;
                buf = nb; cap = nc;
            }
            NotifyEx* o = (NotifyEx*)(buf + used);
            memcpy(o, r, offsetof(NotifyEx, name));
            o->next = 0;
            o->name_bytes = (DWORD)leaf;
            memcpy(o->name, nm + cut, leaf);
            if (any) ((NotifyEx*)(buf + last))->next = (DWORD)(used - last);
            last = used;
            used += rec;
            any = true;
        }
        if (!r->next) break;
        off += r->next;
    }
    if (any) deliver(t, cur, buf, used);
    free(buf);
}

/* Every folder of a region read already, read again (its watch lost track) */
static void region_reread(GrMtree* t, uint32_t root) {
    gr_vec_clear(&t->stack);
    gr_vec_push(&t->stack, root);
    while (t->stack.count) {
        const uint32_t k = t->stack.items[--t->stack.count];
        const GrMtNode* n = &t->nodes.items[k];
        if (!(n->flags & GR_MT_DIR) || n->dir == GR_MT_NONE || !(n->flags & GR_MT_LOADED)) continue;
        crawl_add(t, k, true);
        const Dir* d = &t->dirs.items[n->dir];
        for (uint32_t i = 0; i < d->count; ++i)
            if ((t->nodes.items[d->kids[i]].flags & (GR_MT_DIR | GR_MT_LINK)) == GR_MT_DIR) gr_vec_push(&t->stack, d->kids[i]);
    }
}

/* A folder became a region's top: the watches inside it go (the region's covers them), every folder in it
   joins the region, and those not read yet are read */
static void region_adopt(GrMtree* t, uint32_t root) {
    gr_vec_clear(&t->stack);
    const GrMtNode* rn = &t->nodes.items[root];
    if (rn->dir == GR_MT_NONE) return;
    const Dir* rd = &t->dirs.items[rn->dir];
    for (uint32_t i = 0; i < rd->count; ++i) gr_vec_push(&t->stack, rd->kids[i]);
    while (t->stack.count) {
        const uint32_t k = t->stack.items[--t->stack.count];
        GrMtNode* n = &t->nodes.items[k];
        if (!(n->flags & GR_MT_DIR) || (n->flags & GR_MT_LINK)) continue;
        n->flags |= GR_MT_DEEP;
        if (n->dir == GR_MT_NONE || !(n->flags & (GR_MT_LOADED | GR_MT_LOADING))) {
            if (crawlable(t, n)) crawl_add(t, k, false);
            continue;
        }
        Dir* d = &t->dirs.items[n->dir];
        if (d->watch) {
            watch_remove(t, d->watch);
            d->watch = 0;
            d->subtree = false;
            t->watching--;
            n->flags &= (uint16_t)~GR_MT_WATCHED;
        }
        for (uint32_t i = 0; i < d->count; ++i) gr_vec_push(&t->stack, d->kids[i]);
    }
}

/* A message from a folder's watch, once the folder isn't being read */
static void handle(GrMtree* t, uint32_t dir_id, Msg* m) {
    Dir* d = &t->dirs.items[dir_id];
    if (d->watch != m->watch) { free(m); return; }             /* from a watch let go */
    switch (m->kind) {
        case MSG_CHANGES:
            if (d->subtree) { dispatch(t, dir_id, (ChangeMsg*)m); break; }
            /* fall through */
        case MSG_LOCAL:
            /* Queued: every change already on its way arrives before the flush, which applies them in one batch */
            if (!gr_vec_push(&d->pending, m)) { free(m); return; }
            if (!d->queued) { d->queued = true; gr_vec_push(&t->flush_dirs, d->gen); gr_vec_push(&t->flush_dirs, dir_id); }
            if (!t->flush_posted) {
                Msg* f = (Msg*)malloc(sizeof *f);
                if (f) {
                    *f = (Msg){ t, MSG_FLUSH, 0, 0, 0 };
                    t->flush_posted = gr_event_post(GR_EV_SCAN, 0, 0, f);
                    if (!t->flush_posted) free(f);
                }
            }
            return;
        case MSG_RESCAN:
            if (d->subtree) region_reread(t, m->node);
            else start_read(t, m->node);
            break;
        case MSG_GONE:
            watch_remove(t, d->watch);
            d->watch = 0;
            t->watching--;
            t->nodes.items[m->node].flags &= (uint16_t)~GR_MT_WATCHED;
            break;
    }
    free(m);
}

/* Applies every folder's queued changes, a batch per folder */
static void flush(GrMtree* t) {
    t->flush_posted = false;
    for (size_t i = 0; i + 1 < t->flush_dirs.count; i += 2) {
        const uint32_t gen = t->flush_dirs.items[i], dir_id = t->flush_dirs.items[i + 1];
        Dir* d = &t->dirs.items[dir_id];
        if (d->gen != gen || !d->queued) continue;                 /* went meanwhile */
        d->queued = false;
        if (d->scan) continue;                                     /* being read: applied after it */
        size_t n = d->pending.count;
        ChangeMsg** list = (ChangeMsg**)d->pending.items;
        d->pending.items = NULL;
        d->pending.count = d->pending.cap = 0;
        apply_changes(t, dir_id, list, n);
        for (size_t k = 0; k < n; ++k) free(list[k]);
        free(list);
    }
    gr_vec_clear(&t->flush_dirs);
}

/* What came while the folder was read, now that its watch is known */
static void replay(GrMtree* t, uint32_t dir_id) {
    size_t n = t->dirs.items[dir_id].pending.count;
    Msg** list = (Msg**)t->dirs.items[dir_id].pending.items;
    t->dirs.items[dir_id].pending.items = NULL;
    t->dirs.items[dir_id].pending.count = t->dirs.items[dir_id].pending.cap = 0;
    for (size_t i = 0; i < n; ++i) handle(t, dir_id, list[i]);
    free(list);
    /* The changes among them were queued again: apply them now, in order, before anything newer */
    Dir* d = &t->dirs.items[dir_id];
    if (d->queued && d->pending.count) {
        d->queued = false;
        size_t m = d->pending.count;
        ChangeMsg** ch = (ChangeMsg**)d->pending.items;
        d->pending.items = NULL;
        d->pending.count = d->pending.cap = 0;
        apply_changes(t, dir_id, ch, m);
        for (size_t k = 0; k < m; ++k) free(ch[k]);
        free(ch);
    }
}

/* A piece of a first reading: new nodes, merged into the sorted list where they belong. Pieces mostly
   come in order, so each place is found by a binary search from the last one. */
static bool add_sorted(GrMtree* t, const Scan* s, uint32_t dir_id) {
    if (!s->n) return true;
    if (!gr_vec_reserve(&t->nodes, t->nodes.count + s->n)) return false;
    const uint32_t base = (uint32_t)t->names.count;
    if (!gr_vec_reserve(&t->names, t->names.count + s->names_len) || !gr_vec_reserve(&t->folded, t->folded.count + s->names_len)) return false;
    Dir* d = &t->dirs.items[dir_id];
    const uint32_t cap = d->count + s->n + (d->count + s->n) / 8u + 16u;
    uint32_t* kids = (uint32_t*)malloc(cap * sizeof(uint32_t));
    uint32_t* add = (uint32_t*)malloc((size_t)s->n * sizeof(uint32_t));
    if (!kids || !add) { free(kids); free(add); return false; }
    memcpy(t->names.items + base, s->names, s->names_len * sizeof(wchar_t));
    memcpy(t->folded.items + base, s->names + s->names_len, s->names_len * sizeof(wchar_t));
    t->names.count += s->names_len;
    t->folded.count += s->names_len;
    uint64_t last_hash = 0;
    uint16_t last_ext = 0;
    for (uint32_t k = 0; k < s->n; ++k) {
        const Entry* e = &s->e[s->order ? s->order[k] : k];
        const uint32_t id = new_node(t);
        GrMtNode* n = &t->nodes.items[id];
        n->parent = s->m.node;
        n->name = base + e->name;
        n->name_len = (uint16_t)GR_MIN(e->len, 65535u);
        n->size = e->size;
        n->mtime = e->mtime;
        set_attrs(n, e->attrs, e->tag);
        if (e->attrs & FILE_ATTRIBUTE_DIRECTORY) { n->flags |= GR_MT_DIR; n->type = GR_MT_FOLDER; n->size = 0; }
        else {
            if (!e->ext_len) n->ext = 0;
            else if (e->ext_hash == last_hash) n->ext = last_ext;
            else { n->ext = ext_id(t, s->names + s->names_len + e->name + e->ext_at, (int)e->ext_len, e->ext_hash); last_hash = e->ext_hash; last_ext = n->ext; }
            n->type = n->ext ? t->exts.items[n->ext].type : GR_MT_OTHER;
        }
        count_file(t, n, +1);
        add[k] = id;
    }
    d = &t->dirs.items[dir_id];
    uint32_t k = 0, from = 0;
    for (uint32_t a = 0; a < s->n; ++a) {
        const GrMtNode* n = &t->nodes.items[add[a]];
        const bool is_dir = (n->flags & GR_MT_DIR) != 0;
        /* lower_bound over [from, count) */
        uint32_t lo = from, hi = d->count;
        if (lo < hi && cmp_node(t, d->kids[hi - 1], t->names.items + n->name, n->name_len, is_dir) < 0) lo = hi;   /* after all: the usual case */
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            if (cmp_node(t, d->kids[mid], t->names.items + n->name, n->name_len, is_dir) < 0) lo = mid + 1; else hi = mid;
        }
        memcpy(kids + k, d->kids + from, (lo - from) * sizeof(uint32_t));
        k += lo - from;
        from = lo;
        kids[k++] = add[a];
    }
    memcpy(kids + k, d->kids + from, (d->count - from) * sizeof(uint32_t));
    k += d->count - from;
    free(d->kids);
    free(add);
    d->kids = kids;
    d->count = k;
    d->cap = cap;
    return true;
}

static void merge(GrMtree* t, Scan* s) {
    Dir* d = dir_of_msg(t, &s->m);
    if (!d || d->scan != s->scan) {          /* the folder went while it was read */
        if (!s->part && (!d || d->watch != s->m.watch)) watch_remove(t, s->m.watch);
        return;
    }
    const uint32_t dir_id = t->nodes.items[s->m.node].dir;
    if (s->part) {                           /* a piece: shown now, the reading goes on */
        if (!s->error && add_sorted(t, s, dir_id)) { deep_children(t, s->m.node); touch(t, s->m.node); changed(t); }
        return;
    }
    d->scan = 0;
    t->nodes.items[s->m.node].flags &= (uint16_t)~GR_MT_LOADING;
    bool adopted = false;
    if (s->m.watch && s->subtree) {          /* the region's watch: replaces the folder's own, and those inside */
        if (d->watch) { watch_remove(t, d->watch); t->watching--; }
        d->watch = s->m.watch;
        d->subtree = true;
        t->watching++;
        t->nodes.items[s->m.node].flags |= GR_MT_WATCHED;
        adopted = true;
    } else if (s->m.watch && !d->watch) { d->watch = s->m.watch; t->watching++; t->nodes.items[s->m.node].flags |= GR_MT_WATCHED; }
    else if (s->m.watch) watch_remove(t, s->m.watch);
    t->last_ms = s->ms;
    t->last_entries = s->n;
    if (s->error) {
        GrMtNode* dn = &t->nodes.items[s->m.node];
        dn->flags |= GR_MT_ERROR | GR_MT_LOADED;
        dn->error = (uint16_t)s->error;
        if (s->error != ERROR_ACCESS_DENIED && s->error != ERROR_NOT_READY && s->error != ERROR_PATH_NOT_FOUND)
            gr_incident(GR_INC_WARN, t->core->comp, "scan.read", "a folder could not be read (error %lu)", (unsigned long)s->error);
        replay(t, dir_id);
        touch(t, s->m.node);
        changed(t);
        return;
    }
    if (s->stream) {
        add_sorted(t, s, dir_id);
        d = &t->dirs.items[dir_id];
        GrMtNode* dn = &t->nodes.items[s->m.node];
        dn->flags |= GR_MT_LOADED;
        dn->flags &= (uint16_t)~GR_MT_ERROR;
        if (adopted) region_adopt(t, s->m.node);     /* before the replay: inner watches go first */
        replay(t, dir_id);
        goto done;
    }
    if (!gr_vec_reserve(&t->nodes, t->nodes.count + s->n)) return;
    uint32_t* kids = (uint32_t*)malloc(((size_t)s->n + s->n / 8u + 16u) * sizeof(uint32_t));
    if (!kids) return;
    const uint32_t cap = s->n + s->n / 8u + 16u;
    d = &t->dirs.items[dir_id];
    const uint32_t old_count = d->count;
    uint32_t* old = d->kids;
    if (old_count == 0) {
        /* First reading: the names go into the pool in two bulk copies */
        const uint32_t base = (uint32_t)t->names.count;
        if (!gr_vec_reserve(&t->names, t->names.count + s->names_len) || !gr_vec_reserve(&t->folded, t->folded.count + s->names_len)) { free(kids); return; }
        memcpy(t->names.items + base, s->names, s->names_len * sizeof(wchar_t));
        memcpy(t->folded.items + base, s->names + s->names_len, s->names_len * sizeof(wchar_t));
        t->names.count += s->names_len;
        t->folded.count += s->names_len;
        uint64_t last_hash = 0;
        uint16_t last_ext = 0;
        for (uint32_t k = 0; k < s->n; ++k) {
            const Entry* e = &s->e[s->order ? s->order[k] : k];
            const uint32_t id = new_node(t);
            GrMtNode* n = &t->nodes.items[id];
            n->parent = s->m.node;
            n->name = base + e->name;
            n->name_len = (uint16_t)GR_MIN(e->len, 65535u);
            n->size = e->size;
            n->mtime = e->mtime;
            set_attrs(n, e->attrs, e->tag);
            if (e->attrs & FILE_ATTRIBUTE_DIRECTORY) { n->flags |= GR_MT_DIR; n->type = GR_MT_FOLDER; }
            else {
                if (!e->ext_len) n->ext = 0;
                else if (e->ext_hash == last_hash) n->ext = last_ext;
                else { n->ext = ext_id(t, s->names + s->names_len + e->name + e->ext_at, (int)e->ext_len, e->ext_hash); last_hash = e->ext_hash; last_ext = n->ext; }
                n->type = n->ext ? t->exts.items[n->ext].type : GR_MT_OTHER;
            }
            count_file(t, n, +1);
            kids[k] = id;
        }
    } else {
        /* Read again: what is still there keeps its node (and its id, selection, subfolders) */
        GrMap by_name;
        memset(&by_name, 0, sizeof by_name);
        uint8_t* seen = (uint8_t*)calloc(old_count, 1);
        for (uint32_t i = 0; i < old_count; ++i) {
            const GrMtNode* o = &t->nodes.items[old[i]];
            gr_map_put(&by_name, hash_w(t->names.items + o->name, o->name_len), i);
        }
        for (uint32_t k = 0; k < s->n; ++k) {
            const Entry* e = &s->e[s->order ? s->order[k] : k];
            const wchar_t* nm = s->names + e->name;
            const bool is_dir = (e->attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
            uint64_t i;
            uint32_t id = GR_MT_NONE;
            if (seen && gr_map_get(&by_name, hash_w(nm, (int)e->len), &i) && !seen[i]) {
                const GrMtNode* o = &t->nodes.items[old[i]];
                if (o->name_len == e->len && !memcmp(t->names.items + o->name, nm, e->len * sizeof(wchar_t)) && ((o->flags & GR_MT_DIR) != 0) == is_dir) {
                    id = old[i];
                    seen[i] = 1;
                }
            }
            if (id == GR_MT_NONE) {
                id = new_node(t);
                const uint32_t at = add_name(t, nm, e->len, s->names + s->names_len + e->name);
                GrMtNode* n = &t->nodes.items[id];
                n->parent = s->m.node;
                n->name = at;
                n->name_len = (uint16_t)GR_MIN(e->len, 65535u);
                if (is_dir) n->flags |= GR_MT_DIR;
                classify(t, n);
                count_file(t, n, +1);
            }
            GrMtNode* n = &t->nodes.items[id];
            n->size = is_dir ? 0 : e->size;
            n->mtime = e->mtime;
            set_attrs(n, e->attrs, e->tag);
            kids[k] = id;
        }
        for (uint32_t i = 0; i < old_count; ++i) if (!seen || !seen[i]) free_subtree(t, old[i]);
        free(seen);
        gr_map_free(&by_name);
    }
    d = &t->dirs.items[dir_id];
    free(d->kids);
    d->kids = kids;
    d->count = s->n;
    d->cap = cap;
    GrMtNode* dn = &t->nodes.items[s->m.node];
    dn->flags |= GR_MT_LOADED;
    dn->flags &= (uint16_t)~GR_MT_ERROR;
    if (adopted) region_adopt(t, s->m.node);
    replay(t, dir_id);
done:
    if (!adopted) deep_children(t, s->m.node);
    d = &t->dirs.items[dir_id];
    if (d->again) { d->again = false; start_read(t, s->m.node); }
    compact_names(t);
    touch(t, s->m.node);
    changed(t);
}

static void on_msg(void* ctx, const GrEvent* e) {
    GrMtree* t = (GrMtree*)ctx;
    Msg* m = (Msg*)e->ptr;
    if (!m || m->t != t) return;
    if (m->kind == MSG_SCAN) {
        Scan* s = (Scan*)m;
        if (s->crawl && !s->part) t->crawl_inflight--;
        merge(t, s);
        scan_free(s);
        crawl_pump(t);
        return;
    }
    if (m->kind == MSG_FLUSH) { free(m); flush(t); compact_names(t); crawl_pump(t); changed(t); return; }
    Dir* d = dir_of_msg(t, m);
    if (!d) { free(m); return; }             /* for a folder that went: its watch was let go with it */
    /* Being read: kept for after the reading (its watch may be the one that reading armed) */
    if (d->scan) { if (!gr_vec_push(&d->pending, m)) free(m); return; }
    handle(t, t->nodes.items[m->node].dir, m);
    compact_names(t);
    crawl_pump(t);
    changed(t);
}

/* ---- The tree ------------------------------------------------------------------------------------ */

GrMtree* gr_mt_create(void) {
    gr_mt_topic();
    GrMtree* t = (GrMtree*)calloc(1, sizeof *t);
    Core* c = (Core*)calloc(1, sizeof *c);
    if (!t || !c) { free(t); free(c); return NULL; }
    c->refs = 2;                             /* the tree and the watcher thread */
    c->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    c->comp = gr_comp_register("media.tree");
    t->core = c;
    Ext none;
    memset(&none, 0, sizeof none);
    none.type = GR_MT_OTHER;
    gr_vec_push(&t->exts, none);
    t->filter.size_max = UINT64_MAX;
    t->epoch = 1;
    t->rows_dirty = true;
    t->sub = gr_event_subscribe(GR_EV_SCAN, on_msg, t);
    t->watcher = c->port ? CreateThread(NULL, 256 * 1024, watcher_main, t, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL) : NULL;
    if (t->watcher) SetThreadDescription(t->watcher, L"Greedy media watcher");
    else InterlockedDecrement(&c->refs);
    return t;
}

void gr_mt_destroy(GrMtree* t) {
    if (!t) return;
    gr_event_unsubscribe(t->sub);
    InterlockedExchange(&t->core->closing, 1);
    if (t->watcher) {
        PostQueuedCompletionStatus(t->core->port, 0, KEY_QUIT, NULL);
        WaitForSingleObject(t->watcher, 5000);
        CloseHandle(t->watcher);
        core_release(t->core);
    }
    for (size_t i = 0; i < t->dirs.count; ++i) {
        Dir* d = &t->dirs.items[i];
        for (size_t k = 0; k < d->pending.count; ++k) free(d->pending.items[k]);
        gr_vec_free(&d->pending);
        free(d->kids);
    }
    for (size_t i = 0; i < t->roots.count; ++i) free(t->roots.items[i].path);
    gr_vec_free(&t->nodes); gr_vec_free(&t->free_nodes); gr_vec_free(&t->dirs); gr_vec_free(&t->free_dirs);
    gr_vec_free(&t->names); gr_vec_free(&t->folded); gr_vec_free(&t->roots); gr_vec_free(&t->exts);
    gr_vec_free(&t->rows); gr_vec_free(&t->stack); gr_vec_free(&t->batch_adds); gr_vec_free(&t->batch_gone); gr_vec_free(&t->flush_dirs);
    gr_vec_free(&t->crawl);
    gr_map_free(&t->batch_map);
    gr_map_free(&t->ext_by_hash);
    free(t->filter_exts);
    core_release(t->core);
    free(t);
}

static uint32_t add_root(GrMtree* t, const wchar_t* path, const wchar_t* label, GrMtType type, int drive) {
    const uint32_t id = new_node(t);
    if (id == GR_MT_NONE) return id;
    const uint32_t nm = add_name(t, label, wcslen(label), NULL);
    GrMtNode* n = &t->nodes.items[id];
    n->flags = GR_MT_DIR | GR_MT_ROOT;
    n->type = (uint8_t)type;
    n->name = nm;
    n->name_len = (uint16_t)wcslen(label);
    Root r = { id, _wcsdup(path), drive, false };
    /* Folders first, then drives by letter */
    size_t at = t->roots.count;
    if (drive >= 0) { for (size_t i = 0; i < t->roots.count; ++i) if (t->roots.items[i].drive > drive) { at = i; break; } }
    else { for (size_t i = 0; i < t->roots.count; ++i) if (t->roots.items[i].drive >= 0) { at = i; break; } }
    if (gr_vec_push(&t->roots, r)) {
        memmove(t->roots.items + at + 1, t->roots.items + at, (t->roots.count - 1 - at) * sizeof(Root));
        t->roots.items[at] = r;
    }
    changed(t);
    return id;
}

/* A media folder or one the user added: read whole from the start, so filters see all of it */
uint32_t gr_mt_add_root(GrMtree* t, const wchar_t* path, const wchar_t* label, GrMtType type) {
    const uint32_t id = add_root(t, path, label, type, -1);
    if (id != GR_MT_NONE) make_region(t, id);
    return id;
}

/* Volume names, asked on a worker: even a "local" drive can be a synced folder (Google Drive, OneDrive)
   that takes seconds to answer. 0 not asked, 1 asking, 2 known (g_vol, maybe empty). */
static wchar_t       g_vol[26][64];
static volatile LONG g_vol_state[26];
static UINT          g_vol_kind[26];

static void vol_job(void* arg) {
    const int d = (int)(intptr_t)arg;
    wchar_t root[4] = { (wchar_t)(L'A' + d), L':', L'\\', 0 }, vol[64] = L"";
    const UINT old = SetErrorMode(SEM_FAILCRITICALERRORS);
    GetVolumeInformationW(root, vol, GR_COUNT(vol), NULL, NULL, NULL, NULL, 0);
    SetErrorMode(old);
    wcscpy(g_vol[d], vol);
    MemoryBarrier();
    InterlockedExchange(&g_vol_state[d], 2);
    gr_event_post(GR_EV_DEVICES, GR_DEV_DRIVES, 0, NULL);            /* the media tree takes the name */
}
static void vol_dropped(void* arg) { InterlockedExchange(&g_vol_state[(int)(intptr_t)arg], 0); }

static void drive_label(int d, UINT kind, wchar_t* out, int cap) {
    const bool known = g_vol_state[d] == 2;
    if (known) MemoryBarrier();
    const wchar_t* what = kind == DRIVE_REMOTE ? L"Network" : kind == DRIVE_CDROM ? L"Optical" : kind == DRIVE_REMOVABLE ? L"Removable" : L"Local Disk";
    swprintf(out, (size_t)cap, L"%ls (%lc:)", known && g_vol[d][0] ? g_vol[d] : what, (wint_t)(L'A' + d));
}

static void add_drive(GrMtree* t, int d) {
    wchar_t root[4] = { (wchar_t)(L'A' + d), L':', L'\\', 0 };
    const UINT kind = GetDriveTypeW(root);
    if (kind == DRIVE_NO_ROOT_DIR || kind == DRIVE_UNKNOWN) return;
    g_vol_kind[d] = kind;
    /* Only local drives are asked for their name (a network drive may take seconds even on a worker) */
    if ((kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE) && InterlockedCompareExchange(&g_vol_state[d], 1, 0) == 0) {
        const GrJob j = { vol_job, (void*)(intptr_t)d, GR_PRIO_BACKGROUND, 0, vol_dropped };
        if (!gr_jobs_submit(&j)) InterlockedExchange(&g_vol_state[d], 0);
    }
    wchar_t label[80];
    drive_label(d, kind, label, GR_COUNT(label));
    add_root(t, root, label, GR_MT_DRIVE, d);
    for (size_t i = 0; i < t->roots.count; ++i) if (t->roots.items[i].drive == d) t->roots.items[i].named = g_vol_state[d] == 2 || !(kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE);
}

void gr_mt_add_places(GrMtree* t) {
    static const struct { const KNOWNFOLDERID* id; const wchar_t* label; } kPlaces[] = {
        { &FOLDERID_Videos, L"Videos" }, { &FOLDERID_Music, L"Music" }, { &FOLDERID_Pictures, L"Pictures" },
        { &FOLDERID_Desktop, L"Desktop" }, { &FOLDERID_Downloads, L"Downloads" }, { &FOLDERID_Documents, L"Documents" },
    };
    for (size_t i = 0; i < GR_COUNT(kPlaces); ++i) {
        PWSTR p = NULL;
        if (SUCCEEDED(SHGetKnownFolderPath(kPlaces[i].id, 0, NULL, &p)) && p) gr_mt_add_root(t, p, kPlaces[i].label, GR_MT_PLACE);
        CoTaskMemFree(p);
    }
    gr_mt_sync_drives(t);
}

void gr_mt_sync_drives(GrMtree* t) {
    const DWORD now = GetLogicalDrives();
    DWORD have = 0;
    for (size_t i = 0; i < t->roots.count; ++i) if (t->roots.items[i].drive >= 0) have |= 1u << t->roots.items[i].drive;
    for (size_t i = t->roots.count; i-- > 0;) {
        const Root r = t->roots.items[i];
        if (r.drive < 0 || (now & (1u << r.drive))) continue;
        free_subtree(t, r.node);              /* the drive went: so does all of it */
        free(r.path);
        memmove(t->roots.items + i, t->roots.items + i + 1, (t->roots.count - i - 1) * sizeof(Root));
        t->roots.count--;
        changed(t);
    }
    for (int d = 0; d < 26; ++d) if ((now & (1u << d)) && !(have & (1u << d))) add_drive(t, d);
    /* Names that came since */
    for (size_t i = 0; i < t->roots.count; ++i) {
        Root* r = &t->roots.items[i];
        if (r->drive < 0 || r->named || g_vol_state[r->drive] != 2) continue;
        wchar_t label[80];
        drive_label(r->drive, g_vol_kind[r->drive], label, GR_COUNT(label));
        t->nodes.items[r->node].name = add_name(t, label, wcslen(label), NULL);
        t->nodes.items[r->node].name_len = (uint16_t)wcslen(label);
        r->named = true;
        changed(t);
    }
}

void gr_mt_remove_root(GrMtree* t, uint32_t node) {
    for (size_t i = 0; i < t->roots.count; ++i) {
        if (t->roots.items[i].node != node) continue;
        free_subtree(t, node);
        free(t->roots.items[i].path);
        memmove(t->roots.items + i, t->roots.items + i + 1, (t->roots.count - i - 1) * sizeof(Root));
        t->roots.count--;
        changed(t);
        return;
    }
}

int gr_mt_root_count(const GrMtree* t) { return (int)t->roots.count; }

const wchar_t* gr_mt_root_path(const GrMtree* t, int i, uint32_t* node, bool* is_drive) {
    if (i < 0 || (size_t)i >= t->roots.count) return NULL;
    if (node) *node = t->roots.items[i].node;
    if (is_drive) *is_drive = t->roots.items[i].drive >= 0;
    return t->roots.items[i].path;
}

int gr_mt_path(const GrMtree* t, uint32_t node, wchar_t* out, int cap) {
    uint32_t chain[512];
    int depth = 0;
    uint32_t n = node;
    while (n != GR_MT_NONE && n < t->nodes.count && !(t->nodes.items[n].flags & GR_MT_ROOT) && depth < 512) {
        chain[depth++] = n;
        n = t->nodes.items[n].parent;
    }
    const wchar_t* base = NULL;
    for (size_t i = 0; i < t->roots.count; ++i) if (t->roots.items[i].node == n) base = t->roots.items[i].path;
    if (!base || cap <= 0) { if (cap > 0) out[0] = 0; return 0; }
    int len = 0;
    for (const wchar_t* b = base; *b && len < cap - 1; ++b) out[len++] = *b;
    for (int i = depth - 1; i >= 0; --i) {
        const GrMtNode* d = &t->nodes.items[chain[i]];
        if (len && out[len - 1] != L'\\' && len < cap - 1) out[len++] = L'\\';
        for (uint32_t k = 0; k < d->name_len && len < cap - 1; ++k) out[len++] = t->names.items[d->name + k];
    }
    out[len] = 0;
    return len;
}

/* Reads a folder. Its watch: a region's top gets one over the whole region (unless it has it), a folder
   inside a region none (the region's covers it), any other folder its own. */
static bool start_read_ex(GrMtree* t, uint32_t node, bool crawl) {
    GrMtNode* n = &t->nodes.items[node];
    if (n->dir == GR_MT_NONE && new_dir(t, node) == GR_MT_NONE) return false;
    n = &t->nodes.items[node];
    Dir* d = &t->dirs.items[n->dir];
    if (d->scan) { d->again = true; return false; }
    const bool deep = (n->flags & GR_MT_DEEP) != 0;
    const bool top = deep && ((n->flags & GR_MT_ROOT) || n->parent == GR_MT_NONE || !(t->nodes.items[n->parent].flags & GR_MT_DEEP));
    static wchar_t path[32768];
    wcscpy(path, L"\\\\?\\");
    int pl = 4 + gr_mt_path(t, node, path + 4, (int)GR_COUNT(path) - 8);
    if (!wcsncmp(path + 4, L"\\\\", 2)) {                  /* \\server\share -> \\?\UNC\server\share */
        memmove(path + 8, path + 6, (size_t)(pl - 6 + 1) * sizeof(wchar_t));
        memcpy(path + 4, L"UNC\\", 4 * sizeof(wchar_t));
        pl += 2;
    }
    Scan* s = (Scan*)calloc(1, sizeof(Scan) + (size_t)pl * sizeof(wchar_t));
    if (!s) return false;
    s->m = (Msg){ t, MSG_SCAN, node, d->gen, 0 };
    s->scan = ++t->gen;
    s->subtree = top;
    s->arm = top ? !d->subtree : deep ? false : d->watch == 0;
    s->stream = !(n->flags & GR_MT_LOADED) && d->count == 0;
    s->crawl = crawl;
    s->core = t->core;
    memcpy(s->path, path, ((size_t)pl + 1) * sizeof(wchar_t));
    d->scan = s->scan;
    n->flags |= GR_MT_LOADING;
    InterlockedIncrement(&t->core->refs);
    const GrJob j = { scan_job, s, GR_PRIO_BACKGROUND, t->core->comp, scan_dropped };
    if (!gr_jobs_submit(&j)) {
        InterlockedDecrement(&t->core->refs);
        free(s);
        d->scan = 0;
        n->flags &= (uint16_t)~GR_MT_LOADING;
        return false;
    }
    touch(t, node);
    return true;
}

/* Reads the next folders regions are waiting for, a few at a time */
static void crawl_pump(GrMtree* t) {
    while (t->crawl_inflight < CRAWL_JOBS && t->crawl_head < t->crawl.count) {
        if (t->nodes.count - t->free_nodes.count > CRAWL_LIMIT) { t->limited = true; break; }
        const uint32_t v = t->crawl.items[t->crawl_head++];
        const uint32_t node = v & ~AGAIN_BIT;
        if (node >= t->nodes.count) continue;
        const GrMtNode* n = &t->nodes.items[node];
        if ((n->flags & (GR_MT_DIR | GR_MT_DEAD)) != GR_MT_DIR || (n->flags & GR_MT_LOADING)) continue;
        if ((n->flags & GR_MT_LOADED) && !(v & AGAIN_BIT)) continue;
        if (start_read_ex(t, node, true)) t->crawl_inflight++;
    }
    if (t->crawl_head >= t->crawl.count) { gr_vec_clear(&t->crawl); t->crawl_head = 0; }
}

/* A folder and everything below it read whole, watched as one */
static void make_region(GrMtree* t, uint32_t node) {
    GrMtNode* n = &t->nodes.items[node];
    if ((n->flags & GR_MT_DEEP) || !(n->flags & GR_MT_DIR) || (n->flags & GR_MT_DEAD)) return;
    n->flags |= GR_MT_DEEP;
    n->flags &= (uint16_t)~GR_MT_LINK;       /* opened by the user: read even if it is a link */
    start_read(t, node);
    touch(t, node);
}

void gr_mt_expand(GrMtree* t, uint32_t node, bool open) {
    if (node >= t->nodes.count) return;
    GrMtNode* n = &t->nodes.items[node];
    if (!(n->flags & GR_MT_DIR) || (n->flags & GR_MT_DEAD)) return;
    if (open) {
        n->flags |= GR_MT_EXPANDED;
        if (gr_mt_filtering(t) && !(n->flags & GR_MT_DEEP)) make_region(t, node);   /* to show what matches below */
        else if (!(n->flags & (GR_MT_LOADED | GR_MT_LOADING))) start_read(t, node);
        crawl_pump(t);
    } else {
        n->flags &= (uint16_t)~GR_MT_EXPANDED;
    }
    changed(t);
}

void gr_mt_reload(GrMtree* t, uint32_t node) {
    if (node >= t->nodes.count || !(t->nodes.items[node].flags & GR_MT_DIR) || (t->nodes.items[node].flags & GR_MT_DEAD)) return;
    start_read(t, node);
    changed(t);
}

const GrMtNode* gr_mt_node(const GrMtree* t, uint32_t node) { return node < t->nodes.count ? &t->nodes.items[node] : NULL; }
const wchar_t* gr_mt_name(const GrMtree* t, uint32_t node) { return node < t->nodes.count ? t->names.items + t->nodes.items[node].name : L""; }

const uint32_t* gr_mt_children(const GrMtree* t, uint32_t node, uint32_t* count) {
    *count = 0;
    if (node >= t->nodes.count || t->nodes.items[node].dir == GR_MT_NONE) return NULL;
    const Dir* d = &t->dirs.items[t->nodes.items[node].dir];
    *count = d->count;
    return d->kids;
}

/* ---- Filter and rows ----------------------------------------------------------------------------- */

/* What a filter turning on (or hidden files turning visible) needs read: every folder open and not read
   whole becomes a region, and folders regions skipped as hidden are read */
static void sweep(GrMtree* t, bool open_regions) {
    GR_VEC(uint32_t) st = { 0 };
    for (size_t r = 0; r < t->roots.count; ++r) gr_vec_push(&st, t->roots.items[r].node);
    while (st.count) {
        const uint32_t k = st.items[--st.count];
        GrMtNode* n = &t->nodes.items[k];
        if ((n->flags & (GR_MT_DIR | GR_MT_DEAD)) != GR_MT_DIR) continue;
        if (!(n->flags & GR_MT_DEEP)) {
            if (open_regions && (n->flags & GR_MT_EXPANDED)) { make_region(t, k); continue; }
        } else if (!(n->flags & (GR_MT_LOADED | GR_MT_LOADING))) {
            if (crawlable(t, n)) crawl_add(t, k, false);
            continue;
        }
        if (n->dir == GR_MT_NONE) continue;
        const Dir* d = &t->dirs.items[n->dir];
        for (uint32_t i = 0; i < d->count; ++i)
            if (t->nodes.items[d->kids[i]].flags & GR_MT_DIR) gr_vec_push(&st, d->kids[i]);
    }
    gr_vec_free(&st);
    crawl_pump(t);
}

void gr_mt_set_filter(GrMtree* t, const GrMtFilter* f) {
    const bool was = gr_mt_filtering(t), was_hidden = t->filter.hidden;
    t->filter = *f;
    t->epoch = t->epoch + 1u ? t->epoch + 1u : 1u;     /* every count is stale */
    if (f->exts && f->ext_count > 0) {
        if (f->ext_count > t->filter_ext_cap) {
            uint8_t* n = (uint8_t*)realloc(t->filter_exts, (size_t)f->ext_count);
            if (n) { t->filter_exts = n; t->filter_ext_cap = f->ext_count; }
        }
        const int k = GR_MIN(f->ext_count, t->filter_ext_cap);
        memcpy(t->filter_exts, f->exts, (size_t)k);
        t->filter.exts = t->filter_exts;
        t->filter.ext_count = k;
    } else {
        t->filter.exts = NULL;
    }
    t->filter_text[0] = 0;
    if (f->text && f->text[0]) {
        const int n = (int)GR_MIN(wcslen(f->text), GR_COUNT(t->filter_text) - 1u);
        LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING, f->text, n, t->filter_text, n, NULL, NULL, 0);
        t->filter_text[n] = 0;
    }
    t->filter.text = t->filter_text[0] ? t->filter_text : NULL;
    const bool now = gr_mt_filtering(t);
    if ((now && !was) || (t->filter.hidden && !was_hidden)) sweep(t, now && !was);
    changed(t);
}

bool gr_mt_filtering(const GrMtree* t) {
    const GrMtFilter* f = &t->filter;
    return f->types || f->exts || f->size_min > 0 || f->size_max != UINT64_MAX || f->text;
}

static bool wanted(const GrMtree* t, const GrMtNode* n) {
    const GrMtFilter* f = &t->filter;
    if ((n->flags & GR_MT_HIDDEN) && !f->hidden) return false;
    if (n->flags & GR_MT_DIR) return true;                     /* folders stay, to get anywhere */
    if (f->types && !(f->types & (1u << n->type))) return false;
    if (f->exts && (n->ext >= f->ext_count || !f->exts[n->ext])) return false;
    if (n->size < f->size_min || n->size > f->size_max) return false;
    if (f->text && !wcsstr(t->folded.items + n->name, f->text)) return false;
    return true;
}

/* Files below a folder that match, and its subfolders still to read; only stale folders are counted again
   (what changed made its path stale), so a change costs its depth, not the tree */
static void count_dir(GrMtree* t, uint32_t dir_id, int depth) {
    Dir* d = &t->dirs.items[dir_id];
    if (d->epoch == t->epoch) return;
    uint32_t match = 0, unread = 0;
    if (t->nodes.items[d->node].flags & GR_MT_LOADING) unread++;
    for (uint32_t i = 0; i < d->count; ++i) {
        const GrMtNode* c = &t->nodes.items[d->kids[i]];
        if (!wanted(t, c)) continue;
        if (!(c->flags & GR_MT_DIR)) { match++; continue; }
        if (c->dir != GR_MT_NONE && (c->flags & (GR_MT_LOADED | GR_MT_LOADING))) {
            if (depth < 4096) count_dir(t, c->dir, depth + 1);
            match += t->dirs.items[c->dir].match;
            unread += t->dirs.items[c->dir].unread;
        } else if (crawlable(t, c)) unread++;
    }
    d->match = match;
    d->unread = unread;
    d->epoch = t->epoch;
}

static void rebuild(GrMtree* t) {
    gr_vec_clear(&t->rows);
    t->shown_files = 0;
    /* Filtering, a folder shows only if something below it matches */
    const bool filt = gr_mt_filtering(t);
    if (filt)
        for (size_t r = 0; r < t->roots.count; ++r) {
            const GrMtNode* rn = &t->nodes.items[t->roots.items[r].node];
            if (rn->dir == GR_MT_NONE) continue;
            count_dir(t, rn->dir, 0);
            t->shown_files += t->dirs.items[rn->dir].match;
        }
    typedef struct Frame { uint32_t dir, next; uint16_t depth; } Frame;
    Frame stack[512];
    for (size_t r = 0; r < t->roots.count; ++r) {
        const uint32_t root = t->roots.items[r].node;
        const GrMtNode* rn = &t->nodes.items[root];
        /* Filtering, a place with nothing of the kind is hidden too; it appears when a match turns up */
        if (filt && (rn->dir == GR_MT_NONE || !t->dirs.items[rn->dir].match)) continue;
        GrMtRow row = { root, 0 };
        gr_vec_push(&t->rows, row);
        int sp = 0;
        if ((rn->flags & GR_MT_EXPANDED) && rn->dir != GR_MT_NONE) stack[sp++] = (Frame){ rn->dir, 0, 1 };
        while (sp > 0) {
            Frame* fr = &stack[sp - 1];
            const Dir* d = &t->dirs.items[fr->dir];
            if (fr->next >= d->count) { sp--; continue; }
            const uint32_t ci = d->kids[fr->next++];
            const GrMtNode* c = &t->nodes.items[ci];
            if (!wanted(t, c)) continue;
            if (filt && (c->flags & GR_MT_DIR) && (c->dir == GR_MT_NONE || !t->dirs.items[c->dir].match)) continue;
            GrMtRow cr = { ci, fr->depth };
            if (!gr_vec_push(&t->rows, cr)) break;
            if (!(c->flags & GR_MT_DIR)) { if (!filt) t->shown_files++; continue; }
            if ((c->flags & GR_MT_EXPANDED) && c->dir != GR_MT_NONE && sp < 512)
                stack[sp++] = (Frame){ c->dir, 0, (uint16_t)(fr->depth + 1) };
        }
    }
    t->rows_dirty = false;
    t->version++;
}

const GrMtRow* gr_mt_rows(GrMtree* t, uint32_t* count) {
    if (t->rows_dirty) rebuild(t);
    *count = (uint32_t)t->rows.count;
    return t->rows.items;
}

uint32_t gr_mt_version(const GrMtree* t) { return t->version; }

int64_t gr_mt_matches(const GrMtree* t, uint32_t node, uint32_t* unread) {
    if (unread) *unread = 0;
    if (node >= t->nodes.count) return -1;
    const GrMtNode* n = &t->nodes.items[node];
    if (!(n->flags & GR_MT_DIR) || n->dir == GR_MT_NONE) return -1;
    const Dir* d = &t->dirs.items[n->dir];
    if (d->epoch != t->epoch) return -1;
    if (unread) *unread = d->unread;
    return d->match;
}

int gr_mt_searching(const GrMtree* t) { return (int)(t->crawl.count - t->crawl_head) + t->crawl_inflight; }
bool gr_mt_limited(const GrMtree* t) { return t->limited; }
int gr_mt_ext_count(const GrMtree* t) { return (int)t->exts.count; }
const wchar_t* gr_mt_ext_name(const GrMtree* t, int e) { return e > 0 && (size_t)e < t->exts.count ? t->exts.items[e].name : L""; }
GrMtType gr_mt_ext_type(const GrMtree* t, int e) { return e > 0 && (size_t)e < t->exts.count ? (GrMtType)t->exts.items[e].type : GR_MT_OTHER; }
uint32_t gr_mt_ext_files(const GrMtree* t, int e) { return e > 0 && (size_t)e < t->exts.count ? t->exts.items[e].files : 0; }
uint32_t gr_mt_type_files(const GrMtree* t, GrMtType ty) { return ty < GR_MT_FILE_TYPES ? t->type_files[ty] : 0; }
uint64_t gr_mt_files(const GrMtree* t) { return t->files; }
uint32_t gr_mt_shown_files(const GrMtree* t) { return t->shown_files; }
int gr_mt_watching(const GrMtree* t) { return t->watching; }
uint64_t gr_mt_changes(const GrMtree* t) { return t->changes; }

int gr_mt_loading(const GrMtree* t) {
    int n = 0;
    for (size_t i = 0; i < t->dirs.count; ++i) if (t->dirs.items[i].scan) n++;
    return n;
}

double gr_mt_last_read_ms(const GrMtree* t, uint32_t* entries) { if (entries) *entries = t->last_entries; return t->last_ms; }
