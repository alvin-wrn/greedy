#include "scene/gr_taskedit.h"
#include "scene/gr_names.h"
#include "scene/gr_proc.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

const wchar_t* const gr_cat_names[GR_CATS] = { L"Switcher", L"Layers", L"Moves", L"Sound", L"Titles", L"Sources", L"Tasks" };

static bool sound_prop(const char* p) { return !strcmp(p, "gain_db") || !strcmp(p, "mute") || !strcmp(p, "pan") || !strcmp(p, "delay_ms"); }

GrStepCat gr_step_cat(const GrStep* s) {
    switch (s->act) {
        case GR_ACT_PREVIEW: case GR_ACT_PROGRAM: case GR_ACT_CUT: case GR_ACT_AUTO: case GR_ACT_TBAR: return GR_CAT_SWITCHER;
        case GR_ACT_SHOW: case GR_ACT_HIDE: case GR_ACT_TOGGLE: return GR_CAT_LAYERS;
        case GR_ACT_SET: return sound_prop(s->prop) ? GR_CAT_SOUND : GR_CAT_MOVES;
        case GR_ACT_FIELD: return GR_CAT_TITLES;
        case GR_ACT_SPARE: case GR_ACT_MARK: case GR_ACT_REPLAY: return GR_CAT_SOURCES;
        default: return GR_CAT_TASKS;
    }
}

void gr_step_lane(const GrStep* s, wchar_t* key, int key_cap, wchar_t* label, int label_cap) {
    const wchar_t* slash = s->target[0] == L'#' || s->target[0] == L'.' ? NULL : wcschr(s->target, L'/'), *nice = gr_prop_label(s->prop);
    wchar_t prop[24];
    switch (gr_step_cat(s)) {
        case GR_CAT_SWITCHER:
            swprintf(key, (size_t)key_cap, L"switcher|%hs", s->act == GR_ACT_PREVIEW || s->act == GR_ACT_PROGRAM ? s->prop : "");
            swprintf(label, (size_t)label_cap, L"Scenes");
            break;
        case GR_CAT_LAYERS:
            swprintf(key, (size_t)key_cap, L"show|%ls", s->target);
            swprintf(label, (size_t)label_cap, L"%ls \x00B7 shown", slash ? slash + 1 : s->target);
            break;
        case GR_CAT_TASKS:
            swprintf(key, (size_t)key_cap, L"tasks");
            swprintf(label, (size_t)label_cap, L"Other tasks");
            break;
        case GR_CAT_SOURCES:
            swprintf(key, (size_t)key_cap, L"src|%ls", s->target);
            swprintf(label, (size_t)label_cap, L"%ls", s->target);
            break;
        default:
            swprintf(key, (size_t)key_cap, L"set|%ls|%hs", s->target, s->prop);
            swprintf(prop, 24, L"%hs", s->prop);
            swprintf(label, (size_t)label_cap, L"%ls \x00B7 %ls", slash ? slash + 1 : s->target, nice ? nice : prop);
            break;
    }
}

static void secs(float ms, wchar_t* out, int cap) {
    if (ms < 1000.0f) swprintf(out, (size_t)cap, L"%.0f ms", ms);
    else swprintf(out, (size_t)cap, L"%.3g s", ms / 1000.0f);
}

