#include "app/gr_workspace.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_log.h"
#include "base/gr_settings.h"
#include "ui/gr_controls.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct GrWsGroup {
    GrGroup    g;
    GrPanelWin win;             /* when it floats */
    int        key;
    float      weight;          /* docked: its share of its column's (or zone's) stack */
    int        col;             /* docked in a side: its column (0 the leftmost); elsewhere 0 */
};

#define EDGE_DIP    24.0f       /* a window dropped this close to an edge of the main window docks into that empty zone */
#define BAND_DIP    48.0f       /* this close to a docked group's top or bottom edge: a new group above or below it */
#define TARGET_DIP  88.0f       /* the center's target */
#define SLOP_DIP    6.0f        /* a press must move this far to become a drag */
#define GRIP_DIP    3.0f        /* either side of a line that is dragged */
#define CORNER_DIP  14.0f       /* the square around where a side's line meets the bottom's: a click there gives the corner to the other */
#define MIN_BODY_DIP 56.0f      /* a stacked group keeps its header and this much of its body */
#define BOTTOM_DIP  220.0f      /* the bottom zone opens this high */

static const char* const kPlaceName[] = { "left", "right", "bottom", "center", "float" };

/* ---- Small helpers ------------------------------------------------------------------------------- */

static GrUi ui_of(GrWorkspace* ws) { return ws->host.ui(ws->host.ctx); }

static GrWsPanel* rec_of(GrWorkspace* ws, const GrPanel* p) {
    for (size_t i = 0; i < ws->panels.count; ++i) if (ws->panels.items[i].panel == p) return &ws->panels.items[i];
    return NULL;
}

static GrWsGroup* group_of(GrWorkspace* ws, const GrPanel* p, int* tab) {
    for (int z = 0; z < GR_WS_ZONES; ++z)
        for (size_t k = 0; k < ws->zone[z].groups.count; ++k) {
            const int i = gr_group_find(&ws->zone[z].groups.items[k]->g, p);
            if (i >= 0) { if (tab) *tab = i; return ws->zone[z].groups.items[k]; }
        }
    for (size_t k = 0; k < ws->floats.count; ++k) {
        const int i = gr_group_find(&ws->floats.items[k]->g, p);
        if (i >= 0) { if (tab) *tab = i; return ws->floats.items[k]; }
    }
    return NULL;
}

/* Where a docked group is: its zone and its place in the stack */
static bool where(GrWorkspace* ws, const GrWsGroup* G, int* zone, int* index) {
    for (int z = 0; z < GR_WS_ZONES; ++z)
        for (size_t k = 0; k < ws->zone[z].groups.count; ++k)
            if (ws->zone[z].groups.items[k] == G) { *zone = z; *index = (int)k; return true; }
    return false;
}

static bool floating(const GrWsGroup* G) { return G->g.place == GR_PLACE_FLOAT; }
static bool across(int zone) { return zone == GR_PLACE_BOTTOM; }        /* its stack runs left to right */
static bool sided(int zone) { return zone == GR_PLACE_LEFT || zone == GR_PLACE_RIGHT; }   /* holds columns */

/* ---- Columns (sides) ---------------------------------------------------------------------------- */

static int ncols(const GrWsZone* Z) { return Z->groups.count ? Z->groups.items[Z->groups.count - 1]->col + 1 : 0; }

/* Columns stay numbered 0.. with none empty: after a group leaves, the columns after an emptied one move in */
static void compact(GrWsZone* Z) {
    bool used[GR_WS_COLS] = { false };
    for (size_t i = 0; i < Z->groups.count; ++i) used[GR_CLAMP(Z->groups.items[i]->col, 0, GR_WS_COLS - 1)] = true;
    int map[GR_WS_COLS], n = 0;
    for (int c = 0; c < GR_WS_COLS; ++c) if (used[c]) { map[c] = n; Z->col_dip[n] = Z->col_dip[c]; n++; } else map[c] = 0;
    for (size_t i = 0; i < Z->groups.count; ++i) Z->groups.items[i]->col = map[GR_CLAMP(Z->groups.items[i]->col, 0, GR_WS_COLS - 1)];
}

/* Room for a column at `at`: those from it on move one right. False: the side is full. */
static bool new_column(GrWsZone* Z, int at) {
    const int n = ncols(Z);
    if (n >= GR_WS_COLS) return false;
    at = GR_CLAMP(at, 0, n);
    for (size_t i = 0; i < Z->groups.count; ++i) if (Z->groups.items[i]->col >= at) Z->groups.items[i]->col++;
    memmove(&Z->col_dip[at + 1], &Z->col_dip[at], (size_t)(n - at) * sizeof(float));
    Z->col_dip[at] = GR_PANEL_MIN_W;             /* opens at its narrowest */
    return true;
}

static void inval_main(GrWorkspace* ws, GrRectF r) { if (r.w > 0.0f && r.h > 0.0f) ws->host.invalidate(ws->host.ctx, gr_recti_of(r)); }

static void inval_group(GrWorkspace* ws, GrWsGroup* G) {
    if (floating(G)) gr_panelwin_invalidate(&G->win, (GrRectI){ 0, 0, 0, 0 });
    else inval_main(ws, G->g.dock.rect);
}

/* The docked groups changed size or number: the work area changes with them */
static void layout_changed(GrWorkspace* ws) {
    ws->host.relayout(ws->host.ctx);
    inval_main(ws, ws->area);
}

/* Every panel shown is the active tab of an open group; the rest are hidden (and cost nothing) */
static void visibility(GrWorkspace* ws) {
    for (size_t i = 0; i < ws->panels.count; ++i) {
        GrPanel* p = ws->panels.items[i].panel;
        int tab = -1;
        GrWsGroup* G = group_of(ws, p, &tab);
        const bool on = G && G->g.active == tab && (!floating(G) || G->win.hwnd);
        if (on != p->shown) {
            gr_panel_set_visible(p, on);
            if (on) gr_panel_damage_all(p);
        }
        if (!on && ws->focus == p) ws->focus = NULL;
    }
}

static void layout_saved(GrWorkspace* ws) {
    gr_ws_save(ws);
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);
}

static GrWsGroup* new_group(GrPlace place) {
    GrWsGroup* G = (GrWsGroup*)calloc(1, sizeof *G);
    if (!G) return NULL;
    gr_dock_init(&G->g.dock);
    G->g.place = place;
    G->weight = 1.0f;
    return G;
}

/* Into the zone's stack at `at`, kept within its column's run (groups stay sorted by column) */
static bool insert_group(GrWsZone* Z, size_t at, GrWsGroup* G) {
    size_t lo = 0, hi;
    while (lo < Z->groups.count && Z->groups.items[lo]->col < G->col) lo++;
    for (hi = lo; hi < Z->groups.count && Z->groups.items[hi]->col == G->col; ++hi) {}
    at = GR_CLAMP(at, lo, hi);
    if (!gr_vec_push(&Z->groups, G)) return false;
    memmove(&Z->groups.items[at + 1], &Z->groups.items[at], (Z->groups.count - 1u - at) * sizeof(GrWsGroup*));
    Z->groups.items[at] = G;
    return true;
}

static void forget_pointers(GrWorkspace* ws, GrWsGroup* G) {
    if (ws->hover == G) ws->hover = NULL;
    if (ws->pressed == G) { ws->pressed = NULL; ws->header_down = false; }
    if (ws->body == G) ws->body = NULL;
    ws->sizing = ws->split_hot = false;          /* the lines are numbered by group: they move */
}

/* Takes a group out of where it is (a zone or the floating list); its window stays */
static void detach(GrWorkspace* ws, GrWsGroup* G) {
    int z, i;
    if (where(ws, G, &z, &i)) {
        GrWsZone* Z = &ws->zone[z];
        memmove(&Z->groups.items[i], &Z->groups.items[i + 1], (Z->groups.count - (size_t)i - 1u) * sizeof(GrWsGroup*));
        Z->groups.count--;
        if (sided(z)) compact(Z);
        ws->sizing = ws->split_hot = false;
        return;
    }
    for (size_t k = 0; k < ws->floats.count; ++k)
        if (ws->floats.items[k] == G) {
            memmove(&ws->floats.items[k], &ws->floats.items[k + 1], (ws->floats.count - k - 1u) * sizeof(GrWsGroup*));
            ws->floats.count--;
            break;
        }
}

static void destroy_group(GrWorkspace* ws, GrWsGroup* G) {
    forget_pointers(ws, G);
    detach(ws, G);
    if (G->win.hwnd) gr_panelwin_close(&G->win);
    free(G);
}

static void remember_window(GrWorkspace* ws, GrWsGroup* G) {
    if (!floating(G) || !G->win.hwnd) return;
    RECT r;
    GetWindowRect(G->win.hwnd, &r);
    for (int i = 0; i < G->g.count; ++i) {
        GrWsPanel* rp = rec_of(ws, G->g.panels[i]);
        if (rp) { rp->float_rect = r; rp->key = G->key; rp->place = GR_PLACE_FLOAT; }
    }
}

/* ---- Damage from panels -------------------------------------------------------------------------- */

static void panel_damage(void* host, GrPanel* p, GrRectF r) {
    GrWorkspace* ws = (GrWorkspace*)host;
    int tab;
    GrWsGroup* G = group_of(ws, p, &tab);
    if (!G || tab != G->g.active) return;
    if (r.w <= 0.0f || r.h <= 0.0f) r = G->g.dock.body;
    if (floating(G)) {
        gr_panelwin_invalidate(&G->win, gr_recti_of(r));    /* drawn at its next frame, whatever loop runs */
    } else {
        inval_main(ws, r);
    }
}

