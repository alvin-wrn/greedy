#include "scene/gr_animate.h"
#include "scene/gr_names.h"
#include "scene/gr_taskedit.h"
#include <math.h>
#include <string.h>

bool gr_animate_prop(const GrProp* p) {
    if (p->type != GR_P_FLOAT && p->type != GR_P_INT && p->type != GR_P_BOOL && p->type != GR_P_COLOR && p->type != GR_P_ENUM) return false;
    /* what it is, how it is kept, what its effects are: not a matter of time */
    return strcmp(p->name, "locked") && strcmp(p->name, "kind") && strcmp(p->name, "sync") && !(!strncmp(p->name, "proc", 4) && strstr(p->name, ".kind"));
}

static void* object_of(GrProduction* P, const GrPosed* q) {
    switch (q->type) {
        case GR_OBJ_LAYER: { GrScene* sc = gr_scene_get(P, q->scene); return sc ? gr_layer_get(sc, q->obj, NULL) : NULL; }
        case GR_OBJ_SOURCE: return gr_src_get(P, q->obj);
        case GR_OBJ_SCENE: return gr_scene_get(P, q->obj);
        case GR_OBJ_BANK: return gr_bank_get(P, q->obj);
        default: return NULL;
    }
}

static void remember(GrAnimator* a, const GrTarget* t, const GrProp* p, double was) {
    for (size_t i = 0; i < a->posed.count; ++i) if (a->posed.items[i].obj == t->id && a->posed.items[i].prop == p) return;
    const GrPosed q = { t->type, t->id, t->scene, p, was };
    gr_vec_push(&a->posed, q);
}

static void look(GrAnimator* a, GrProduction* P) {
    const GrScene* sc = gr_scene_get(P, a->scene);
    gr_vec_clear(&a->seen);
    if (sc && sc->layers.count && gr_vec_reserve(&a->seen, sc->layers.count)) {
        memcpy(a->seen.items, sc->layers.items, sc->layers.count * sizeof(GrLayer));
        a->seen.count = sc->layers.count;
    }
    a->version = P->version;
}

static void pose(GrAnimator* a, GrProduction* P) {
    const GrTask* t = gr_task_get(P, a->task);
    for (size_t i = 0; t && i < t->tracks.count; ++i) {
        const GrTrack* k = &t->tracks.items[i];
        if (k->off || !k->keys.count) continue;
        GrTargets ts;
        gr_targets(P, k->target, a->scene, &ts);
        for (size_t q = 0; q < ts.n; ++q) {
            /* only what is in the scene worked on: anything else may be on air */
            if (ts.at[q].type != GR_OBJ_LAYER || ts.at[q].scene != a->scene) continue;
            const GrProp* p = gr_prop_find(ts.at[q].type, k->prop);
            if (!p) continue;
            const double now = gr_prop_num(ts.at[q].obj, p), v = gr_track_at(k, p->type, a->at_ms);
            remember(a, &ts.at[q], p, now);
            if (now != v) gr_prop_set_num(P, ts.at[q].type, ts.at[q].obj, p, v);
        }
        gr_targets_free(&ts);
    }
    look(a, P);
}

bool gr_animate_start(GrAnimator* a, GrProduction* P, GrObjId task, GrObjId scene, float at_ms) {
    if (a->on) gr_animate_stop(a, P);
    GrTask* t = gr_task_get(P, task);
    const GrScene* sc = gr_scene_get(P, scene);
    if (!t || !sc) return false;
    a->on = true;
    a->task = task;
    a->scene = scene;
    a->at_ms = fmaxf(0.0f, at_ms);
    gr_task_stop(P, task);                      /* a live run of it would pull the same strings */
    pose(a, P);
    return true;
}

void gr_animate_stop(GrAnimator* a, GrProduction* P) {
    if (!a->on) return;
    a->on = a->playing = false;
    for (size_t i = 0; i < a->posed.count; ++i) {
        const GrPosed* q = &a->posed.items[i];
        void* o = object_of(P, q);
        if (o && gr_prop_num(o, q->prop) != q->was) gr_prop_set_num(P, q->type, o, q->prop, q->was);
    }
    gr_vec_free(&a->posed);
    gr_vec_free(&a->seen);
}

void gr_animate_lift(GrAnimator* a, GrProduction* P) {
    if (!a->on) return;
    void (*cb)(void*, GrObjType, GrObjId) = P->changed;
    const uint32_t version = P->version;
    const bool dirty = P->dirty;
    P->changed = NULL;
    for (size_t i = 0; i < a->posed.count; ++i) {
        GrPosed* q = &a->posed.items[i];
        void* o = object_of(P, q);
        if (!o) continue;
        const double now = gr_prop_num(o, q->prop);
        if (now != q->was) gr_prop_set_num(P, q->type, o, q->prop, q->was);
        q->was = now;
    }
    P->changed = cb;
    P->version = version;
    P->dirty = dirty;
}

