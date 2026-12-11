#include "scene/gr_studio.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include "base/gr_settings.h"
#include "base/gr_writer.h"
#include "base/gr_fexist.h"
#include "scene/gr_undo.h"
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>

static GrProduction g_prod;
static uint32_t g_topic;
static bool g_posted;               /* a change event is on its way: the next changes ride on it */
static GrTime g_changed_at;
static wchar_t g_path[MAX_PATH];    /* where it is saved (empty: nowhere) */
static wchar_t g_notice[160];
static int g_sub, g_files_sub, g_comp_sub;

/* The presence thread found a file come or go: sources follow */
static void files_changed(void* ctx, const GrEvent* e) { (void)ctx; (void)e; gr_prod_resolve(&g_prod); }
/* A device came, went or changed: sources follow, once for all that arrive together (at the start, dozens) */
static uint32_t g_found_topic;
static bool g_finding;
static int g_res_sub, g_found_sub;
static void devices_changed(void* ctx, const GrEvent* e) { (void)ctx; (void)e; if (!g_finding) g_finding = gr_event_post(g_found_topic, 0, 0, NULL); }
static void devices_found(void* ctx, const GrEvent* e) { (void)ctx; (void)e; g_finding = false; gr_prod_resolve(&g_prod); }
static GrObjId g_rec;               /* the task being recorded */
static GrTime  g_rec_t0;            /* its first action: steps land at their moment from it, however long it waited for that one */
static uint32_t g_seen;             /* the version last told */
static GrObjId g_edited;            /* the scene being edited */
static bool g_live = true;
static GrAnimator g_anim;
static GrUndo g_undo;
static GrTime g_dirty_at;           /* the oldest change not saved yet (0: none) */
static GrTime g_started;
#define SETTLE (8 * GR_TIME_SECOND)  /* how long the devices have to be found at the start before a spare takes over */

static void changed(void* ctx, GrObjType what, GrObjId id) {
    (void)ctx;
    g_changed_at = gr_now();
    if (!g_dirty_at) g_dirty_at = g_changed_at;
    if (g_posted) return;
    g_posted = gr_event_post(g_topic, (uint64_t)what, id, NULL);
}

/* First subscriber of the topic: the batch is delivered, the next change posts again */
static void delivered(void* ctx, const GrEvent* e) { (void)ctx; (void)e; g_posted = false; }

/* A fault was contained (base/gr_fault): what is in memory may no longer be right, and the next autosave
   would write it over the last good one. That one is copied aside first, once; from then on saves go on. */
static void on_component(void* ctx, const GrEvent* e) {
    (void)ctx;
    static bool kept;
    if (e->b != GR_COMP_FAULTED || kept || !g_path[0]) return;
    kept = true;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t to[MAX_PATH];
    swprintf(to, MAX_PATH, L"%ls.before-fault-%04u%02u%02u-%02u%02u%02u", g_path, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (CopyFileW(g_path, to, TRUE)) gr_log("Studio   a component failed: the production as last saved is kept in %ls", to);
}

/* A production to start from: one bank and one empty scene, the size of the main screen's picture standard */
static void fresh(GrProduction* P) {
    GrScene* sc = gr_scene_add(P, L"Scene 1", 1920, 1080, (GrRate){ 60, 1 });
    GrBank* b = gr_bank_add(P, L"Program");
    if (sc && b) { b->program = sc->id; }
    P->dirty = false;
}

void gr_studio_start(void) {
    gr_prod_init(&g_prod);
    g_topic = gr_event_topic("studio");
    g_sub = gr_event_subscribe(g_topic, delivered, NULL);
    gr_fexist_start();
    g_files_sub = gr_event_subscribe(gr_fexist_topic(), files_changed, NULL);
    g_comp_sub = gr_event_subscribe(GR_EV_COMPONENT, on_component, NULL);
    g_found_topic = gr_event_topic("studio.devices");
    g_found_sub = gr_event_subscribe(g_found_topic, devices_found, NULL);
    g_res_sub = gr_event_subscribe(GR_EV_RESOURCE, devices_changed, NULL);
    wchar_t* appdata = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &appdata))) {
        wchar_t dir[MAX_PATH];
        swprintf(dir, MAX_PATH, L"%ls\\Greedy\\productions", appdata);
        CreateDirectoryW(dir, NULL);
        swprintf(g_path, MAX_PATH, L"%ls\\%ls.greedy", dir, gr_settings_workspace() ? gr_settings_workspace() : L"default");
        CoTaskMemFree(appdata);
    }
    wchar_t from[MAX_PATH], kept[MAX_PATH] = L"";
    wcscpy(from, g_path);
    const GrOpened how = from[0] ? gr_prod_open(&g_prod, from, g_path, kept) : GR_OPENED_NONE;
    const wchar_t* name = wcsrchr(kept[0] ? kept : g_path, L'\\');
    name = name ? name + 1 : L"";
    g_notice[0] = 0;
    switch (how) {
        case GR_OPENED_OK: case GR_OPENED_NONE: break;
        case GR_OPENED_CUT: swprintf(g_notice, 160, L"The production's file was damaged: what could be read is here, the file is kept as %.80ls", name); break;
        case GR_OPENED_BAD: swprintf(g_notice, 160, L"The production's file was damaged and couldn't be read: it is kept as %.80ls", name); break;
        case GR_OPENED_AWAY:
            if (g_path[0]) swprintf(g_notice, 160, L"The production's file couldn't be opened and is left alone: this is saved as %.80ls", name);
            else wcscpy(g_notice, L"The production's file couldn't be opened: what you do now is not being saved");
            break;
    }
    if (!g_prod.scenes.count && !g_prod.sources.count && how != GR_OPENED_OK) fresh(&g_prod);
    if (g_notice[0]) {
        char u[600] = "";
        WideCharToMultiByte(CP_UTF8, 0, g_notice, -1, u, (int)sizeof u - 1, NULL, NULL);
        gr_incident(GR_INC_ERROR, GR_COMP_CORE, "production.open", "%s", u);
        gr_log("Studio   %ls (%ls)", g_notice, from);
    }
    g_prod.starting = true;
    g_started = gr_now();
    gr_prod_resolve(&g_prod);
    g_prod.changed = changed;
    g_prod.ctx = NULL;
    gr_undo_reset(&g_undo, &g_prod);
}

