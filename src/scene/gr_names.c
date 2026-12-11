#include "scene/gr_names.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

wchar_t* gr_name_id(GrObjType type, void* o) {
    switch (type) {
        case GR_OBJ_SOURCE: return ((GrSource*)o)->tag;
        case GR_OBJ_SCENE:  return ((GrScene*)o)->tag;
        case GR_OBJ_LAYER:  return ((GrLayer*)o)->tag;
        default: return NULL;
    }
}
wchar_t* gr_name_classes(GrObjType type, void* o) {
    switch (type) {
        case GR_OBJ_SOURCE: return ((GrSource*)o)->classes;
        case GR_OBJ_SCENE:  return ((GrScene*)o)->classes;
        case GR_OBJ_LAYER:  return ((GrLayer*)o)->classes;
        default: return NULL;
    }
}

static bool word_char(wchar_t c) { return iswalnum(c) || c == L'-' || c == L'_'; }

/* The word at *at (letters, digits, - and _), copied; false: none */
static bool take_word(const wchar_t** at, wchar_t out[32]) {
    int n = 0;
    while (word_char(**at)) { if (n < 31) out[n++] = **at; ++*at; }
    out[n] = 0;
    return n > 0;
}

bool gr_class_has(const wchar_t* classes, const wchar_t* cls) {
    const size_t n = wcslen(cls);
    for (const wchar_t* s = classes; n && (s = wcsstr(s, cls)) != NULL; s += n)
        if ((s == classes || s[-1] == L' ') && (s[n] == 0 || s[n] == L' ')) return true;
    return false;
}

/* ---- Every thing that can carry them ---- */

typedef bool (*Visit)(void* ctx, GrObjType type, void* obj, GrObjId id, const GrScene* sc);    /* false: enough */

static bool each_layer(GrScene* sc, Visit f, void* ctx) {
    for (size_t k = 0; k < sc->layers.count; ++k) if (!f(ctx, GR_OBJ_LAYER, &sc->layers.items[k], sc->layers.items[k].id, sc)) return false;
    return true;
}

/* within: a draft whose layers stand for its scene's (0: live ones only); all: drafts too */
static void each(GrProduction* P, GrObjId within, bool all, Visit f, void* ctx) {
    const GrScene* w = within ? gr_scene_get(P, within) : NULL;
    const GrObjId instead = w ? w->draft_of : 0;
    for (size_t i = 0; i < P->sources.count; ++i) if (!f(ctx, GR_OBJ_SOURCE, &P->sources.items[i], P->sources.items[i].id, NULL)) return;
    for (size_t i = 0; i < P->scenes.count; ++i) {
        GrScene* sc = &P->scenes.items[i];
        if (!all && ((sc->draft_of && sc->id != within) || sc->id == instead)) continue;
        if (!f(ctx, GR_OBJ_SCENE, sc, sc->id, sc) || !each_layer(sc, f, ctx)) return;
    }
}

/* ---- What a target means ---- */

static void add(GrTargets* t, GrTarget x) {
    for (size_t i = 0; i < t->n; ++i) if (t->at[i].obj == x.obj) return;
    if (t->n == t->cap) {
        const size_t cap = t->cap * 2;
        GrTarget* q = (GrTarget*)malloc(cap * sizeof *q);
        if (!q) return;
        memcpy(q, t->at, t->n * sizeof *q);
        if (t->at != t->few) free(t->at);
        t->at = q;
        t->cap = cap;
    }
    t->at[t->n++] = x;
}
void gr_targets_free(GrTargets* t) { if (t->at != t->few) free(t->at); t->at = t->few; t->n = 0; }

typedef struct Want { GrTargets* out; wchar_t name[32]; bool cls; } Want;
static bool want(void* ctx, GrObjType type, void* obj, GrObjId id, const GrScene* sc) {
    Want* w = (Want*)ctx;
    if (w->cls ? !gr_class_has(gr_name_classes(type, obj), w->name) : _wcsicmp(gr_name_id(type, obj), w->name) != 0) return true;
    add(w->out, (GrTarget){ type, obj, id, type == GR_OBJ_LAYER ? sc->id : 0 });
    return w->cls;                              /* an id is one thing's */
}

