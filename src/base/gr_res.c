#include "base/gr_res.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_map.h"
#include "base/gr_vec.h"
#include <windows.h>
#include <string.h>
#include <wchar.h>

#define MAX_COMPS 1024

typedef struct Entry { GrResInfo info; bool seen; } Entry;

static SRWLOCK         g_lock = SRWLOCK_INIT;
static GR_VEC(Entry)   g_res;                 /* id - 1 is the index */
static GrMap           g_by_key;              /* hash of kind and key -> index */
static volatile LONG   g_version;
static volatile LONG64 g_mem[MAX_COMPS];

static uint64_t key_hash(GrResKind kind, const wchar_t* key) {
    uint64_t h = 1469598103934665603ull ^ (uint64_t)kind;     /* FNV-1a over the key's UTF-16 */
    for (; *key; ++key) { h ^= (uint64_t)*key; h *= 1099511628211ull; }
    return h == UINT64_MAX ? h - 1u : h;
}

static void changed(GrResId id, GrResChange c) {
    InterlockedIncrement(&g_version);
    gr_event_post(GR_EV_RESOURCE, id, c, NULL);
}

void gr_res_init(void) {}

void gr_res_free(void) {
    AcquireSRWLockExclusive(&g_lock);
    gr_vec_free(&g_res);
    gr_map_free(&g_by_key);
    ReleaseSRWLockExclusive(&g_lock);
}

void gr_res_begin(GrResKind kind) {
    AcquireSRWLockExclusive(&g_lock);
    for (size_t i = 0; i < g_res.count; ++i) if (g_res.items[i].info.kind == kind) g_res.items[i].seen = false;
    ReleaseSRWLockExclusive(&g_lock);
}

GrResId gr_res_publish(const GrResInfo* in) {
    AcquireSRWLockExclusive(&g_lock);
    const uint64_t h = key_hash(in->kind, in->key);
    uint64_t idx;
    GrResId id = 0;
    GrResChange what = GR_RES_CHANGED;
    bool notify = false;
    /* A hash names one entry; a collision (another key) is told apart by comparing the key */
    if (gr_map_get(&g_by_key, h, &idx) && idx < g_res.count && g_res.items[idx].info.kind == in->kind &&
        !wcscmp(g_res.items[idx].info.key, in->key)) {
        Entry* e = &g_res.items[idx];
        const bool was = e->info.present;
        GrResInfo keep = e->info;
        e->info = *in;
        e->info.id = keep.id;
        e->info.users = keep.users;
        e->info.exclusive = keep.exclusive;
        e->info.present = true;
        e->seen = true;
        id = keep.id;
        notify = !was || memcmp(&keep, &e->info, sizeof keep) != 0;
        what = was ? GR_RES_CHANGED : GR_RES_ADDED;
    } else {
        Entry e;
        memset(&e, 0, sizeof e);
        e.info = *in;
        e.info.id = (GrResId)(g_res.count + 1u);
        e.info.present = true;
        e.info.users = 0;
        e.info.exclusive = -1;
        e.seen = true;
        if (gr_vec_push(&g_res, e)) {
            gr_map_put(&g_by_key, h, g_res.count - 1u);
            id = e.info.id;
            notify = true;
            what = GR_RES_ADDED;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (notify) changed(id, what);
    return id;
}

void gr_res_end(GrResKind kind) {
    GrResId gone[64];
    int n = 0;
    bool more = false;
    AcquireSRWLockExclusive(&g_lock);
    for (size_t i = 0; i < g_res.count; ++i) {
        Entry* e = &g_res.items[i];
        if (e->info.kind == kind && !e->seen && e->info.present) {
            e->info.present = false;
            if (n < (int)GR_COUNT(gone)) gone[n++] = e->info.id; else more = true;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    for (int i = 0; i < n; ++i) changed(gone[i], GR_RES_REMOVED);
    if (more) changed(0, GR_RES_REMOVED);
}

bool gr_res_get(GrResId id, GrResInfo* out) {
    AcquireSRWLockShared(&g_lock);
    const bool ok = id && id <= g_res.count;
    if (ok) *out = g_res.items[id - 1u].info;
    ReleaseSRWLockShared(&g_lock);
    return ok;
}

int gr_res_list(GrResKind kind, GrResInfo* out, int cap, bool absent) {
    int n = 0;
    AcquireSRWLockShared(&g_lock);
    for (size_t i = 0; i < g_res.count; ++i) {
        const GrResInfo* r = &g_res.items[i].info;
        if (r->kind != kind || (!r->present && !absent)) continue;
        if (n < cap) out[n] = *r;
        n++;
    }
    ReleaseSRWLockShared(&g_lock);
    return n;
}

uint32_t gr_res_version(void) { return (uint32_t)g_version; }

bool gr_res_acquire(GrResId id, int comp, bool exclusive, wchar_t* why, int why_cap) {
    bool ok = false;
    int holder = -1;
    AcquireSRWLockExclusive(&g_lock);
    if (id && id <= g_res.count) {
        GrResInfo* r = &g_res.items[id - 1u].info;
        if (!r->present) {
            if (why) swprintf(why, (size_t)why_cap, L"%ls is not connected", r->name);
        } else if (r->exclusive >= 0) {
            holder = r->exclusive;
        } else if (exclusive && r->users) {
            if (why) swprintf(why, (size_t)why_cap, L"%ls is in use (%u users): it can't be taken exclusively", r->name, (unsigned)r->users);
        } else {
            r->users++;
            if (exclusive) r->exclusive = comp;
            ok = true;
        }
        if (holder >= 0 && why) {
            char n8[32];
            memcpy(n8, gr_comp_info(holder).name, sizeof n8);
            wchar_t nw[32];
            MultiByteToWideChar(CP_UTF8, 0, n8, -1, nw, 32);
            swprintf(why, (size_t)why_cap, L"%ls is in exclusive use by %ls", r->name, nw);
        }
    } else if (why) {
        swprintf(why, (size_t)why_cap, L"unknown resource");
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (ok) changed(id, GR_RES_ACQUIRED);
    return ok;
}

void gr_res_release(GrResId id, int comp, bool exclusive) {
    bool done = false;
    AcquireSRWLockExclusive(&g_lock);
    if (id && id <= g_res.count) {
        GrResInfo* r = &g_res.items[id - 1u].info;
        if (r->users) { r->users--; done = true; }
        if (exclusive && r->exclusive == comp) r->exclusive = -1;
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (done) changed(id, GR_RES_RELEASED);
}

void gr_res_mem(int comp, int64_t delta) {
    if (comp >= 0 && comp < MAX_COMPS) InterlockedExchangeAdd64(&g_mem[comp], delta);
}

int64_t gr_res_mem_of(int comp) { return comp >= 0 && comp < MAX_COMPS ? (int64_t)g_mem[comp] : 0; }