void gr_studio_stop(void) {
    gr_animate_stop(&g_anim, &g_prod);      /* every layer as it is, not as it was posed */
    /* Through the writer too, so an older autosave still queued can't land after this one */
    if (g_prod.dirty && g_path[0]) {
        size_t n = 0;
        char* text = gr_prod_text(&g_prod, &n);
        if (!text || !gr_writer_put(g_path, text, n)) { if (!gr_prod_save(&g_prod, g_path)) gr_log("Studio   %ls", g_prod.error); }
        else g_prod.dirty = false;
    }
    gr_event_unsubscribe(g_sub);
    gr_event_unsubscribe(g_files_sub);
    gr_event_unsubscribe(g_comp_sub);
    gr_event_unsubscribe(g_res_sub);
    gr_event_unsubscribe(g_found_sub);
    gr_fexist_stop();
    g_prod.changed = NULL;
    gr_undo_free(&g_undo);
    gr_prod_free(&g_prod);
}

GrProduction* gr_studio(void) { return &g_prod; }
uint32_t gr_studio_topic(void) { return g_topic; }
const wchar_t* gr_studio_path(void) { return g_path; }
const wchar_t* gr_studio_notice(void) { return g_notice; }

bool gr_studio_busy(void) { return gr_prod_moving(&g_prod) || g_anim.on; }

void gr_studio_edit(GrObjId scene, bool live) { g_edited = scene; g_live = live; }
bool gr_studio_live(void) { return g_live; }
GrObjId gr_studio_edited(void) {
    if (gr_scene_get(&g_prod, g_edited)) return g_edited;
    const GrBank* b = g_prod.banks.count ? &g_prod.banks.items[0] : NULL;
    return b && b->preview ? b->preview : b && b->program ? b->program : g_prod.scenes.count ? g_prod.scenes.items[0].id : 0;
}
GrAnimator* gr_studio_animator(void) { return &g_anim; }
int gr_studio_signal(const GrSignal* s) { return g_live && !g_anim.on ? gr_prod_signal(&g_prod, s, gr_now()) : 0; }