/* ---- Layout -------------------------------------------------------------------------------------- */

static float side_width(const GrUi* ui, float dip, GrRectF area) {
    const float lo = gr_px(ui, GR_PANEL_MIN_W), hi = fmaxf(lo, roundf(area.w * 0.45f));
    return GR_CLAMP(roundf(dip * ui->scale), lo, hi);
}

static float bottom_height(const GrUi* ui, float dip, GrRectF area) {
    const float lo = gr_px(ui, GR_PANEL_HEADER_H + MIN_BODY_DIP), hi = fmaxf(lo, roundf(area.h * 0.7f));
    return GR_CLAMP(roundf(dip * ui->scale), lo, hi);
}

static float min_len(const GrUi* ui) { return gr_px(ui, GR_PANEL_HEADER_H + MIN_BODY_DIP); }

/* Groups [from, to) of a zone share `box`'s length by weight */
static void stack_layout(GrWsZone* Z, GrUi* ui, bool row, GrRectF box, size_t from, size_t to) {
    float sum = 0.0f;
    for (size_t i = from; i < to; ++i) { if (!(Z->groups.items[i]->weight > 0.0f)) Z->groups.items[i]->weight = 1.0f; sum += Z->groups.items[i]->weight; }
    const float total = row ? box.w : box.h;
    float at = row ? box.x : box.y;
    const float end = at + total;
    for (size_t i = from; i < to; ++i) {
        GrWsGroup* G = Z->groups.items[i];
        const float len = i + 1u == to ? end - at : roundf(total * G->weight / sum);
        const GrRectF r = row ? (GrRectF){ at, box.y, len, box.h } : (GrRectF){ box.x, at, box.w, len };
        gr_group_sync(&G->g);
        gr_dock_layout(&G->g.dock, ui, r);
        at += len;
    }
}

/* A side's width: its columns' (each at least a panel's narrowest), at most 60% of the window */
static float side_total(const GrWsZone* Z, const GrUi* ui, GrRectF area) {
    const float lo = gr_px(ui, GR_PANEL_MIN_W);
    float w = 0.0f;
    for (int c = 0, n = ncols(Z); c < n; ++c) w += fmaxf(lo, roundf(Z->col_dip[c] * ui->scale));
    return fminf(w, fmaxf(lo, roundf(area.w * 0.6f)));
}

/* A side: its columns across its width (shrunk alike when it has less than they ask), the groups of each stacked */
static void side_layout(GrWsZone* Z, GrUi* ui) {
    const int n = ncols(Z);
    const float lo = gr_px(ui, GR_PANEL_MIN_W);
    float want[GR_WS_COLS], sum = 0.0f;
    for (int c = 0; c < n; ++c) { want[c] = fmaxf(lo, roundf(Z->col_dip[c] * ui->scale)); sum += want[c]; }
    float x = Z->rect.x;
    size_t i = 0;
    for (int c = 0; c < n; ++c) {
        const float w = c + 1 == n ? Z->rect.x + Z->rect.w - x : roundf(want[c] * Z->rect.w / sum);
        Z->col_rect[c] = (GrRectF){ x, Z->rect.y, w, Z->rect.h };
        x += w;
        const size_t from = i;
        while (i < Z->groups.count && Z->groups.items[i]->col == c) i++;
        stack_layout(Z, ui, false, Z->col_rect[c], from, i);
    }
}

/* The height a side zone has: above the bottom zone, unless it took the corner (k: 0 left, 1 right) */
static GrRectF side_column(const GrWorkspace* ws, int k) {
    const GrRectF A = ws->area;
    const GrWsZone* B = &ws->zone[GR_PLACE_BOTTOM];
    return B->groups.count && !ws->side_full[k] ? (GrRectF){ A.x, A.y, A.w, fmaxf(0.0f, B->rect.y - A.y) } : A;
}


GrRectF gr_ws_layout(GrWorkspace* ws, GrUi* ui, GrRectF area) {
    ws->area = area;
    /* Each bottom corner belongs to the bottom zone (it runs under that side: room for timelines) or to
       the side (it runs the whole height), each on its own: clicked where their lines meet */
    GrWsZone* B = &ws->zone[GR_PLACE_BOTTOM];
    const float bh = B->groups.count ? fminf(bottom_height(ui, B->size_dip, area), area.h) : 0.0f;
    float x0 = area.x, x1 = area.x + area.w;
    for (int s = GR_PLACE_LEFT; s <= GR_PLACE_RIGHT; ++s) {
        GrWsZone* Z = &ws->zone[s];
        if (!Z->groups.count) { Z->rect = (GrRectF){ 0, 0, 0, 0 }; continue; }
        const int k = s == GR_PLACE_LEFT ? 0 : 1;
        const float w = fminf(side_total(Z, ui, area), fmaxf(0.0f, x1 - x0));
        const float h = ws->side_full[k] ? area.h : area.h - bh;
        Z->rect = s == GR_PLACE_LEFT ? (GrRectF){ x0, area.y, w, h } : (GrRectF){ x1 - w, area.y, w, h };
        if (s == GR_PLACE_LEFT) x0 += w; else x1 -= w;
    }
    if (B->groups.count) {
        const GrWsZone* L = &ws->zone[GR_PLACE_LEFT];
        const GrWsZone* R = &ws->zone[GR_PLACE_RIGHT];
        const float bx0 = L->groups.count && ws->side_full[0] ? x0 : area.x;
        const float bx1 = R->groups.count && ws->side_full[1] ? x1 : area.x + area.w;
        B->rect = (GrRectF){ bx0, area.y + area.h - bh, fmaxf(0.0f, bx1 - bx0), bh };
    } else {
        B->rect = (GrRectF){ 0, 0, 0, 0 };
    }
    GrRectF mid = { x0, area.y, fmaxf(0.0f, x1 - x0), area.h - bh };
    GrWsZone* C = &ws->zone[GR_PLACE_CENTER];
    C->rect = C->groups.count ? mid : (GrRectF){ 0, 0, 0, 0 };
    for (int z = 0; z < GR_WS_ZONES; ++z) {
        GrWsZone* Z = &ws->zone[z];
        if (!Z->groups.count) continue;
        if (sided(z)) side_layout(Z, ui);
        else stack_layout(Z, ui, across(z), Z->rect, 0, Z->groups.count);
    }
    ws->work = C->groups.count ? (GrRectF){ mid.x, mid.y, 0.0f, 0.0f } : mid;
    const float t = gr_px(ui, TARGET_DIP);
    ws->target = (GrRectF){ roundf(mid.x + (mid.w - t) * 0.5f), roundf(mid.y + (mid.h - t) * 0.5f), t, t };
    return ws->work;
}

/* ---- The lines between parts --------------------------------------------------------------------- */

/* Whether a line exists: a zone's inner edge, a line between two groups of one column, a line between columns */
static bool split_ok(const GrWorkspace* ws, GrWsSplit s) {
    const GrWsZone* Z = &ws->zone[s.zone];
    if (!Z->groups.count) return false;
    if (s.index == -1) return s.zone != GR_PLACE_CENTER;
    if (s.index <= -2) return sided(s.zone) && -2 - s.index < ncols(Z) - 1;
    return (size_t)s.index + 1u < Z->groups.count && Z->groups.items[s.index]->col == Z->groups.items[s.index + 1]->col;
}

#define SPLIT_FIRST (-1 - GR_WS_COLS)       /* every line of a zone: index from this while index + 1 < groups */

static GrRectF split_rect(GrWorkspace* ws, const GrUi* ui, GrWsSplit s) {
    const float g = gr_px(ui, GRIP_DIP);
    const GrWsZone* Z = &ws->zone[s.zone];
    if (s.index <= -2) {
        const GrRectF r = Z->col_rect[-2 - s.index];
        return (GrRectF){ r.x + r.w - g, Z->rect.y, g * 2.0f, Z->rect.h };
    }
    if (s.index < 0) {
        const GrRectF r = Z->rect;
        switch (s.zone) {
            case GR_PLACE_LEFT:   return (GrRectF){ r.x + r.w - g, r.y, g * 2.0f, r.h };
            case GR_PLACE_RIGHT:  return (GrRectF){ r.x - g, r.y, g * 2.0f, r.h };
            case GR_PLACE_BOTTOM: return (GrRectF){ r.x, r.y - g, r.w, g * 2.0f };
            default:              return (GrRectF){ 0, 0, 0, 0 };
        }
    }
    const GrRectF r = Z->groups.items[s.index]->g.dock.rect;
    return across(s.zone) ? (GrRectF){ r.x + r.w - g, r.y, g * 2.0f, r.h } : (GrRectF){ r.x, r.y + r.h - g, r.w, g * 2.0f };
}

static bool split_at(GrWorkspace* ws, float x, float y, GrWsSplit* out) {
    const GrUi ui = ui_of(ws);
    for (int z = 0; z < GR_WS_ZONES; ++z) {
        const GrWsZone* Z = &ws->zone[z];
        for (int i = SPLIT_FIRST; i + 1 < (int)Z->groups.count; ++i) {
            const GrWsSplit s = { z, i };
            if (split_ok(ws, s) && gr_rectf_has(split_rect(ws, &ui, s), x, y)) { *out = s; return true; }
        }
    }
    return false;
}