void gr_step_summary(const GrStep* s, wchar_t* out, int cap) {
    wchar_t d[24];
    switch (s->act) {
        case GR_ACT_PREVIEW: swprintf(out, (size_t)cap, L"Next: %ls", s->target); break;
        case GR_ACT_PROGRAM: swprintf(out, (size_t)cap, L"Live: %ls", s->target); break;
        case GR_ACT_CUT:     swprintf(out, (size_t)cap, L"Cut"); break;
        case GR_ACT_AUTO:    swprintf(out, (size_t)cap, L"Transition"); break;
        case GR_ACT_TBAR:    swprintf(out, (size_t)cap, L"Transition to %ls", s->value); break;
        case GR_ACT_SHOW:    swprintf(out, (size_t)cap, L"Show"); break;
        case GR_ACT_HIDE:    swprintf(out, (size_t)cap, L"Hide"); break;
        case GR_ACT_TOGGLE:  swprintf(out, (size_t)cap, L"Toggle"); break;
        case GR_ACT_SET:
            if (s->dur_ms > 0.0f) { secs(s->dur_ms, d, 24); swprintf(out, (size_t)cap, L"\x2192 %ls over %ls", s->value, d); }
            else swprintf(out, (size_t)cap, L"= %ls", s->value);
            break;
        case GR_ACT_FIELD:   swprintf(out, (size_t)cap, L"%hs = %ls", s->prop, s->value); break;
        case GR_ACT_SPARE:   swprintf(out, (size_t)cap, L"Spare %ls", s->value[0] ? s->value : L"(next)"); break;
        case GR_ACT_MARK:    swprintf(out, (size_t)cap, L"Mark"); break;
        case GR_ACT_REPLAY:  swprintf(out, (size_t)cap, L"Replay %ls", s->value[0] ? s->value : L"(last)"); break;
        case GR_ACT_RUN:     swprintf(out, (size_t)cap, L"Run %ls", s->target); break;
        default:             swprintf(out, (size_t)cap, L"%hs", gr_act_names[s->act]); break;
    }
}

/* Re-sorts and finds the step again by its contents and moment (steps are values: no ids) */
static bool same(const GrStep* a, const GrStep* b) {
    return a->act == b->act && a->at_ms == b->at_ms && a->dur_ms == b->dur_ms && a->ease == b->ease && !wcscmp(a->target, b->target) &&
           !strcmp(a->prop, b->prop) && !wcscmp(a->value, b->value);
}

static int resort(GrTask* t, const GrStep* s) {
    gr_task_sort(t);
    for (size_t i = 0; i < t->steps.count; ++i) if (same(&t->steps.items[i], s)) return (int)i;
    return -1;
}

int gr_task_add_at(GrProduction* P, GrObjId task, const GrStep* s) {
    GrTask* t = gr_task_get(P, task);
    if (!t) return -1;
    GrStep c = *s;
    c.at_ms = fmaxf(0.0f, c.at_ms);
    c.dur_ms = fmaxf(0.0f, c.dur_ms);
    if (!gr_vec_push(&t->steps, c)) return -1;
    const int i = resort(t, &c);
    gr_prod_touch(P, GR_OBJ_TASK, task);
    return i;
}

int gr_task_retime(GrProduction* P, GrObjId task, int index, float at_ms, float dur_ms) {
    GrTask* t = gr_task_get(P, task);
    if (!t || index < 0 || (size_t)index >= t->steps.count) return -1;
    GrStep* s = &t->steps.items[index];
    s->at_ms = fmaxf(0.0f, roundf(at_ms));
    s->dur_ms = fmaxf(0.0f, roundf(dur_ms));
    const GrStep c = *s;
    const int i = resort(t, &c);
    gr_prod_touch(P, GR_OBJ_TASK, task);
    return i;
}

int gr_task_set_step(GrProduction* P, GrObjId task, int index, const GrStep* s) {
    GrTask* t = gr_task_get(P, task);
    if (!t || index < 0 || (size_t)index >= t->steps.count) return -1;
    t->steps.items[index] = *s;
    const int i = resort(t, s);
    gr_prod_touch(P, GR_OBJ_TASK, task);
    return i;
}

void gr_task_remove_step(GrProduction* P, GrObjId task, int index) {
    GrTask* t = gr_task_get(P, task);
    if (!t || index < 0 || (size_t)index >= t->steps.count) return;
    memmove(&t->steps.items[index], &t->steps.items[index + 1], (t->steps.count - (size_t)index - 1) * sizeof(GrStep));
    t->steps.count--;
    gr_prod_touch(P, GR_OBJ_TASK, task);
}

