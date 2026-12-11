#include "scene/gr_arrange.h"
#include "base/gr_map.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

const wchar_t* const gr_align_labels[GR_ALIGNS] = {
    L"Align left edges", L"Align horizontal centres", L"Align right edges", L"Align top edges", L"Align vertical centres",
    L"Align bottom edges", L"Distribute horizontally", L"Distribute vertically", L"Space horizontally", L"Space vertically",
};
const wchar_t* const gr_align_to_labels[GR_ALIGN_TOS] = { L"Selection", L"Container", L"Canvas", L"Key layer" };

/* ---- The tree ---- */

size_t gr_arrange_rows(const GrScene* sc, const GrObjId* closed, size_t nclosed, GrLayerRow* out, size_t cap) {
    if (!sc || !sc->layers.count) return 0;
    const size_t n = sc->layers.count;
    /* Children of each layer (n: the top level), in list order: counted, then placed */
    GrMap at;
    memset(&at, 0, sizeof at);
    for (size_t i = 0; i < n; ++i) gr_map_put(&at, sc->layers.items[i].id, i);
    uint32_t* parent = (uint32_t*)malloc(n * sizeof(uint32_t));
    uint32_t* start = (uint32_t*)calloc(n + 2, sizeof(uint32_t));
    uint32_t* list = (uint32_t*)malloc(n * sizeof(uint32_t));
    uint32_t* stack = (uint32_t*)malloc((n + 1) * sizeof(uint32_t));
    uint16_t* depth = (uint16_t*)malloc((n + 1) * sizeof(uint16_t));
    size_t rows = 0;
    if (!parent || !start || !list || !stack || !depth) goto done;
    for (size_t i = 0; i < n; ++i) {
        uint64_t p;
        const GrLayer* l = &sc->layers.items[i];
        /* a parent that isn't a group of this scene: at the top level */
        parent[i] = (uint32_t)n;
        if (l->parent && gr_map_get(&at, l->parent, &p) && sc->layers.items[p].kind == GR_LK_GROUP && p != i) parent[i] = (uint32_t)p;
        start[parent[i] + 1]++;
    }
    for (size_t i = 0; i <= n; ++i) start[i + 1] += start[i];
    {
        uint32_t* fill = (uint32_t*)malloc((n + 1) * sizeof(uint32_t));
        if (!fill) goto done;
        memcpy(fill, start, (n + 1) * sizeof(uint32_t));
        for (size_t i = 0; i < n; ++i) list[fill[parent[i]]++] = (uint32_t)i;
        free(fill);
    }
    /* Depth first, the last child (the top) first; a cycle in parents can't loop: each layer is listed once */
    /* (pushed in list order, so the top, last in the list, comes off first) */
    size_t sp = 0;
    for (uint32_t k = start[n]; k < start[n + 1]; ++k) { stack[sp] = list[k]; depth[sp] = 0; sp++; }
    size_t guard = 0;
    while (sp && guard++ <= n) {
        sp--;
        const uint32_t i = stack[sp];
        const uint16_t d = depth[sp];
        const GrLayer* l = &sc->layers.items[i];
        const bool group = l->kind == GR_LK_GROUP;
        const bool kids = start[i + 1] > start[i];
        bool open = true;
        for (size_t c = 0; c < nclosed && open; ++c) if (closed[c] == l->id) open = false;
        if (rows < cap) out[rows] = (GrLayerRow){ i, d, group, open, kids, -1 };
        rows++;
        if (group && open && d < 60000)
            for (uint32_t k = start[i]; k < start[i + 1] && sp <= n; ++k) { stack[sp] = list[k]; depth[sp] = (uint16_t)(d + 1); sp++; }
    }
done:
    free(parent); free(start); free(list); free(stack); free(depth);
    gr_map_free(&at);
    return rows;
}

/* ---- Where a layer is ---- */

static void mat_mul(const float* a, const float* b, float* o) {
    const float r[6] = { a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1], a[0] * b[2] + a[2] * b[3], a[1] * b[2] + a[3] * b[3],
                         a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5] };
    memcpy(o, r, sizeof r);
}