/* A layer's path in the scene being edited, by the scene's own layers */
static bool in_scene(GrProduction* P, const wchar_t* text, GrObjId within, GrTargets* out) {
    GrScene* sc = within ? gr_scene_get(P, within) : NULL;
    const size_t n = sc ? wcslen(sc->name) : 0;
    if (!sc) return false;
    const wchar_t* name = !wcsncmp(text, sc->name, n) && text[n] == L'/' ? text + n + 1 : wcschr(text, L'/') ? NULL : text;
    for (size_t k = 0; name && k < sc->layers.count; ++k)
        if (!wcscmp(sc->layers.items[k].name, name)) { add(out, (GrTarget){ GR_OBJ_LAYER, &sc->layers.items[k], sc->layers.items[k].id, sc->id }); return true; }
    return false;
}

static bool named(GrProduction* P, const wchar_t* text, GrObjId within, GrTargets* out) {
    if (in_scene(P, text, within, out)) return true;
    GrScene* sc = NULL;
    GrLayer* l = gr_layer_find(P, text, &sc);
    if (l) { add(out, (GrTarget){ GR_OBJ_LAYER, l, l->id, sc->id }); return true; }
    GrObjType type;
    void* o = gr_object_named(P, text, &type);
    if (!o) return false;
    add(out, (GrTarget){ type, o, *(const GrObjId*)o, 0 });
    return true;
}

void gr_targets(GrProduction* P, const wchar_t* text, GrObjId within, GrTargets* out) {
    out->at = out->few;
    out->n = 0;
    out->cap = GR_COUNT(out->few);
    if (text[0] != L'#' && text[0] != L'.' && (named(P, text, within, out) || !wcschr(text, L','))) return;
    for (const wchar_t* s = text; *s;) {
        while (*s == L' ' || *s == L',') s++;
        if (*s == L'#' || *s == L'.') {
            Want w = { .out = out, .cls = *s == L'.' };
            s++;
            if (take_word(&s, w.name)) each(P, within, false, want, &w);
            else if (*s) s++;
            continue;
        }
        wchar_t one[96];
        int n = 0;
        while (*s && *s != L',') { if (n < 95) one[n++] = *s; s++; }
        while (n && one[n - 1] == L' ') n--;
        one[n] = 0;
        if (n) named(P, one, within, out);
    }
}

/* ---- Naming ---- */

typedef struct Same { const wchar_t* name; GrObjType type; const void* obj; GrObjId id, origin; bool taken; } Same;
static bool same(void* ctx, GrObjType type, void* obj, GrObjId id, const GrScene* sc) {
    (void)sc;
    Same* s = (Same*)ctx;
    if (obj == s->obj || _wcsicmp(gr_name_id(type, obj), s->name)) return true;
    /* a draft's layer and the one it prepares are the same one */
    const GrObjId origin = type == GR_OBJ_LAYER ? ((GrLayer*)obj)->origin : type == GR_OBJ_SCENE ? ((GrScene*)obj)->draft_of : 0;
    if (type == s->type && ((origin && origin == s->id) || (s->origin && s->origin == id))) return true;
    s->taken = true;
    return false;
}

bool gr_name_tidy(GrProduction* P, GrObjType type, const void* obj, bool classes, const wchar_t* text, wchar_t out[96]) {
    int n = 0;
    const int cap = classes ? 95 : 31;
    if (classes) {
        out[0] = 0;
        for (const wchar_t* s = text; *s;) {
            wchar_t w[32];
            if (!take_word(&s, w)) { s++; continue; }
            if (gr_class_has(out, w) || n + (int)wcslen(w) + 1 > cap) continue;
            n += swprintf(out + n, (size_t)(96 - n), n ? L" %ls" : L"%ls", w);
        }
        return true;
    }
    for (const wchar_t* s = text; *s && n < cap; ++s) {
        if (word_char(*s)) out[n++] = *s;
        else if (n && out[n - 1] != L'-') out[n++] = L'-';
    }
    while (n && out[n - 1] == L'-') n--;
    out[n] = 0;
    if (!n) return true;
    Same q = { out, type, obj, *(const GrObjId*)obj, type == GR_OBJ_LAYER ? ((const GrLayer*)obj)->origin : type == GR_OBJ_SCENE ? ((const GrScene*)obj)->draft_of : 0, false };
    each(P, 0, true, same, &q);
    if (q.taken) swprintf(P->error, 160, L"#%ls is something else's id already", out);
    return !q.taken;
}