int gr_task_lanes(const GrTask* t, int* lane_of, wchar_t (*labels)[64], int cap) {
    /* Keys of the lanes so far; a task has few lanes, a linear search is the fastest there is */
    enum { KEYS = 128 };
    static wchar_t keys[KEYS][140];
    int n = 0;
    for (size_t i = 0; i < t->steps.count; ++i) {
        wchar_t key[140], label[64];
        gr_step_lane(&t->steps.items[i], key, 140, label, 64);
        int k = 0;
        while (k < n && wcscmp(keys[k], key)) k++;
        if (k == n) {
            if (n >= cap || n >= KEYS) { lane_of[i] = n - 1; continue; }
            wcscpy(keys[n], key);
            if (labels) wcscpy(labels[n], label);
            n++;
        }
        lane_of[i] = k;
    }
    return n;
}

/* ---- Tracks and their points ------------------------------------------------------------------------ */

static GrTrack* track_at(GrProduction* P, GrObjId task, int track) {
    GrTask* t = gr_task_get(P, task);
    return t && track >= 0 && (size_t)track < t->tracks.count ? &t->tracks.items[track] : NULL;
}

int gr_track_of(GrProduction* P, GrObjId task, const wchar_t* target, const char* prop, bool make) {
    GrTask* t = gr_task_get(P, task);
    if (!t) return -1;
    /* beside the others of the same target: after its last */
    size_t after = t->tracks.count;
    for (size_t i = 0; i < t->tracks.count; ++i) {
        if (wcscmp(t->tracks.items[i].target, target)) continue;
        if (!strcmp(t->tracks.items[i].prop, prop)) return (int)i;
        after = i + 1;
    }
    if (!make) return -1;
    GrTrack n;
    memset(&n, 0, sizeof n);
    wcsncpy(n.target, target, 95);
    strncpy(n.prop, prop, 23);
    if (!gr_vec_push(&t->tracks, n)) return -1;
    memmove(&t->tracks.items[after + 1], &t->tracks.items[after], (t->tracks.count - 1 - after) * sizeof n);
    t->tracks.items[after] = n;
    gr_prod_touch(P, GR_OBJ_TASK, task);
    return (int)after;
}

void gr_track_remove(GrProduction* P, GrObjId task, int track) {
    GrTrack* k = track_at(P, task, track);
    if (!k) return;
    gr_track_free(k);
    gr_vec_remove(&gr_task_get(P, task)->tracks, (size_t)track);
    gr_prod_touch(P, GR_OBJ_TASK, task);
}

void gr_track_off(GrProduction* P, GrObjId task, int track, bool off) {
    GrTrack* k = track_at(P, task, track);
    if (!k || k->off == off) return;
    k->off = off;
    gr_prod_touch(P, GR_OBJ_TASK, task);
}

int gr_key_put(GrProduction* P, GrObjId task, int track, float at_ms, double v) {
    GrTrack* k = track_at(P, task, track);
    if (!k) return -1;
    at_ms = fmaxf(0.0f, roundf(at_ms));
    size_t i = 0;
    while (i < k->keys.count && k->keys.items[i].at_ms < at_ms - 0.5f) i++;
    if (i < k->keys.count && fabsf(k->keys.items[i].at_ms - at_ms) <= 0.5f) k->keys.items[i].v = v;
    else {
        const GrKey n = { at_ms, v, GR_EASE_INOUT };
        if (!gr_vec_push(&k->keys, n)) return -1;
        memmove(&k->keys.items[i + 1], &k->keys.items[i], (k->keys.count - 1 - i) * sizeof n);
        k->keys.items[i] = n;
    }
    gr_prod_touch(P, GR_OBJ_TASK, task);
    return (int)i;
}

void gr_key_set(GrProduction* P, GrObjId task, int track, int key, float at_ms, double v, int ease) {
    GrTrack* k = track_at(P, task, track);
    if (!k || key < 0 || (size_t)key >= k->keys.count) return;
    GrKey* q = &k->keys.items[key];
    if (at_ms >= 0.0f) {
        const float lo = key ? q[-1].at_ms + 1.0f : 0.0f, hi = (size_t)key + 1 < k->keys.count ? q[1].at_ms - 1.0f : 1e9f;
        q->at_ms = fminf(fmaxf(roundf(at_ms), lo), fmaxf(lo, hi));
    }
    q->v = v;
    if (ease >= 0 && ease < GR_EASES) q->ease = (uint8_t)ease;
    gr_prod_touch(P, GR_OBJ_TASK, task);
}