/* The layer's own matrix in its parent's space: turned about its centre */
static void own_mat(const GrLayer* l, float* m) {
    if (l->rot == 0.0f) { m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 1; m[4] = l->x; m[5] = l->y; return; }
    const float a = l->rot * 3.14159265f / 180.0f, c = cosf(a), s = sinf(a), hw = l->w * 0.5f, hh = l->h * 0.5f;
    m[0] = c; m[1] = s; m[2] = -s; m[3] = c;
    m[4] = l->x + hw - (c * hw - s * hh);
    m[5] = l->y + hh - (s * hw + c * hh);
}

/* The parent group's space onto the canvas (identity at the top level) */
static void parent_mat(GrScene* sc, const GrLayer* l, float* m) {
    m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 1; m[4] = 0; m[5] = 0;
    GrObjId up = l->parent;
    for (int guard = 0; up && guard < 256; ++guard) {
        const GrLayer* g = gr_layer_get(sc, up, NULL);
        if (!g || g->kind != GR_LK_GROUP) break;
        float gm[6];
        own_mat(g, gm);
        mat_mul(gm, m, m);
        up = g->parent;
    }
}

void gr_arrange_matrix(GrScene* sc, const GrLayer* l, float* m) {
    float p[6], o[6];
    parent_mat(sc, l, p);
    own_mat(l, o);
    mat_mul(p, o, m);
}

static GrRectF box_of(const float* m, float w, float h) {
    const float xs[4] = { 0, w, w, 0 }, ys[4] = { 0, 0, h, h };
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < 4; ++i) {
        const float X = m[0] * xs[i] + m[2] * ys[i] + m[4], Y = m[1] * xs[i] + m[3] * ys[i] + m[5];
        x0 = fminf(x0, X); y0 = fminf(y0, Y); x1 = fmaxf(x1, X); y1 = fmaxf(y1, Y);
    }
    return (GrRectF){ x0, y0, x1 - x0, y1 - y0 };
}

GrRectF gr_arrange_bounds(GrScene* sc, const GrLayer* l) {
    float m[6];
    gr_arrange_matrix(sc, l, m);
    return box_of(m, l->w, l->h);
}

GrObjId gr_arrange_pick(const GrDrawList* plan, float x, float y, float slop) {
    if (!plan) return 0;
    for (size_t i = plan->count; i-- > 0;) {
        const GrDrawItem* it = &plan->items[i];
        if (it->op != GR_OP_ITEM || it->depth > 0 || (it->state & GR_ITEM_HIDDEN)) continue;   /* inside nested scenes: their own layers */
        const float* m = it->m;
        const float det = m[0] * m[3] - m[1] * m[2];
        if (fabsf(det) < 1e-12f) continue;
        /* the point in the layer's own space */
        const float dx = x - m[4], dy = y - m[5];
        const float lx = (m[3] * dx - m[2] * dy) / det, ly = (-m[1] * dx + m[0] * dy) / det;
        const float sx = sqrtf(m[0] * m[0] + m[1] * m[1]), sy = sqrtf(m[2] * m[2] + m[3] * m[3]);
        const float ex = slop / fmaxf(sx, 1e-6f), ey = slop / fmaxf(sy, 1e-6f);
        if (lx >= -ex && ly >= -ey && lx <= it->lw + ex && ly <= it->lh + ey) return it->layer;
    }
    return 0;
}

/* ---- Drawing with a tool ---- */

GrRectF gr_arrange_box(float x0, float y0, float x1, float y1, bool even, bool centred) {
    float dx = x1 - x0, dy = y1 - y0;
    if (even) {
        const float s = fmaxf(fabsf(dx), fabsf(dy));
        dx = dx < 0.0f ? -s : s;
        dy = dy < 0.0f ? -s : s;
    }
    if (centred) return (GrRectF){ x0 - fabsf(dx), y0 - fabsf(dy), fabsf(dx) * 2.0f, fabsf(dy) * 2.0f };
    return (GrRectF){ fminf(x0, x0 + dx), fminf(y0, y0 + dy), fabsf(dx), fabsf(dy) };
}