static void id_set(GrProduction* P, GrObjType type, void* obj, const wchar_t* text) { gr_prop_set(P, type, obj, gr_prop_find(type, "id"), text); }

void gr_target_text(GrProduction* P, GrObjType type, GrObjId id, GrObjId scene, wchar_t* out, int cap) {
    out[0] = 0;
    GrScene* sc = type == GR_OBJ_LAYER ? gr_scene_get(P, scene) : NULL;
    void* o = type == GR_OBJ_LAYER ? (sc ? (void*)gr_layer_get(sc, id, NULL) : NULL) : type == GR_OBJ_SOURCE ? (void*)gr_src_get(P, id) :
              type == GR_OBJ_SCENE ? (void*)gr_scene_get(P, id) : type == GR_OBJ_BANK ? (void*)gr_bank_get(P, id) : (void*)gr_task_get(P, id);
    if (!o) return;
    const wchar_t* tag = gr_name_id(type, o);
    if (tag && tag[0]) { swprintf(out, (size_t)cap, L"#%ls", tag); return; }
    if (type == GR_OBJ_LAYER) swprintf(out, (size_t)cap, L"%ls/%ls", sc->name, ((GrLayer*)o)->name);
    else swprintf(out, (size_t)cap, L"%ls", type == GR_OBJ_SOURCE ? ((GrSource*)o)->name : type == GR_OBJ_SCENE ? ((GrScene*)o)->name : type == GR_OBJ_BANK ? ((GrBank*)o)->name : ((GrTask*)o)->name);
    /* Does that find it? A name shared, empty, or that reads as something else doesn't */
    GrTargets t;
    gr_targets(P, out, scene, &t);
    bool ok = t.n == 1 && t.at[0].obj == o;
    gr_targets_free(&t);
    if (ok && type == GR_OBJ_LAYER) ok = ((GrLayer*)o)->name[0] != 0;
    if (ok && type == GR_OBJ_LAYER) for (size_t k = 0; k < sc->layers.count; ++k) if (&sc->layers.items[k] != o && !wcscmp(sc->layers.items[k].name, ((GrLayer*)o)->name)) ok = false;
    if (ok || !tag) return;
    const wchar_t* name = type == GR_OBJ_LAYER ? ((GrLayer*)o)->name : type == GR_OBJ_SOURCE ? ((GrSource*)o)->name : ((GrScene*)o)->name;
    wchar_t mine[64];
    swprintf(mine, 64, L"%.20ls%ls%u", name[0] ? name : L"layer", L"-", type == GR_OBJ_LAYER && ((GrLayer*)o)->origin ? ((GrLayer*)o)->origin : id);
    id_set(P, type, o, mine);
    if (tag[0]) swprintf(out, (size_t)cap, L"#%ls", tag);
}

/* ---- The list of them ---- */