static float split_pos(GrWorkspace* ws, GrWsSplit s) {
    const GrWsZone* Z = &ws->zone[s.zone];
    if (s.index <= -2) { const GrRectF r = Z->col_rect[-2 - s.index]; return r.x + r.w; }
    if (s.index < 0) {
        const GrRectF r = Z->rect;
        return s.zone == GR_PLACE_LEFT ? r.x + r.w : s.zone == GR_PLACE_RIGHT ? r.x : r.y;
    }
    const GrRectF r = Z->groups.items[s.index]->g.dock.rect;
    return across(s.zone) ? r.x + r.w : r.y + r.h;
}

/* A vertical line, dragged sideways */
static bool split_vertical(GrWsSplit s) { return s.index <= -2 || (s.index < 0 ? s.zone != GR_PLACE_BOTTOM : across(s.zone)); }

static void split_drag(GrWorkspace* ws, float x, float y) {
    const GrUi ui = ui_of(ws);
    const GrWsSplit s = ws->split;
    GrWsZone* Z = &ws->zone[s.zone];
    const float pos = (split_vertical(s) ? x : y) - ws->split_offset;
    const float lo = gr_px(&ui, GR_PANEL_MIN_W);
    if (s.index <= -2) {
        /* Between two columns: one grows as much as the other shrinks */
        const int c = -2 - s.index;
        const GrRectF a = Z->col_rect[c], b = Z->col_rect[c + 1];
        const float both = a.w + b.w;
        if (both < lo * 2.0f) return;
        const float la = GR_CLAMP(pos - a.x, lo, both - lo);
        Z->col_dip[c] = la / ui.scale;
        Z->col_dip[c + 1] = (both - la) / ui.scale;
    } else if (s.index < 0) {
        const GrRectF r = Z->rect;
        if (sided(s.zone)) {
            /* The column nearest the center: the others keep their width */
            const int c = s.zone == GR_PLACE_LEFT ? ncols(Z) - 1 : 0;
            const GrRectF cr = Z->col_rect[c];
            const float w = s.zone == GR_PLACE_LEFT ? pos - cr.x : cr.x + cr.w - pos;
            Z->col_dip[c] = side_width(&ui, w / ui.scale, ws->area) / ui.scale;
        } else {
            Z->size_dip = bottom_height(&ui, (r.y + r.h - pos) / ui.scale, ws->area) / ui.scale;
        }
    } else {
        GrWsGroup* a = Z->groups.items[s.index];
        GrWsGroup* b = Z->groups.items[s.index + 1];
        const bool row = across(s.zone);
        const float start = row ? a->g.dock.rect.x : a->g.dock.rect.y;
        const float both = row ? a->g.dock.rect.w + b->g.dock.rect.w : a->g.dock.rect.h + b->g.dock.rect.h;
        const float lo2 = fminf(min_len(&ui), both * 0.5f);
        const float la = GR_CLAMP(pos - start, lo2, both - lo2);
        const float wsum = a->weight + b->weight;
        a->weight = wsum * la / both;
        b->weight = wsum - a->weight;
    }
    layout_changed(ws);
}
static void set_split_hot(GrWorkspace* ws, bool on, GrWsSplit s) {
    if (on == ws->split_hot && (!on || (s.zone == ws->hot_split.zone && s.index == ws->hot_split.index))) return;
    const GrUi ui = ui_of(ws);
    if (ws->split_hot) inval_main(ws, split_rect(ws, &ui, ws->hot_split));
    ws->split_hot = on;
    ws->hot_split = s;
    if (on) inval_main(ws, split_rect(ws, &ui, s));
}

/* ---- The bottom corners ------------------------------------------------------------------------- */

/* Where side k's line meets the bottom zone's, when both are there */
static bool corner_point(const GrWorkspace* ws, int k, float* x, float* y) {
    const GrWsZone* S = &ws->zone[k ? GR_PLACE_RIGHT : GR_PLACE_LEFT];
    const GrWsZone* B = &ws->zone[GR_PLACE_BOTTOM];
    if (!S->groups.count || !B->groups.count) return false;
    *x = k ? S->rect.x : S->rect.x + S->rect.w;
    *y = B->rect.y;
    return true;
}

static GrRectF corner_rect(const GrWorkspace* ws, const GrUi* ui, int k) {
    float x, y;
    if (!corner_point(ws, k, &x, &y)) return (GrRectF){ 0, 0, 0, 0 };
    const float s = gr_px(ui, CORNER_DIP);
    return (GrRectF){ roundf(x - s * 0.5f), roundf(y - s * 0.5f), s, s };
}

static int corner_at(GrWorkspace* ws, float x, float y) {
    const GrUi ui = ui_of(ws);
    for (int k = 0; k < 2; ++k) if (gr_rectf_has(corner_rect(ws, &ui, k), x, y)) return k;
    return -1;
}

static void set_corner_hot(GrWorkspace* ws, int k) {
    if (k == ws->corner_hot) return;
    const GrUi ui = ui_of(ws);
    if (ws->corner_hot >= 0) inval_main(ws, corner_rect(ws, &ui, ws->corner_hot));
    ws->corner_hot = k;
    if (k >= 0) inval_main(ws, corner_rect(ws, &ui, k));
}

/* The handle, shown under the mouse: the line that a click makes run through the corner, lit */
static void corner_draw(GrWorkspace* ws, GrUi* ui, int k) {
    float x, y;
    if (!corner_point(ws, k, &x, &y)) return;
    const GrRectF r = corner_rect(ws, ui, k);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f)), t = line * 2.0f;
    gr_canvas_frame(ui->canvas, r, GR_C_PANEL, gr_px(ui, 4.0f), line, GR_C_ACCENT);
    const float in = gr_px(ui, 3.0f);
    if (ws->side_full[k]) gr_canvas_rect(ui->canvas, (GrRectF){ r.x + in, roundf(y - t * 0.5f), r.w - 2.0f * in, t }, GR_C_ACCENT, 0.0f);   /* to the bottom */
    else gr_canvas_rect(ui->canvas, (GrRectF){ roundf(x - t * 0.5f), r.y + in, t, r.h - 2.0f * in }, GR_C_ACCENT, 0.0f);                /* to the side */
}

/* ---- Where a window would dock ------------------------------------------------------------------- */

/* The space a zone would take if it got a group */
static GrRectF would_take(GrWorkspace* ws, int zone) {
    const GrUi ui = ui_of(ws);
    const GrRectF A = ws->area;
    const GrWsZone* Z = &ws->zone[zone];
    if (Z->groups.count) return Z->rect;
    switch (zone) {
        case GR_PLACE_LEFT:  { const GrRectF s = side_column(ws, 0); const float w = side_width(&ui, GR_PANEL_MIN_W, A); return (GrRectF){ s.x, s.y, w, s.h }; }
        case GR_PLACE_RIGHT: { const GrRectF s = side_column(ws, 1); const float w = side_width(&ui, GR_PANEL_MIN_W, A); return (GrRectF){ s.x + s.w - w, s.y, w, s.h }; }
        case GR_PLACE_BOTTOM: {
            const float h = bottom_height(&ui, BOTTOM_DIP, A);
            const GrWsZone* L = &ws->zone[GR_PLACE_LEFT];
            const GrWsZone* R = &ws->zone[GR_PLACE_RIGHT];
            const float x0 = L->groups.count && ws->side_full[0] ? L->rect.x + L->rect.w : A.x;
            const float x1 = R->groups.count && ws->side_full[1] ? R->rect.x : A.x + A.w;
            return (GrRectF){ x0, A.y + A.h - h, x1 - x0, h };
        }
        default: return ws->work;
    }
}