bool gr_studio_tick(void) {
    const GrTime now = gr_now();
    gr_prod_tick(&g_prod, now);
    if (g_anim.on) {
        /* another scene, or from Preparation to Live: nothing is posed there unasked, it may be on air; and what
           comes on air while it is animated is seen as it is */
        if (gr_studio_edited() != g_anim.scene || gr_scene_on_air(&g_prod, g_anim.scene) || gr_task_running(&g_prod, g_anim.task, now, NULL)) gr_animate_stop(&g_anim, &g_prod);
        gr_animate_tick(&g_anim, &g_prod, now);
    }
    /* A transition moving changes no saved state, but the views must follow it */
    if (g_prod.version != g_seen) {
        g_seen = g_prod.version;
        if (!g_posted) g_posted = gr_event_post(g_topic, GR_OBJ_BANK, 0, NULL);
    } else if ((g_prod.runs.count || g_anim.playing) && !g_posted) {
        /* A task waiting for its next moment changes nothing, but its timeline's playhead moves */
        g_posted = gr_event_post(g_topic, GR_OBJ_TASK, 0, NULL);
    }
    if (g_prod.starting && now - g_started > SETTLE) { g_prod.starting = false; gr_prod_resolve(&g_prod); }
    /* A change is over when it has been quiet a moment and no button is held (a drag is one step) */
    if (g_prod.version != g_undo.version && !gr_prod_moving(&g_prod) && now - g_changed_at > GR_TIME_SECOND / 3 && GetAsyncKeyState(VK_LBUTTON) >= 0) {
        gr_animate_lift(&g_anim, &g_prod);
        gr_undo_note(&g_undo, &g_prod);
        gr_animate_lift(&g_anim, &g_prod);
    }
    /* Quiet for a second, or changing for ten (a task that loops never is quiet) */
    if (g_prod.dirty && g_path[0] && (now - g_changed_at > GR_TIME_SECOND || (g_dirty_at && now - g_dirty_at > 10 * GR_TIME_SECOND))) {
        /* Written out by the file writer: the disk never holds the interface (a failure is logged there) */
        size_t n = 0;
        gr_animate_lift(&g_anim, &g_prod);      /* as it is, not as it is posed */
        char* text = gr_prod_text(&g_prod, &n);
        gr_animate_lift(&g_anim, &g_prod);
        g_dirty_at = 0;
        if (text && gr_writer_put(g_path, text, n)) g_prod.dirty = false;
        else { gr_log("Studio   cannot save %ls", g_path); g_changed_at = now; }
    }
    return gr_studio_busy();
}

bool gr_studio_can_undo(bool redo) { return redo ? g_undo.future.count > 0 && g_undo.version == g_prod.version : g_undo.past.count > 0 || g_undo.version != g_prod.version; }

bool gr_studio_undo(bool redo) {
    /* animating, it goes on from the same moment */
    const bool anim = g_anim.on;
    const GrObjId task = g_anim.task, scene = g_anim.scene;
    const float at = g_anim.at_ms;
    g_prod.error[0] = 0;
    gr_animate_stop(&g_anim, &g_prod);
    const bool ok = redo ? gr_undo_forward(&g_undo, &g_prod) : gr_undo_back(&g_undo, &g_prod);
    gr_prod_resolve(&g_prod);
    if (anim) gr_animate_start(&g_anim, &g_prod, task, scene, at);
    return ok;
}

GrObjId gr_studio_record_start(void) {
    wchar_t name[64];
    for (int n = 1;; ++n) { swprintf(name, 64, L"Recorded %d", n); if (!gr_task_find(&g_prod, name)) break; }
    GrTask* t = gr_task_add(&g_prod, name);
    g_rec = t ? t->id : 0;
    g_rec_t0 = gr_now();
    return g_rec;
}

void gr_studio_record_stop(void) { g_rec = 0; changed(NULL, GR_OBJ_TASK, 0); }
GrObjId gr_studio_recording(void) { return gr_task_get(&g_prod, g_rec) ? g_rec : 0; }

void gr_studio_record(GrActKind act, const wchar_t* target, const char* prop, const wchar_t* value) {
    GrTask* t = gr_task_get(&g_prod, g_rec);
    if (!t) return;
    if (!t->steps.count) g_rec_t0 = gr_now();
    /* The same property set again right away: one step with the last value (a drag is one move) */
    if (t->steps.count) {
        GrStep* last = &t->steps.items[t->steps.count - 1];
        if (act == GR_ACT_SET && last->act == GR_ACT_SET && !wcscmp(last->target, target) && !strcmp(last->prop, prop ? prop : "")) {
            wcsncpy(last->value, value ? value : L"", GR_COUNT(last->value) - 1);
            last->at_ms = (float)((double)(gr_now() - g_rec_t0) / 1e6);
            changed(NULL, GR_OBJ_TASK, t->id);
            return;
        }
    }
    if (gr_task_step(t, act, target, prop, value)) t->steps.items[t->steps.count - 1].at_ms = (float)((double)(gr_now() - g_rec_t0) / 1e6);
    g_prod.dirty = true;
    changed(NULL, GR_OBJ_TASK, t->id);
}

void gr_studio_layer_path(GrObjId scene, GrObjId layer, wchar_t* out, int cap) {
    GrScene* sc = gr_scene_get(&g_prod, scene);
    const GrLayer* l = gr_layer_get(sc, layer, NULL);
    swprintf(out, (size_t)cap, L"%ls/%ls", sc ? sc->name : L"", l ? l->name : L"");
}