typedef struct Coll { GrProduction* P; GrNameList* out; } Coll;
static void entry(GrNameList* l, const wchar_t* name, bool cls, int uses, int steps) {
    for (size_t i = 0; i < l->count; ++i)
        if (l->items[i].cls == cls && (cls ? !wcscmp(l->items[i].name, name) : !_wcsicmp(l->items[i].name, name))) { l->items[i].uses += uses; l->items[i].steps += steps; return; }
    GrNameEntry e;
    memset(&e, 0, sizeof e);
    wcsncpy(e.name, name, 31);
    e.cls = cls;
    e.uses = uses;
    e.steps = steps;
    gr_vec_push(l, e);
}
static bool collect(void* ctx, GrObjType type, void* obj, GrObjId id, const GrScene* sc) {
    (void)id;
    Coll* c = (Coll*)ctx;
    /* What a draft's layer has and its live one has too is counted once; what only the draft has, is its own */
    const void* live = NULL;
    if (type == GR_OBJ_LAYER && sc && sc->draft_of && ((const GrLayer*)obj)->origin) {
        GrScene* from = gr_scene_get(c->P, sc->draft_of);
        if (from) live = gr_layer_get(from, ((const GrLayer*)obj)->origin, NULL);
    }
    if (type == GR_OBJ_SCENE && ((const GrScene*)obj)->draft_of) live = gr_scene_get(c->P, ((const GrScene*)obj)->draft_of);
    const wchar_t* tag = gr_name_id(type, obj);
    if (tag[0]) entry(c->out, tag, false, !(live && !_wcsicmp(gr_name_id(type, (void*)live), tag)), 0);
    for (const wchar_t* s = gr_name_classes(type, obj); *s;) { wchar_t w[32]; if (take_word(&s, w)) entry(c->out, w, true, !(live && gr_class_has(gr_name_classes(type, (void*)live), w)), 0); else s++; }
    return true;
}
/* The ids and classes a target names */
static void in_target(GrNameList* l, const wchar_t* text) {
    if (text[0] != L'#' && text[0] != L'.') return;
    for (const wchar_t* s = text; *s;) {
        if (*s != L'#' && *s != L'.') { s++; continue; }
        const bool cls = *s++ == L'.';
        wchar_t w[32];
        if (take_word(&s, w)) entry(l, w, cls, 0, 1);
    }
}
static int by_name(const void* a, const void* b) {
    const GrNameEntry* x = (const GrNameEntry*)a, *y = (const GrNameEntry*)b;
    return x->cls != y->cls ? (int)x->cls - (int)y->cls : _wcsicmp(x->name, y->name);
}

void gr_names_list(GrProduction* P, GrNameList* out) {
    gr_vec_clear(out);
    Coll c = { P, out };
    each(P, 0, true, collect, &c);
    for (size_t i = 0; i < P->tasks.count; ++i) {
        const GrTask* t = &P->tasks.items[i];
        for (size_t k = 0; k < t->steps.count; ++k) in_target(out, t->steps.items[k].target);
        for (size_t k = 0; k < t->tracks.count; ++k) in_target(out, t->tracks.items[k].target);
    }
    if (out->count > 1) qsort(out->items, out->count, sizeof *out->items, by_name);
}

void gr_class_set(GrProduction* P, GrObjType type, void* obj, const wchar_t* cls, bool on) {
    const wchar_t* have = gr_name_classes(type, obj);
    if (!have || gr_class_has(have, cls) == on) return;
    wchar_t out[200] = L"";
    for (const wchar_t* s = have; *s;) {
        wchar_t w[32];
        if (!take_word(&s, w)) { s++; continue; }
        if (wcscmp(w, cls)) { if (out[0]) wcscat(out, L" "); wcscat(out, w); }
    }
    if (on) { if (out[0]) wcscat(out, L" "); wcsncat(out, cls, 31); }
    gr_prop_set(P, type, obj, gr_prop_find(type, "class"), out);
}

typedef struct Ren { GrProduction* P; bool cls; const wchar_t* old, *to; } Ren;
static bool rename_one(void* ctx, GrObjType type, void* obj, GrObjId id, const GrScene* sc) {
    (void)id; (void)sc;
    Ren* r = (Ren*)ctx;
    if (r->cls) {
        if (!gr_class_has(gr_name_classes(type, obj), r->old)) return true;
        gr_class_set(r->P, type, obj, r->old, false);
        if (r->to[0]) gr_class_set(r->P, type, obj, r->to, true);
    } else if (!_wcsicmp(gr_name_id(type, obj), r->old)) {
        wcsncpy(gr_name_id(type, obj), r->to, 31);      /* known to be free; a draft's layer and its live one both change */
        gr_prod_touch(r->P, type, *(const GrObjId*)obj);
    }
    return true;
}
/* The old handle in a target, written as the new one */
static bool retarget(wchar_t* text, size_t cap, bool cls, const wchar_t* old, const wchar_t* to) {
    if (text[0] != L'#' && text[0] != L'.') return false;
    wchar_t out[200];
    size_t n = 0;
    bool hit = false;
    for (const wchar_t* s = text; *s && n < 160;) {
        out[n++] = *s;
        if ((*s != L'#' && *s != L'.') || (*s == L'.') != cls) { s++; continue; }
        s++;
        const wchar_t* at = s;
        wchar_t w[32];
        if (!take_word(&s, w)) continue;
        const bool mine = cls ? !wcscmp(w, old) : !_wcsicmp(w, old);
        hit |= mine;
        for (const wchar_t* q = mine ? to : at; mine ? *q : q < s; ++q) if (n < 160) out[n++] = *q;
    }
    out[n] = 0;
    if (hit) { wcsncpy(text, out, cap - 1); text[cap - 1] = 0; }
    return hit;
}