/* ---- Moving ---- */

void gr_arrange_delta(GrScene* sc, const GrLayer* l, float dx, float dy, float* lx, float* ly) {
    float p[6];
    parent_mat(sc, l, p);
    const float det = p[0] * p[3] - p[1] * p[2];
    if (fabsf(det) < 1e-12f) { *lx = dx; *ly = dy; return; }
    *lx = (p[3] * dx - p[2] * dy) / det;
    *ly = (-p[1] * dx + p[0] * dy) / det;
}

void gr_arrange_into(GrScene* sc, GrObjId parent, float x, float y, float* px, float* py) {
    *px = x; *py = y;
    const GrLayer* g = parent ? gr_layer_get(sc, parent, NULL) : NULL;
    if (!g) return;
    float m[6];
    gr_arrange_matrix(sc, g, m);
    const float det = m[0] * m[3] - m[1] * m[2];
    if (fabsf(det) < 1e-12f) return;
    const float dx = x - m[4], dy = y - m[5];
    *px = (m[3] * dx - m[2] * dy) / det;
    *py = (-m[1] * dx + m[0] * dy) / det;
}

GrObjId gr_arrange_top(GrScene* sc, GrObjId id) {
    for (int guard = 0; guard < 256; ++guard) {
        const GrLayer* l = gr_layer_get(sc, id, NULL);
        if (!l || !l->parent || !gr_layer_get(sc, l->parent, NULL)) return id;
        id = l->parent;
    }
    return id;
}

GrObjId gr_arrange_below(GrScene* sc, GrObjId id, GrObjId inside) {
    for (int guard = 0; guard < 256; ++guard) {
        const GrLayer* l = gr_layer_get(sc, id, NULL);
        if (!l) return 0;
        if (l->parent == inside) return id;
        if (!l->parent) return 0;
        id = l->parent;
    }
    return 0;
}

/* Moves a layer by (dx, dy) on the canvas: its parent may be turned */
static void move_by(GrProduction* P, GrScene* sc, GrLayer* l, float dx, float dy) {
    if (dx == 0.0f && dy == 0.0f) return;
    float lx, ly;
    gr_arrange_delta(sc, l, dx, dy, &lx, &ly);
    const GrProp* px = gr_prop_find(GR_OBJ_LAYER, "x"), *py = gr_prop_find(GR_OBJ_LAYER, "y");
    if (lx != 0.0f) gr_prop_set_num(P, GR_OBJ_LAYER, l, px, l->x + lx);
    if (ly != 0.0f) gr_prop_set_num(P, GR_OBJ_LAYER, l, py, l->y + ly);
}

bool gr_arrange_drop(GrProduction* P, GrScene* sc, GrObjId id, GrObjId target, GrDrop where) {
    size_t ti;
    GrLayer* l = gr_layer_get(sc, id, NULL);
    GrLayer* t = gr_layer_get(sc, target, &ti);
    if (!l || !t || id == target) return false;
    const GrObjId parent = where == GR_DROP_INTO ? target : t->parent;
    if (where == GR_DROP_INTO && t->kind != GR_LK_GROUP) return false;
    if (parent && (parent == id || gr_layer_in(sc, parent, id))) return false;     /* into itself */
    /* where it is on the canvas now, kept: its box in the new parent's space */
    float before[6];
    gr_arrange_matrix(sc, l, before);
    if (l->parent != parent) {
        if (!gr_layer_place(P, sc, id, parent, 0)) return false;
        l = gr_layer_get(sc, id, NULL);
        float after[6];
        gr_arrange_matrix(sc, l, after);
        move_by(P, sc, l, before[4] - after[4], before[5] - after[5]);
        /* a turned parent turns it too: what it was turned on the canvas is kept as well as can be by its own turn */
    }
    /* Its place in the list: above the target is just after it (or after all the target holds, which
       is drawn with it); below is just before it; into, last of the group's */
    size_t li;
    gr_layer_get(sc, id, &li);
    t = gr_layer_get(sc, target, &ti);
    int to;
    if (where == GR_DROP_INTO) {
        to = (int)sc->layers.count - 1;
        /* last among the group's: after its last child in the list, or just after the group */
        int last = (int)ti;
        for (size_t i = 0; i < sc->layers.count; ++i) if (i != li && sc->layers.items[i].parent == target && (int)i > last) last = (int)i;
        to = last;
    } else if (where == GR_DROP_ABOVE) to = (int)ti;
    else to = (int)ti - 1;
    /* gr_layer_move takes the place it ends at: moving down the list shifts the rest up by one */
    if ((int)li > to) to += 1;
    to = GR_CLAMP(to, 0, (int)sc->layers.count - 1);
    if ((int)li != to) gr_layer_move(P, sc, id, to);
    return true;
}

