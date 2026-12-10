#include "scene/gr_taskedit.h"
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
    switch (gr_step_cat(s)) {
        case GR_CAT_SWITCHER:
            swprintf(key, (size_t)key_cap, L"switcher|%hs", s->act == GR_ACT_PREVIEW || s->act == GR_ACT_PROGRAM ? s->prop : "");
            swprintf(label, (size_t)label_cap, L"Switcher");
            break;
        case GR_CAT_LAYERS:
            swprintf(key, (size_t)key_cap, L"show|%ls", s->target);
            swprintf(label, (size_t)label_cap, L"%ls \x00B7 shown", s->target);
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
            swprintf(label, (size_t)label_cap, L"%ls \x00B7 %hs", s->target, s->prop);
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
        case GR_ACT_PREVIEW: swprintf(out, (size_t)cap, L"Preview %ls", s->target); break;
        case GR_ACT_PROGRAM: swprintf(out, (size_t)cap, L"On air %ls", s->target); break;
        case GR_ACT_CUT:     swprintf(out, (size_t)cap, L"Cut"); break;
        case GR_ACT_AUTO:    swprintf(out, (size_t)cap, L"Auto"); break;
        case GR_ACT_TBAR:    swprintf(out, (size_t)cap, L"T-bar %ls", s->value); break;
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