bool gr_names_rename(GrProduction* P, bool cls, const wchar_t* old, const wchar_t* to) {
    wchar_t tidy[96];
    static const GrObjId none = 0;
    if (cls) { const wchar_t* s = to; while (*s && !word_char(*s)) s++; wchar_t w[32]; if (!take_word(&s, w)) w[0] = 0; wcscpy(tidy, w); }
    else {
        if (_wcsicmp(old, to) && !gr_name_tidy(P, GR_OBJ_BANK, &none, false, to, tidy)) return false;
        if (!_wcsicmp(old, to)) { wcsncpy(tidy, to, 31); tidy[31] = 0; }
    }
    if (!wcscmp(old, tidy)) return true;
    Ren r = { P, cls, old, tidy };
    each(P, 0, true, rename_one, &r);
    if (!tidy[0]) return true;
    for (size_t i = 0; i < P->tasks.count; ++i) {
        GrTask* t = &P->tasks.items[i];
        bool hit = false;
        for (size_t k = 0; k < t->steps.count; ++k) hit |= retarget(t->steps.items[k].target, 96, cls, old, tidy);
        for (size_t k = 0; k < t->tracks.count; ++k) hit |= retarget(t->tracks.items[k].target, 96, cls, old, tidy);
        if (hit) gr_prod_touch(P, GR_OBJ_TASK, t->id);
    }
    return true;
}

/* ---- Tasks keep finding what is renamed ---------------------------------------------------------------- */

static bool put(GrProduction* P, GrTask* t, wchar_t* target, const wchar_t* to) {
    if (!wcscmp(target, to)) return false;
    wcsncpy(target, to, 95);
    target[95] = 0;
    gr_prod_touch(P, GR_OBJ_TASK, t->id);
    return true;
}

/* A layer of `scene` called `old`, now `name`: what a target that meant it should say (false: it meant another) */
static bool layer_meant(GrProduction* P, const GrTask* t, const wchar_t* target, const GrScene* sc, const wchar_t* old) {
    const size_t n = wcslen(sc->name);
    if (!wcsncmp(target, sc->name, n) && target[n] == L'/') return !wcscmp(target + n + 1, old);
    if (wcscmp(target, old)) return false;
    if (t->scene == sc->id) return true;
    GrTargets ts;                               /* by its name alone: if nothing is called that any more, it was this one */
    gr_targets(P, target, 0, &ts);
    const bool other = ts.n > 0;
    gr_targets_free(&ts);
    return !other;
}

static void layer_renamed(GrProduction* P, GrObjId scene, GrObjId layer, const wchar_t* old) {
    const GrScene* sc = gr_scene_get(P, scene);
    if (!sc) return;
    /* another of that name below it, in the same scene: that is the one a name finds */
    for (size_t i = 0; i < sc->layers.count && sc->layers.items[i].id != layer; ++i) if (!wcscmp(sc->layers.items[i].name, old)) return;
    wchar_t to[96] = L"";
    for (size_t i = 0; i < P->tasks.count; ++i) {
        GrTask* t = &P->tasks.items[i];
        for (size_t k = 0; k < t->steps.count + t->tracks.count; ++k) {
            wchar_t* tg = k < t->steps.count ? t->steps.items[k].target : t->tracks.items[k - t->steps.count].target;
            if (!layer_meant(P, t, tg, sc, old)) continue;
            if (!to[0]) gr_target_text(P, GR_OBJ_LAYER, layer, scene, to, 96);
            if (to[0]) put(P, t, tg, to);
        }
    }
}