void gr_key_remove(GrProduction* P, GrObjId task, int track, int key) {
    GrTrack* k = track_at(P, task, track);
    if (!k || key < 0 || (size_t)key >= k->keys.count) return;
    if (k->keys.count == 1) { gr_track_remove(P, task, track); return; }
    gr_vec_remove(&k->keys, (size_t)key);
    gr_prod_touch(P, GR_OBJ_TASK, task);
}

const wchar_t* gr_prop_label(const char* prop) {
    static const struct { const char* p; const wchar_t* l; } k[] = {
        { "x", L"Left" }, { "y", L"Top" }, { "w", L"Width" }, { "h", L"Height" }, { "rot", L"Rotation" }, { "opacity", L"Opacity" },
        { "crop_l", L"Crop left" }, { "crop_t", L"Crop top" }, { "crop_r", L"Crop right" }, { "crop_b", L"Crop bottom" }, { "visible", L"Shown" },
        { "blend", L"Blend" }, { "key_tol", L"Key tolerance" }, { "key_color", L"Key colour" }, { "gain_db", L"Sound level" }, { "pan", L"Sound pan" },
        { "mute", L"Sound muted" }, { "blur", L"Blur" }, { "fill.color", L"Fill colour" }, { "stroke.color", L"Stroke colour" }, { "stroke.width", L"Stroke width" },
        { "text.size", L"Text size" }, { "text.tracking", L"Tracking" }, { "radius.tl", L"Corner, top left" }, { "radius.tr", L"Corner, top right" },
        { "radius.br", L"Corner, bottom right" }, { "radius.bl", L"Corner, bottom left" }, { "shadow.opacity", L"Shadow opacity" }, { "shadow.size", L"Shadow size" },
        { "shadow.distance", L"Shadow distance" }, { "shadow.color", L"Shadow colour" }, { "glow.opacity", L"Glow opacity" }, { "glow.size", L"Glow size" },
    };
    for (size_t i = 0; i < GR_COUNT(k); ++i) if (!strcmp(k[i].p, prop)) return k[i].l;
    return NULL;
}

void gr_track_label(GrProduction* P, const GrTrack* t, wchar_t* who, int who_cap, wchar_t* what, int what_cap) {
    const wchar_t* slash = t->target[0] == L'#' || t->target[0] == L'.' ? NULL : wcschr(t->target, L'/');
    swprintf(who, (size_t)who_cap, L"%ls", slash ? slash + 1 : t->target);
    GrTargets ts;
    gr_targets(P, t->target, 0, &ts);
    const wchar_t* nice = gr_prop_label(t->prop);
    if (!(ts.n && ts.at[0].type == GR_OBJ_LAYER && gr_proc_prop_label((const GrLayer*)ts.at[0].obj, t->prop, what, what_cap))) {
        if (nice) swprintf(what, (size_t)what_cap, L"%ls", nice);
        else {
            swprintf(what, (size_t)what_cap, L"%hs", t->prop);
            for (wchar_t* c = what; *c; ++c) if (*c == L'_' || *c == L'.') *c = L' ';
            if (what[0] >= L'a' && what[0] <= L'z') what[0] = (wchar_t)(what[0] - 32);
        }
    }
    /* an id is the name of no one thing: show whose it is */
    if (t->target[0] == L'#' && ts.n == 1 && ts.at[0].type == GR_OBJ_LAYER && ((GrLayer*)ts.at[0].obj)->name[0])
        swprintf(who, (size_t)who_cap, L"%ls  %ls", t->target, ((GrLayer*)ts.at[0].obj)->name);
    gr_targets_free(&ts);
}