static GrWsDrop drop_at(GrWorkspace* ws, POINT screen) {
    GrWsDrop d = { GR_WS_DROP_NONE, 0, 0, { 0, 0, 0, 0 } };
    if (!IsWindowVisible(ws->host.hwnd) || IsIconic(ws->host.hwnd) || GetKeyState(VK_CONTROL) < 0) return d;
    /* Over a window of Greedy's other than the main one (another floating group): not over the main window */
    POINT c = screen;
    ScreenToClient(ws->host.hwnd, &c);
    ws->host.relayout(ws->host.ctx);
    const GrUi ui = ui_of(ws);
    const float x = (float)c.x, y = (float)c.y;
    const GrRectF A = ws->area;
    if (!gr_rectf_has(A, x, y)) return d;
    const float edge = gr_px(&ui, EDGE_DIP), band = gr_px(&ui, BAND_DIP);
    /* An empty zone, from its edge of the main window */
    int zone = -1;
    const GrWsZone* B = &ws->zone[GR_PLACE_BOTTOM];
    const bool sides = !B->groups.count || y < B->rect.y;             /* beside the bottom zone, its own ends count */
    if (sides && !ws->zone[GR_PLACE_LEFT].groups.count && x < A.x + edge) zone = GR_PLACE_LEFT;
    else if (sides && !ws->zone[GR_PLACE_RIGHT].groups.count && x >= A.x + A.w - edge) zone = GR_PLACE_RIGHT;
    else if (!ws->zone[GR_PLACE_BOTTOM].groups.count && y >= A.y + A.h - edge) {                        /* the width it would take */
        const GrRectF b = would_take(ws, GR_PLACE_BOTTOM);
        if (x >= b.x && x < b.x + b.w) zone = GR_PLACE_BOTTOM;
    }
    if (zone >= 0) { d.kind = GR_WS_DROP_ZONE; d.zone = zone; d.show = would_take(ws, zone); return d; }
    /* A docked group: its header, or near either end of it along its stack */
    for (int z = 0; z < GR_WS_ZONES; ++z)
        for (size_t i = 0; i < ws->zone[z].groups.count; ++i) {
            const GrDock* dk = &ws->zone[z].groups.items[i]->g.dock;
            const GrRectF r = dk->rect;
            if (!gr_rectf_has(r, x, y)) continue;
            d.zone = z;
            d.index = (int)i;
            const bool row = across(z);
            const float pos = row ? x - r.x : y - r.y, len = row ? r.w : r.h;
            const float b = fminf(band, len * 0.3f);
            const float from = row ? 0.0f : dk->header.h;        /* in a column, the band above starts below the header */
            if (gr_rectf_has(dk->header, x, y)) {
                d.kind = GR_WS_DROP_TABS;
                d.show = r;
                return d;
            }
            if (sided(z) && ncols(&ws->zone[z]) < GR_WS_COLS) {
                /* Near its left or right edge: a new column on that side of its column */
                const float bx = fminf(band, r.w * 0.25f);
                if (x < r.x + bx || x >= r.x + r.w - bx) {
                    const GrRectF cr = ws->zone[z].col_rect[ws->zone[z].groups.items[i]->col];
                    const float half = roundf(cr.w * 0.5f);
                    d.kind = x < r.x + bx ? GR_WS_DROP_LEFT : GR_WS_DROP_RIGHT;
                    d.show = d.kind == GR_WS_DROP_LEFT ? (GrRectF){ cr.x, cr.y, half, cr.h } : (GrRectF){ cr.x + cr.w - half, cr.y, half, cr.h };
                    return d;
                }
            }
            if (pos < from + b) {
                d.kind = GR_WS_DROP_BEFORE;
            } else if (pos > len - b) {
                d.kind = GR_WS_DROP_AFTER;
            } else {
                d.kind = GR_WS_DROP_NONE;                    /* over its body: it just moves */
                return d;
            }
            /* Before or after: the half it would take */
            const float half = roundf(len * 0.5f);
            if (d.kind == GR_WS_DROP_BEFORE) d.show = row ? (GrRectF){ r.x, r.y, half, r.h } : (GrRectF){ r.x, r.y, r.w, half };
            else d.show = row ? (GrRectF){ r.x + len - half, r.y, half, r.h } : (GrRectF){ r.x, r.y + len - half, r.w, half };
            return d;
        }
    /* The center, while it is empty: its target */
    if (!ws->zone[GR_PLACE_CENTER].groups.count && gr_rectf_has(ws->target, x, y)) {
        d.kind = GR_WS_DROP_ZONE;
        d.zone = GR_PLACE_CENTER;
        d.show = ws->work;
    }
    return d;
}

static void set_drop(GrWorkspace* ws, GrWsDrop d, bool dragging) {
    const bool same = d.kind == ws->drop.kind && d.zone == ws->drop.zone && d.index == ws->drop.index && dragging == ws->dragging;
    if (same) return;
    if (ws->drop.kind) inval_main(ws, ws->drop.show);
    if (dragging != ws->dragging || d.kind != ws->drop.kind) inval_main(ws, ws->target);
    ws->drop = d;
    ws->dragging = dragging;
    if (d.kind) inval_main(ws, d.show);
    ws->host.render_now(ws->host.ctx);           /* shown at the next frame */
}

/* ---- Floating and docking ------------------------------------------------------------------------ */

static void win_event(void* ctx, GrPanelWin* w, GrPanelEvent e, POINT pt);

static GrPanelHost win_host(GrWorkspace* ws) {
    GrUi ui = ui_of(ws);
    GrPanelHost h = { ws, win_event, ws->host.device(ws->host.ctx), ui.canvas, ui.fonts, ui.icons };
    return h;
}

static void set_home(GrWorkspace* ws, GrWsGroup* G, GrPlace z) {
    for (int i = 0; i < G->g.count; ++i) {
        GrWsPanel* rp = rec_of(ws, G->g.panels[i]);
        if (rp) { rp->place = z; rp->home = z; }
    }
}

/* The group into a window of its own at `outer` (screen) */
static bool float_group(GrWorkspace* ws, GrWsGroup* G, RECT outer) {
    const bool was_docked = !floating(G);
    if (was_docked) { set_home(ws, G, G->g.place); detach(ws, G); }
    G->g.place = GR_PLACE_FLOAT;
    if (!G->key) G->key = ++ws->next_key;
    const GrPanelHost host = win_host(ws);
    if (!gr_vec_push(&ws->floats, G) || !gr_panelwin_open(&G->win, &host, &G->g, ws->host.hwnd, outer)) {
        gr_log("Panel    could not float the group");
        detach(ws, G);
        G->g.place = GR_PLACE_RIGHT;
        if (!insert_group(&ws->zone[GR_PLACE_RIGHT], ws->zone[GR_PLACE_RIGHT].groups.count, G)) free(G);
        visibility(ws);
        layout_changed(ws);
        return false;
    }
    gr_panelwin_set_motion(&G->win, ws->reduced_motion);
    remember_window(ws, G);
    visibility(ws);
    if (was_docked) layout_changed(ws);
    layout_saved(ws);
    return true;
}

/* A floating window the size a docked group has, with the press point of its header under the cursor */
static RECT window_for(GrWorkspace* ws, GrRectF docked, POINT cursor_client, float grab_x, float grab_y) {
    GrUi ui = ui_of(ws);
    const UINT dpi = (UINT)lroundf(ui.scale * 96.0f);
    const int w = (int)fminf(docked.w, 480.0f * ui.scale), h = (int)fminf(fmaxf(docked.h, 240.0f * ui.scale), 640.0f * ui.scale);
    int ow, oh, inset;
    gr_panelwin_outer_for(dpi, w, h, &ow, &oh, &inset);
    grab_x = fminf(grab_x, (float)w - 40.0f * ui.scale);
    POINT at = { (LONG)(cursor_client.x - grab_x), (LONG)(cursor_client.y - grab_y) };
    ClientToScreen(ws->host.hwnd, &at);
    RECT r = { at.x - inset, at.y, at.x - inset + ow, at.y + oh };
    return r;
}

static void dock_group(GrWorkspace* ws, GrWsGroup* G, GrWsDrop d) {
    ws->drop.kind = GR_WS_DROP_NONE;
    ws->dragging = false;
    if (floating(G)) {
        remember_window(ws, G);
        detach(ws, G);
        if (G->win.hwnd) gr_panelwin_close(&G->win);
    }
    GrWsZone* Z = &ws->zone[d.zone];
    set_home(ws, G, (GrPlace)d.zone);
    if (d.kind == GR_WS_DROP_TABS && d.index < (int)Z->groups.count && Z->groups.items[d.index] != G) {
        /* Joins that group; the panel shown is the one that came */
        GrWsGroup* T = Z->groups.items[d.index];
        const int first = T->g.count;
        for (int i = 0; i < G->g.count && T->g.count < GR_DOCK_TABS; ++i) T->g.panels[T->g.count++] = G->g.panels[i];
        T->g.active = GR_MIN(first + G->g.active, T->g.count - 1);
        forget_pointers(ws, G);
        free(G);
    } else {
        G->g.place = (GrPlace)d.zone;
        G->col = 0;
        size_t at = Z->groups.count;
        if ((d.kind == GR_WS_DROP_BEFORE || d.kind == GR_WS_DROP_AFTER) && Z->groups.count) {
            /* Takes half of the group it goes beside, in its column */
            GrWsGroup* N = Z->groups.items[GR_MIN((size_t)d.index, Z->groups.count - 1u)];
            N->weight *= 0.5f;
            G->weight = N->weight;
            G->col = N->col;
            at = (size_t)d.index + (d.kind == GR_WS_DROP_AFTER ? 1u : 0u);
        } else if ((d.kind == GR_WS_DROP_LEFT || d.kind == GR_WS_DROP_RIGHT) && Z->groups.count) {
            /* A column of its own beside the group's */
            const int c = Z->groups.items[GR_MIN((size_t)d.index, Z->groups.count - 1u)]->col + (d.kind == GR_WS_DROP_RIGHT ? 1 : 0);
            G->weight = 1.0f;
            G->col = new_column(Z, c) ? c : ncols(Z) - 1;
        } else {
            G->weight = 1.0f;
            if (!Z->groups.count) { Z->size_dip = BOTTOM_DIP; Z->col_dip[0] = GR_PANEL_MIN_W; }     /* opens at its narrowest */
        }
        if (!insert_group(Z, at, G)) { free(G); return; }
    }
    visibility(ws);
    layout_changed(ws);
    layout_saved(ws);
    SetForegroundWindow(ws->host.hwnd);
}