void gr_name_follow(GrProduction* P, GrObjType type, GrObjId id, const wchar_t* old) {
    if (!old[0] || !P->tasks.count) return;
    if (type == GR_OBJ_LAYER) {
        for (size_t i = 0; i < P->scenes.count; ++i)
            if (!P->scenes.items[i].draft_of && gr_layer_get(&P->scenes.items[i], id, NULL)) { layer_renamed(P, P->scenes.items[i].id, id, old); return; }
        return;                                 /* a draft's: its tasks follow when it is sent */
    }
    const wchar_t* name = type == GR_OBJ_SCENE ? (gr_scene_get(P, id) ? gr_scene_get(P, id)->name : NULL) : type == GR_OBJ_SOURCE ? (gr_src_get(P, id) ? gr_src_get(P, id)->name : NULL) :
                          type == GR_OBJ_BANK ? (gr_bank_get(P, id) ? gr_bank_get(P, id)->name : NULL) : (gr_task_get(P, id) ? gr_task_get(P, id)->name : NULL);
    if (!name) return;
    GrObjType ot;
    const bool other = gr_object_named(P, old, &ot) != NULL;       /* something else is called that: it is what is meant */
    wchar_t now[64];
    wcsncpy(now, name, 63);
    now[63] = 0;
    const size_t n = wcslen(old);
    const bool scene_left = type == GR_OBJ_SCENE && gr_scene_find(P, old);
    for (size_t i = 0; i < P->tasks.count; ++i) {
        GrTask* t = &P->tasks.items[i];
        for (size_t k = 0; k < t->steps.count + t->tracks.count; ++k) {
            GrStep* s = k < t->steps.count ? &t->steps.items[k] : NULL;
            wchar_t* tg = s ? s->target : t->tracks.items[k - t->steps.count].target;
            if (type == GR_OBJ_SCENE && !scene_left && !wcsncmp(tg, old, n) && tg[n] == L'/') {
                wchar_t to[200];
                swprintf(to, 200, L"%ls%ls", now, tg + n);
                if (wcslen(to) < 96) put(P, t, tg, to);
                continue;
            }
            /* a step that can only mean this kind of thing means it, whatever else is called the same */
            const bool sure = s && ((type == GR_OBJ_SCENE && !scene_left && (s->act == GR_ACT_PREVIEW || s->act == GR_ACT_PROGRAM)) || (type == GR_OBJ_TASK && s->act == GR_ACT_RUN));
            if (!wcscmp(tg, old) && (sure || !other)) put(P, t, tg, now);
            if (s && type == GR_OBJ_SOURCE && s->act == GR_ACT_SPARE && !wcscmp(s->value, old)) { wcscpy(s->value, now); gr_prod_touch(P, GR_OBJ_TASK, t->id); }
        }
    }
}

void gr_task_rescene(GrProduction* P, GrObjId task, GrObjId scene) {
    GrTask* t = gr_task_get(P, task);
    const GrScene* to = scene ? gr_scene_get(P, scene) : NULL;
    if (to && to->draft_of) { scene = to->draft_of; to = gr_scene_get(P, scene); }
    if (!t || t->scene == scene) return;
    const GrScene* from = t->scene ? gr_scene_get(P, t->scene) : NULL;
    t->scene = scene;
    gr_prod_touch(P, GR_OBJ_TASK, task);
    if (!to || !from) return;
    const size_t n = wcslen(from->name);
    for (size_t k = 0; k < t->steps.count + t->tracks.count; ++k) {
        wchar_t* tg = k < t->steps.count ? t->steps.items[k].target : t->tracks.items[k - t->steps.count].target;
        const wchar_t* layer = NULL;
        wchar_t name[64], out[200];
        if (!wcsncmp(tg, from->name, n) && tg[n] == L'/') layer = tg + n + 1;
        else if (tg[0] == L'#') {               /* one thing's handle: the layer of the same name there is its counterpart */
            GrTargets ts;
            gr_targets(P, tg, 0, &ts);
            if (ts.n == 1 && ts.at[0].type == GR_OBJ_LAYER && ts.at[0].scene == from->id) { wcscpy(name, ((const GrLayer*)ts.at[0].obj)->name); layer = name; }
            gr_targets_free(&ts);
            bool there = false;
            for (size_t i = 0; layer && i < to->layers.count; ++i) there |= !wcscmp(to->layers.items[i].name, layer);
            if (!there) layer = NULL;
        }
        if (!layer) continue;
        swprintf(out, 200, L"%ls/%ls", to->name, layer);
        if (wcslen(out) < 96) put(P, t, tg, out);
    }
}