void gr_animate_seek(GrAnimator* a, GrProduction* P, float ms) {
    if (!a->on) return;
    gr_animate_tick(a, P, 0);                   /* what was changed at the moment it leaves */
    a->at_ms = fmaxf(0.0f, ms);
    pose(a, P);
}

void gr_animate_play(GrAnimator* a, GrProduction* P, GrTime now) {
    if (!a->on) return;
    if (!a->playing) {
        gr_animate_tick(a, P, now);
        const GrTask* t = gr_task_get(P, a->task);
        a->from_ms = t && a->at_ms >= gr_task_length(t) - 1.0f ? 0.0f : a->at_ms;
        a->t0 = now;
    }
    a->playing = !a->playing;
    look(a, P);
}

/* The track that moves this property of this layer already (-1: none) */
static int track_moving(GrAnimator* a, GrProduction* P, const GrTask* t, const void* layer, const char* prop) {
    for (size_t i = 0; i < t->tracks.count; ++i) {
        if (strcmp(t->tracks.items[i].prop, prop)) continue;
        GrTargets ts;
        bool hit = false;
        gr_targets(P, t->tracks.items[i].target, a->scene, &ts);
        for (size_t q = 0; q < ts.n; ++q) hit |= ts.at[q].obj == layer;
        gr_targets_free(&ts);
        if (hit) return (int)i;
    }
    return -1;
}

static bool changed(GrAnimator* a, GrProduction* P) {
    int np;
    const GrProp* ps = gr_props(GR_OBJ_LAYER, &np);
    bool any = false, shared = false;
    const GrScene* sc = gr_scene_get(P, a->scene);
    for (size_t k = 0; sc && k < sc->layers.count; ++k) {
        const GrLayer* l = &sc->layers.items[k], *was = NULL;
        if (k < a->seen.count && a->seen.items[k].id == l->id) was = &a->seen.items[k];
        else for (size_t i = 0; i < a->seen.count && !was; ++i) if (a->seen.items[i].id == l->id) was = &a->seen.items[i];
        if (!was) continue;                     /* new: nothing about it changed */
        for (int i = 0; i < np; ++i) {
            const GrProp* p = &ps[i];
            if (!memcmp((const char*)l + p->off, (const char*)was + p->off, p->size) || !gr_animate_prop(p)) continue;
            /* an effect put there or taken away moves the values of the others: that is not animating them */
            if (!strncmp(p->name, "proc", 4)) { const int s = p->name[4] - '1'; if (s >= 0 && s < GR_PROCS && l->proc[s].kind != was->proc[s].kind) continue; }
            const GrTarget tg = { GR_OBJ_LAYER, (void*)l, l->id, a->scene };
            const double v = gr_prop_num(l, p), before = gr_prop_num(was, p);
            remember(a, &tg, p, before);
            GrTask* t = gr_task_get(P, a->task);
            if (!t) return any;
            int tr = track_moving(a, P, t, l, p->name);
            if (tr < 0) {
                wchar_t target[96];
                gr_target_text(P, GR_OBJ_LAYER, l->id, a->scene, target, 96);
                tr = gr_track_of(P, a->task, target, p->name, true);
                if (tr < 0) continue;
                /* a move needs somewhere to come from: where it was, at the start */
                if (a->at_ms > 0.0f) gr_key_put(P, a->task, tr, 0.0f, before);
            } else {
                GrTargets ts;
                gr_targets(P, t->tracks.items[tr].target, a->scene, &ts);
                shared |= ts.n > 1;
                gr_targets_free(&ts);
            }
            gr_key_put(P, a->task, tr, a->at_ms, v);
            any = true;
        }
    }
    if (shared) pose(a, P);                     /* a class: the others follow */
    return any;
}

bool gr_animate_tick(GrAnimator* a, GrProduction* P, GrTime now) {
    if (!a->on) return false;
    const GrTask* t = gr_task_get(P, a->task);
    if (!t || !gr_scene_get(P, a->scene)) { gr_animate_stop(a, P); return true; }
    if (a->playing && now) {
        const float len = gr_task_length(t);
        a->at_ms = a->from_ms + (float)((double)(now - a->t0) / 1e6);
        if (a->at_ms >= len) {
            if (t->loop && len > 10.0f) { a->at_ms = fmodf(a->at_ms, len); a->from_ms = a->at_ms; a->t0 = now; }
            else { a->at_ms = len; a->playing = false; }
        }
        pose(a, P);
        return true;
    }
    if (P->version == a->version) return false;
    /* tasks running or transitions change things too: those aren't the operator's hand */
    const bool hand = P->runs.count == 0 && P->anims.count == 0;
    const bool any = hand && changed(a, P);
    look(a, P);
    return any;
}