/* One panel out of its group into a window of its own */
static GrWsGroup* tear(GrWorkspace* ws, GrWsGroup* G, int tab, RECT outer) {
    if (tab < 0 || tab >= G->g.count) return NULL;
    GrWsGroup* N = new_group(GR_PLACE_FLOAT);
    if (!N) return NULL;
    GrPanel* p = G->g.panels[tab];
    GrWsPanel* rp = rec_of(ws, p);
    if (rp && !floating(G)) rp->home = G->g.place;
    memmove(&G->g.panels[tab], &G->g.panels[tab + 1], (size_t)(G->g.count - tab - 1) * sizeof(GrPanel*));
    G->g.count--;
    if (G->g.active >= G->g.count) G->g.active = G->g.count - 1;
    N->g.panels[0] = p;
    N->g.count = 1;
    inval_group(ws, G);
    if (!floating(G)) layout_changed(ws);
    if (!float_group(ws, N, outer)) return NULL;
    return N;
}

static void close_panel(GrWorkspace* ws, GrPanel* p) {
    int tab;
    GrWsGroup* G = group_of(ws, p, &tab);
    if (!G) return;
    GrWsPanel* rp = rec_of(ws, p);
    if (rp) {
        if (floating(G) && G->win.hwnd) { GetWindowRect(G->win.hwnd, &rp->float_rect); rp->key = G->key; }
        rp->place = G->g.place;
        if (!floating(G)) {
            int z, i;
            rp->key = G->key;
            rp->weight = G->weight;
            rp->col = G->col;
            if (where(ws, G, &z, &i)) rp->slot = i;
        }
    }
    memmove(&G->g.panels[tab], &G->g.panels[tab + 1], (size_t)(G->g.count - tab - 1) * sizeof(GrPanel*));
    G->g.count--;
    if (G->g.active >= G->g.count) G->g.active = G->g.count - 1;
    if (G->g.active < 0) G->g.active = 0;
    gr_panel_set_visible(p, false);
    if (ws->focus == p) ws->focus = NULL;
    const bool docked = !floating(G);
    if (!G->g.count) destroy_group(ws, G);
    else inval_group(ws, G);
    visibility(ws);
    if (docked) layout_changed(ws);
    layout_saved(ws);
}

static void select_tab(GrWorkspace* ws, GrWsGroup* G, int tab) {
    if (tab < 0 || tab >= G->g.count || tab == G->g.active) return;
    G->g.active = tab;
    visibility(ws);
    inval_group(ws, G);
    layout_saved(ws);
}

static void win_event(void* ctx, GrPanelWin* w, GrPanelEvent e, POINT pt) {
    GrWorkspace* ws = (GrWorkspace*)ctx;
    GrWsGroup* G = NULL;
    for (size_t k = 0; k < ws->floats.count; ++k) if (&ws->floats.items[k]->win == w) G = ws->floats.items[k];
    if (!G) return;
    switch (e) {
        case GR_PANEL_CLOSE:
            if (pt.x) { while (G->g.count > 1) close_panel(ws, G->g.panels[G->g.count - 1]); }
            close_panel(ws, gr_group_panel(&G->g));
            break;
        case GR_PANEL_DOCK: {
            /* Back to the zone it came from: into its first group as tabs, or as the zone's group */
            const GrWsPanel* rp = rec_of(ws, gr_group_panel(&G->g));
            const int z = rp && rp->home < GR_PLACE_FLOAT ? (int)rp->home : GR_PLACE_RIGHT;
            GrWsDrop d = { ws->zone[z].groups.count ? GR_WS_DROP_TABS : GR_WS_DROP_ZONE, z, 0, { 0, 0, 0, 0 } };
            dock_group(ws, G, d);
            break;
        }
        case GR_PANEL_MOVING: set_drop(ws, drop_at(ws, pt), true); break;
        case GR_PANEL_MOVED: {
            const GrWsDrop d = drop_at(ws, pt);
            if (d.kind) dock_group(ws, G, d);
            else { GrWsDrop none = { GR_WS_DROP_NONE, 0, 0, { 0, 0, 0, 0 } }; set_drop(ws, none, false); remember_window(ws, G); layout_saved(ws); }
            break;
        }
        case GR_PANEL_ACTIVE:
            ws->host.active(ws->host.ctx, pt.x != 0);
            break;
        case GR_PANEL_KEY:
            ws->host.key(ws->host.ctx, (UINT)pt.x);
            break;
        case GR_PANEL_TAB:
            select_tab(ws, G, (int)pt.x);
            break;
        case GR_PANEL_TEAR: {
            POINT c;
            GetCursorPos(&c);
            const GrRectF tr = G->g.dock.tab[GR_CLAMP((int)pt.x, 0, GR_DOCK_TABS - 1)];
            RECT wr;
            GetWindowRect(G->win.hwnd, &wr);
            const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
            const LONG gx = (LONG)(tr.x + tr.w * 0.5f);
            RECT outer = { c.x - gx, c.y - (LONG)(tr.h * 0.5f), c.x - gx + ww, c.y - (LONG)(tr.h * 0.5f) + wh };
            GrWsGroup* N = tear(ws, G, (int)pt.x, outer);
            if (N) gr_panelwin_grab(&N->win);
            break;
        }
    }
}

/* ---- Opening, closing, settings ------------------------------------------------------------------ */

void gr_ws_init(GrWorkspace* ws, const GrWsHost* host) {
    memset(ws, 0, sizeof *ws);
    ws->host = *host;
    ws->active = true;
    ws->corner_hot = ws->corner_press = -1;
    for (int c = 0; c < GR_WS_COLS; ++c) ws->zone[GR_PLACE_LEFT].col_dip[c] = ws->zone[GR_PLACE_RIGHT].col_dip[c] = GR_PANEL_MIN_W;
    ws->zone[GR_PLACE_BOTTOM].size_dip = BOTTOM_DIP;
}

void gr_ws_free(GrWorkspace* ws) {
    while (ws->floats.count) destroy_group(ws, ws->floats.items[ws->floats.count - 1]);
    for (int z = 0; z < GR_WS_ZONES; ++z) {
        while (ws->zone[z].groups.count) destroy_group(ws, ws->zone[z].groups.items[ws->zone[z].groups.count - 1]);
        gr_vec_free(&ws->zone[z].groups);
    }
    for (size_t i = 0; i < ws->panels.count; ++i) gr_panel_set_visible(ws->panels.items[i].panel, false);
    gr_vec_free(&ws->floats);
    gr_vec_free(&ws->panels);
}

void gr_ws_add(GrWorkspace* ws, GrPanel* p, GrPlace place) {
    GrWsPanel r;
    memset(&r, 0, sizeof r);
    r.panel = p;
    r.place = place;
    r.home = place == GR_PLACE_FLOAT ? GR_PLACE_RIGHT : place;
    char name[48];
    snprintf(name, sizeof name, "panel.%s", p->id);
    p->comp = gr_comp_register(name);
    p->host = ws;
    p->damage = panel_damage;
    gr_vec_push(&ws->panels, r);
}

bool gr_ws_is_open(const GrWorkspace* ws, const GrPanel* p) { return group_of((GrWorkspace*)ws, p, NULL) != NULL; }

/* A good first place for a floating window: beside the right edge of the main window, inside it */
static RECT default_float(GrWorkspace* ws) {
    GrUi ui = ui_of(ws);
    RECT m;
    GetWindowRect(ws->host.hwnd, &m);
    const int w = (int)(GR_PANEL_W * ui.scale), h = (int)(560.0f * ui.scale);
    RECT r = { m.right - w - (int)(48 * ui.scale), m.top + (int)(80 * ui.scale), 0, 0 };
    r.right = r.left + w;
    r.bottom = r.top + h;
    return r;
}

/* A saved window position on this workstation's screens: pulled back onto one if it is off them all */
static RECT on_screen(RECT r) {
    if (MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) return r;
    HMONITOR m = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof mi, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0 };
    GetMonitorInfoW(m, &mi);
    const LONG w = GR_MIN(r.right - r.left, mi.rcWork.right - mi.rcWork.left), h = GR_MIN(r.bottom - r.top, mi.rcWork.bottom - mi.rcWork.top);
    RECT o = { mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2, mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2, 0, 0 };
    o.right = o.left + w;
    o.bottom = o.top + h;
    return o;
}

