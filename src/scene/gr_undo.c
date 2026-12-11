#include "scene/gr_undo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STEPS_MAX 200

static void drop(GrUndo* u, GrUndoText* t) { u->bytes -= t->n; free(t->p); t->p = NULL; t->n = 0; }
static void forget_future(GrUndo* u) {
    for (size_t i = 0; i < u->future.count; ++i) drop(u, &u->future.items[i]);
    u->future.count = 0;
}

static bool take(GrProduction* P, GrUndoText* out) { out->p = gr_prod_snapshot(P, &out->n); return out->p != NULL; }

void gr_undo_free(GrUndo* u) {
    forget_future(u);
    for (size_t i = 0; i < u->past.count; ++i) drop(u, &u->past.items[i]);
    if (u->now.p) drop(u, &u->now);
    gr_vec_free(&u->past);
    gr_vec_free(&u->future);
    u->bytes = 0;
}

void gr_undo_reset(GrUndo* u, GrProduction* P) {
    gr_undo_free(u);
    if (take(P, &u->now)) u->bytes = u->now.n;
    u->version = P->version;
}

bool gr_undo_note(GrUndo* u, GrProduction* P) {
    if (u->now.p && u->version == P->version) return false;
    GrUndoText t;
    if (!take(P, &t)) return false;
    u->version = P->version;
    if (u->now.p && t.n == u->now.n && !memcmp(t.p, u->now.p, t.n)) { free(t.p); return false; }
    if (u->now.p && !gr_vec_push(&u->past, u->now)) drop(u, &u->now);
    u->now = t;
    u->bytes += t.n;
    forget_future(u);
    /* the oldest go when there are too many, or they take too much */
    const size_t most = u->max_bytes ? u->max_bytes : (size_t)64 << 20;
    while (u->past.count > 1 && (u->past.count > STEPS_MAX || u->bytes > most)) { drop(u, &u->past.items[0]); gr_vec_remove(&u->past, 0); }
    return true;
}

/* Every scene on air in t, or it isn't taken back */
static bool take_back(GrUndo* u, GrProduction* P, const GrUndoText* t) {
    GrObjId air[16];
    size_t n = 0;
    for (size_t i = 0; i < P->banks.count && n < 16; ++i) if (P->banks.items[i].program) air[n++] = P->banks.items[i].program;
    GrProduction look;                          /* read apart first: the air never sees it */
    gr_prod_init(&look);
    bool ok = gr_prod_restore(&look, t->p, t->n);
    for (size_t i = 0; ok && i < n; ++i)
        if (!gr_scene_get(&look, air[i]) && gr_scene_get(P, air[i])) { ok = false; swprintf(P->error, 160, L"That would take away the scene on air: put another one on air first"); }
    gr_prod_free(&look);
    if (!ok) return false;
    ok = gr_prod_restore(P, t->p, t->n);
    u->version = P->version;
    return ok;
}

static bool step(GrUndo* u, GrProduction* P, bool back) {
    gr_undo_note(u, P);                         /* what wasn't over yet is a step of its own */
    /* sides picked after: noting empties the future */
    if (!(back ? u->past.count : u->future.count) || !u->now.p) return false;
    const GrUndoText t = back ? u->past.items[u->past.count - 1] : u->future.items[u->future.count - 1];
    if (!take_back(u, P, &t)) return false;
    const bool kept = back ? gr_vec_push(&u->future, u->now) : gr_vec_push(&u->past, u->now);
    if (!kept) drop(u, &u->now);
    if (back) u->past.count--; else u->future.count--;
    u->now = t;
    return true;
}

bool gr_undo_back(GrUndo* u, GrProduction* P) { return step(u, P, true); }
bool gr_undo_forward(GrUndo* u, GrProduction* P) { return step(u, P, false); }