/* ---- Aligning ---- */

typedef struct Item { GrLayer* l; GrRectF b; } Item;

static int by_x(const void* a, const void* b) {
    const float d = (((const Item*)a)->b.x + ((const Item*)a)->b.w * 0.5f) - (((const Item*)b)->b.x + ((const Item*)b)->b.w * 0.5f);
    return d < 0 ? -1 : d > 0;
}
static int by_y(const void* a, const void* b) {
    const float d = (((const Item*)a)->b.y + ((const Item*)a)->b.h * 0.5f) - (((const Item*)b)->b.y + ((const Item*)b)->b.h * 0.5f);
    return d < 0 ? -1 : d > 0;
}

static GrRectF container_of(GrScene* sc, const GrLayer* l) {
    const GrLayer* g = l->parent ? gr_layer_get(sc, l->parent, NULL) : NULL;
    if (g && g->kind == GR_LK_GROUP) return gr_arrange_bounds(sc, g);
    return (GrRectF){ 0, 0, (float)sc->w, (float)sc->h };
}

int gr_arrange_align(GrProduction* P, GrScene* sc, const GrObjId* ids, size_t n, GrAlign how, GrAlignTo to, GrObjId key) {
    if (!sc || !ids || !n || how < 0 || how >= GR_ALIGNS) return 0;
    Item* it = (Item*)malloc(n * sizeof(Item));
    if (!it) return 0;
    size_t m = 0;
    for (size_t i = 0; i < n; ++i) {
        GrLayer* l = gr_layer_get(sc, ids[i], NULL);
        bool dup = false;
        for (size_t j = 0; j < m && !dup; ++j) dup = it[j].l == l;
        if (!l || dup) continue;
        /* a layer whose group is also in the list moves with it */
        bool held = false;
        for (size_t j = 0; j < n && !held; ++j) held = ids[j] != l->id && gr_layer_in(sc, l->id, ids[j]);
        if (held) continue;
        it[m++] = (Item){ l, gr_arrange_bounds(sc, l) };
    }
    int moved = 0;
    const bool spread = how >= GR_DISTRIBUTE_H;
    const bool horiz = how <= GR_ALIGN_RIGHT || how == GR_DISTRIBUTE_H || how == GR_SPACE_H;
    /* the box aligned against, for all of them, or each against its container */
    GrRectF ref = { 0 };
    const GrLayer* keyl = to == GR_TO_KEY ? gr_layer_get(sc, key, NULL) : NULL;
    if (to == GR_TO_KEY && !keyl) to = GR_TO_SELECTION;
    /* One on its own has nothing of the selection to go against but itself: what holds it, then */
    if (m == 1 && (to == GR_TO_SELECTION || it[0].l == keyl)) { to = GR_TO_CONTAINER; keyl = NULL; }
    if (to == GR_TO_SELECTION || (spread && to == GR_TO_KEY)) {
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (size_t i = 0; i < m; ++i) {
            x0 = fminf(x0, it[i].b.x); y0 = fminf(y0, it[i].b.y);
            x1 = fmaxf(x1, it[i].b.x + it[i].b.w); y1 = fmaxf(y1, it[i].b.y + it[i].b.h);
        }
        ref = (GrRectF){ x0, y0, x1 - x0, y1 - y0 };
    } else if (to == GR_TO_CANVAS) ref = (GrRectF){ 0, 0, (float)sc->w, (float)sc->h };
    else if (to == GR_TO_KEY) ref = gr_arrange_bounds(sc, keyl);
    else if (m) ref = container_of(sc, it[0].l);
    if (!spread) {
        for (size_t i = 0; i < m; ++i) {
            if (it[i].l->locked || it[i].l == keyl) continue;
            const GrRectF r = to == GR_TO_CONTAINER ? container_of(sc, it[i].l) : ref;
            const GrRectF b = it[i].b;
            float dx = 0.0f, dy = 0.0f;
            switch (how) {
                case GR_ALIGN_LEFT:    dx = r.x - b.x; break;
                case GR_ALIGN_HCENTER: dx = (r.x + r.w * 0.5f) - (b.x + b.w * 0.5f); break;
                case GR_ALIGN_RIGHT:   dx = (r.x + r.w) - (b.x + b.w); break;
                case GR_ALIGN_TOP:     dy = r.y - b.y; break;
                case GR_ALIGN_VCENTER: dy = (r.y + r.h * 0.5f) - (b.y + b.h * 0.5f); break;
                case GR_ALIGN_BOTTOM:  dy = (r.y + r.h) - (b.y + b.h); break;
                default: break;
            }
            if (fabsf(dx) > 1e-4f || fabsf(dy) > 1e-4f) { move_by(P, sc, it[i].l, dx, dy); moved++; }
        }
        free(it);
        return moved;
    }
    /* Spreading: against the selection the outermost two stay; against a box they go to its edges */
    const bool within = to == GR_TO_SELECTION || to == GR_TO_KEY;
    if (m < (within ? 3u : 2u)) { free(it); return 0; }
    qsort(it, m, sizeof(Item), horiz ? by_x : by_y);
    const float lo = horiz ? ref.x : ref.y, hi = horiz ? ref.x + ref.w : ref.y + ref.h;
    float want[512];
    float* pos = m <= 512 ? want : (float*)malloc(m * sizeof(float));
    if (!pos) { free(it); return 0; }
    #define B0(i) (horiz ? it[i].b.x : it[i].b.y)
    #define BS(i) (horiz ? it[i].b.w : it[i].b.h)
    if (how == GR_DISTRIBUTE_H || how == GR_DISTRIBUTE_V) {
        /* centres: from the first's to the last's (against a box: the first at its start, the last at its end) */
        const float c0 = within ? B0(0) + BS(0) * 0.5f : lo + BS(0) * 0.5f;
        const float c1 = within ? B0(m - 1) + BS(m - 1) * 0.5f : hi - BS(m - 1) * 0.5f;
        for (size_t i = 0; i < m; ++i) pos[i] = c0 + (c1 - c0) * (float)i / (float)(m - 1) - BS(i) * 0.5f;
    } else {
        float total = 0.0f;
        for (size_t i = 0; i < m; ++i) total += BS(i);
        const float a = within ? B0(0) : lo, b = within ? B0(m - 1) + BS(m - 1) : hi;
        const float gap = (b - a - total) / (float)(m - 1);
        float at = a;
        for (size_t i = 0; i < m; ++i) { pos[i] = at; at += BS(i) + gap; }
    }
    for (size_t i = 0; i < m; ++i) {
        if (it[i].l->locked) continue;
        const float d = pos[i] - B0(i);
        if (fabsf(d) > 1e-4f) { move_by(P, sc, it[i].l, horiz ? d : 0.0f, horiz ? 0.0f : d); moved++; }
    }
    #undef B0
    #undef BS
    if (pos != want) free(pos);
    free(it);
    return moved;
}