static void open_one(GrWorkspace* ws, GrWsPanel* rp, bool show) {
    GrPanel* p = rp->panel;
    if (rp->place == GR_PLACE_FLOAT) {
        /* With the panels it floated with, if their window is open */
        for (size_t k = 0; rp->key && k < ws->floats.count; ++k) {
            GrWsGroup* G = ws->floats.items[k];
            if (G->key == rp->key && G->g.count < GR_DOCK_TABS) {
                G->g.panels[G->g.count++] = p;
                if (show) G->g.active = G->g.count - 1;
                visibility(ws);
                inval_group(ws, G);
                return;
            }
        }
        GrWsGroup* N = new_group(GR_PLACE_FLOAT);
        if (!N) return;
        N->g.panels[0] = p;
        N->g.count = 1;
        N->key = rp->key ? rp->key : ++ws->next_key;
        if (N->key > ws->next_key) ws->next_key = N->key;
        RECT r = rp->float_rect.right > rp->float_rect.left ? on_screen(rp->float_rect) : default_float(ws);
        {   /* opens at its narrowest, where it was */
            const GrUi ui = ui_of(ws);
            int ow, oh, inset;
            gr_panelwin_outer_for((UINT)lroundf(ui.scale * 96.0f), (int)(GR_PANEL_MIN_W * ui.scale), r.bottom - r.top, &ow, &oh, &inset);
            r.right = r.left + ow;
        }
        float_group(ws, N, r);
        return;
    }
    const int z = (int)rp->place;
    GrWsZone* Z = &ws->zone[z];
    GrWsGroup* G = NULL;
    for (size_t k = 0; rp->key && k < Z->groups.count; ++k) if (Z->groups.items[k]->key == rp->key) G = Z->groups.items[k];
    if (!G && !rp->key && Z->groups.count) G = Z->groups.items[0];      /* never placed: with what is there, as tabs */
    if (!G || G->g.count >= GR_DOCK_TABS) {
        if (!Z->groups.count && !ws->restoring) { Z->size_dip = BOTTOM_DIP; Z->col_dip[0] = GR_PANEL_MIN_W; }       /* opens at its narrowest */
        G = new_group((GrPlace)z);
        if (!G) return;
        if (sided(z)) {
            /* Its column, if that is still there; otherwise a new one after the last */
            const int n = ncols(Z);
            G->col = GR_CLAMP(rp->col, 0, n);
            if (G->col == n && n > 0) { if (n < GR_WS_COLS) Z->col_dip[n] = GR_PANEL_MIN_W; else G->col = n - 1; }
        }
        G->key = rp->key ? rp->key : ++ws->next_key;
        if (G->key > ws->next_key) ws->next_key = G->key;
        G->weight = rp->weight > 0.0f ? rp->weight : 1.0f;
        if (!insert_group(Z, (size_t)GR_MAX(rp->slot, 0), G)) { free(G); return; }
    }
    G->g.panels[G->g.count++] = p;
    if (show || G->g.count == 1) G->g.active = G->g.count - 1;
    visibility(ws);
    layout_changed(ws);
}

void gr_ws_open_small(GrWorkspace* ws, GrPanel* p, float w_dip, float h_dip) {
    GrWsPanel* rp = rec_of(ws, p);
    if (rp && !gr_ws_is_open(ws, p)) {
        const GrUi ui = ui_of(ws);
        POINT c;
        GetCursorPos(&c);
        MONITORINFO mi = { sizeof mi, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0 };
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        const LONG w = (LONG)(fmaxf(w_dip, GR_PANEL_MIN_W) * ui.scale) + 24, h = (LONG)(h_dip * ui.scale);
        const LONG x = GR_CLAMP(c.x - w - (LONG)(24 * ui.scale), mi.rcWork.left, GR_MAX(mi.rcWork.left, mi.rcWork.right - w));
        const LONG y = GR_CLAMP(c.y - (LONG)(40 * ui.scale), mi.rcWork.top, GR_MAX(mi.rcWork.top, mi.rcWork.bottom - h));
        rp->place = GR_PLACE_FLOAT;
        rp->key = 0;
        rp->float_rect = (RECT){ x, y, x + w, y + h };
    }
    gr_ws_open(ws, p, true);
}

void gr_ws_open(GrWorkspace* ws, GrPanel* p, bool open) {
    GrWsPanel* rp = rec_of(ws, p);
    if (!rp || open == gr_ws_is_open(ws, p)) {
        /* Already open: bring it to the front of its group */
        int tab;
        GrWsGroup* G = open ? group_of(ws, p, &tab) : NULL;
        if (G) { select_tab(ws, G, tab); if (floating(G) && G->win.hwnd) SetForegroundWindow(G->win.hwnd); }
        return;
    }
    if (open) { if (!gr_comp_ok(p->comp)) gr_comp_restart(p->comp); open_one(ws, rp, true); layout_saved(ws); }
    else close_panel(ws, p);
}

static const char* const kZoneSize[] = { "dock.left.width", "dock.right.width", "dock.bottom.height" };   /* sides: the first column */

void gr_ws_save(GrWorkspace* ws) {
    char k[96];
    for (int z = 0; z < 3; ++z) gr_put_num(kZoneSize[z], z == GR_PLACE_BOTTOM ? ws->zone[z].size_dip : ws->zone[z].col_dip[0]);
    gr_put_bool("dock.left.full", ws->side_full[0]);
    gr_put_bool("dock.right.full", ws->side_full[1]);
    for (size_t i = 0; i < ws->panels.count; ++i) {
        GrWsPanel* rp = &ws->panels.items[i];
        int tab = -1;
        GrWsGroup* G = group_of(ws, rp->panel, &tab);
        if (G) {
            rp->place = G->g.place;
            if (floating(G)) remember_window(ws, G);
            else {
                int z, s;
                if (!G->key) G->key = ++ws->next_key;
                rp->key = G->key;
                rp->weight = G->weight;
                rp->col = G->col;
                rp->home = G->g.place;
                if (where(ws, G, &z, &s)) rp->slot = s;
            }
        }
        const char* id = rp->panel->id;
        snprintf(k, sizeof k, "panel.%s.open", id);   gr_put_bool(k, G != NULL);
        snprintf(k, sizeof k, "panel.%s.place", id);
        {
            wchar_t w[12];
            swprintf(w, 12, L"%hs", kPlaceName[GR_CLAMP((int)rp->place, 0, 4)]);
            gr_put_str(k, w);
            swprintf(w, 12, L"%hs", kPlaceName[GR_CLAMP((int)rp->home, 0, 3)]);
            snprintf(k, sizeof k, "panel.%s.home", id); gr_put_str(k, w);
        }
        snprintf(k, sizeof k, "panel.%s.tab", id);    gr_put_int(k, G ? tab : 0);
        snprintf(k, sizeof k, "panel.%s.shown", id);  gr_put_bool(k, G && G->g.active == tab);
        snprintf(k, sizeof k, "panel.%s.group", id);  gr_put_int(k, rp->key);
        snprintf(k, sizeof k, "panel.%s.slot", id);   gr_put_int(k, rp->slot);
        snprintf(k, sizeof k, "panel.%s.weight", id); gr_put_num(k, rp->weight);
        snprintf(k, sizeof k, "panel.%s.col", id);    gr_put_int(k, rp->col);
        if (rp->float_rect.right > rp->float_rect.left) { snprintf(k, sizeof k, "panel.%s.window", id); gr_put_rect(k, &rp->float_rect); }
    }
}

static GrPlace place_named(const wchar_t* s, GrPlace fallback) {
    for (int i = 0; s && i < 5; ++i) {
        wchar_t w[12];
        swprintf(w, 12, L"%hs", kPlaceName[i]);
        if (!wcscmp(s, w)) return (GrPlace)i;
    }
    return fallback;
}

typedef struct Pending { GrWsPanel* rp; int order; bool shown; } Pending;

static int by_order(const void* a, const void* b) {
    const Pending* x = (const Pending*)a;
    const Pending* y = (const Pending*)b;
    if (x->rp->place != y->rp->place) return (int)x->rp->place - (int)y->rp->place;
    if (x->rp->place != GR_PLACE_FLOAT && x->rp->slot != y->rp->slot) return x->rp->slot - y->rp->slot;
    if (x->rp->key != y->rp->key) return x->rp->key - y->rp->key;
    return x->order - y->order;
}

void gr_ws_restore(GrWorkspace* ws) {
    char k[96];
    for (int z = 0; z < 3; ++z) {
        const float v = (float)gr_set_num(kZoneSize[z], z == 2 ? BOTTOM_DIP : GR_PANEL_MIN_W);
        if (z == GR_PLACE_BOTTOM) ws->zone[z].size_dip = v; else ws->zone[z].col_dip[0] = v;
    }
    ws->side_full[0] = gr_set_bool("dock.left.full", false);
    ws->side_full[1] = gr_set_bool("dock.right.full", false);
    Pending* list = (Pending*)calloc(ws->panels.count + 1u, sizeof(Pending));
    if (!list) return;
    int n = 0;
    for (size_t i = 0; i < ws->panels.count; ++i) {
        GrWsPanel* rp = &ws->panels.items[i];
        const char* id = rp->panel->id;
        snprintf(k, sizeof k, "panel.%s.place", id);  rp->place = place_named(gr_set_str(k, NULL), rp->place);
        snprintf(k, sizeof k, "panel.%s.home", id);   rp->home = place_named(gr_set_str(k, NULL), rp->place == GR_PLACE_FLOAT ? rp->home : rp->place);
        if (rp->home == GR_PLACE_FLOAT) rp->home = GR_PLACE_RIGHT;
        snprintf(k, sizeof k, "panel.%s.group", id);  rp->key = gr_set_int(k, 0);
        if (rp->key > ws->next_key) ws->next_key = rp->key;
        snprintf(k, sizeof k, "panel.%s.slot", id);   rp->slot = gr_set_int(k, 0);
        snprintf(k, sizeof k, "panel.%s.weight", id); rp->weight = (float)gr_set_num(k, 1.0);
        snprintf(k, sizeof k, "panel.%s.col", id);    rp->col = GR_CLAMP(gr_set_int(k, 0), 0, GR_WS_COLS - 1);
        snprintf(k, sizeof k, "panel.%s.window", id); gr_set_rect(k, &rp->float_rect);
        snprintf(k, sizeof k, "panel.%s.open", id);
        if (!gr_set_bool(k, false)) continue;
        list[n].rp = rp;
        snprintf(k, sizeof k, "panel.%s.tab", id);   list[n].order = gr_set_int(k, 0);
        snprintf(k, sizeof k, "panel.%s.shown", id); list[n].shown = gr_set_bool(k, false);
        n++;
    }
    qsort(list, (size_t)n, sizeof(Pending), by_order);
    ws->restoring = true;
    for (int i = 0; i < n; ++i) {
        /* Slots are where groups were; restored in order, each goes after those before it */
        GrWsPanel* rp = list[i].rp;
        if (rp->place != GR_PLACE_FLOAT) rp->slot = GR_MIN(rp->slot, (int)ws->zone[rp->place].groups.count);
        open_one(ws, rp, list[i].shown);
    }
    ws->restoring = false;
    free(list);
    visibility(ws);
}

/* ---- The main window ----------------------------------------------------------------------------- */

void gr_ws_draw(GrWorkspace* ws, GrUi* ui) {
    GrCanvas* c = ui->canvas;
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    for (int z = 0; z < GR_WS_ZONES; ++z) {
        const GrWsZone* Z = &ws->zone[z];
        for (size_t i = 0; i < Z->groups.count; ++i) {
            GrWsGroup* G = Z->groups.items[i];
            if (!gr_canvas_visible(c, G->g.dock.rect)) continue;
            gr_dock_draw(&G->g.dock, ui);
            GrPanel* p = gr_group_panel(&G->g);
            if (p && gr_canvas_visible(c, G->g.dock.body)) {
                const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(G->g.dock.body));
                gr_panel_draw(p, ui, G->g.dock.body);
                gr_canvas_clip(c, outer);
            }
        }
        /* The lines: the zone's inner edge and those between its groups, lit while dragged or under the mouse */
        for (int i = SPLIT_FIRST; i + 1 < (int)Z->groups.count; ++i) {
            const GrWsSplit s = { z, i };
            if (!split_ok(ws, s)) continue;
            const bool lit = (ws->sizing && ws->split.zone == z && ws->split.index == i) || (ws->split_hot && ws->hot_split.zone == z && ws->hot_split.index == i);
            const float pos = split_pos(ws, s), t = lit ? line * 2.0f : line;
            const GrRectF sr = split_rect(ws, ui, s);
            GrRectF r;
            if (split_vertical(s)) r = (GrRectF){ z == GR_PLACE_RIGHT && i == -1 ? pos : pos - t, sr.y, t, sr.h };
            else r = (GrRectF){ sr.x, z == GR_PLACE_BOTTOM && i < 0 ? pos : pos - t, sr.w, t };
            if (gr_canvas_visible(c, r)) gr_canvas_rect(c, r, lit ? GR_C_ACCENT : GR_C_LINE, 0.0f);
        }
    }
    if (ws->corner_hot >= 0 && !ws->dragging) corner_draw(ws, ui, ws->corner_hot);
    /* While a window is dragged: the center's target, and where it would go */
    if (ws->dragging && !ws->zone[GR_PLACE_CENTER].groups.count && ws->work.w > ws->target.w && gr_canvas_visible(c, ws->target)) {
        const bool on = ws->drop.kind == GR_WS_DROP_ZONE && ws->drop.zone == GR_PLACE_CENTER;
        gr_canvas_rect(c, ws->target, GR_C_PANEL, gr_px(ui, 10.0f));             /* over the empty screen's logo */
        gr_canvas_frame(c, ws->target, on ? GR_C_ACCENT_SOFT : GR_C_PANEL, gr_px(ui, 10.0f), line, on ? GR_C_ACCENT : GR_C_LINE);
        const float ip = gr_px(ui, 28.0f);
        gr_draw_icon(ui, GR_ICON_DOCK, (GrRectF){ ws->target.x + (ws->target.w - ip) * 0.5f, ws->target.y + (ws->target.h - ip) * 0.5f, ip, ip }, 22.0f, on ? GR_C_TEXT : GR_C_TEXT_DIM);
    }
    if (ws->drop.kind) {
        const GrRectF r = ws->drop.show;
        if (gr_canvas_visible(c, r)) gr_canvas_frame(c, r, GR_C_ACCENT_SOFT, 0.0f, fmaxf(1.0f, gr_px(ui, 2.0f)), GR_C_ACCENT);
    }
}

static GrWsGroup* docked_at(GrWorkspace* ws, float x, float y, GrDockHit* hit, int* tab) {
    for (int z = 0; z < GR_WS_ZONES; ++z)
        for (size_t i = 0; i < ws->zone[z].groups.count; ++i) {
            GrWsGroup* G = ws->zone[z].groups.items[i];
            const GrDockHit h = gr_dock_hit(&G->g.dock, x, y, tab);
            if (h != GR_DOCK_NONE) { if (hit) *hit = h; return G; }
        }
    if (hit) *hit = GR_DOCK_NONE;
    return NULL;
}

static void set_hover(GrWorkspace* ws, GrWsGroup* G, GrDockHit h, int tab) {
    if (ws->hover && ws->hover != G) {
        GrWsGroup* old = ws->hover;
        old->g.dock.hover = GR_DOCK_NONE;
        old->g.dock.hover_tab = -1;
        inval_main(ws, old->g.dock.header);
        GrPanel* p = gr_group_panel(&old->g);
        if (p) gr_panel_mouse_leave(p);
    }
    ws->hover = G;
    if (!G) return;
    GrDock* d = &G->g.dock;
    if (d->hover != h || d->hover_tab != tab) {
        const bool chrome = d->hover != GR_DOCK_BODY || h != GR_DOCK_BODY;
        d->hover = h;
        d->hover_tab = tab;
        if (chrome) inval_main(ws, d->header);
    }
}

bool gr_ws_dragging(const GrWorkspace* ws) { return ws->sizing || ws->header_down || ws->body || ws->pressed || ws->corner_press >= 0; }

bool gr_ws_mouse_move(GrWorkspace* ws, float x, float y) {
    GrUi ui = ui_of(ws);
    if (ws->sizing) { split_drag(ws, x, y); return true; }
    if (ws->body) {
        GrPanel* p = gr_group_panel(&ws->body->g);
        if (p) gr_panel_mouse_move(p, x, y);
        return true;
    }
    if (ws->header_down && ws->pressed) {
        const float slop = SLOP_DIP * ui.scale;
        if (fabsf(x - ws->press_x) < slop && fabsf(y - ws->press_y) < slop) return true;
        GrWsGroup* G = ws->pressed;
        const int tab = ws->press_tab;
        ws->header_down = false;
        ws->pressed = NULL;
        ReleaseCapture();
        /* Out by the header: under the cursor, held at the same spot of the header */
        const GrRectF dr = G->g.dock.rect;
        const POINT cur = { (LONG)x, (LONG)y };
        RECT outer = window_for(ws, dr, cur, ws->press_x - dr.x, ws->press_y - dr.y);
        GrWsGroup* moved = NULL;
        if (tab >= 0 && G->g.count > 1) moved = tear(ws, G, tab, outer);
        else if (float_group(ws, G, outer)) moved = G;
        if (moved) {
            gr_panelwin_grab(&moved->win);
        }
        return true;
    }
    if (ws->pressed) return true;
    if (ws->corner_press >= 0) return true;
    const int corner = corner_at(ws, x, y);
    set_corner_hot(ws, corner);
    if (corner >= 0) { set_split_hot(ws, false, ws->hot_split); set_hover(ws, NULL, GR_DOCK_NONE, -1); return true; }
    GrWsSplit s;
    const bool on_split = split_at(ws, x, y, &s);
    set_split_hot(ws, on_split, s);
    if (on_split) { set_hover(ws, NULL, GR_DOCK_NONE, -1); return true; }
    GrDockHit h;
    int tab;
    GrWsGroup* G = docked_at(ws, x, y, &h, &tab);
    set_hover(ws, G, h, tab);
    if (G) {
        GrPanel* p = gr_group_panel(&G->g);
        if (p) { if (h == GR_DOCK_BODY) gr_panel_mouse_move(p, x, y); else gr_panel_mouse_leave(p); }
    }
    return G != NULL;
}

bool gr_ws_mouse_down(GrWorkspace* ws, float x, float y, int clicks) {
    const int corner = corner_at(ws, x, y);
    if (corner >= 0) { ws->corner_press = corner; SetCapture(ws->host.hwnd); return true; }
    GrWsSplit s;
    if (split_at(ws, x, y, &s)) {
        ws->sizing = true;
        ws->split = s;
        ws->split_offset = (split_vertical(s) ? x : y) - split_pos(ws, s);
        const GrUi ui = ui_of(ws);
        inval_main(ws, split_rect(ws, &ui, s));
        SetCapture(ws->host.hwnd);
        return true;
    }
    GrDockHit h;
    int tab;
    GrWsGroup* G = docked_at(ws, x, y, &h, &tab);
    GrPanel* before = ws->focus;
    if (!G) {
        if (before) { before->focused = false; gr_panel_damage_all(before); ws->focus = NULL; }
        return false;
    }
    GrDock* d = &G->g.dock;
    switch (h) {
        case GR_DOCK_CLOSE:
        case GR_DOCK_AUX:
            d->press = h;
            ws->pressed = G;
            inval_main(ws, d->header);
            break;
        case GR_DOCK_TAB:
            select_tab(ws, G, tab);
            /* fall through - a tab is also dragged out */
        case GR_DOCK_HEADER:
            ws->pressed = G;
            ws->press_tab = h == GR_DOCK_TAB ? tab : -1;
            ws->header_down = true;
            ws->press_x = x;
            ws->press_y = y;
            break;
        case GR_DOCK_BODY: {
            GrPanel* p = gr_group_panel(&G->g);
            if (p) {
                if (before && before != p) { before->focused = false; gr_panel_damage_all(before); }
                ws->focus = p;
                ws->body = G;
                gr_panel_mouse_down(p, x, y, clicks, GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_CONTROL) < 0);
            }
            break;
        }
        default: break;
    }
    SetCapture(ws->host.hwnd);
    return true;
}

bool gr_ws_mouse_up(GrWorkspace* ws, float x, float y) {
    if (ws->corner_press >= 0) {
        const int k = ws->corner_press;
        ws->corner_press = -1;
        ReleaseCapture();
        if (corner_at(ws, x, y) == k) {                     /* the corner changes hands */
            ws->side_full[k] = !ws->side_full[k];
            layout_changed(ws);
            layout_saved(ws);
            inval_main(ws, ws->area);
        }
        return true;
    }
    if (ws->sizing) {
        ws->sizing = false;
        ReleaseCapture();
        inval_main(ws, ws->area);
        layout_saved(ws);
        return true;
    }
    if (ws->body) {
        GrWsGroup* G = ws->body;
        ws->body = NULL;
        ReleaseCapture();
        GrPanel* p = gr_group_panel(&G->g);
        if (p) gr_panel_mouse_up(p, x, y);
        return true;
    }
    if (ws->header_down) { ws->header_down = false; ws->pressed = NULL; ReleaseCapture(); return true; }
    if (ws->pressed) {
        GrWsGroup* G = ws->pressed;
        const GrDockHit pressed = G->g.dock.press;
        ws->pressed = NULL;
        G->g.dock.press = GR_DOCK_NONE;
        ReleaseCapture();
        inval_main(ws, G->g.dock.header);
        int tab;
        if (gr_dock_hit(&G->g.dock, x, y, &tab) == pressed) {
            if (pressed == GR_DOCK_CLOSE) close_panel(ws, gr_group_panel(&G->g));
            else if (pressed == GR_DOCK_AUX) {
                /* Out into a window over where it was docked, the size it had */
                GrUi ui = ui_of(ws);
                const GrRectF dr = G->g.dock.rect;
                const float off = 24.0f * ui.scale;
                const POINT at = { (LONG)(dr.x + off), (LONG)(dr.y + off) };
                float_group(ws, G, window_for(ws, dr, at, 0.0f, 0.0f));
            }
        }
        return true;
    }
    return false;
}

bool gr_ws_context(GrWorkspace* ws, float x, float y) {
    GrDockHit h;
    GrWsGroup* G = ws->body ? NULL : docked_at(ws, x, y, &h, NULL);
    GrPanel* p = G && h == GR_DOCK_BODY ? gr_group_panel(&G->g) : NULL;
    if (!p) return false;
    if (p->context && ws->focus != p) {
        if (ws->focus) { ws->focus->focused = false; gr_panel_damage_all(ws->focus); }
        ws->focus = p;
    }
    gr_panel_context(p, x, y);
    return true;
}

void gr_ws_mouse_leave(GrWorkspace* ws) {
    if (gr_ws_dragging(ws)) return;
    set_hover(ws, NULL, GR_DOCK_NONE, -1);
    set_split_hot(ws, false, ws->hot_split);
    set_corner_hot(ws, -1);
}

void gr_ws_capture_lost(GrWorkspace* ws) {
    ws->corner_press = -1;
    if (ws->sizing) { ws->sizing = false; inval_main(ws, ws->area); }
    if (ws->pressed) { ws->pressed->g.dock.press = GR_DOCK_NONE; inval_main(ws, ws->pressed->g.dock.header); ws->pressed = NULL; }
    ws->header_down = false;
    if (ws->body) {
        GrPanel* p = gr_group_panel(&ws->body->g);
        if (p && p->active != GR_HIT_NONE) { gr_panel_damage_hit(p, p->active); p->active = GR_HIT_NONE; }
        ws->body = NULL;
    }
}

bool gr_ws_wheel(GrWorkspace* ws, float x, float y, float dy) {
    GrDockHit h;
    GrWsGroup* G = docked_at(ws, x, y, &h, NULL);
    if (!G || h != GR_DOCK_BODY) return false;
    GrPanel* p = gr_group_panel(&G->g);
    return p && gr_panel_wheel(p, x, y, dy);
}

bool gr_ws_focus(GrWorkspace* ws, GrPanel* p) {
    const GrWsGroup* G = group_of(ws, p, NULL);
    if (!G) return false;
    p->focused = true;
    if (floating(G)) { if (G->win.hwnd) SetFocus(G->win.hwnd); return false; }
    if (ws->focus && ws->focus != p) { ws->focus->focused = false; gr_panel_damage_all(ws->focus); }
    ws->focus = p;
    return true;
}

bool gr_ws_key(GrWorkspace* ws, UINT vk, bool ctrl, bool shift) { return ws->focus && gr_panel_key(ws->focus, vk, ctrl, shift); }
bool gr_ws_char(GrWorkspace* ws, wchar_t c) { return ws->focus && gr_panel_char(ws->focus, c); }

bool gr_ws_set_cursor(GrWorkspace* ws, float x, float y) {
    static const LPCWSTR ids[] = { IDC_ARROW, IDC_HAND, IDC_IBEAM, IDC_SIZEWE, IDC_CROSS, IDC_SIZENS };
    if (!ws->sizing && !ws->body && (ws->corner_press >= 0 || corner_at(ws, x, y) >= 0)) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return true; }
    GrWsSplit s;
    if (ws->sizing || (!ws->body && split_at(ws, x, y, &s))) {
        SetCursor(LoadCursorW(NULL, split_vertical(ws->sizing ? ws->split : s) ? IDC_SIZEWE : IDC_SIZENS));
        return true;
    }
    GrDockHit h;
    GrWsGroup* G = ws->body ? ws->body : docked_at(ws, x, y, &h, NULL);
    if (!G) return false;
    if (ws->body) h = GR_DOCK_BODY;
    if (h != GR_DOCK_BODY) return false;
    GrPanel* p = gr_group_panel(&G->g);
    if (!p) return false;
    const GrCursor c = gr_panel_cursor(p, x, y);
    SetCursor(LoadCursorW(NULL, ids[(int)c < 6 ? (int)c : 0]));
    return true;
}

/* ---- Floating windows ---------------------------------------------------------------------------- */


void gr_ws_set_active(GrWorkspace* ws, bool active) {
    ws->active = active;
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_set_active(&ws->floats.items[k]->win, active);
}

void gr_ws_set_motion(GrWorkspace* ws, bool reduced) {
    ws->reduced_motion = reduced;
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_set_motion(&ws->floats.items[k]->win, reduced);
}

bool gr_ws_to_screen(GrWorkspace* ws, const GrPanel* p, float x, float y, POINT* out) {
    const GrWsGroup* G = group_of(ws, p, NULL);
    if (!G) return false;
    *out = (POINT){ (LONG)x, (LONG)y };
    return ClientToScreen(floating(G) ? G->win.hwnd : ws->host.hwnd, out) != 0;
}

/* The panel of group G at a point of its window's client area */
static GrPanel* body_at(GrWsGroup* G, HWND h, POINT s, float* x, float* y) {
    ScreenToClient(h, &s);
    *x = (float)s.x;
    *y = (float)s.y;
    return gr_rectf_has(G->g.dock.body, *x, *y) ? gr_group_panel(&G->g) : NULL;
}

GrPanel* gr_ws_panel_at(GrWorkspace* ws, POINT s, float* x, float* y) {
    HWND at = WindowFromPoint(s);
    for (size_t k = 0; k < ws->floats.count; ++k) if (ws->floats.items[k]->win.hwnd == at) return body_at(ws->floats.items[k], at, s, x, y);
    if (at != ws->host.hwnd) {
        if (!g_framestat_on) return NULL;
        /* Being measured, under other windows: whichever of ours holds the point */
        for (size_t k = 0; k < ws->floats.count; ++k) {
            RECT r;
            if (GetWindowRect(ws->floats.items[k]->win.hwnd, &r) && PtInRect(&r, s)) return body_at(ws->floats.items[k], ws->floats.items[k]->win.hwnd, s, x, y);
        }
    }
    POINT c = s;
    ScreenToClient(ws->host.hwnd, &c);
    GrDockHit hit;
    GrWsGroup* G = docked_at(ws, (float)c.x, (float)c.y, &hit, NULL);
    return G ? body_at(G, ws->host.hwnd, s, x, y) : NULL;
}

bool gr_ws_owns(const GrWorkspace* ws, HWND h) {
    for (size_t k = 0; k < ws->floats.count; ++k) if (ws->floats.items[k]->win.hwnd == h) return true;
    return false;
}

void gr_ws_device_lost(GrWorkspace* ws) {
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_device_lost(&ws->floats.items[k]->win);
}

void gr_ws_kick(GrWorkspace* ws) {
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_kick(&ws->floats.items[k]->win);
}

void gr_ws_unstarve(GrWorkspace* ws, int64_t now) {
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_unstarve(&ws->floats.items[k]->win, now);
}

void gr_ws_watch(GrWorkspace* ws, int64_t now) {
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_watch(&ws->floats.items[k]->win, now);
}

void gr_ws_device_new(GrWorkspace* ws, GrDevice* d) {
    for (size_t k = 0; k < ws->floats.count; ++k) if (ws->floats.items[k]->win.hwnd) gr_panelwin_device_new(&ws->floats.items[k]->win, d);
}
