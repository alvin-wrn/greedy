#include "ui/gr_composer_panel.h"
#include "ui/gr_dnd.h"
#include "base/gr_events.h"
#include "base/gr_select.h"
#include "media/gr_preview.h"
#include "scene/gr_arrange.h"
#include "scene/gr_compose.h"
#include "scene/gr_layout.h"
#include "scene/gr_pictures.h"
#include "scene/gr_proc.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_filepick.h"
#include "ui/gr_popup.h"
#include "ui/gr_proc_panel.h"
#include "ui/gr_rename.h"
#include "ui/gr_scenedraw.h"
#include "ui/gr_widgets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* The Scene Composer: what each scene is made of and where everything goes, and the switcher that puts
   scenes on air. Scenes on one side, the stage (rulers, guides, safe areas, layouts) in the middle, the
   layers of the scene on the other. Narrower, the scenes and layers share one column behind tabs;
   narrower still, the stage, the layers and the scenes each take the whole panel behind tabs. Controls
   that don't fit a bar move behind its "more" button: nothing is ever drawn over anything else.
   Everything it changes goes through scene/gr_compose, scene/gr_layout and the property table. */

enum { HIT_STAGE = 1, HIT_SCENES, HIT_LAYERS, HIT_GO, HIT_NEW_SCENE, HIT_ADD, HIT_UP, HIT_DOWN, HIT_DEL_LAYER,
       HIT_SCROLL_S, HIT_SCROLL_L, HIT_MORE, HIT_LAYOUT, HIT_GUIDES, HIT_SAFE, HIT_RULER_TOP, HIT_RULER_LEFT, HIT_SHAPE, HIT_SHAPE_PLOT,
       HIT_FX, HIT_GROUP, HIT_ALIGN_TO, HIT_SEND, HIT_DISCARD, HIT_RENAME, HIT_DUP_LAYER, HIT_DUP_SCENE, HIT_DEL_SCENE, HIT_SCENE_UP, HIT_SCENE_DOWN,
       HIT_DUR = 100 /* stepper: +1 -, +2 + */ };
enum { KIND_SCENE = 1, KIND_LAYER, KIND_EYE, KIND_LOCK, KIND_HANDLE, KIND_TRANS, KIND_GUIDE, KIND_TAB, KIND_SIDETAB, KIND_POP,
       KIND_TOOL, KIND_ALIGN, KIND_MODE, KIND_FOLD, KIND_PROC, KIND_PROC_EYE, KIND_PROC_BIN, KIND_GO, KIND_PRESET };
enum { DRAG_NONE, DRAG_MOVE, DRAG_SIZE, DRAG_SHAPE, DRAG_SCENE, DRAG_DUR, DRAG_GUIDE, DRAG_DRAW, DRAG_ROW, DRAG_MARQUEE, DRAG_PROC };
/* What the popup was opened for, and its commands */
enum { POP_ADD = 1, POP_MORE, POP_LAYOUT, POP_GUIDES, POP_ALIGN, POP_LAYER, POP_PROC, POP_SCENE, POP_EMPTY, POP_GUIDE };
enum { CMD_RES = 0x10000, CMD_FILE_SEL = 0x20000, CMD_BROWSE, CMD_MATTE, CMD_TITLE = 0x20100, CMD_NEST = 0x30000,
       CMD_LAYOUT = 0x40000, CMD_FIT = 0x40100, CMD_FILL, CMD_MARGIN, CMD_SHOW_GUIDES = 0x50000, CMD_SNAP, CMD_CENTRE_GUIDES, CMD_THIRDS_GUIDES,
       CMD_CLEAR_GUIDES, CMD_TRANS = 0x60000, CMD_DUR = 0x60100, CMD_CUT = 0x70000, CMD_AUTO, CMD_SHAPE, CMD_OUT, CMD_SAFE, CMD_ALIGN_TO = 0x80000,
       CMD_L_PROCS = 0x90000, CMD_L_VISIBLE = 0x90100, CMD_L_LOCK, CMD_L_COPY, CMD_L_GONE,
       CMD_P_OPEN, CMD_P_ON, CMD_P_UP, CMD_P_DOWN, CMD_P_RESET, CMD_P_GONE,
       CMD_L_RENAME, CMD_L_CLIP, CMD_L_CUT, CMD_L_PASTE, CMD_L_GROUP, CMD_L_APART, CMD_L_UP, CMD_L_DOWN, CMD_L_ALL, CMD_L_ADD,
       CMD_S_GO, CMD_S_SEE, CMD_S_RENAME, CMD_S_COPY, CMD_S_CLIP, CMD_S_PASTE, CMD_S_UP, CMD_S_DOWN, CMD_S_GONE, CMD_S_NEW, CMD_G_GONE };
/* The drawing tools, and the kind of layer each one draws */
enum { TOOL_SELECT, TOOL_RECT, TOOL_ELLIPSE, TOOL_POLYGON, TOOL_STAR, TOOL_TEXT, TOOLS };
static const GrIconId kToolIcon[TOOLS] = { GR_ICON_POINTER, GR_ICON_RECT, GR_ICON_ELLIPSE, GR_ICON_POLYGON, GR_ICON_STAR, GR_ICON_TEXT };
static const GrLayerKind kToolKind[TOOLS] = { GR_LK_SOURCE, GR_LK_RECT, GR_LK_ELLIPSE, GR_LK_POLYGON, GR_LK_STAR, GR_LK_TEXT };
static const wchar_t* const kToolTip[TOOLS] = {
    L"Select (V)\nClick a layer to select it (a group first; double-click to reach inside), Ctrl+click to add or take away, drag on empty canvas to select a box of them",
    L"Rectangle (R)\nDrag on the stage to draw one: Shift makes it square, Alt draws it from its centre",
    L"Ellipse (E)\nDrag on the stage to draw one: Shift makes it round, Alt draws it from its centre",
    L"Polygon (P)\nDrag on the stage to draw one (six sides; change them in Properties): Shift keeps it even, Alt from its centre",
    L"Star (S)\nDrag on the stage to draw one (five points; change them in Properties): Shift keeps it even, Alt from its centre",
    L"Text (T)\nClick for a text box, or drag to size it; type its words in Properties",
};
static const GrIconId kAlignIcon[GR_ALIGNS] = { GR_ICON_ALIGN_LEFT, GR_ICON_ALIGN_HCENTER, GR_ICON_ALIGN_RIGHT, GR_ICON_ALIGN_TOP, GR_ICON_ALIGN_VCENTER,
                                                GR_ICON_ALIGN_BOTTOM, GR_ICON_DIST_H, GR_ICON_DIST_V, GR_ICON_SPACE_H, GR_ICON_SPACE_V };
#define SEL_MAX 512

#define BAR_DIP    38.0f
#define TOOL_DIP   32.0f
#define RULER_DIP  18.0f
#define HANDLE_DIP 8.0f
#define SNAP_DIP   7.0f
#define GUIDE_C    GR_RGB(0x3FC4E8)
#define LIVE_C     GR_RGB(0xE5484D)
#define SHAPE_DIP  176.0f

typedef struct Comp {
    GrPanel    panel;
    GrObjId    scene, layer;            /* edited; selected */
    GrScroll   s_scenes, s_layers;
    GrRectF    r_scenes, r_layers, r_stage, r_shape, r_rtop, r_rleft, r_view;
    float      k;                       /* screen pixels per canvas pixel */
    int        drag, handle;
    float      px, py;                  /* the press, on screen */
    GrLayer    start;                   /* the layer as it was when the drag began */
    GrObjId    drag_scene;
    float      guide_x, guide_y;        /* snap lines on the canvas while dragging (< 0: none) */
    int        guide;                   /* the guide dragged */
    bool       guide_new;
    float      dur_from;
    bool       shape_open;              /* the transition's key points show under the bar */
    int        shape_pt;                /* the one selected (-1: none) */
    int        sub_studio, sub_sel, sub_pics;
    int        tab, side_tab;           /* narrow: 0 stage 1 layers 2 scenes; two columns: 0 layers 1 scenes */
    bool       fill, margin, show_guides, snap, show_safe;
    GrPopup    pop;
    GrBarGroup bar_groups[8];
    GrDrawList scratch;
    GrSceneLatency lat;                 /* the stage's latency line, kept until the production changes */
    GrObjId    lat_scene;
    uint32_t   lat_version;
    bool       lat_known;
    /* Designing */
    bool       prep;                    /* Preparation: editing the scene's draft, unseen, until it is sent to live */
    int        tool;
    GrObjId    sel[SEL_MAX];            /* the selection; `layer` is its key (the last clicked) */
    int        nsel;
    GrObjId    closed[256];             /* groups shown closed in the layer list */
    int        nclosed;
    GR_VEC(GrLayerRow) rows;            /* the layer list as drawn */
    int        align_to;                /* GrAlignTo */
    float      draw_x, draw_y;          /* where a tool's drag began, on the canvas */
    GrRectF    draw_box;                /* what it draws, on the canvas */
    float      start_x[SEL_MAX], start_y[SEL_MAX];  /* the selection's places when a move began */
    GrObjId    row_layer, drop_target;  /* a row dragged in the list, and where it would go */
    int        drop_where;              /* GrDrop; -1: nowhere */
    int        dnd;                     /* something from another panel is over: 1 the list of layers, 2 the stage */
    GrDrawList plan;                    /* what the stage shows, for picking */
    GrObjId    proc_layer;              /* an effect pressed, dragged or whose menu is open: its layer ... */
    int        proc_at, proc_to;        /* ... its place, and where it would go */
    /* Editing */
    bool       on_scenes;               /* the keys act on the list of scenes (the last thing pressed), not on layers */
    GrRename   ren;                     /* a scene's or a layer's name being written */
    GrLayerClip clip;                   /* what was copied: layers, or a scene */
    GrObjId    clip_scene;
    bool       scene_drop;              /* a scene dragged over the list: it would go there ... */
    GrObjId    scene_before;            /* ... before this one (0: last) */
    int        guide_at;                /* the guide whose menu is open */
} Comp;

static Comp* comp_of(GrPanel* p) { return (Comp*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }
static GrProduction* P_(void) { return gr_studio(); }

static GrBank* bank(void) {
    GrProduction* P = P_();
    return P->banks.count ? &P->banks.items[0] : gr_bank_add(P, L"Program");
}

/* The scene picked in the list (never a draft) */
static GrScene* live_scene(Comp* v) {
    GrProduction* P = P_();
    GrScene* sc = gr_scene_get(P, v->scene);
    if (sc && !gr_scene_listed(sc)) { v->scene = sc->draft_of; sc = gr_scene_get(P, v->scene); }
    if (!sc)
        for (size_t i = 0; i < P->scenes.count && !sc; ++i)
            if (gr_scene_listed(&P->scenes.items[i])) { sc = &P->scenes.items[i]; v->scene = sc->id; }
    return sc;
}

/* The scene being edited: the live one, or in Preparation its draft (made the first time). Pointers into the
   scenes don't outlive a call that may add one. */
static GrScene* scene_of(Comp* v) {
    GrScene* sc = live_scene(v);
    if (!sc || !v->prep) return sc;
    const GrObjId id = sc->id;
    GrScene* d = gr_scene_draft(P_(), id, true);
    return d ? d : gr_scene_get(P_(), id);
}
static GrObjId edited_id(Comp* v) { const GrScene* sc = scene_of(v); return sc ? sc->id : 0; }

/* ---- The selection ---- */

static bool sel_has(const Comp* v, GrObjId id) {
    for (int i = 0; i < v->nsel; ++i) if (v->sel[i] == id) return true;
    return false;
}
static void sel_tell(Comp* v) {
    if (v->layer) gr_select_object(GR_OBJ_LAYER, v->layer, edited_id(v));
    else gr_select_object(GR_OBJ_SCENE, v->scene, 0);
    gr_panel_damage_all(&v->panel);
}
static void select_layer(Comp* v, GrObjId id) {
    v->layer = id;
    v->shape_pt = -1;
    v->nsel = id ? 1 : 0;
    v->sel[0] = id;
    if (id) gr_select_object(GR_OBJ_LAYER, id, edited_id(v));
    gr_panel_damage_all(&v->panel);
}
static void sel_toggle(Comp* v, GrObjId id) {
    for (int i = 0; i < v->nsel; ++i)
        if (v->sel[i] == id) {
            v->sel[i] = v->sel[--v->nsel];
            if (v->layer == id) v->layer = v->nsel ? v->sel[v->nsel - 1] : 0;
            sel_tell(v);
            return;
        }
    if (v->nsel < SEL_MAX) v->sel[v->nsel++] = id;
    v->layer = id;
    sel_tell(v);
}
/* Layers gone (removed, another scene) leave the selection */
static void sel_prune(Comp* v, GrScene* sc) {
    int o = 0;
    for (int i = 0; i < v->nsel; ++i) if (gr_layer_get(sc, v->sel[i], NULL)) v->sel[o++] = v->sel[i];
    v->nsel = o;
    if (v->layer && !gr_layer_get(sc, v->layer, NULL)) v->layer = o ? v->sel[o - 1] : 0;
    if (v->layer && !sel_has(v, v->layer) && v->nsel < SEL_MAX) v->sel[v->nsel++] = v->layer;
}

static void record_layer(Comp* v, GrActKind act, const char* prop, const wchar_t* value) {
    if (!gr_studio_recording()) return;
    wchar_t path[160];
    gr_studio_layer_path(v->scene, v->layer, path, 160);
    gr_studio_record(act, path, prop, value);
}

static void added(Comp* v, GrObjId layer) {
    if (layer) { select_layer(v, layer); if (v->tab == 2) v->tab = 0; }
    gr_panel_damage_all(&v->panel);
}

/* ---- The stage: from screen to canvas, snapping -------------------------------------------------------- */

static float to_cx(Comp* v, float x) { return (x - v->r_stage.x) / v->k; }
static float to_cy(Comp* v, float y) { return (y - v->r_stage.y) / v->k; }

/* The nearest line a moving edge can stick to: the canvas' edges and centre, guides, other layers' edges and centres */
static float snap(Comp* v, const GrScene* sc, float at, bool x, float* guide) {
    const float reach = SNAP_DIP * v->panel.ui.scale / v->k;
    float best = at, d = reach;
    const float canvas[3] = { 0.0f, (x ? sc->w : sc->h) * 0.5f, (float)(x ? sc->w : sc->h) };
    for (int i = 0; i < 3; ++i) if (fabsf(canvas[i] - at) < d) { d = fabsf(canvas[i] - at); best = canvas[i]; }
    for (size_t i = 0; v->show_guides && i < sc->guides.count; ++i)
        if (sc->guides.items[i].vertical == x && fabsf(sc->guides.items[i].at - at) < d) { d = fabsf(sc->guides.items[i].at - at); best = sc->guides.items[i].at; }
    for (size_t i = 0; i < sc->layers.count; ++i) {
        const GrLayer* l = &sc->layers.items[i];
        if (sel_has(v, l->id) || !l->visible || l->parent) continue;
        const float e[3] = { x ? l->x : l->y, x ? l->x + l->w * 0.5f : l->y + l->h * 0.5f, x ? l->x + l->w : l->y + l->h };
        for (int k = 0; k < 3; ++k) if (fabsf(e[k] - at) < d) { d = fabsf(e[k] - at); best = e[k]; }
    }
    *guide = d < reach ? best : -1.0f;
    return best;
}

static GrRectF layer_screen(Comp* v, GrScene* sc, const GrLayer* l) {
    const GrRectF b = gr_arrange_bounds(sc, l);
    return (GrRectF){ v->r_stage.x + b.x * v->k, v->r_stage.y + b.y * v->k, b.w * v->k, b.h * v->k };
}

/* Turned on the canvas, itself or through a group: its outline isn't a box, and it has no handles */
static bool turned(GrScene* sc, const GrLayer* l) {
    float m[6];
    gr_arrange_matrix(sc, l, m);
    return fabsf(m[1]) > 1e-5f || fabsf(m[2]) > 1e-5f;
}

/* The eight handles: corners 0..3 (TL TR BR BL), edges 4..7 (T R B L) */
static GrRectF handle_rect(const GrUi* ui, GrRectF r, int h) {
    const float s = gr_px(ui, HANDLE_DIP);
    static const float fx[8] = { 0, 1, 1, 0, 0.5f, 1, 0.5f, 0 }, fy[8] = { 0, 0, 1, 1, 0, 0.5f, 1, 0.5f };
    return (GrRectF){ roundf(r.x + r.w * fx[h] - s * 0.5f), roundf(r.y + r.h * fy[h] - s * 0.5f), s, s };
}

static void set_rect(GrLayer* l, float x, float y, float w, float h) {
    GrProduction* P = P_();
    const GrProp* px = gr_prop_find(GR_OBJ_LAYER, "x"), *py = gr_prop_find(GR_OBJ_LAYER, "y"), *pw = gr_prop_find(GR_OBJ_LAYER, "w"), *ph = gr_prop_find(GR_OBJ_LAYER, "h");
    if (roundf(x) != l->x) gr_prop_set_num(P, GR_OBJ_LAYER, l, px, roundf(x));
    if (roundf(y) != l->y) gr_prop_set_num(P, GR_OBJ_LAYER, l, py, roundf(y));
    if (roundf(w) != l->w) gr_prop_set_num(P, GR_OBJ_LAYER, l, pw, roundf(w));
    if (roundf(h) != l->h) gr_prop_set_num(P, GR_OBJ_LAYER, l, ph, roundf(h));
}

static void drag_layer(Comp* v, float x, float y) {
    GrScene* sc = scene_of(v);
    GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    if (!l || l->locked) return;
    const GrLayer s = v->start;
    const float dx = (x - v->px) / v->k, dy = (y - v->py) / v->k;
    const bool free_snap = !v->snap || GetKeyState(VK_MENU) < 0 || l->parent;  /* Alt: no snapping; inside groups, none */
    v->guide_x = v->guide_y = -1.0f;
    if (v->drag == DRAG_MOVE) {
        float nx = s.x + dx, ny = s.y + dy;
        if (!free_snap) {
            /* whichever of its left, centre and right sticks nearest */
            float g, best = nx, bd = 1e9f;
            const float off[3] = { 0.0f, s.w * 0.5f, s.w };
            for (int i = 0; i < 3; ++i) { const float t = snap(v, sc, nx + off[i], true, &g); if (g >= 0.0f && fabsf(t - (nx + off[i])) < bd) { bd = fabsf(t - (nx + off[i])); best = t - off[i]; v->guide_x = g; } }
            nx = best; bd = 1e9f; best = ny;
            const float offy[3] = { 0.0f, s.h * 0.5f, s.h };
            for (int i = 0; i < 3; ++i) { const float t = snap(v, sc, ny + offy[i], false, &g); if (g >= 0.0f && fabsf(t - (ny + offy[i])) < bd) { bd = fabsf(t - (ny + offy[i])); best = t - offy[i]; v->guide_y = g; } }
            ny = best;
        }
        /* the whole selection, by what the key layer moved (in each one's own space); held by a selected group, a layer goes with it */
        const float mx = nx - s.x, my = ny - s.y;
        for (int i = 0; i < v->nsel; ++i) {
            GrLayer* m = gr_layer_get(sc, v->sel[i], NULL);
            if (!m || m->locked) continue;
            bool held = false;
            for (int j = 0; j < v->nsel && !held; ++j) held = j != i && gr_layer_in(sc, m->id, v->sel[j]);
            if (held) continue;
            float lx, ly;
            gr_arrange_delta(sc, m, mx, my, &lx, &ly);
            set_rect(m, v->start_x[i] + lx, v->start_y[i] + ly, m->w, m->h);
        }
    } else {
        const int h = v->handle;
        float x0 = s.x, y0 = s.y, x1 = s.x + s.w, y1 = s.y + s.h;
        const bool left = h == 0 || h == 3 || h == 7, right = h == 1 || h == 2 || h == 5, top = h == 0 || h == 1 || h == 4, bottom = h == 2 || h == 3 || h == 6;
        if (left) x0 = free_snap ? x0 + dx : snap(v, sc, x0 + dx, true, &v->guide_x);
        if (right) x1 = free_snap ? x1 + dx : snap(v, sc, x1 + dx, true, &v->guide_x);
        if (top) y0 = free_snap ? y0 + dy : snap(v, sc, y0 + dy, false, &v->guide_y);
        if (bottom) y1 = free_snap ? y1 + dy : snap(v, sc, y1 + dy, false, &v->guide_y);
        /* Corners keep the shape, Shift frees it */
        if (h < 4 && GetKeyState(VK_SHIFT) >= 0 && s.w > 0.0f && s.h > 0.0f) {
            const float aspect = s.w / s.h;
            const float w = fmaxf(4.0f, x1 - x0), hh = fmaxf(4.0f, y1 - y0);
            if (w / hh > aspect) { const float nw = hh * aspect; if (left) x0 = x1 - nw; else x1 = x0 + nw; }
            else { const float nh = w / aspect; if (top) y0 = y1 - nh; else y1 = y0 + nh; }
            v->guide_x = v->guide_y = -1.0f;
        }
        if (x1 - x0 < 4.0f) { if (left) x0 = x1 - 4.0f; else x1 = x0 + 4.0f; }
        if (y1 - y0 < 4.0f) { if (top) y0 = y1 - 4.0f; else y1 = y0 + 4.0f; }
        set_rect(l, x0, y0, x1 - x0, y1 - y0);
    }
}

/* ---- Drawing: the switcher bar ------------------------------------------------------------------------- */

static const wchar_t* const kTrans[] = { L"Cut", L"Mix", L"Dip", L"Wipe", L"Push" };
static const wchar_t* const kTransTip[] = {
    L"Cut\nThe next scene replaces this one at once",
    L"Mix\nA cross-dissolve: one scene fades into the next over the duration",
    L"Dip\nFades down through a colour (black by default) and up into the next scene",
    L"Wipe\nAn edge sweeps across the frame, revealing the next scene",
    L"Push\nThe next scene slides in, pushing this one out of the frame"
};

/* How far along the transition's own bar the key points are, as a sentence for each kind */
static const wchar_t* const kTransIs[] = { L"", L"how much of the new scene is seen", L"how far through the colour it is", L"how far across the edge is", L"how far in the new scene is" };
static const wchar_t* const kShapeNames[GR_SHAPES] = { L"Even", L"Smooth", L"Slow start", L"Slow end", L"Pause midway" };

/* What is on air, as a small red mark: the only one there is */
static float live_pill(GrUi* ui, float right, float mid, bool draw) {
    GrFont* f = font(ui, 700, 9.0f);
    const float w = gr_font_width(f, L"LIVE", -1) + gr_px(ui, 10.0f), h = gr_px(ui, 15.0f);
    if (draw) {
        gr_canvas_rect(ui->canvas, (GrRectF){ roundf(right - w), roundf(mid - h * 0.5f), w, h }, LIVE_C, gr_px(ui, 3.0f));
        gr_text(ui->canvas, f, roundf(right - w + gr_px(ui, 5.0f)), roundf(mid + gr_font_cap(f) * 0.5f), L"LIVE", GR_RGB(0xFFFFFF), 0.0f);
    }
    return w;
}

static void go_live(Comp* v, GrObjId scene) {
    GrProduction* P = P_();
    GrBank* b = bank();
    const GrScene* sc = gr_scene_get(P, scene);
    if (!b || !sc || !gr_bank_go(P, b, scene, gr_now())) return;
    if (gr_studio_recording()) {
        gr_studio_record(GR_ACT_PREVIEW, sc->name, "", L"");
        gr_studio_record(b->trans == GR_TRANS_CUT ? GR_ACT_CUT : GR_ACT_AUTO, b->name, "", L"");
    }
    gr_panel_damage_all(&v->panel);
}

static void draw_bar(Comp* v, GrUi* ui, GrRectF r) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrBank* b = bank();
    if (!b) return;
    const float pad = gr_px(ui, 10.0f), h = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 8.0f), y = roundf(r.y + (r.h - h) * 0.5f);
    const GrScene* sc = live_scene(v);
    const bool on = sc && b->program == sc->id && !b->running, cut = b->trans == GR_TRANS_CUT;
    /* Groups, by how much they matter when room runs out: going live first, then how */
    GrBarGroup* g = v->bar_groups;
    memset(g, 0, sizeof v->bar_groups);
    const float go_w = fmaxf(gr_button_width(ui, L"Going live 100%", GR_ICON_COUNT), gr_button_width(ui, L"This scene is live", GR_ICON_COUNT));
    g[0] = (GrBarGroup){ .w = go_w, .prio = 9 };
    g[1] = (GrBarGroup){ .w = gr_px(ui, 220.0f), .prio = 5 };
    g[2] = (GrBarGroup){ .w = gr_px(ui, 104.0f), .prio = 4 };
    g[3] = (GrBarGroup){ .w = gr_button_width(ui, L"Key points", GR_ICON_KEYFRAME), .prio = 3 };
    GrRectF more;
    const bool has_more = gr_bar_fit(g, 4, r.x + pad, r.x + r.w - pad, y, h, gap, h, &more);
    if (g[0].r.w > 0) {
        wchar_t lb[32];
        if (b->running) swprintf(lb, 32, L"Going live %.0f%%", b->pos * 100.0f);
        else wcscpy(lb, on ? L"This scene is live" : L"Go live");
        gr_button(ui, p, HIT_GO, g[0].r, lb, GR_ICON_COUNT, !on, sc != NULL && !on);
        gr_hit_tip(p, b->running ? L"On its way\nClick to have it there at once" : on ? L"This scene is live\nIt is what the audience sees; changes to it show at once. Work in Preparation to change it unseen"
                                 : L"Go live (Space; Enter: without the transition)\nPuts the scene you are editing on air, with the transition beside this button");
        if (b->running) gr_canvas_rect(c, (GrRectF){ g[0].r.x, g[0].r.y + g[0].r.h - gr_px(ui, 3.0f), g[0].r.w * b->pos, gr_px(ui, 3.0f) }, LIVE_C, 0.0f);
    }
    if (g[1].r.w > 0) {
        gr_segmented(ui, p, KIND_TRANS, g[1].r, kTrans, 5, GR_MIN((int)b->trans, 4), true);
        for (int i = 0; i < 5; ++i) gr_hit_tip_id(p, gr_id(KIND_TRANS, (uint32_t)i), kTransTip[i]);
    }
    if (g[2].r.w > 0) {
        wchar_t ms[24];
        swprintf(ms, 24, L"%.0f ms", b->trans_ms);
        gr_stepper(ui, p, HIT_DUR, g[2].r, ms, !cut);
        gr_hit_tip_id(p, HIT_DUR, L"Transition duration\nDrag sideways to change it, or use \x2212 and + (100 ms)");
        gr_hit_tip_id(p, HIT_DUR + 1, L"100 ms shorter");
        gr_hit_tip_id(p, HIT_DUR + 2, L"100 ms longer");
    }
    if (g[3].r.w > 0) {
        gr_button(ui, p, HIT_SHAPE, g[3].r, L"Key points", GR_ICON_KEYFRAME, v->shape_open && !cut, !cut);
        gr_hit_tip(p, cut ? L"Key points\nA cut takes no time: choose another transition to shape it" : L"Key points\nOpens the transition along its duration, to shape it: slower here, faster there, held for a moment");
    }
    if (has_more) {
        gr_button(ui, p, HIT_MORE, more, L"\x2026", GR_ICON_COUNT, false, true);
        gr_hit_tip(p, L"More\nThe transition's controls that don't fit at this width");
    }
    gr_canvas_rect(c, (GrRectF){ r.x, r.y + r.h - 1.0f, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
}

/* The transition along its duration: from the scene on air (bottom) to the next one (top), its key points on it */
static void draw_shape(Comp* v, GrUi* ui, GrRectF r) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrBank* b = bank();
    const float pad = gr_px(ui, 10.0f), one = fmaxf(1.0f, gr_px(ui, 1.0f));
    GrFont* fs = font(ui, 400, 10.5f), *fl = font(ui, 600, 10.5f);
    gr_canvas_rect(c, r, GR_C_CHROME, 0.0f);
    gr_canvas_rect(c, (GrRectF){ r.x, r.y + r.h - one, r.w, one }, GR_C_LINE, 0.0f);
    /* The ready-made ones */
    const float ph = gr_px(ui, 24.0f);
    GrRectF seg = { r.x + pad, r.y + gr_px(ui, 6.0f), fminf(r.w - pad * 2.0f, gr_px(ui, 430.0f)), ph };
    gr_segmented(ui, p, KIND_PRESET, seg, kShapeNames, GR_SHAPES, gr_bank_shape_is(b), true);
    static const wchar_t* const kTip[GR_SHAPES] = {
        L"Even\nThe same speed from start to end: no key points", L"Smooth\nStarts and ends gently", L"Slow start\nGently at first, then all at once",
        L"Slow end\nMost of it at once, then settles gently", L"Pause midway\nStops halfway for a moment, both scenes in sight, then goes on",
    };
    for (int i = 0; i < GR_SHAPES; ++i) gr_hit_tip_id(p, gr_id(KIND_PRESET, (uint32_t)i), kTip[i]);
    const wchar_t* how = L"Click: add a key point \x00B7 Drag: move it \x00B7 Double-click: remove it";
    const float hw = gr_font_width(fs, how, -1);
    if (seg.x + seg.w + pad + hw <= r.x + r.w - pad) gr_text(c, fs, r.x + r.w - pad - hw, roundf(seg.y + (ph + gr_font_cap(fs)) * 0.5f), how, GR_C_TEXT_FAINT, 0.0f);
    /* The plot: names of the two ends at the left, its time below */
    const float lw = gr_px(ui, 72.0f), bottom = gr_px(ui, 20.0f), m = gr_px(ui, 8.0f);
    const float top = seg.y + ph + gr_px(ui, 10.0f);
    const GrRectF t = { r.x + pad + lw, top, fmaxf(0.0f, r.w - pad * 2.0f - lw - m), fmaxf(0.0f, r.y + r.h - bottom - top) };
    v->r_shape = t;
    if (t.w < 40.0f || t.h < 20.0f) return;
    gr_text(c, fl, r.x + pad, roundf(t.y + gr_font_cap(fl)), L"New scene", GR_C_TEXT_DIM, lw - m);
    gr_text(c, fl, r.x + pad, roundf(t.y + t.h), L"Live now", GR_C_TEXT_DIM, lw - m);
    gr_canvas_rect(c, t, GR_RGB(0x101015), 0.0f);
    for (int i = 0; i <= 4; ++i) {
        const float x = roundf(t.x + t.w * i / 4.0f), yy = roundf(t.y + t.h * i / 4.0f);
        gr_canvas_rect(c, (GrRectF){ x, t.y, one, t.h }, GR_C_LINE, 0.0f);
        if (i % 2 == 0) gr_canvas_rect(c, (GrRectF){ t.x, yy, t.w, one }, GR_C_LINE, 0.0f);
        wchar_t ms[24];
        swprintf(ms, 24, L"%.0f ms", b->trans_ms * i / 4.0f);
        const float w = gr_font_width(fs, ms, -1);
        gr_text(c, fs, fmaxf(t.x, fminf(x - w * 0.5f, t.x + t.w - w)), roundf(t.y + t.h + gr_px(ui, 14.0f)), ms, GR_C_TEXT_FAINT, 0.0f);
    }
    float px = 0.0f, py = 0.0f;
    const int n = GR_MAX(2, (int)(t.w / gr_px(ui, 3.0f)));
    for (int i = 0; i <= n; ++i) {
        const float k = (float)i / (float)n, x = t.x + t.w * k;
        const float yy = t.y + t.h * (1.0f - (b->shape.n ? GR_CLAMP(gr_curve_eval(&b->shape, false, k), 0.0f, 1.0f) : k));
        if (i) gr_canvas_line(c, px, py, x, yy, fmaxf(1.5f, gr_px(ui, 1.6f)), GR_C_ACCENT);
        px = x;
        py = yy;
    }
    gr_hit_add(p, HIT_SHAPE_PLOT, (GrRectF){ t.x - m, t.y - m, t.w + m * 2.0f, t.h + m * 2.0f }, GR_CURSOR_CROSS);
    wchar_t tip[260];
    swprintf(tip, 260, L"The transition's key points\nAcross: its time. Up: %ls. Click to add a key point, drag to move it, double-click (or Delete) to remove it", kTransIs[GR_CLAMP((int)b->trans, 0, 4)]);
    gr_hit_tip(p, tip);
    for (int i = 0; i < b->shape.n; ++i) {
        const bool sel = i == v->shape_pt;
        const float ps = gr_px(ui, sel ? 13.0f : 10.0f), x = roundf(t.x + t.w * b->shape.x[i]), yy = roundf(t.y + t.h * (1.0f - b->shape.y[i]));
        gr_canvas_frame(c, (GrRectF){ x - ps * 0.5f, yy - ps * 0.5f, ps, ps }, GR_C_ACCENT, ps * 0.5f, fmaxf(1.0f, gr_px(ui, 1.5f)), sel ? GR_RGB(0xFFFFFF) : GR_RGBA(0x000000, 0xC0));
        if (sel) {
            wchar_t at[48];
            swprintf(at, 48, L"%.0f ms \x00B7 %.0f%%", b->shape.x[i] * b->trans_ms, b->shape.y[i] * 100.0f);
            const float w = gr_font_width(fs, at, -1);
            gr_text(c, fs, GR_CLAMP(x + ps, t.x, t.x + t.w - w), GR_CLAMP(yy - ps, t.y + gr_px(ui, 12.0f), t.y + t.h), at, GR_C_TEXT, 0.0f);
        }
    }
    if (b->running && !b->manual) gr_canvas_rect(c, (GrRectF){ roundf(t.x + t.w * b->pos), t.y, fmaxf(1.0f, gr_px(ui, 2.0f)), t.h }, LIVE_C, 0.0f);
}

static void shape_xy(const Comp* v, float x, float y, float* px, float* py) {
    *px = GR_CLAMP((x - v->r_shape.x) / fmaxf(1.0f, v->r_shape.w), 0.0f, 1.0f);
    *py = GR_CLAMP(1.0f - (y - v->r_shape.y) / fmaxf(1.0f, v->r_shape.h), 0.0f, 1.0f);
    if (*py < 0.02f) *py = 0.0f;
    if (*py > 0.98f) *py = 1.0f;
}
/* ---- Drawing: the scene list and the layer list ---------------------------------------------------------- */

static float list_header(Comp* v, GrUi* ui, GrRectF r, float y, const wchar_t* title, uint32_t plus_id, const wchar_t* tip) {
    const float ny = gr_section(ui, r.x + gr_px(ui, GR_PAD), y, r.w - gr_px(ui, GR_PAD) * 2.0f - gr_px(ui, 22.0f), title);
    if (plus_id) {
        gr_icon_button(ui, &v->panel, plus_id, (GrRectF){ r.x + r.w - gr_px(ui, GR_PAD) - gr_px(ui, 20.0f), y - gr_px(ui, 2.0f), gr_px(ui, 20.0f), gr_px(ui, 20.0f) }, GR_ICON_PLUS, false);
        gr_hit_tip(&v->panel, tip);
    }
    return ny;
}

static void draw_scenes(Comp* v, GrUi* ui, GrRectF r, bool header) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrBank* b = bank();
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 4.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    float y = header ? list_header(v, ui, r, r.y + gr_px(ui, 10.0f), L"SCENES", 0, NULL)
                     : r.y + gr_px(ui, 4.0f);
    const float h = gr_px(ui, GR_CONTROL_H), foot = h + gr_px(ui, 16.0f), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    v->r_scenes = (GrRectF){ r.x, y, r.w, fmaxf(0.0f, r.y + r.h - foot - y) };
    gr_hit_add(p, HIT_SCENES, v->r_scenes, GR_CURSOR_ARROW);
    v->s_scenes.view = v->r_scenes.h;
    /* Drafts (scenes being prepared) are no scenes of their own: they show in the stage, in Preparation */
    size_t listed = 0;
    for (size_t i = 0; i < P->scenes.count; ++i) listed += gr_scene_listed(&P->scenes.items[i]);
    v->s_scenes.content = rh * (float)listed;
    gr_scroll_clamp(&v->s_scenes);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(v->r_scenes));
    size_t row_i = 0;
    for (size_t i = 0; i < P->scenes.count; ++i) {
        const GrScene* sc = &P->scenes.items[i];
        if (!gr_scene_listed(sc)) continue;
        const GrRectF row = { r.x, v->r_scenes.y + rh * (float)row_i++ - v->s_scenes.pos, r.w, rh };
        if (row.y + row.h < v->r_scenes.y) continue;
        if (row.y > v->r_scenes.y + v->r_scenes.h) break;
        const uint32_t id = gr_id(KIND_SCENE, (uint32_t)i);
        if (v->drag == DRAG_SCENE && v->scene_drop && v->scene_before == sc->id) gr_canvas_rect(c, (GrRectF){ row.x, row.y - line, row.w, line * 2.0f }, GR_C_ACCENT, 0.0f);
        if (sc->id == v->scene) {
            gr_canvas_rect(c, row, GR_C_SELECTED, 0.0f);
            if (v->on_scenes) gr_canvas_rect(c, (GrRectF){ row.x, row.y, line * 2.0f, row.h }, GR_C_ACCENT, 0.0f);     /* the keys are for it */
        }
        else if (p->hot == id || p->hot == gr_id(KIND_GO, (uint32_t)i)) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        if (gr_rename_is(&v->ren, GR_OBJ_SCENE, sc->id)) {
            gr_rename_draw(&v->ren, ui, p, (GrRectF){ row.x + pad - gr_px(ui, 6.0f), row.y + gr_px(ui, 2.0f), row.w - pad * 2.0f + gr_px(ui, 12.0f), row.h - gr_px(ui, 4.0f) });
            continue;
        }
        /* The one on air wears a mark; the others can be sent there */
        const bool on = b && sc->id == b->program, going = b && b->running && sc->id == b->to;
        wchar_t n[16];
        const GrScene* dr = gr_scene_draft(P, sc->id, false);
        swprintf(n, 16, dr && gr_scene_pending(P, sc->id) ? L"\x25CF %zu" : L"%zu", sc->layers.count);
        GrFont* fs = font(ui, 400, 10.5f);
        float right = row.x + row.w - pad;
        const float mid = row.y + row.h * 0.5f;
        const uint32_t go = gr_id(KIND_GO, (uint32_t)i);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
        wchar_t tip[260];
        swprintf(tip, 260, L"%ls%ls\nClick: edit it \x00B7 Double-click: rename it \x00B7 Right-click: duplicate, delete and more \x00B7 Drag it along the list, to the Preview, or onto the stage to put it inside the scene being edited",
                 sc->name, on ? L" (live)" : L"");
        gr_hit_tip(p, tip);
        if (on) right -= live_pill(ui, right, mid, true) + gr_px(ui, 8.0f);
        else if (p->hot == id || p->hot == go || going) {
            const float gw = gr_button_width(ui, going ? L"\x2026" : L"Go live", GR_ICON_COUNT), gh = row.h - gr_px(ui, 4.0f);
            gr_button(ui, p, go, (GrRectF){ right - gw + gr_px(ui, 4.0f), roundf(mid - gh * 0.5f), gw, gh }, going ? L"\x2026" : L"Go live", GR_ICON_COUNT, false, true);
            gr_hit_tip(p, L"Go live\nPuts this scene on air, with the transition chosen above");
            right -= gw;
        } else {
            const float nw = gr_font_width(fs, n, -1);
            gr_text(c, fs, right - nw, base, n, GR_C_TEXT_FAINT, 0.0f);
            right -= nw + gr_px(ui, 8.0f);
        }
        gr_text(c, f, row.x + pad, base, sc->name, GR_C_TEXT, right - row.x - pad);
    }
    if (v->drag == DRAG_SCENE && v->scene_drop && !v->scene_before) gr_canvas_rect(c, (GrRectF){ r.x, v->r_scenes.y + v->s_scenes.content - v->s_scenes.pos - line, r.w, line * 2.0f }, GR_C_ACCENT, 0.0f);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_S, &v->s_scenes, v->r_scenes);
    /* New, a copy, up, down and delete, as icons */
    const float fy = r.y + r.h - foot + gr_px(ui, 8.0f), bw = gr_px(ui, 26.0f), step = bw + gr_px(ui, 3.0f);
    float bx = r.x + pad;
    const GrScene* me = live_scene(v);
    const bool air = me && gr_scene_on_air(P, me->id);
    gr_icon_button(ui, p, HIT_NEW_SCENE, (GrRectF){ bx, fy, bw, h }, GR_ICON_PLUS, false);
    gr_hit_tip(p, L"New scene\nEmpty, the same size and rate as the one being edited");
    gr_icon_button(ui, p, HIT_DUP_SCENE, (GrRectF){ bx += step, fy, bw, h }, GR_ICON_DUPLICATE, false);
    gr_hit_tip(p, L"Duplicate (Ctrl+D)\nA new scene with all that this one has, to prepare one starting from another");
    gr_icon_button(ui, p, HIT_SCENE_UP, (GrRectF){ bx += step, fy, bw, h }, GR_ICON_ARROW_UP, false);
    gr_hit_tip(p, L"Up\nThis scene one place up the list (or drag it)");
    gr_icon_button(ui, p, HIT_SCENE_DOWN, (GrRectF){ bx += step, fy, bw, h }, GR_ICON_ARROW_DOWN, false);
    gr_hit_tip(p, L"Down\nThis scene one place down the list (or drag it)");
    gr_icon_button(ui, p, HIT_DEL_SCENE, (GrRectF){ r.x + r.w - pad - bw, fy, bw, h }, GR_ICON_TRASH, false);
    gr_hit_tip(p, air ? L"Delete\nThis scene is live: put another one on air first" : listed < 2 ? L"Delete\nThe only scene there is stays" : L"Delete (Del)\nThe whole scene; Ctrl+Z brings it back");
}

static const wchar_t* kind_label(GrProduction* P, const GrSource* s) {
    (void)P;
    if (!s) return L"?";
    switch (s->kind) {
        case GR_SRC_TITLE:  return L"graphic";
        case GR_SRC_SCENE:  return L"scene";
        case GR_SRC_COLOR:  return L"matte";
        case GR_SRC_FILE:   return s->channels && !s->w ? L"sound" : L"file";
        case GR_SRC_REPLAY: return L"replay";
        default:            return s->using_spare ? L"spare" : !s->res ? L"missing" : s->res_kind <= GR_RES_ASIO_BUS ? L"sound" : L"device";
    }
}

static const wchar_t* layer_kind_label(GrProduction* P, const GrLayer* l) {
    static const wchar_t* const kNames[GR_LK_KINDS] = { L"", L"rectangle", L"ellipse", L"polygon", L"star", L"path", L"text", L"group" };
    if (l->kind != GR_LK_SOURCE && l->kind < GR_LK_KINDS) return kNames[l->kind];
    return kind_label(P, gr_src_get(P, l->source));
}

/* One of a layer's effects, under it: its eye, its name, and a click opens its window */
static void proc_row(Comp* v, GrUi* ui, const GrLayer* l, uint32_t i, const GrLayerRow* rw, GrRectF row) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrFont* f = font(ui, 400, 11.0f);
    const GrProc* q = &l->proc[rw->proc];
    const uint32_t ref = i << 4 | (uint32_t)rw->proc, id = gr_id(KIND_PROC, ref), eye = gr_id(KIND_PROC_EYE, ref), bin = gr_id(KIND_PROC_BIN, ref);
    const float ip = gr_px(ui, 13.0f), pad = gr_px(ui, GR_PAD), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    const bool hot = p->hot == id || p->hot == eye || p->hot == bin;
    if (sel_has(v, l->id)) gr_canvas_rect(c, row, GR_RGBA(0x8A69F8, 0x14), 0.0f);
    if (hot) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
    gr_hit_add(p, id, row, GR_CURSOR_HAND);
    wchar_t tip[260];
    swprintf(tip, 260, L"%ls\n%ls. Click to set it in the Processors window; drag to change its place in the cascade", gr_proc_info(q->kind)->label, gr_proc_info(q->kind)->tip);
    gr_hit_tip(p, tip);
    float x = row.x + gr_px(ui, 6.0f) + (gr_px(ui, 14.0f) + gr_px(ui, 8.0f)) * 2.0f + gr_px(ui, 14.0f) * rw->depth;
    /* the branch from the layer */
    gr_canvas_rect(c, (GrRectF){ x + gr_px(ui, 2.0f), row.y, line, row.h * 0.5f }, GR_C_FIELD_LINE, 0.0f);
    gr_canvas_rect(c, (GrRectF){ x + gr_px(ui, 2.0f), row.y + row.h * 0.5f, gr_px(ui, 7.0f), line }, GR_C_FIELD_LINE, 0.0f);
    x += gr_px(ui, 13.0f);
    gr_draw_icon(ui, q->on ? GR_ICON_EYE : GR_ICON_EYE_OFF, (GrRectF){ x, row.y + (row.h - ip) * 0.5f, ip, ip }, 13.0f, q->on ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT);
    gr_hit_add(p, eye, (GrRectF){ x - gr_px(ui, 4.0f), row.y, ip + gr_px(ui, 8.0f), row.h }, GR_CURSOR_HAND);
    gr_hit_tip(p, q->on ? L"On\nClick to see the layer without this effect" : L"Off\nClick to turn this effect on again");
    x += ip + gr_px(ui, 8.0f);
    const float right = row.x + row.w - pad - ip;
    gr_text(c, f, x, roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f), gr_proc_info(q->kind)->label, q->on ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, right - x - gr_px(ui, 6.0f));
    gr_hit_add(p, bin, (GrRectF){ right - gr_px(ui, 4.0f), row.y, ip + gr_px(ui, 8.0f), row.h }, GR_CURSOR_HAND);
    gr_hit_tip(p, L"Remove this effect");
    if (hot) gr_draw_icon(ui, GR_ICON_TRASH, (GrRectF){ right, row.y + (row.h - ip) * 0.5f, ip, ip }, 13.0f, p->hot == bin ? GR_C_TEXT : GR_C_TEXT_FAINT);
    if (v->drag == DRAG_PROC && v->proc_layer == l->id && v->proc_to == rw->proc && v->proc_to != v->proc_at)
        gr_canvas_rect(c, (GrRectF){ x, v->proc_to < v->proc_at ? row.y : row.y + row.h - line * 2.0f, row.x + row.w - x, line * 2.0f }, GR_C_ACCENT, 0.0f);
}

static void draw_layers(Comp* v, GrUi* ui, GrRectF r, bool header) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrScene* sc = scene_of(v);
    if (sc) sel_prune(v, sc);
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 4.0f), h = gr_px(ui, GR_CONTROL_H);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    float y = header ? list_header(v, ui, r, r.y + gr_px(ui, 10.0f), v->prep ? L"LAYERS \x00B7 PREPARING" : L"LAYERS", 0, NULL) : r.y + gr_px(ui, 6.0f);
    /* Adding is one button: everything that can go into a scene, in one list */
    gr_button(ui, p, HIT_ADD, (GrRectF){ r.x + pad, y, r.w - pad * 2.0f, h }, L"Add to scene", GR_ICON_PLUS, true, sc != NULL);
    gr_hit_tip(p, L"Add to this scene\nScreens, windows, cameras, microphones and other sound, files, Greedy's graphics (lower thirds, scores, clocks...) and other scenes. Shapes and text: the drawing tools above the stage.");
    y += h + gr_px(ui, 8.0f);
    const float foot = h + gr_px(ui, 16.0f);
    v->r_layers = (GrRectF){ r.x, y, r.w, fmaxf(0.0f, r.y + r.h - foot - y) };
    /* The tree as rows: top first, each group followed by what it holds */
    size_t n = 0;
    if (sc && sc->layers.count) {
        if (gr_vec_reserve(&v->rows, sc->layers.count)) n = gr_arrange_rows(sc, v->closed, (size_t)v->nclosed, v->rows.items, sc->layers.count);
        n = GR_MIN(n, sc->layers.count);
    }
    /* Each layer's processing under it, first to last */
    size_t all = n;
    for (size_t i = 0; i < n; ++i) all += (size_t)gr_proc_count(&sc->layers.items[v->rows.items[i].index]);
    if (n && gr_vec_reserve(&v->rows, all)) {
        size_t o = all;
        for (size_t i = n; i-- > 0;) {
            GrLayerRow rw = v->rows.items[i];
            for (int k = gr_proc_count(&sc->layers.items[rw.index]); k-- > 0;) {
                GrLayerRow pr = rw;
                pr.group = pr.kids = false;
                pr.proc = (int8_t)k;
                v->rows.items[--o] = pr;
            }
            rw.proc = -1;
            v->rows.items[--o] = rw;
        }
        n = all;
    }
    v->rows.count = n;
    gr_hit_add(p, HIT_LAYERS, v->r_layers, GR_CURSOR_ARROW);
    v->s_layers.view = v->r_layers.h;
    v->s_layers.content = rh * (float)n;
    gr_scroll_clamp(&v->s_layers);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(v->r_layers));
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f)), ip = gr_px(ui, 14.0f), indent = gr_px(ui, 14.0f);
    for (size_t row_i = (size_t)(v->s_layers.pos / rh); row_i < n; ++row_i) {
        const GrLayerRow* rw = &v->rows.items[row_i];
        const size_t i = rw->index;
        const GrLayer* l = &sc->layers.items[i];
        const GrSource* s = gr_src_get(P, l->source);
        const GrRectF row = { r.x, v->r_layers.y + rh * (float)row_i - v->s_layers.pos, r.w, rh };
        if (row.y > v->r_layers.y + v->r_layers.h) break;
        if (rw->proc >= 0) { proc_row(v, ui, l, (uint32_t)i, rw, row); continue; }
        const uint32_t id = gr_id(KIND_LAYER, (uint32_t)i);
        const bool picked = sel_has(v, l->id);
        if (picked) gr_canvas_rect(c, row, l->id == v->layer ? GR_C_SELECTED : GR_C_ACCENT_SOFT, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
        gr_hit_tip(p, L"Select the layer (Ctrl: add or take away, Shift: a run of them)\nDouble-click: rename it \x00B7 Right-click: copy, processors, and more\nDrag it up or down the list to put it elsewhere: between layers, or onto a group to go inside it");
        /* Being dropped: a line where it would go, or the group it would go into */
        if ((v->drag == DRAG_ROW || v->drag == DRAG_SCENE || v->dnd == 1) && v->drop_target == l->id && v->drop_where >= 0) {
            if (v->drop_where == GR_DROP_INTO) gr_canvas_frame(c, row, GR_C_ACCENT_SOFT, 0.0f, line * 2.0f, GR_C_ACCENT);
            else gr_canvas_rect(c, (GrRectF){ row.x + pad + indent * rw->depth, v->drop_where == GR_DROP_ABOVE ? row.y - line : row.y + row.h - line, row.w - pad, line * 2.0f }, GR_C_ACCENT, 0.0f);
        }
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        /* Shown and locked, as an eye and a padlock */
        float x = row.x + gr_px(ui, 6.0f);
        const GrRectF eye = { x, row.y, ip + gr_px(ui, 8.0f), row.h };
        gr_draw_icon(ui, l->visible ? GR_ICON_EYE : GR_ICON_EYE_OFF, (GrRectF){ x + gr_px(ui, 4.0f), row.y + (row.h - ip) * 0.5f, ip, ip }, 14.0f, l->visible ? GR_C_TEXT : GR_C_TEXT_FAINT);
        gr_hit_add(p, gr_id(KIND_EYE, (uint32_t)i), eye, GR_CURSOR_HAND);
        gr_hit_tip(p, l->visible ? L"Shown\nClick to hide this layer (it stays in the scene)" : L"Hidden\nClick to show this layer");
        x += eye.w;
        const GrRectF lock = { x, row.y, ip + gr_px(ui, 8.0f), row.h };
        gr_draw_icon(ui, l->locked ? GR_ICON_LOCK : GR_ICON_UNLOCK, (GrRectF){ x + gr_px(ui, 4.0f), row.y + (row.h - ip) * 0.5f, ip, ip }, 14.0f, l->locked ? GR_C_WARN : GR_RGBA(0x62626E, 0x90));
        gr_hit_add(p, gr_id(KIND_LOCK, (uint32_t)i), lock, GR_CURSOR_HAND);
        gr_hit_tip(p, l->locked ? L"Locked\nIt can't be moved, resized or aligned; click to unlock" : L"Unlocked\nClick to lock it in place");
        x += lock.w + indent * rw->depth;
        /* A group opens and closes */
        if (rw->group) {
            const GrRectF fold = { x, row.y, ip + gr_px(ui, 4.0f), row.h };
            if (rw->kids) {
                gr_draw_icon(ui, rw->open ? GR_ICON_CHEVRON_DOWN : GR_ICON_CHEVRON_RIGHT, (GrRectF){ x, row.y + (row.h - ip) * 0.5f, ip, ip }, 14.0f, GR_C_TEXT_DIM);
                gr_hit_add(p, gr_id(KIND_FOLD, (uint32_t)i), fold, GR_CURSOR_HAND);
                gr_hit_tip(p, rw->open ? L"Close the group\nHides what it holds in this list" : L"Open the group\nShows what it holds");
            }
            x += fold.w;
        }
        if (gr_rename_is(&v->ren, GR_OBJ_LAYER, l->id)) {
            gr_rename_draw(&v->ren, ui, p, (GrRectF){ x - gr_px(ui, 4.0f), row.y + gr_px(ui, 2.0f), row.x + row.w - pad - x + gr_px(ui, 8.0f), row.h - gr_px(ui, 4.0f) });
            continue;
        }
        GrFont* fs = font(ui, 400, 10.0f);
        const wchar_t* kind = layer_kind_label(P, l);
        const float kw = gr_font_width(fs, kind, -1);
        const float name_w = row.x + row.w - pad - kw - gr_px(ui, 8.0f) - x;
        gr_text(c, f, x, base, l->name, l->visible ? GR_C_TEXT : GR_C_TEXT_DIM, name_w);
        if (name_w > gr_px(ui, 40.0f))
            gr_text(c, fs, row.x + row.w - pad - kw, base, kind, s && s->kind == GR_SRC_DEVICE && !s->res && !s->using_spare ? GR_C_WARN : GR_C_TEXT_FAINT, 0.0f);
    }
    if (v->dnd == 1 && !v->drop_target) gr_canvas_frame(c, v->r_layers, 0, 0.0f, line * 2.0f, GR_C_ACCENT);
    if (!n) gr_text(c, font(ui, 400, 11.0f), r.x + pad, v->r_layers.y + gr_px(ui, 14.0f), L"Empty: add a source above, or draw with the tools over the stage", GR_C_TEXT_FAINT, r.w - pad * 2.0f);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_L, &v->s_layers, v->r_layers);
    /* Up, down, group and remove, as icons */
    const float fy = r.y + r.h - foot + gr_px(ui, 8.0f);
    const bool has = gr_layer_get(sc, v->layer, NULL) != NULL;
    const float bw = gr_px(ui, 25.0f), gap = gr_px(ui, 2.0f);
    float bx = r.x + pad;
    gr_icon_button(ui, p, HIT_UP, (GrRectF){ bx, fy, bw, h }, GR_ICON_ARROW_UP, false);
    gr_hit_tip(p, has ? L"Up\nThe selected layer one step nearer the top among those beside it (drawn over more)" : L"Up\nSelect a layer first");
    bx += bw + gap;
    gr_icon_button(ui, p, HIT_DOWN, (GrRectF){ bx, fy, bw, h }, GR_ICON_ARROW_DOWN, false);
    gr_hit_tip(p, has ? L"Down\nThe selected layer one step nearer the bottom among those beside it" : L"Down\nSelect a layer first");
    bx += bw + gap;
    gr_icon_button(ui, p, HIT_GROUP, (GrRectF){ bx, fy, bw, h }, GR_ICON_GROUP, false);
    gr_hit_tip(p, L"Group (Ctrl+G)\nPuts the selected layers in a new group, which can take parameters, styles and a frame. Ctrl+Shift+G takes a group apart.");
    bx += bw + gap;
    gr_icon_button(ui, p, HIT_FX, (GrRectF){ bx, fy, bw, h }, GR_ICON_FX, false);
    gr_hit_tip(p, has ? L"Processors\nColour, curves, blur, keys, glow and more on the selected layer, in cascade: each on what the one before gives" : L"Processors\nSelect a layer first");
    bx += bw + gap;
    gr_icon_button(ui, p, HIT_DUP_LAYER, (GrRectF){ bx, fy, bw, h }, GR_ICON_DUPLICATE, false);
    gr_hit_tip(p, has ? L"Duplicate (Ctrl+D)\nA copy of the selected layers, just above them" : L"Duplicate\nSelect a layer first");
    gr_icon_button(ui, p, HIT_DEL_LAYER, (GrRectF){ r.x + r.w - pad - bw, fy, bw, h }, GR_ICON_TRASH, false);
    gr_hit_tip(p, has ? L"Remove (Delete)\nTakes the selected layers out of this scene; their sources stay for other scenes" : L"Remove\nSelect a layer first");
}
/* ---- Drawing: the stage ------------------------------------------------------------------------------------ */

/* A tick step on the ruler, in canvas pixels, so labels are at least min_px apart on screen */
static float ruler_step(float k, float min_px) {
    static const float steps[] = { 1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 5000, 10000 };
    for (size_t i = 0; i < GR_COUNT(steps); ++i) if (steps[i] * k >= min_px) return steps[i];
    return 10000.0f;
}

static void draw_rulers(Comp* v, GrUi* ui, const GrScene* sc) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrRectF st = v->r_stage, top = v->r_rtop, left = v->r_rleft;
    GrFont* f = font(ui, 400, 9.0f);
    gr_canvas_rect(c, top, GR_C_CHROME, 0.0f);
    gr_canvas_rect(c, left, GR_C_CHROME, 0.0f);
    gr_canvas_rect(c, (GrRectF){ left.x, top.y, left.w, top.h }, GR_C_CHROME, 0.0f);
    /* Minor ticks: quarters of a 2, 20, 200... step, fifths of the rest */
    const float step = ruler_step(v->k, gr_px(ui, 56.0f));
    const float lead = step / powf(10.0f, floorf(log10f(step) + 1e-4f));
    const float minor = step / (fabsf(lead - 2.0f) < 0.01f ? 4.0f : 5.0f);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(top));
    for (float x = 0.0f; x <= (float)sc->w + 0.5f; x += minor) {
        const bool major = fmodf(x + 0.01f, step) < 0.1f;
        const float sx = roundf(st.x + x * v->k);
        gr_canvas_rect(c, (GrRectF){ sx, top.y + top.h - (major ? top.h * 0.55f : top.h * 0.25f), line, major ? top.h * 0.55f : top.h * 0.25f }, major ? GR_C_TEXT_FAINT : GR_C_LINE, 0.0f);
        if (major) { wchar_t n[16]; swprintf(n, 16, L"%.0f", x); gr_text(c, f, sx + gr_px(ui, 3.0f), top.y + gr_font_cap(f) + gr_px(ui, 3.0f), n, GR_C_TEXT_FAINT, 0.0f); }
    }
    gr_canvas_clip(c, o);
    const GrRectI o2 = gr_canvas_clip_push(c, gr_recti_of(left));
    for (float y = 0.0f; y <= (float)sc->h + 0.5f; y += minor) {
        const bool major = fmodf(y + 0.01f, step) < 0.1f;
        const float sy = roundf(st.y + y * v->k);
        gr_canvas_rect(c, (GrRectF){ left.x + left.w - (major ? left.w * 0.55f : left.w * 0.25f), sy, major ? left.w * 0.55f : left.w * 0.25f, line }, major ? GR_C_TEXT_FAINT : GR_C_LINE, 0.0f);
        if (major) {
            /* The digits stacked one under the other below the tick, as rulers do: the whole number fits the
               narrow ruler */
            wchar_t n[16]; swprintf(n, 16, L"%.0f", y);
            float dy = sy + gr_px(ui, 3.0f);
            for (const wchar_t* d = n; *d; ++d) {
                const wchar_t one[2] = { *d, 0 };
                dy += gr_font_cap(f) + gr_px(ui, 1.5f);
                gr_text(c, f, left.x + gr_px(ui, 3.0f), roundf(dy), one, GR_C_TEXT_FAINT, 0.0f);
            }
        }
    }
    gr_canvas_clip(c, o2);
    gr_hit_add(p, HIT_RULER_TOP, top, GR_CURSOR_SIZENS);
    gr_hit_tip(p, L"Ruler (canvas pixels)\nDrag down onto the stage to place a horizontal guide; layers snap to guides");
    gr_hit_add(p, HIT_RULER_LEFT, left, GR_CURSOR_SIZEWE);
    gr_hit_tip(p, L"Ruler (canvas pixels)\nDrag across onto the stage to place a vertical guide");
}

static void stage_tools(Comp* v, GrUi* ui, GrRectF r, const GrScene* sc) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    const float pad = gr_px(ui, 10.0f), h = gr_px(ui, GR_CONTROL_H), y = roundf(r.y + (r.h - h) * 0.5f), ib = gr_px(ui, 26.0f);
    static const wchar_t* const kModes[] = { L"Live", L"Preparation" };
    const GrObjId live = v->scene;
    const bool pending = v->prep && gr_scene_pending(P, live);
    GrBarGroup g[8];
    memset(g, 0, sizeof g);
    g[0] = (GrBarGroup){ .w = gr_px(ui, 168.0f), .prio = 10 };
    g[1] = (GrBarGroup){ .w = v->prep ? gr_button_width(ui, L"Send to live", GR_ICON_COUNT) + gr_px(ui, 4.0f) + gr_button_width(ui, L"Discard", GR_ICON_COUNT) : 0.0f, .prio = 10 };
    g[2] = (GrBarGroup){ .w = ib * TOOLS, .prio = 9 };
    g[3] = (GrBarGroup){ .w = ib * GR_ALIGNS + gr_px(ui, 4.0f) + gr_button_width(ui, L"Container", GR_ICON_CHEVRON_DOWN), .prio = 5 };
    g[4] = (GrBarGroup){ .w = gr_button_width(ui, L"Layout", GR_ICON_CHEVRON_DOWN), .prio = 4 };
    g[5] = (GrBarGroup){ .w = gr_button_width(ui, L"Guides", GR_ICON_CHEVRON_DOWN), .prio = 3 };
    g[6] = (GrBarGroup){ .w = gr_button_width(ui, L"Safe areas", GR_ICON_COUNT), .prio = 2 };
    g[7] = (GrBarGroup){ .w = gr_px(ui, 60.0f), .prio = 1, .flex = true };
    gr_bar_fit(g, 8, r.x + pad, r.x + r.w - pad, y, h, gr_px(ui, 10.0f), 0.0f, NULL);
    if (g[0].r.w > 0) {
        gr_segmented(ui, p, KIND_MODE, g[0].r, kModes, 2, v->prep ? 1 : 0, sc != NULL);
        gr_hit_tip_id(p, gr_id(KIND_MODE, 0), L"Live\nEverything done here is seen at once, on air too if the scene is on air");
        gr_hit_tip_id(p, gr_id(KIND_MODE, 1), L"Preparation\nWork on a copy of the scene no one sees, then send it to live in one cut. The copy is kept until it is sent or discarded.");
    }
    if (g[1].r.w > 0 && v->prep) {
        const float bw = gr_button_width(ui, L"Send to live", GR_ICON_COUNT);
        gr_button(ui, p, HIT_SEND, (GrRectF){ g[1].r.x, y, bw, h }, L"Send to live", GR_ICON_COUNT, true, pending);
        gr_hit_tip(p, pending ? L"Send to live\nWhat was prepared replaces the live scene in one change (if it is on air, the audience sees it switch at once)" : L"Send to live\nNothing prepared differs from the live scene yet");
        gr_button(ui, p, HIT_DISCARD, (GrRectF){ g[1].r.x + bw + gr_px(ui, 4.0f), y, gr_button_width(ui, L"Discard", GR_ICON_COUNT), h }, L"Discard", GR_ICON_COUNT, false, pending);
        gr_hit_tip(p, L"Discard\nThrows away what was prepared: the copy becomes the live scene again");
    }
    if (g[2].r.w > 0)
        for (int t = 0; t < TOOLS; ++t) {
            gr_icon_button(ui, p, gr_id(KIND_TOOL, (uint32_t)t), (GrRectF){ g[2].r.x + ib * t, y, ib, h }, kToolIcon[t], v->tool == t);
            gr_hit_tip(p, kToolTip[t]);
        }
    if (g[3].r.w > 0) {
        static const wchar_t* const kAlignTip[GR_ALIGNS] = {
            L"Align left edges", L"Align horizontal centres", L"Align right edges", L"Align top edges", L"Align vertical centres", L"Align bottom edges",
            L"Distribute horizontally\nCentres evenly apart (against the selection: three or more, the outermost stay)",
            L"Distribute vertically\nCentres evenly apart (against the selection: three or more, the outermost stay)",
            L"Space horizontally\nThe same gap between each (against the selection: three or more, the outermost stay)",
            L"Space vertically\nThe same gap between each (against the selection: three or more, the outermost stay)",
        };
        const GrLayer* one = sc && v->nsel == 1 ? gr_layer_get((GrScene*)sc, v->sel[0], NULL) : NULL;
        const wchar_t* against = one && v->align_to != GR_TO_CANVAS ? (one->parent ? L"its group" : L"the canvas") : gr_align_to_labels[v->align_to];
        for (int a = 0; a < GR_ALIGNS; ++a) {
            gr_icon_button(ui, p, gr_id(KIND_ALIGN, (uint32_t)a), (GrRectF){ g[3].r.x + ib * a, y, ib, h }, kAlignIcon[a], false);
            wchar_t tip[260];
            swprintf(tip, 260, L"%ls\nAgainst: %ls (the button to the right)%ls", kAlignTip[a], against,
                     v->nsel ? L"" : L". Select layers first.");
            if (wcschr(kAlignTip[a], L'\n')) swprintf(tip, 260, L"%ls. Against: %ls%ls", kAlignTip[a], against, v->nsel ? L"" : L". Select layers first.");
            gr_hit_tip(p, tip);
        }
        const float tx = g[3].r.x + ib * GR_ALIGNS + gr_px(ui, 4.0f);
        gr_button(ui, p, HIT_ALIGN_TO, (GrRectF){ tx, y, g[3].r.x + g[3].r.w - tx, h }, gr_align_to_labels[v->align_to], GR_ICON_CHEVRON_DOWN, false, true);
        gr_hit_tip(p, L"Align against\nSelection: the box around them all (one alone: its group, or the canvas) \x00B7 Container: each one's group (the canvas outside groups) \x00B7 Canvas \x00B7 Key layer: the one clicked last, which stays");
    }
    if (g[4].r.w > 0) { gr_button(ui, p, HIT_LAYOUT, g[4].r, L"Layout", GR_ICON_CHEVRON_DOWN, false, sc != NULL); gr_hit_tip(p, L"Layouts\nArrange this scene's pictures at once: side by side, insets in a corner, a main picture with others, a grid"); }
    if (g[5].r.w > 0) { gr_button(ui, p, HIT_GUIDES, g[5].r, L"Guides", GR_ICON_CHEVRON_DOWN, v->show_guides && sc && sc->guides.count, sc != NULL); gr_hit_tip(p, L"Guides\nShow, snap to, add (centre, thirds) or clear the lines layers line up on. New ones: drag from a ruler."); }
    if (g[6].r.w > 0) { gr_button(ui, p, HIT_SAFE, g[6].r, L"Safe areas", GR_ICON_COUNT, v->show_safe, true); gr_hit_tip(p, L"Safe areas\nAction safe (93%) and title safe (90%): keep text inside the inner one so no screen crops it"); }
    if (g[7].r.w > gr_px(ui, 40.0f) && sc) {
        wchar_t info[120];
        swprintf(info, 120, L"%d \x00D7 %d \x00B7 %.4g fps \x00B7 %zu layer%ls", sc->w, sc->h, sc->fps.den ? (double)sc->fps.num / sc->fps.den : 0.0, sc->layers.count, sc->layers.count == 1 ? L"" : L"s");
        GrFont* f = font(ui, 400, 11.0f);
        const float tw = gr_font_width(f, info, -1);
        if (tw <= g[7].r.w) gr_text(ui->canvas, f, g[7].r.x + g[7].r.w - tw, roundf(y + (h + gr_font_cap(f)) * 0.5f), info, GR_C_TEXT_DIM, 0.0f);
    }
}
static void draw_stage(Comp* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrScene* sc = scene_of(v);
    gr_canvas_rect(c, r, GR_C_BG, 0.0f);
    const float tool = gr_px(ui, TOOL_DIP), ruler = gr_px(ui, RULER_DIP), info_h = gr_px(ui, 22.0f);
    stage_tools(v, ui, (GrRectF){ r.x, r.y, r.w, tool }, sc);
    if (!sc) { v->r_stage = (GrRectF){ 0, 0, 0, 0 }; return; }
    const float pad = gr_px(ui, 12.0f);
    const GrRectF view = { r.x + ruler, r.y + tool + ruler, r.w - ruler, r.h - tool - ruler - info_h };
    v->r_view = view;
    const GrRectF box = { view.x + pad, view.y + pad, view.w - pad * 2.0f, view.h - pad * 2.0f };
    if (box.w < 8.0f || box.h < 8.0f) { v->r_stage = (GrRectF){ 0, 0, 0, 0 }; return; }
    v->r_stage = gr_scene_fit(box, sc->w, sc->h);
    v->k = v->r_stage.w > 0.0f ? v->r_stage.w / (float)sc->w : 1.0f;
    v->r_rtop = (GrRectF){ view.x, r.y + tool, view.w, ruler };
    v->r_rleft = (GrRectF){ r.x, view.y, ruler, view.h };
    gr_hit_add(p, HIT_STAGE, view, GR_CURSOR_ARROW);
    const GrRectF st = v->r_stage;
    const GrRectI ov = gr_canvas_clip_push(c, gr_recti_of(view));
    gr_pictures_begin(GR_VIEW_COMPOSER);
    gr_scene_draw(ui, P, sc->id, st, true, 1.0f, &v->scratch);
    gr_pictures_end();
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    if (v->show_safe)
        for (int k = 0; k < 2; ++k) {
            const float f = k ? 0.90f : 0.93f;
            const GrRectF s = { roundf(st.x + st.w * (1.0f - f) * 0.5f), roundf(st.y + st.h * (1.0f - f) * 0.5f), roundf(st.w * f), roundf(st.h * f) };
            gr_canvas_frame(c, s, 0, 0.0f, line, GR_RGBA(0xFFFFFF, k ? 0x30 : 0x1C));
        }
    gr_canvas_frame(c, st, 0, 0.0f, line, GR_C_LINE);
    /* Guides across the whole view, so one dragged past the canvas edge can still be seen */
    if (v->show_guides)
        for (size_t i = 0; i < sc->guides.count; ++i) {
            const GrGuide* g = &sc->guides.items[i];
            const bool held = v->drag == DRAG_GUIDE && v->guide == (int)i;
            const GrColor gc = held ? GR_RGB(0x8FE3F7) : GUIDE_C;
            GrRectF hr;
            if (g->vertical) { const float x = roundf(st.x + g->at * v->k); gr_canvas_rect(c, (GrRectF){ x, view.y, line, view.h }, gc, 0.0f); hr = (GrRectF){ x - gr_px(ui, 3.0f), view.y, gr_px(ui, 7.0f), view.h }; }
            else { const float y = roundf(st.y + g->at * v->k); gr_canvas_rect(c, (GrRectF){ view.x, y, view.w, line }, gc, 0.0f); hr = (GrRectF){ view.x, y - gr_px(ui, 3.0f), view.w, gr_px(ui, 7.0f) }; }
            gr_hit_add(p, gr_id(KIND_GUIDE, (uint32_t)i), hr, g->vertical ? GR_CURSOR_SIZEWE : GR_CURSOR_SIZENS);
            wchar_t tip[120];
            swprintf(tip, 120, L"Guide at %.0f px\nDrag to move it; drag it back onto its ruler, or right-click, to remove it", g->at);
            gr_hit_tip(p, tip);
        }
    /* The selection: each one's outline (turned with it), the key layer's handles (a layer of this scene: nested
       ones are edited in their own) */
    sel_prune(v, sc);
    for (int i = 0; i < v->nsel; ++i) {
        const GrLayer* sl = gr_layer_get(sc, v->sel[i], NULL);
        if (!sl) continue;
        const GrColor oc = sl->locked ? GR_C_WARN : sl->id == v->layer ? GR_C_ACCENT : GR_RGBA(0x8A69F8, 0xA0);
        float m[6];
        gr_arrange_matrix(sc, sl, m);
        const float xs[4] = { 0, sl->w, sl->w, 0 }, ys[4] = { 0, 0, sl->h, sl->h };
        float qx[4], qy[4];
        for (int k = 0; k < 4; ++k) { qx[k] = st.x + (m[0] * xs[k] + m[2] * ys[k] + m[4]) * v->k; qy[k] = st.y + (m[1] * xs[k] + m[3] * ys[k] + m[5]) * v->k; }
        for (int k = 0; k < 4; ++k) gr_canvas_line(c, qx[k], qy[k], qx[(k + 1) & 3], qy[(k + 1) & 3], line * 1.5f, oc);
    }
    const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    if (l && !l->locked && !turned(sc, l) && v->nsel == 1 && v->tool == TOOL_SELECT) {
        const GrRectF lr = layer_screen(v, sc, l);
        for (int h = 0; h < 8; ++h) {
            const GrRectF hr = handle_rect(ui, lr, h);
            gr_canvas_frame(c, hr, GR_RGB(0xFFFFFF), 0.0f, line, GR_C_ACCENT);
            gr_hit_add(p, gr_id(KIND_HANDLE, (uint32_t)h), hr, h == 4 || h == 6 ? GR_CURSOR_SIZENS : h == 5 || h == 7 ? GR_CURSOR_SIZEWE : GR_CURSOR_CROSS);
            gr_hit_tip(p, L"Resize\nCorners keep the shape (Shift frees it); Alt stops snapping");
        }
    }
    /* What a tool is drawing, or the box being swept to select */
    if (v->drag == DRAG_DRAW || v->drag == DRAG_MARQUEE) {
        const GrRectF b = { st.x + v->draw_box.x * v->k, st.y + v->draw_box.y * v->k, v->draw_box.w * v->k, v->draw_box.h * v->k };
        gr_canvas_frame(c, b, v->drag == DRAG_MARQUEE ? GR_RGBA(0x8A69F8, 0x22) : 0, 0.0f, line, GR_C_ACCENT);
        if (v->drag == DRAG_DRAW) {
            wchar_t sz[48];
            swprintf(sz, 48, L"%.0f \x00D7 %.0f", v->draw_box.w, v->draw_box.h);
            GrFont* fs = font(ui, 400, 10.5f);
            gr_text(c, fs, b.x + b.w + gr_px(ui, 6.0f), b.y + b.h + gr_px(ui, 14.0f), sz, GR_C_TEXT, 0.0f);
        }
    }
    /* Preparing: the stage says so, so no one takes it for what is on air */
    const GrAnimator* an = gr_studio_animator();
    const bool anim = an->on && an->scene == sc->id;
    if (v->prep || anim) {
        const GrColor fc = anim ? GR_C_CLOSE : GR_RGB(0xE0A030);
        gr_canvas_frame(c, st, 0, 0.0f, line * 2.0f, fc);
        GrFont* fs = font(ui, 600, 10.0f);
        wchar_t at[64];
        swprintf(at, 64, L"ANIMATING \x00B7 %.2f s \x00B7 CHANGES BECOME POINTS", an->at_ms / 1000.0f);
        const wchar_t* tag = anim ? at : gr_scene_pending(P, v->scene) ? L"PREPARING \x00B7 NOT LIVE \x00B7 CHANGED" : L"PREPARING \x00B7 NOT LIVE";
        const float tw = gr_font_width(fs, tag, -1) + gr_px(ui, 12.0f), th = gr_px(ui, 18.0f);
        gr_canvas_rect(c, (GrRectF){ st.x, st.y, tw, th }, fc, 0.0f);
        gr_text(c, fs, st.x + gr_px(ui, 6.0f), roundf(st.y + (th + gr_font_cap(fs)) * 0.5f), tag, anim ? GR_RGB(0xFFFFFF) : GR_RGB(0x1A1206), 0.0f);
    }
    if (v->drag == DRAG_MOVE || v->drag == DRAG_SIZE) {
        if (v->guide_x >= 0.0f) gr_canvas_rect(c, (GrRectF){ roundf(st.x + v->guide_x * v->k), st.y, line, st.h }, GR_RGB(0xE06CB0), 0.0f);
        if (v->guide_y >= 0.0f) gr_canvas_rect(c, (GrRectF){ st.x, roundf(st.y + v->guide_y * v->k), st.w, line }, GR_RGB(0xE06CB0), 0.0f);
    }
    if (v->drag == DRAG_SCENE || v->dnd == 2) gr_canvas_frame(c, st, GR_C_ACCENT_SOFT, 0.0f, line * 2.0f, GR_C_ACCENT);
    gr_canvas_clip(c, ov);
    draw_rulers(v, ui, sc);
    /* What the scene costs in time, or what went wrong */
    /* Worked out again only when the production changed (it walks every layer of every nested scene) */
    if (v->lat_scene != sc->id || v->lat_version != P->version || !v->lat_known) {
        GrTimeList waits = { 0 };
        v->lat = gr_scene_latency(P, sc->id, gr_frames_to_time(1, sc->fps), &waits);
        gr_vec_free(&waits);
        v->lat_scene = sc->id;
        v->lat_version = P->version;
        v->lat_known = true;
    }
    const GrSceneLatency lat = v->lat;
    wchar_t info[200];
    if (l) swprintf(info, 200, L"%ls \x00B7 %.0f, %.0f \x00B7 %.0f \x00D7 %.0f", l->name, l->x, l->y, l->w, l->h);
    else if (lat.ok && sc->layers.count) swprintf(info, 200, L"Out %.1f ms after capture \x00B7 %.1f ms held to line sources up", (double)lat.worst / 1e6, (double)lat.induced / 1e6);
    else swprintf(info, 200, L"%ls", sc->name);
    GrFont* f = font(ui, 400, 11.0f);
    const float base = roundf(r.y + r.h - info_h * 0.5f + gr_font_cap(f) * 0.5f);
    gr_text(c, f, r.x + pad, base, P->error[0] ? P->error : info, P->error[0] ? GR_C_WARN : GR_C_TEXT_DIM, r.w - pad * 2.0f);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Comp* v = comp_of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    if (v->ren.on && !p->focused) gr_rename_end(&v->ren, p, true);
    float bar = gr_px(ui, BAR_DIP);
    draw_bar(v, ui, (GrRectF){ body.x, body.y, body.w, bar });
    v->r_shape = (GrRectF){ 0, 0, 0, 0 };
    if (v->shape_open && bank() && bank()->trans != GR_TRANS_CUT) {
        const float sh = fminf(gr_px(ui, SHAPE_DIP), body.h * 0.5f);
        draw_shape(v, ui, (GrRectF){ body.x, body.y + bar, body.w, sh });
        bar += sh;
    }
    gr_studio_edit(edited_id(v), !v->prep);
    const float side = GR_CLAMP(roundf(body.w * 0.18f), gr_px(ui, 190.0f), gr_px(ui, 250.0f));
    const float top = body.y + bar, h = body.h - bar, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    v->r_scenes = v->r_layers = (GrRectF){ 0, 0, 0, 0 };
    if (body.w >= side * 2.0f + gr_px(ui, 380.0f)) {
        /* Three columns */
        draw_scenes(v, ui, (GrRectF){ body.x, top, side, h }, true);
        draw_layers(v, ui, (GrRectF){ body.x + body.w - side, top, side, h }, true);
        gr_canvas_rect(c, (GrRectF){ body.x + side, top, line, h }, GR_C_LINE, 0.0f);
        gr_canvas_rect(c, (GrRectF){ body.x + body.w - side - line, top, line, h }, GR_C_LINE, 0.0f);
        draw_stage(v, ui, (GrRectF){ body.x + side + line, top, body.w - side * 2.0f - line * 2.0f, h });
    } else if (body.w >= side + gr_px(ui, 320.0f)) {
        /* Two: the stage, and the layers and scenes sharing a column behind tabs */
        static const wchar_t* const kSide[] = { L"Layers", L"Scenes" };
        const float th = gr_px(ui, GR_TAB_H) + gr_px(ui, 6.0f);
        const GrRectF col = { body.x + body.w - side, top, side, h };
        gr_tabs(ui, p, KIND_SIDETAB, (GrRectF){ col.x + gr_px(ui, 8.0f), top + gr_px(ui, 4.0f), col.w - gr_px(ui, 16.0f), gr_px(ui, GR_TAB_H) }, kSide, 2, v->side_tab);
        if (v->side_tab == 1) draw_scenes(v, ui, (GrRectF){ col.x, top + th, col.w, h - th }, false);
        else draw_layers(v, ui, (GrRectF){ col.x, top + th, col.w, h - th }, false);
        gr_canvas_rect(c, (GrRectF){ col.x - line, top, line, h }, GR_C_LINE, 0.0f);
        draw_stage(v, ui, (GrRectF){ body.x, top, body.w - side - line, h });
    } else {
        /* Narrow: each part takes the whole panel behind tabs */
        static const wchar_t* const kTabs[] = { L"Stage", L"Layers", L"Scenes" };
        const float th = gr_px(ui, GR_TAB_H) + gr_px(ui, 6.0f);
        gr_tabs(ui, p, KIND_TAB, (GrRectF){ body.x + gr_px(ui, 8.0f), top + gr_px(ui, 4.0f), body.w - gr_px(ui, 16.0f), gr_px(ui, GR_TAB_H) }, kTabs, 3, v->tab);
        GrRectF rest = { body.x, top + th, body.w, h - th };
        if (v->tab && P_()->error[0]) {     /* why something could not be done: the stage has its own line for it */
            const float eh = gr_px(ui, 22.0f);
            GrFont* f = font(ui, 400, 11.0f);
            rest.h -= eh;
            gr_text(c, f, rest.x + gr_px(ui, GR_PAD), roundf(rest.y + rest.h + (eh + gr_font_cap(f)) * 0.5f), P_()->error, GR_C_WARN, rest.w - gr_px(ui, GR_PAD) * 2.0f);
        }
        if (v->tab) { v->r_stage = (GrRectF){ 0, 0, 0, 0 }; gr_pictures_hide(GR_VIEW_COMPOSER); }
        if (v->tab == 1) draw_layers(v, ui, rest, false);
        else if (v->tab == 2) draw_scenes(v, ui, rest, false);
        else draw_stage(v, ui, rest);
    }
    gr_popup_draw(&v->pop, ui, p, body);
}

/* ---- The popups ------------------------------------------------------------------------------------------ */

static void add_res_items(GrPopup* m, GrResKind kind, const wchar_t* head, GrIconId icon) {
    GrResInfo list[64];
    const int n = gr_res_list(kind, list, 64, false);
    if (n <= 0) return;
    gr_popup_heading(m, head);
    for (int i = 0; i < n; ++i) {
        GrPopItem* it = gr_popup_add(m, list[i].name, CMD_RES + (int)list[i].id, true);
        if (!it) return;
        it->icon = icon;
        wcsncpy(it->detail, list[i].detail, 47);
        swprintf(it->tip, 200, L"%ls\n%ls \x00B7 added as a layer on top; the same source is used again wherever it is added", list[i].name, list[i].detail);
    }
}

static void open_add(Comp* v, GrRectF anchor) {
    GrProduction* P = P_();
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_ADD);
    add_res_items(m, GR_RES_DISPLAY, L"SCREENS", GR_ICON_MONITOR);
    add_res_items(m, GR_RES_WINDOW, L"WINDOWS", GR_ICON_WINDOW);
    add_res_items(m, GR_RES_CAMERA, L"CAMERAS", GR_ICON_CAMERA);
    add_res_items(m, GR_RES_AUDIO_IN, L"MICROPHONES AND LINE INPUTS", GR_ICON_MIC);
    add_res_items(m, GR_RES_ASIO_BUS, L"BUSES", GR_ICON_BUS);
    add_res_items(m, GR_RES_AUDIO_LOOPBACK, L"WHAT A SPEAKER PLAYS", GR_ICON_LOOPBACK);
    add_res_items(m, GR_RES_APP_LOOPBACK, L"WHAT AN APP PLAYS", GR_ICON_LOOPBACK);
    gr_popup_heading(m, L"FILES");
    const GrSelection s = gr_selection();
    if (s.kind == GR_SEL_FILE) {
        const wchar_t* nm = wcsrchr(s.path, L'\\');
        GrPopItem* it = gr_popup_add(m, nm ? nm + 1 : s.path, CMD_FILE_SEL, true);
        if (it) { it->icon = GR_ICON_FILE; wcscpy(it->detail, L"selected"); swprintf(it->tip, 200, L"The file selected in the Media Browser\n%ls", s.path); }
    }
    GrPopItem* br = gr_popup_add(m, L"Browse for a file\x2026", CMD_BROWSE, true);
    if (br) { br->icon = GR_ICON_FOLDER; wcscpy(br->tip, L"Browse for a file\nA video, a picture or a sound from anywhere"); }
    gr_popup_heading(m, L"GREEDY'S GRAPHICS");
    for (int k = 0; k < GR_TITLE_KINDS; ++k) {
        GrPopItem* it = gr_popup_add(m, gr_title_labels[k], CMD_TITLE + k, true);
        if (it) swprintf(it->tip, 200, L"%ls\nA new graphic with texts to start from; its texts are fields tasks can fill live", gr_title_labels[k]);
    }
    GrPopItem* mt = gr_popup_add(m, L"Colour matte", CMD_MATTE, true);
    if (mt) wcscpy(mt->tip, L"Colour matte\nA flat colour: a background, a box behind text");
    if (P->scenes.count > 1) {
        gr_popup_heading(m, L"OTHER SCENES");
        for (size_t i = 0; i < P->scenes.count; ++i) {
            if (P->scenes.items[i].id == v->scene || !gr_scene_listed(&P->scenes.items[i])) continue;
            GrPopItem* it = gr_popup_add(m, P->scenes.items[i].name, CMD_NEST + (int)i, true);
            if (it) { swprintf(it->tip, 200, L"%ls inside this scene\nHalf size, centred; it shows whatever that scene shows, live", P->scenes.items[i].name); }
        }
    }
}

static void open_layout(Comp* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_LAYOUT);
    gr_popup_heading(m, L"ARRANGE THE PICTURES");
    for (int k = 0; k < GR_LAYOUT_KINDS; ++k) {
        GrPopItem* it = gr_popup_add(m, gr_layout_names[k], CMD_LAYOUT + k, true);
        if (it) wcsncpy(it->tip, gr_layout_tips[k], 199);
    }
    gr_popup_heading(m, L"HOW");
    GrPopItem* it = gr_popup_add(m, L"Keep each picture's shape", CMD_FIT, true);
    if (it) { it->checked = !v->fill; wcscpy(it->tip, L"Fitted\nEach picture whole inside its cell, bars where the shapes differ"); }
    it = gr_popup_add(m, L"Fill the cells", CMD_FILL, true);
    if (it) { it->checked = v->fill; wcscpy(it->tip, L"Filled\nEach picture fills its cell, cut evenly where it overflows (as a multiview)"); }
    it = gr_popup_add(m, L"Inside title-safe margins", CMD_MARGIN, true);
    if (it) { it->checked = v->margin; wcscpy(it->tip, L"Margins\nKeeps the cells 5% in from the edges, with gaps between them"); }
}

static void open_guides(Comp* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_GUIDES);
    GrPopItem* it = gr_popup_add(m, L"Show guides", CMD_SHOW_GUIDES, true);
    if (it) it->checked = v->show_guides;
    it = gr_popup_add(m, L"Snap to edges and guides", CMD_SNAP, true);
    if (it) { it->checked = v->snap; wcscpy(it->tip, L"Snap\nMoving layers stick to the canvas' edges and centre, guides and other layers (Alt while dragging: not this time)"); }
    gr_popup_heading(m, L"ADD");
    it = gr_popup_add(m, L"Centre lines", CMD_CENTRE_GUIDES, true);
    if (it) wcscpy(it->tip, L"Centre lines\nA vertical and a horizontal guide through the middle");
    it = gr_popup_add(m, L"Rule of thirds", CMD_THIRDS_GUIDES, true);
    if (it) wcscpy(it->tip, L"Rule of thirds\nTwo vertical and two horizontal guides at a third and two thirds");
    const GrScene* sc = scene_of(v);
    gr_popup_add(m, L"Clear guides", CMD_CLEAR_GUIDES, sc && sc->guides.count > 0);
}

static void open_more(Comp* v, GrRectF anchor) {
    const GrBank* b = bank();
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_MORE);
    GrBarGroup* g = v->bar_groups;
    if (g[1].r.w <= 0) {
        gr_popup_heading(m, L"TRANSITION");
        for (int i = 0; i < 5; ++i) { GrPopItem* it = gr_popup_add(m, kTrans[i], CMD_TRANS + i, true); if (it) { it->checked = b && (int)b->trans == i; wcsncpy(it->tip, kTransTip[i], 199); } }
    }
    if (g[3].r.w <= 0) { GrPopItem* it = gr_popup_add(m, L"Key points of the transition", CMD_SHAPE, b && b->trans != GR_TRANS_CUT); if (it) it->checked = v->shape_open; }
    if (g[2].r.w <= 0) {
        gr_popup_heading(m, L"DURATION");
        static const int kMs[] = { 250, 500, 1000, 1500, 2000, 3000 };
        for (size_t i = 0; i < GR_COUNT(kMs); ++i) {
            wchar_t n[16]; swprintf(n, 16, L"%d ms", kMs[i]);
            GrPopItem* it = gr_popup_add(m, n, CMD_DUR + kMs[i] / 50, true);
            if (it) it->checked = b && fabsf(b->trans_ms - (float)kMs[i]) < 1.0f;
        }
    }
    gr_popup_add(m, L"See what is live in the Preview", CMD_OUT, true);
}

/* A scene live in the Preview window (in Preparation, its draft) */
static void show_scene(GrObjId id) {
    GrProduction* P = P_();
    const GrScene* sc = gr_scene_get(P, id), *of = sc && sc->draft_of ? gr_scene_get(P, sc->draft_of) : NULL;
    if (!sc) return;
    GrPreviewSource s;
    memset(&s, 0, sizeof s);
    s.kind = GR_PREVIEW_SCENE;
    s.ext = id;
    wcsncpy(s.name, of ? of->name : sc->name, 127);
    wcscpy(s.detail, of ? L"preparation" : L"scene");
    gr_preview_show(&s);
}

/* The Preview window showing the scene edited: it follows the mode */
static void follow_mode(Comp* v) {
    GrPreviewSource s;
    gr_preview_get(&s);
    if (s.kind != GR_PREVIEW_SCENE || !s.ext) return;
    const GrScene* x = gr_scene_get(P_(), (GrObjId)s.ext);
    if (x && x->id != v->scene && x->draft_of != v->scene) return;
    const GrObjId id = edited_id(v);
    if (id && id != (GrObjId)s.ext) show_scene(id);
}

static void show_program(void) {
    GrBank* b = bank();
    GrPreviewSource s;
    memset(&s, 0, sizeof s);
    s.kind = GR_PREVIEW_SCENE;
    s.ext = 0;                                  /* the bank's program, as on air */
    swprintf(s.name, 128, L"Live");
    (void)b;
    swprintf(s.detail, 128, L"what is live now");
    gr_preview_show(&s);
}

static void add_guide(GrScene* sc, bool vertical, float at) {
    for (size_t i = 0; i < sc->guides.count; ++i) if (sc->guides.items[i].vertical == vertical && fabsf(sc->guides.items[i].at - at) < 0.5f) return;
    GrGuide g = { vertical, roundf(at) };
    gr_vec_push(&sc->guides, g);
}

/* One step up or down among the layers beside it (in the same group) */
static void step_layer(Comp* v, GrScene* sc, bool up) {
    size_t i;
    const GrLayer* l = gr_layer_get(sc, v->layer, &i);
    if (!l) return;
    const GrObjId parent = l->parent;
    if (up) { for (size_t j = i + 1; j < sc->layers.count; ++j) if (sc->layers.items[j].parent == parent) { gr_arrange_drop(P_(), sc, v->layer, sc->layers.items[j].id, GR_DROP_ABOVE); return; } }
    else for (size_t j = i; j-- > 0;) if (sc->layers.items[j].parent == parent) { gr_arrange_drop(P_(), sc, v->layer, sc->layers.items[j].id, GR_DROP_BELOW); return; }
}

static void remove_selected(Comp* v, GrScene* sc) {
    GrObjId ids[SEL_MAX];
    const int n = v->nsel;
    memcpy(ids, v->sel, sizeof(GrObjId) * (size_t)n);
    for (int i = 0; i < n; ++i) if (gr_layer_get(sc, ids[i], NULL)) gr_layer_remove(P_(), sc, ids[i]);
    select_layer(v, 0);
    gr_select_clear();
}

/* Ctrl+G: the selection into a new group; Ctrl+Shift+G (or the button with one group selected): the group taken apart */
static void group_selected(Comp* v, GrScene* sc, bool apart) {
    GrProduction* P = P_();
    const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    if (!l) { swprintf(P->error, 160, L"Select the layers to group first"); return; }
    if (apart) {
        if (l->kind != GR_LK_GROUP) { swprintf(P->error, 160, L"Only a group can be taken apart"); return; }
        gr_layer_ungroup(P, sc, l->id);
        select_layer(v, 0);
        return;
    }
    const GrLayer* g = gr_layer_group(P, sc, v->sel, (size_t)v->nsel);
    if (g) select_layer(v, g->id);
    else swprintf(P->error, 160, L"These layers can't be grouped (they must be beside each other in the same group)");
}

static void open_align_to(Comp* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_ALIGN);
    gr_popup_heading(m, L"ALIGN AGAINST");
    static const wchar_t* const kTip[GR_ALIGN_TOS] = {
        L"Selection\nThe box around all the selected layers; one alone goes against its group, or the canvas",
        L"Container\nEach layer's group; the canvas for layers in no group",
        L"Canvas\nThe whole picture",
        L"Key layer\nThe layer clicked last, which stays where it is",
    };
    for (int k = 0; k < GR_ALIGN_TOS; ++k) {
        GrPopItem* it = gr_popup_add(m, gr_align_to_labels[k], CMD_ALIGN_TO + k, true);
        if (it) { it->checked = v->align_to == k; wcsncpy(it->tip, kTip[k], 199); }
    }
}

/* ---- Processing ---- */

static GrLayer* proc_layer(Comp* v) {
    GrScene* sc = scene_of(v);
    GrLayer* l = sc ? gr_layer_get(sc, v->proc_layer, NULL) : NULL;
    return l && v->proc_at < gr_proc_count(l) ? l : NULL;
}

/* ---- Scenes and layers: copied, pasted, named, deleted ---- */

static void pick_scene(Comp* v, GrObjId id) {
    v->scene = id;
    select_layer(v, 0);
    v->on_scenes = true;
    gr_select_object(GR_OBJ_SCENE, id, 0);
    gr_panel_damage_all(&v->panel);
}

/* The listed scene beside another, in the list's order (0: none) */
static GrObjId scene_beside(GrObjId id, bool up) {
    const GrProduction* P = P_();
    GrObjId last = 0;
    bool seen = false;
    for (size_t i = 0; i < P->scenes.count; ++i) {
        const GrScene* sc = &P->scenes.items[i];
        if (!gr_scene_listed(sc)) continue;
        if (sc->id == id) { if (up) return last; seen = true; }
        else if (seen) return sc->id;
        last = sc->id;
    }
    return 0;
}

static void new_scene(Comp* v) {
    GrProduction* P = P_();
    const GrScene* from = live_scene(v);
    wchar_t name[64];
    for (int n = 1;; ++n) { swprintf(name, 64, L"Scene %d", n); if (!gr_scene_find(P, name)) break; }
    GrScene* ns = gr_scene_add(P, name, from ? from->w : 1920, from ? from->h : 1080, from ? from->fps : (GrRate){ 60, 1 });
    if (ns) pick_scene(v, ns->id);
}

static void copy_scene(Comp* v, GrObjId id) {
    const GrScene* d = gr_scene_dup(P_(), id);
    if (d) pick_scene(v, d->id);
}

static void delete_scene(Comp* v) {
    GrProduction* P = P_();
    const GrScene* sc = live_scene(v);
    if (!sc) return;
    const GrObjId id = sc->id, up = scene_beside(id, true), down = scene_beside(id, false), draft = gr_scene_draft(P, id, false) ? gr_scene_draft(P, id, false)->id : 0;
    if (!up && !down) { swprintf(P->error, 160, L"The only scene there is stays: make another one first"); return; }
    if (gr_scene_on_air(P, id)) { swprintf(P->error, 160, L"\x201C%.60ls\x201D is live: put another scene on air first, then delete it", sc->name); return; }
    GrAnimator* an = gr_studio_animator();
    if (an->on && (an->scene == id || an->scene == draft)) gr_animate_stop(an, P);
    if (v->clip_scene == id) v->clip_scene = 0;
    gr_scene_remove(P, id);
    pick_scene(v, down ? down : up);
}

static void shift_scene(Comp* v, bool up) {
    const GrScene* sc = live_scene(v);
    if (!sc) return;
    const GrObjId other = scene_beside(sc->id, up);
    if (!other) return;
    /* down: before the one after that one */
    gr_scene_place(P_(), sc->id, up ? other : scene_beside(other, false));
    v->on_scenes = true;
    gr_panel_damage_all(&v->panel);
}

static void rename_it(Comp* v) {
    const GrScene* sc = scene_of(v);
    if (!sc) return;
    if (v->on_scenes || !v->layer) gr_rename_start(&v->ren, &v->panel, HIT_RENAME, GR_OBJ_SCENE, v->scene, 0);
    else {
        if (v->tab == 0) v->tab = 1;        /* where its name is, when the panel is narrow */
        v->side_tab = 0;
        gr_rename_start(&v->ren, &v->panel, HIT_RENAME, GR_OBJ_LAYER, v->layer, sc->id);
    }
}

static bool copy_layers(Comp* v) {
    GrScene* sc = scene_of(v);
    if (!sc || !v->nsel || !gr_layers_copy(sc, v->sel, (size_t)v->nsel, &v->clip)) return false;
    v->clip_scene = 0;
    return true;
}

static void paste_layers(Comp* v, const GrLayerClip* clip) {
    GrScene* sc = scene_of(v);
    if (!sc) return;
    const size_t n = gr_layers_paste(P_(), sc, clip, v->layer, v->sel, SEL_MAX);
    if (!n) return;                         /* the production says why */
    v->nsel = (int)GR_MIN(n, (size_t)SEL_MAX);
    v->layer = v->sel[v->nsel - 1];
    v->on_scenes = false;
    sel_tell(v);
}

static void paste(Comp* v) {
    if (v->clip_scene) { if (gr_scene_get(P_(), v->clip_scene)) copy_scene(v, v->clip_scene); else v->clip_scene = 0; }
    else if (v->clip.layers.count) paste_layers(v, &v->clip);
    else swprintf(P_()->error, 160, L"Nothing has been copied yet");
}
static bool can_paste(const Comp* v) { return v->clip_scene || v->clip.layers.count; }

static void duplicate_layers(Comp* v) {
    GrScene* sc = scene_of(v);
    GrLayerClip clip = { 0 };
    if (sc && v->nsel && gr_layers_copy(sc, v->sel, (size_t)v->nsel, &clip)) paste_layers(v, &clip);
    gr_layerclip_free(&clip);
}

static void select_all(Comp* v) {
    GrScene* sc = scene_of(v);
    if (!sc) return;
    v->nsel = 0;
    for (size_t i = sc->layers.count; i-- > 0 && v->nsel < SEL_MAX;) if (!sc->layers.items[i].parent) v->sel[v->nsel++] = sc->layers.items[i].id;
    v->layer = v->nsel ? v->sel[0] : 0;
    v->on_scenes = false;
    sel_tell(v);
}

/* ---- Their menus ---- */

static GrPopItem* item(GrPopup* m, const wchar_t* label, int cmd, bool enabled, GrIconId icon, const wchar_t* keys, const wchar_t* tip) {
    GrPopItem* it = gr_popup_add(m, label, cmd, enabled);
    if (!it) return NULL;
    it->icon = icon;
    if (keys) wcsncpy(it->detail, keys, 47);
    if (tip) wcsncpy(it->tip, tip, 199);
    return it;
}

static void open_scene_menu(Comp* v, GrRectF anchor) {
    const GrScene* sc = live_scene(v);
    if (!sc) return;
    const bool air = gr_scene_on_air(P_(), sc->id), up = scene_beside(sc->id, true) != 0, down = scene_beside(sc->id, false) != 0;
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_SCENE);
    item(m, L"Go live", CMD_S_GO, !(bank() && bank()->program == sc->id && !bank()->running), GR_ICON_COUNT, NULL, L"Go live\nPuts this scene on air, with the transition chosen above");
    item(m, L"See it in the Preview", CMD_S_SEE, true, GR_ICON_EYE, NULL, L"See it in the Preview\nIn the Preview window, without putting it on air");
    gr_popup_heading(m, L"SCENE");
    item(m, L"Rename", CMD_S_RENAME, true, GR_ICON_PENCIL, L"F2", L"Rename\nThe tasks that name it follow");
    item(m, L"Duplicate", CMD_S_COPY, true, GR_ICON_DUPLICATE, L"Ctrl+D", L"Duplicate\nA new scene with all that this one has, to prepare one starting from another");
    item(m, L"Copy", CMD_S_CLIP, true, GR_ICON_COUNT, L"Ctrl+C", NULL);
    item(m, v->clip_scene ? L"Paste the scene" : L"Paste into it", CMD_S_PASTE, can_paste(v), GR_ICON_COUNT, L"Ctrl+V", v->clip_scene ? L"Paste\nA copy of the scene copied" : L"Paste\nThe layers copied, into this scene");
    item(m, L"Up", CMD_S_UP, up, GR_ICON_ARROW_UP, NULL, NULL);
    item(m, L"Down", CMD_S_DOWN, down, GR_ICON_ARROW_DOWN, NULL, NULL);
    item(m, L"New scene", CMD_S_NEW, true, GR_ICON_PLUS, NULL, NULL);
    item(m, L"Delete", CMD_S_GONE, !air && (up || down), GR_ICON_TRASH, L"Del",
         air ? L"Delete\nIt is live: put another scene on air first" : up || down ? L"Delete\nThe whole scene; Ctrl+Z brings it back" : L"Delete\nThe only scene there is stays");
}

/* The right button where there is nothing: in the list of scenes, or in a scene */
static void open_empty_menu(Comp* v, GrRectF anchor, bool scenes) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_EMPTY);
    if (scenes) {
        item(m, L"New scene", CMD_S_NEW, true, GR_ICON_PLUS, NULL, NULL);
        item(m, L"Paste", CMD_S_PASTE, v->clip_scene != 0, GR_ICON_COUNT, L"Ctrl+V", L"Paste\nA copy of the scene copied");
        return;
    }
    const GrScene* sc = scene_of(v);
    item(m, L"Add to scene\x2026", CMD_L_ADD, sc != NULL, GR_ICON_PLUS, NULL, NULL);
    item(m, L"Paste", CMD_L_PASTE, sc && can_paste(v), GR_ICON_COUNT, L"Ctrl+V", NULL);
    item(m, L"Select all", CMD_L_ALL, sc && sc->layers.count, GR_ICON_COUNT, L"Ctrl+A", NULL);
}

static void open_guide_menu(Comp* v, GrRectF anchor, int guide) {
    v->guide_at = guide;
    gr_popup_open(&v->pop, KIND_POP, anchor, POP_GUIDE);
    item(&v->pop, L"Remove this guide", CMD_G_GONE, true, GR_ICON_TRASH, NULL, NULL);
    gr_popup_add(&v->pop, L"Clear guides", CMD_CLEAR_GUIDES, true);
}

static void open_layer_menu(Comp* v, GrRectF anchor) {
    GrScene* sc = scene_of(v);
    const GrLayer* l = sc ? gr_layer_get(sc, v->layer, NULL) : NULL;
    if (!l) { swprintf(P_()->error, 160, L"Select a layer first"); return; }
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_LAYER);
    item(m, L"Processors\x2026", CMD_L_PROCS, true, GR_ICON_FX, NULL, L"Processors\nColour, curves, blur, keys, glow and the rest: tick the ones this layer goes through, and set them");
    gr_popup_heading(m, v->nsel > 1 ? L"LAYERS" : L"LAYER");
    item(m, L"Rename", CMD_L_RENAME, v->nsel == 1, GR_ICON_PENCIL, L"F2", L"Rename\nThe tasks that name it follow");
    item(m, L"Duplicate", CMD_L_COPY, true, GR_ICON_DUPLICATE, L"Ctrl+D", NULL);
    item(m, L"Cut", CMD_L_CUT, true, GR_ICON_COUNT, L"Ctrl+X", NULL);
    item(m, L"Copy", CMD_L_CLIP, true, GR_ICON_COUNT, L"Ctrl+C", L"Copy\nTo paste in this scene or in another");
    item(m, L"Paste", CMD_L_PASTE, can_paste(v), GR_ICON_COUNT, L"Ctrl+V", NULL);
    item(m, l->visible ? L"Hide" : L"Show", CMD_L_VISIBLE, true, l->visible ? GR_ICON_EYE_OFF : GR_ICON_EYE, NULL, NULL);
    item(m, l->locked ? L"Unlock" : L"Lock", CMD_L_LOCK, true, l->locked ? GR_ICON_UNLOCK : GR_ICON_LOCK, NULL, NULL);
    item(m, L"Up", CMD_L_UP, v->nsel == 1, GR_ICON_ARROW_UP, NULL, L"Up\nOne step nearer the top (drawn over more)");
    item(m, L"Down", CMD_L_DOWN, v->nsel == 1, GR_ICON_ARROW_DOWN, NULL, NULL);
    if (v->nsel == 1 && l->kind == GR_LK_GROUP) item(m, L"Take the group apart", CMD_L_APART, true, GR_ICON_GROUP, L"Ctrl+Shift+G", NULL);
    else item(m, L"Group", CMD_L_GROUP, true, GR_ICON_GROUP, L"Ctrl+G", NULL);
    item(m, L"Delete", CMD_L_GONE, true, GR_ICON_TRASH, L"Del", L"Delete\nOut of this scene; what it shows stays for other scenes. Ctrl+Z brings it back");
}

static void open_proc_menu(Comp* v, GrRectF anchor) {
    const GrLayer* l = proc_layer(v);
    if (!l) return;
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_PROC);
    gr_popup_heading(m, gr_proc_info(l->proc[v->proc_at].kind)->label);
    gr_popup_add(m, L"Settings", CMD_P_OPEN, true);
    gr_popup_add(m, l->proc[v->proc_at].on ? L"Turn off" : L"Turn on", CMD_P_ON, true);
    gr_popup_add(m, L"Up, before the one above", CMD_P_UP, v->proc_at > 0);
    gr_popup_add(m, L"Down, after the one below", CMD_P_DOWN, v->proc_at < gr_proc_count(l) - 1);
    gr_popup_add(m, L"Reset", CMD_P_RESET, true);
    gr_popup_add(m, L"Remove", CMD_P_GONE, true);
}

static void proc_on(Comp* v) {
    GrLayer* l = proc_layer(v);
    if (!l) return;
    char prop[24];
    snprintf(prop, sizeof prop, "proc%d.on", v->proc_at + 1);
    const bool on = !l->proc[v->proc_at].on;
    gr_prop_set_num(P_(), GR_OBJ_LAYER, l, gr_prop_find(GR_OBJ_LAYER, prop), on);
    const GrObjId keep = v->layer;
    v->layer = v->proc_layer;
    record_layer(v, GR_ACT_SET, prop, on ? L"1" : L"0");
    v->layer = keep;
}

static void proc_shift(Comp* v, int to) {
    GrLayer* l = proc_layer(v);
    if (!l || to < 0 || to >= gr_proc_count(l) || to == v->proc_at) return;
    gr_proc_move(P_(), l, v->proc_at, to);
    gr_proc_panel_moved(v->proc_layer, v->proc_at, to);
}

static void proc_gone(Comp* v) {
    GrLayer* l = proc_layer(v);
    if (!l) return;
    gr_proc_remove(P_(), l, v->proc_at);
    gr_proc_panel_moved(v->proc_layer, v->proc_at, -1);
}

/* The layer's and the effects' menus; true: it was one of theirs */
static bool run_layer_cmd(Comp* v, int cmd) {
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    GrLayer* l = sc ? gr_layer_get(sc, v->layer, NULL) : NULL;
    switch (cmd) {
        case CMD_L_PROCS: if (l) gr_proc_panel_show(sc->id, v->layer, -1); else swprintf(P->error, 160, L"Select a layer first"); return true;
        case CMD_L_VISIBLE: case CMD_L_LOCK:
            if (l) {
                const bool vis = cmd == CMD_L_VISIBLE;
                gr_prop_set_num(P, GR_OBJ_LAYER, l, gr_prop_find(GR_OBJ_LAYER, vis ? "visible" : "locked"), vis ? !l->visible : !l->locked);
                if (vis) record_layer(v, l->visible ? GR_ACT_SHOW : GR_ACT_HIDE, "", L"");
            }
            return true;
        case CMD_L_COPY: duplicate_layers(v); return true;
        case CMD_L_RENAME: v->on_scenes = false; rename_it(v); return true;
        case CMD_L_CLIP: copy_layers(v); return true;
        case CMD_L_CUT: if (copy_layers(v)) remove_selected(v, sc); return true;
        case CMD_L_PASTE: case CMD_S_PASTE: paste(v); return true;
        case CMD_L_GROUP: case CMD_L_APART: if (sc) group_selected(v, sc, cmd == CMD_L_APART); return true;
        case CMD_L_UP: case CMD_L_DOWN: if (sc) step_layer(v, sc, cmd == CMD_L_UP); return true;
        case CMD_L_ALL: select_all(v); return true;
        case CMD_L_ADD: open_add(v, v->pop.anchor); return true;
        case CMD_S_GO: go_live(v, v->scene); return true;
        case CMD_S_SEE: show_scene(edited_id(v)); return true;
        case CMD_S_RENAME: v->on_scenes = true; rename_it(v); return true;
        case CMD_S_COPY: copy_scene(v, v->scene); return true;
        case CMD_S_CLIP: v->clip_scene = v->scene; return true;
        case CMD_S_UP: case CMD_S_DOWN: shift_scene(v, cmd == CMD_S_UP); return true;
        case CMD_S_NEW: new_scene(v); return true;
        case CMD_S_GONE: delete_scene(v); return true;
        case CMD_G_GONE:
            if (sc && v->guide_at < (int)sc->guides.count) { gr_vec_remove(&sc->guides, (size_t)v->guide_at); gr_prod_touch(P, GR_OBJ_SCENE, sc->id); }
            return true;
        case CMD_L_GONE: if (sc) remove_selected(v, sc); return true;
        case CMD_P_OPEN: if (sc && proc_layer(v)) gr_proc_panel_show(sc->id, v->proc_layer, v->proc_at); return true;
        case CMD_P_ON: proc_on(v); return true;
        case CMD_P_UP: proc_shift(v, v->proc_at - 1); return true;
        case CMD_P_DOWN: proc_shift(v, v->proc_at + 1); return true;
        case CMD_P_RESET: { GrLayer* pl = proc_layer(v); if (pl) gr_proc_reset(P, pl, v->proc_at); return true; }
        case CMD_P_GONE: proc_gone(v); return true;
        default: return false;
    }
}

static void run_cmd(Comp* v, int cmd) {
    P_()->error[0] = 0;
    if (run_layer_cmd(v, cmd)) { gr_panel_damage_all(&v->panel); return; }
    GrProduction* P = P_();
    GrBank* b = bank();
    GrScene* sc = scene_of(v);
    P->error[0] = 0;
    if (cmd >= CMD_RES && cmd < CMD_FILE_SEL && sc) { const GrObjId s = gr_compose_source(P, (GrResId)(cmd - CMD_RES), NULL); added(v, s ? gr_compose_add(P, sc->id, s) : 0); return; }
    if (cmd == CMD_FILE_SEL && sc) { const GrSelection s = gr_selection(); if (s.kind == GR_SEL_FILE) { const GrObjId id = gr_compose_source(P, 0, s.path); added(v, id ? gr_compose_add(P, sc->id, id) : 0); } return; }
    if (cmd == CMD_BROWSE && sc) {
        wchar_t path[MAX_PATH];
        const GrObjId scene = sc->id;
        if (gr_pick_media_file(path, MAX_PATH)) { const GrObjId id = gr_compose_source(P, 0, path); added(v, id ? gr_compose_add(P, scene, id) : 0); }
        return;
    }
    if (cmd >= CMD_TITLE && cmd < CMD_TITLE + GR_TITLE_KINDS && sc) { added(v, gr_compose_add_made(P, sc->id, GR_SRC_TITLE, (GrTitleKind)(cmd - CMD_TITLE))); return; }
    if (cmd == CMD_MATTE && sc) { added(v, gr_compose_add_made(P, sc->id, GR_SRC_COLOR, 0)); return; }
    if (cmd >= CMD_NEST && cmd < CMD_LAYOUT && sc) {
        const size_t i = (size_t)(cmd - CMD_NEST);
        if (i < P->scenes.count) added(v, gr_compose_nest(P, sc->id, P->scenes.items[i].id, -1.0f, -1.0f));
        return;
    }
    if (cmd >= CMD_ALIGN_TO && cmd < CMD_ALIGN_TO + GR_ALIGN_TOS) { v->align_to = cmd - CMD_ALIGN_TO; gr_panel_damage_all(&v->panel); return; }
    if (cmd >= CMD_LAYOUT && cmd < CMD_LAYOUT + GR_LAYOUT_KINDS && sc) {
        const int n = gr_layout_apply(P, sc, (GrLayoutKind)(cmd - CMD_LAYOUT), v->margin ? 0.05f : 0.0f, v->margin ? 0.02f : 0.0f, v->fill);
        if (!n) swprintf(P->error, 160, L"No pictures to arrange: layouts move device, file and scene layers that are shown and not locked");
        gr_panel_damage_all(&v->panel);
        return;
    }
    switch (cmd) {
        case CMD_FIT: v->fill = false; break;
        case CMD_FILL: v->fill = true; break;
        case CMD_MARGIN: v->margin = !v->margin; break;
        case CMD_SHOW_GUIDES: v->show_guides = !v->show_guides; break;
        case CMD_SNAP: v->snap = !v->snap; break;
        case CMD_CENTRE_GUIDES: if (sc) { add_guide(sc, true, sc->w * 0.5f); add_guide(sc, false, sc->h * 0.5f); v->show_guides = true; gr_prod_touch(P, GR_OBJ_SCENE, sc->id); } break;
        case CMD_THIRDS_GUIDES:
            if (sc) {
                for (int k = 1; k <= 2; ++k) { add_guide(sc, true, sc->w * (float)k / 3.0f); add_guide(sc, false, sc->h * (float)k / 3.0f); }
                v->show_guides = true;
                gr_prod_touch(P, GR_OBJ_SCENE, sc->id);
            }
            break;
        case CMD_CLEAR_GUIDES: if (sc) { gr_vec_clear(&sc->guides); gr_prod_touch(P, GR_OBJ_SCENE, sc->id); } break;
        case CMD_CUT:
            if (b) {                            /* at once, whatever transition is chosen */
                const GrTransKind keep = b->trans;
                b->trans = GR_TRANS_CUT;
                go_live(v, live_scene(v) ? v->scene : 0);
                b = bank();
                if (b) b->trans = keep;
            }
            break;
        case CMD_AUTO: if (live_scene(v)) go_live(v, v->scene); break;
        case CMD_SHAPE: v->shape_open = !v->shape_open; break;
        case CMD_OUT: show_program(); break;
        default:
            if (cmd >= CMD_TRANS && cmd < CMD_TRANS + 5 && b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans"), cmd - CMD_TRANS);
            else if (cmd >= CMD_DUR && cmd < CMD_DUR + 200 && b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans_ms"), (cmd - CMD_DUR) * 50);
            break;
    }
    gr_panel_damage_all(&v->panel);
}

/* ---- Input ---------------------------------------------------------------------------------------------- */

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    GrBank* b = bank();
    GrScene* sc = scene_of(v);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run_cmd(v, cmd); gr_panel_damage_all(p); return; }
    P->error[0] = 0;
    if (gr_rename_press(&v->ren, p, id, x, clicks, shift)) return;
    sc = scene_of(v);                       /* a name given may have moved things */
    v->px = x; v->py = y;
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    /* What the keys are for from here on */
    if (kind == KIND_SCENE || id == HIT_SCENES || (id >= HIT_DUP_SCENE && id <= HIT_SCENE_DOWN)) v->on_scenes = true;
    else if (kind == KIND_LAYER || kind == KIND_HANDLE || kind == KIND_PROC || id == HIT_STAGE || id == HIT_LAYERS) v->on_scenes = false;
    if (id == HIT_LAYERS && !ctrl && !shift) { select_layer(v, 0); gr_select_object(GR_OBJ_SCENE, v->scene, 0); }
    if (id == HIT_SCENES || id == HIT_LAYERS) { gr_panel_damage_all(p); return; }
    if (kind == KIND_TAB) { v->tab = (int)idx; gr_panel_damage_all(p); return; }
    if (kind == KIND_SIDETAB) { v->side_tab = (int)idx; gr_panel_damage_all(p); return; }
    if (kind == KIND_SCENE && idx < P->scenes.count) {
        if (clicks == 2) {
            v->scene = P->scenes.items[idx].id;
            rename_it(v);
        } else {
            v->drag_scene = P->scenes.items[idx].id;     /* dragged far enough, it may be dropped on the stage as a nested scene */
        }
        gr_panel_damage_all(p);
        return;
    }
    if ((kind == KIND_EYE || kind == KIND_LOCK) && sc && idx < sc->layers.count) {
        GrLayer* l = &sc->layers.items[idx];
        const GrProp* pr = gr_prop_find(GR_OBJ_LAYER, kind == KIND_EYE ? "visible" : "locked");
        gr_prop_set_num(P, GR_OBJ_LAYER, l, pr, kind == KIND_EYE ? !l->visible : !l->locked);
        if (kind == KIND_EYE) { const GrObjId keep = v->layer; v->layer = l->id; record_layer(v, l->visible ? GR_ACT_SHOW : GR_ACT_HIDE, "", L""); v->layer = keep; }
        return;
    }
    if ((kind == KIND_PROC || kind == KIND_PROC_EYE || kind == KIND_PROC_BIN) && sc && (idx >> 4) < sc->layers.count) {
        v->proc_layer = sc->layers.items[idx >> 4].id;
        v->proc_at = v->proc_to = (int)(idx & 15);
        if (kind == KIND_PROC_EYE) proc_on(v);
        else if (kind == KIND_PROC_BIN) proc_gone(v);
        else if (!sel_has(v, v->proc_layer)) select_layer(v, v->proc_layer);
        if (kind != KIND_PROC) v->proc_layer = 0;
        return;
    }
    if (kind == KIND_LAYER && sc && idx < sc->layers.count) {
        const GrObjId lid = sc->layers.items[idx].id;
        if (ctrl) { sel_toggle(v, lid); return; }
        if (clicks == 2 && !shift) { select_layer(v, lid); rename_it(v); return; }
        if (shift && v->layer) {
            /* a run of rows, from the key layer's to this one */
            int a = -1, b = -1;
            for (size_t r = 0; r < v->rows.count; ++r) {
                if (v->rows.items[r].proc >= 0) continue;
                const GrObjId rid = sc->layers.items[v->rows.items[r].index].id;
                if (rid == v->layer) a = (int)r;
                if (rid == lid) b = (int)r;
            }
            if (a >= 0 && b >= 0) {
                const GrObjId key = v->layer;
                v->nsel = 0;
                for (int r = GR_MIN(a, b); r <= GR_MAX(a, b) && v->nsel < SEL_MAX; ++r) if (v->rows.items[r].proc < 0) v->sel[v->nsel++] = sc->layers.items[v->rows.items[r].index].id;
                v->layer = key;
                sel_tell(v);
                return;
            }
        }
        if (!sel_has(v, lid)) select_layer(v, lid);
        else { v->layer = lid; sel_tell(v); }
        v->row_layer = lid;                     /* dragged far enough, it moves in the tree */
        v->drop_where = -1;
        return;
    }
    if (kind == KIND_FOLD && sc && idx < sc->layers.count) {
        const GrObjId gid = sc->layers.items[idx].id;
        bool was = false;
        for (int i = 0; i < v->nclosed; ++i) if (v->closed[i] == gid) { v->closed[i] = v->closed[--v->nclosed]; was = true; break; }
        if (!was && v->nclosed < (int)GR_COUNT(v->closed)) v->closed[v->nclosed++] = gid;
        gr_panel_damage_all(p);
        return;
    }
    if (kind == KIND_MODE) {
        const bool prep = idx == 1;
        if (prep != v->prep) { v->prep = prep; select_layer(v, 0); follow_mode(v); }
        gr_panel_damage_all(p);
        return;
    }
    if (kind == KIND_TOOL && idx < TOOLS) { v->tool = (int)idx; gr_panel_damage_all(p); return; }
    if (kind == KIND_ALIGN && sc && idx < GR_ALIGNS) {
        const int moved = gr_arrange_align(P, sc, v->sel, (size_t)v->nsel, (GrAlign)idx, (GrAlignTo)v->align_to, v->layer);
        if (!moved && v->nsel) {
            const GrLayer* l = gr_layer_get(sc, v->sel[0], NULL);
            const bool spread = idx >= GR_DISTRIBUTE_H, within = v->align_to == GR_TO_SELECTION || v->align_to == GR_TO_KEY;
            if (spread && v->nsel < 2) swprintf(P->error, 160, L"Spreading takes several layers: select them first (Ctrl+click)");
            else if (spread && within && v->nsel < 3) swprintf(P->error, 160, L"Spreading against the selection takes three layers or more");
            else if (v->nsel == 1 && l && l->locked) swprintf(P->error, 160, L"This layer is locked: unlock it to move it");
            else if (v->nsel == 1) swprintf(P->error, 160, L"It is there already");
        }
        if (!v->nsel) swprintf(P->error, 160, L"Select layers to align first");
        gr_panel_damage_all(p);
        return;
    }
    if (kind == KIND_PRESET && b) { v->shape_pt = -1; gr_bank_shape_set(P, b, (GrShape)idx); return; }
    if (kind == KIND_TRANS && b) { const GrProp* pr = gr_prop_find(GR_OBJ_BANK, "trans"); gr_prop_set_num(P, GR_OBJ_BANK, b, pr, idx); return; }
    if (kind == KIND_HANDLE && sc) {
        const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
        if (l) { v->drag = DRAG_SIZE; v->handle = (int)idx; v->start = *l; v->start_x[0] = l->x; v->start_y[0] = l->y; }
        return;
    }
    if (kind == KIND_GUIDE && sc && idx < sc->guides.count) { v->drag = DRAG_GUIDE; v->guide = (int)idx; v->guide_new = false; return; }
    switch (id) {
        case HIT_RULER_TOP: case HIT_RULER_LEFT:
            if (sc && v->k > 0.0f) {
                /* A new guide, under the mouse from the start */
                const bool vertical = id == HIT_RULER_LEFT;
                GrGuide g = { vertical, roundf(vertical ? to_cx(v, x) : to_cy(v, y)) };
                if (gr_vec_push(&sc->guides, g)) { v->drag = DRAG_GUIDE; v->guide = (int)sc->guides.count - 1; v->guide_new = true; v->show_guides = true; }
                gr_panel_damage_all(p);
            }
            return;
        case HIT_STAGE: {
            const float cx = sc ? to_cx(v, x) : 0.0f, cy = sc ? to_cy(v, y) : 0.0f;
            /* A drawing tool: a box from here */
            if (sc && v->tool != TOOL_SELECT) {
                v->drag = DRAG_DRAW;
                v->draw_x = cx; v->draw_y = cy;
                v->draw_box = (GrRectF){ cx, cy, 0.0f, 0.0f };
                return;
            }
            if (!sc || !gr_rectf_has(v->r_stage, x, y)) { if (!ctrl) select_layer(v, 0); gr_select_object(GR_OBJ_SCENE, v->scene, 0); gr_panel_damage_all(p); return; }
            /* What is under the press: a group first (the outermost, or the one beside the layer selected, inside
               the same group); a double click reaches the layer itself */
            gr_scene_plan(P, sc->id, &v->plan);
            const GrObjId leaf = gr_arrange_pick(&v->plan, cx, cy, 3.0f * p->ui.scale / fmaxf(v->k, 1e-6f));
            GrObjId hit = 0;
            if (leaf) {
                if (clicks == 2) hit = leaf;
                else {
                    const GrLayer* key = gr_layer_get(sc, v->layer, NULL);
                    if (key && key->parent) hit = gr_arrange_below(sc, leaf, key->parent);
                    if (!hit) hit = gr_arrange_top(sc, leaf);
                }
            }
            if (ctrl) { if (hit) sel_toggle(v, hit); return; }
            if (!hit) {
                /* empty canvas: a box swept to select */
                select_layer(v, 0);
                gr_select_object(GR_OBJ_SCENE, v->scene, 0);
                v->drag = DRAG_MARQUEE;
                v->draw_x = cx; v->draw_y = cy;
                v->draw_box = (GrRectF){ cx, cy, 0.0f, 0.0f };
                return;
            }
            if (!sel_has(v, hit)) select_layer(v, hit);
            else { v->layer = hit; sel_tell(v); }
            const GrLayer* l = gr_layer_get(sc, hit, NULL);
            if (l && !l->locked) {
                v->drag = DRAG_MOVE;
                v->start = *l;
                for (int i = 0; i < v->nsel; ++i) { const GrLayer* m = gr_layer_get(sc, v->sel[i], NULL); v->start_x[i] = m ? m->x : 0.0f; v->start_y[i] = m ? m->y : 0.0f; }
            }
            return;
        }
        case HIT_SHAPE_PLOT:
            if (b) {
                int hit = -1;
                float best = 11.0f * p->ui.scale;
                best *= best;
                for (int k = 0; k < b->shape.n; ++k) {
                    const float dx = v->r_shape.x + v->r_shape.w * b->shape.x[k] - x, dy = v->r_shape.y + v->r_shape.h * (1.0f - b->shape.y[k]) - y;
                    if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; hit = k; }
                }
                if (hit >= 0 && clicks == 2) { gr_bank_point_remove(P, b, hit); v->shape_pt = -1; }
                else {
                    float kx, ky;
                    shape_xy(v, x, y, &kx, &ky);
                    v->shape_pt = hit >= 0 ? hit : gr_bank_point_add(P, b, kx, ky);
                    if (v->shape_pt >= 0) v->drag = DRAG_SHAPE;
                }
                gr_panel_damage_all(p);
            }
            return;
        case HIT_DUR: if (b) { v->drag = DRAG_DUR; v->dur_from = b->trans_ms; } return;
        case HIT_SCROLL_S: gr_scroll_press(&v->s_scenes, &p->ui, v->r_scenes, y); return;
        case HIT_SCROLL_L: gr_scroll_press(&v->s_layers, &p->ui, v->r_layers, y); return;
        default: return;
    }
}

/* Where something dropped on the list of layers would go: the row under the mouse, above or below it, or into
   a group from its middle; never beside itself or inside itself (moved) */
static void row_target(Comp* v, float y, GrObjId moved) {
    GrScene* sc = scene_of(v);
    const float rh = gr_px(&v->panel.ui, GR_ROW_H + 4.0f);
    const float at = (y - v->r_layers.y + v->s_layers.pos) / rh;
    v->drop_where = -1;
    v->drop_target = 0;
    if (!sc || at < 0.0f || !v->rows.count) return;
    const size_t r = GR_MIN((size_t)at, v->rows.count - 1);
    const float frac = at >= (float)v->rows.count ? 1.0f : at - floorf(at);
    const GrLayerRow* rw = &v->rows.items[r];
    if (rw->index >= sc->layers.count) return;
    const GrLayer* t = &sc->layers.items[rw->index];
    if (moved && (t->id == moved || gr_layer_in(sc, t->id, moved))) return;
    v->drop_target = t->id;
    if (rw->proc >= 0) v->drop_where = GR_DROP_BELOW;
    else if (rw->group && frac > 0.3f && frac < 0.7f) v->drop_where = GR_DROP_INTO;
    else v->drop_where = frac < 0.5f ? GR_DROP_ABOVE : GR_DROP_BELOW;
}

/* A layer just made, put where row_target said */
static void to_target(Comp* v, GrObjId layer) {
    GrScene* sc = scene_of(v);
    if (sc && layer && v->drop_where >= 0 && v->drop_target && v->drop_target != layer) gr_arrange_drop(P_(), sc, layer, v->drop_target, (GrDrop)v->drop_where);
    v->drop_where = -1;
    v->drop_target = 0;
}

/* A device or a file from a browser: onto the list of layers (where it is let go), or the stage (centred there) */
static bool drop(GrPanel* p, const GrDragItem* it, int phase, float x, float y) {
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    const int over = !sc || phase == GR_DROP_LEAVE ? 0 : gr_rectf_has(v->r_layers, x, y) ? 1 : v->r_stage.w > 0.0f && gr_rectf_has(v->r_view, x, y) ? 2 : 0;
    if (over == 1) row_target(v, y, 0);
    else { v->drop_where = -1; v->drop_target = 0; }
    if (over != v->dnd || over == 1) gr_panel_damage_all(p);
    v->dnd = over;
    if (it->kind == GR_DRAG_SCENE) { v->dnd = 0; return false; }       /* its own: dragged inside it */
    if (phase != GR_DROP_HERE || !over) return over != 0;
    v->dnd = 0;
    gr_panel_damage_all(p);
    const GrObjId src = gr_compose_source(P, it->kind == GR_DRAG_RES ? it->res : 0, it->kind == GR_DRAG_FILE ? it->path : NULL);
    const GrObjId lid = src ? gr_compose_add(P, scene_of(v)->id, src) : 0;
    if (!lid) { v->drop_where = -1; return true; }
    if (over == 1) to_target(v, lid);
    else {
        GrScene* s2 = scene_of(v);
        GrLayer* l = gr_layer_get(s2, lid, NULL);
        /* One that fills the canvas stays so; a smaller one goes where it was let go */
        if (l && (l->w < (float)s2->w - 0.5f || l->h < (float)s2->h - 0.5f)) set_rect(l, roundf(to_cx(v, x) - l->w * 0.5f), roundf(to_cy(v, y) - l->h * 0.5f), l->w, l->h);
    }
    added(v, lid);
    return true;
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    if (gr_rename_drag(&v->ren, p, id, x)) return;
    if (gr_id_kind(id) == KIND_SCENE && v->drag_scene && fabsf(y - v->py) + fabsf(x - v->px) > gr_px(&p->ui, 6.0f)) {
        if (v->drag != DRAG_SCENE) {        /* and to other panels: the Preview shows it */
            const GrScene* ds = gr_scene_get(P, v->drag_scene);
            GrDragItem it;
            memset(&it, 0, sizeof it);
            it.kind = GR_DRAG_SCENE;
            it.scene = v->drag_scene == v->scene ? edited_id(v) : v->drag_scene;
            wcsncpy(it.name, ds ? ds->name : L"", 127);
            gr_dnd_begin(p, &it);
        }
        v->drag = DRAG_SCENE;
        if (v->tab == 2 && y < v->r_scenes.y) v->tab = 0;       /* narrow: up out of the list, to the stage */
        gr_panel_damage_all(p);
    }
    if (gr_id_kind(id) == KIND_LAYER && v->row_layer && v->drag == DRAG_NONE && fabsf(y - v->py) + fabsf(x - v->px) > gr_px(&p->ui, 5.0f)) {
        v->drag = DRAG_ROW;
        /* what the layer shows, to other panels */
        GrScene* sc = scene_of(v);
        const GrLayer* l = sc ? gr_layer_get(sc, v->row_layer, NULL) : NULL;
        const GrSource* s = l ? gr_src_live(P, l->source) : NULL;
        GrDragItem it;
        memset(&it, 0, sizeof it);
        if (s && s->kind == GR_SRC_DEVICE && s->res) { it.kind = GR_DRAG_RES; it.res = s->res; }
        else if (s && s->kind == GR_SRC_FILE) { it.kind = GR_DRAG_FILE; wcsncpy(it.path, s->path, MAX_PATH - 1); }
        else if (s && s->kind == GR_SRC_SCENE) { it.kind = GR_DRAG_SCENE; it.scene = s->scene; }
        if (it.kind) { wcsncpy(it.name, l->name, 127); gr_dnd_begin(p, &it); }
    }
    if (gr_dnd_active(p)) {
        gr_dnd_move(p, x, y);
        if (!gr_dnd_active(p)) { v->drag = DRAG_NONE; v->drag_scene = v->row_layer = 0; gr_panel_damage_all(p); return; }      /* Escape */
        if (gr_dnd_elsewhere(p)) { v->drop_where = -1; v->drop_target = 0; gr_panel_damage_all(p); return; }
    }
    if (gr_id_kind(id) == KIND_PROC && v->proc_layer && v->drag == DRAG_NONE && fabsf(y - v->py) > gr_px(&p->ui, 6.0f)) v->drag = DRAG_PROC;
    switch (v->drag) {
        case DRAG_PROC: {                   /* an effect, to another place in its layer's cascade */
            const GrScene* sc = scene_of(v);
            const float at = (y - v->r_layers.y + v->s_layers.pos) / gr_px(&p->ui, GR_ROW_H + 4.0f);
            v->proc_to = v->proc_at;
            if (sc && at >= 0.0f && (size_t)at < v->rows.count) {
                const GrLayerRow* rw = &v->rows.items[(size_t)at];
                if (rw->index < sc->layers.count && sc->layers.items[rw->index].id == v->proc_layer && rw->proc >= 0) v->proc_to = rw->proc;
            }
            gr_panel_damage_all(p);
            return;
        }
        case DRAG_DRAW: case DRAG_MARQUEE: {
            const bool even = v->drag == DRAG_DRAW && GetKeyState(VK_SHIFT) < 0, centred = v->drag == DRAG_DRAW && GetKeyState(VK_MENU) < 0;
            v->draw_box = gr_arrange_box(v->draw_x, v->draw_y, to_cx(v, x), to_cy(v, y), even, centred);
            gr_panel_damage_all(p);
            return;
        }
        case DRAG_SCENE:                    /* over the list of layers: where it would go in it */
            if (gr_rectf_has(v->r_layers, x, y)) row_target(v, y, 0); else { v->drop_where = -1; v->drop_target = 0; }
            /* along its own list: before which one */
            v->scene_drop = gr_rectf_has(v->r_scenes, x, y);
            v->scene_before = 0;
            if (v->scene_drop) {
                float top = v->r_scenes.y - v->s_scenes.pos;
                const float rh = gr_px(&p->ui, GR_ROW_H + 4.0f);
                for (size_t i = 0; i < P->scenes.count && !v->scene_before; ++i) {
                    if (!gr_scene_listed(&P->scenes.items[i])) continue;
                    if (y < top + rh * 0.5f) v->scene_before = P->scenes.items[i].id;
                    top += rh;
                }
            }
            gr_panel_damage_all(p);
            return;
        case DRAG_ROW: row_target(v, y, v->row_layer); gr_panel_damage_all(p); return;
        default: break;
    }
    switch (v->drag) {        case DRAG_MOVE: case DRAG_SIZE: drag_layer(v, x, y); gr_panel_damage_all(p); break;
        case DRAG_SHAPE: {
            GrBank* b = bank();
            float kx, ky;
            shape_xy(v, x, y, &kx, &ky);
            if (b) v->shape_pt = gr_bank_point_move(P, b, v->shape_pt, kx, ky);
            gr_panel_damage_all(p);
            break;
        }
        case DRAG_DUR: {
            GrBank* b = bank();
            if (b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans_ms"), roundf(GR_CLAMP(v->dur_from + (x - v->px) * 10.0f / p->ui.scale, 0.0f, 60000.0f) / 10.0f) * 10.0f);
            break;
        }
        case DRAG_GUIDE: {
            GrScene* sc = scene_of(v);
            if (!sc || v->guide >= (int)sc->guides.count) break;
            GrGuide* g = &sc->guides.items[v->guide];
            float at = g->vertical ? to_cx(v, x) : to_cy(v, y);
            /* Sticks to the centre and the edges, so a centre guide is exact */
            const float span = (float)(g->vertical ? sc->w : sc->h), reach = SNAP_DIP * p->ui.scale / v->k;
            const float marks[3] = { 0.0f, span * 0.5f, span };
            for (int k = 0; k < 3; ++k) if (fabsf(at - marks[k]) < reach) at = marks[k];
            g->at = roundf(at);
            gr_panel_damage_all(p);
            break;
        }
        default:
            if (id == HIT_SCROLL_S && gr_scroll_drag(&v->s_scenes, &p->ui, v->r_scenes, y)) gr_panel_damage_all(p);
            if (id == HIT_SCROLL_L && gr_scroll_drag(&v->s_layers, &p->ui, v->r_layers, y)) gr_panel_damage_all(p);
            break;
    }
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    GrBank* b = bank();
    GrScene* sc = scene_of(v);
    const bool elsewhere = gr_dnd_elsewhere(p);
    gr_dnd_end(p, x, y);
    const int was = elsewhere ? DRAG_NONE : v->drag;
    v->drag = DRAG_NONE;
    v->guide_x = v->guide_y = -1.0f;
    const GrObjId dropped = v->drag_scene;
    v->drag_scene = 0;
    const GrObjId row = v->row_layer;
    v->row_layer = 0;
    if (was == DRAG_PROC || gr_id_kind(id) == KIND_PROC) {
        if (was == DRAG_PROC) proc_shift(v, v->proc_to);
        else if (inside && sc && proc_layer(v)) gr_proc_panel_show(sc->id, v->proc_layer, v->proc_at);
        v->proc_layer = 0;
        gr_panel_damage_all(p);
        return;
    }
    if (was == DRAG_DRAW && sc) {
        /* A new shape where the box was drawn, inside the group selected (or the one holding the layer selected) */
        GrRectF bx = v->draw_box;
        const bool text = v->tool == TOOL_TEXT;
        if (bx.w < 2.0f || bx.h < 2.0f) {
            /* a click: a shape of a standard size from there */
            const float s = text ? 0.0f : 200.0f;
            bx = text ? (GrRectF){ v->draw_x, v->draw_y, 600.0f, 120.0f } : (GrRectF){ v->draw_x - s * 0.5f, v->draw_y - s * 0.5f, s, s };
        }
        GrObjId parent = 0;
        const GrLayer* key = gr_layer_get(sc, v->layer, NULL);
        if (key) parent = key->kind == GR_LK_GROUP ? key->id : key->parent;
        float lx, ly;
        gr_arrange_into(sc, parent, bx.x, bx.y, &lx, &ly);
        float m[6] = { 1, 0, 0, 1, 0, 0 };
        const GrLayer* g = parent ? gr_layer_get(sc, parent, NULL) : NULL;
        if (g) gr_arrange_matrix(sc, g, m);
        const float sx = sqrtf(m[0] * m[0] + m[1] * m[1]), sy = sqrtf(m[2] * m[2] + m[3] * m[3]);
        GrLayer* nl = gr_layer_add_kind(P, sc, kToolKind[v->tool], parent, lx, ly, bx.w / fmaxf(sx, 1e-6f), bx.h / fmaxf(sy, 1e-6f));
        if (nl) select_layer(v, nl->id);
        else swprintf(P->error, 160, L"The shape could not be made");
        v->tool = TOOL_SELECT;
        gr_panel_damage_all(p);
        return;
    }
    if (was == DRAG_MARQUEE && sc) {
        /* Every top-level layer (or each group, whole) the swept box touches */
        const GrRectF bx = v->draw_box;
        v->nsel = 0;
        v->layer = 0;
        for (size_t i = sc->layers.count; i-- > 0 && v->nsel < SEL_MAX;) {
            const GrLayer* l = &sc->layers.items[i];
            if (l->parent || !l->visible) continue;
            const GrRectF b = gr_arrange_bounds(sc, l);
            if (b.x < bx.x + bx.w && b.x + b.w > bx.x && b.y < bx.y + bx.h && b.y + b.h > bx.y) { v->sel[v->nsel++] = l->id; if (!v->layer) v->layer = l->id; }
        }
        sel_tell(v);
        return;
    }
    if (was == DRAG_ROW && sc) {
        if (v->drop_where >= 0 && v->drop_target) {
            if (!gr_arrange_drop(P, sc, row, v->drop_target, (GrDrop)v->drop_where)) swprintf(P->error, 160, L"It can't go there");
        }
        v->drop_where = -1;
        v->drop_target = 0;
        gr_panel_damage_all(p);
        return;
    }
    if (was == DRAG_SCENE) {
        if (v->scene_drop && gr_rectf_has(v->r_scenes, x, y)) {
            if (v->scene_before != dropped) gr_scene_place(P, dropped, v->scene_before);
        }
        else if (sc && gr_rectf_has(v->r_layers, x, y)) {
            const GrObjId nl = gr_compose_nest(P, sc->id, dropped, -1.0f, 0.0f);
            to_target(v, nl);
            added(v, nl);
        }
        else if (gr_rectf_has(v->r_stage, x, y) && sc) added(v, gr_compose_nest(P, sc->id, dropped, to_cx(v, x), to_cy(v, y)));
        gr_panel_damage_all(p);
        return;
    }
    if (was == DRAG_GUIDE) {
        /* Let go over its ruler or outside the view: removed */
        if (sc && v->guide < (int)sc->guides.count) {
            const GrGuide g = sc->guides.items[v->guide];
            const bool gone = g.vertical ? x < v->r_view.x || x > v->r_view.x + v->r_view.w : y < v->r_view.y || y > v->r_view.y + v->r_view.h;
            if (gone) { memmove(&sc->guides.items[v->guide], &sc->guides.items[v->guide + 1], (sc->guides.count - (size_t)v->guide - 1) * sizeof(GrGuide)); sc->guides.count--; }
            gr_prod_touch(P, GR_OBJ_SCENE, sc->id);
        }
        gr_panel_damage_all(p);
        return;
    }
    if (elsewhere) { v->drop_where = -1; v->drop_target = 0; gr_panel_damage_all(p); return; }
    if (dropped && gr_id_kind(id) == KIND_SCENE && inside) {
        /* A click on a scene, not a drag: it is the one edited */
        pick_scene(v, dropped);
        return;
    }
    if (was == DRAG_MOVE || was == DRAG_SIZE) {
        const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
        if (l && gr_studio_recording() && memcmp(&v->start, l, sizeof *l)) {
            wchar_t n[32];
            const char* const props[] = { "x", "y", "w", "h" };
            const float vals[] = { l->x, l->y, l->w, l->h }, old[] = { v->start.x, v->start.y, v->start.w, v->start.h };
            for (int k = 0; k < 4; ++k) if (vals[k] != old[k]) { swprintf(n, 32, L"%g", vals[k]); record_layer(v, GR_ACT_SET, props[k], n); }
        }
        gr_panel_damage_all(p);
        return;
    }
    if (was == DRAG_DUR || was == DRAG_SHAPE) return;
    if (!inside) return;
    if (gr_id_kind(id) == KIND_GO) { const uint32_t gi = gr_id_index(id); if (gi < P->scenes.count) go_live(v, P->scenes.items[gi].id); gr_panel_damage_all(p); return; }
    switch (id) {
        case HIT_GO: run_cmd(v, CMD_AUTO); break;
        case HIT_SHAPE: run_cmd(v, CMD_SHAPE); break;
        case HIT_DUR + 1: case HIT_DUR + 2:
            if (b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans_ms"), GR_MAX(0.0f, b->trans_ms + (id == HIT_DUR + 2 ? 100.0f : -100.0f)));
            break;
        case HIT_MORE: open_more(v, gr_hit_rect(p, HIT_MORE)); gr_panel_damage_all(p); break;
        case HIT_ADD: if (sc) { open_add(v, gr_hit_rect(p, HIT_ADD)); gr_panel_damage_all(p); } break;
        case HIT_LAYOUT: if (sc) { open_layout(v, gr_hit_rect(p, HIT_LAYOUT)); gr_panel_damage_all(p); } break;
        case HIT_GUIDES: if (sc) { open_guides(v, gr_hit_rect(p, HIT_GUIDES)); gr_panel_damage_all(p); } break;
        case HIT_SAFE: v->show_safe = !v->show_safe; gr_panel_damage_all(p); break;
        case HIT_NEW_SCENE: new_scene(v); break;
        case HIT_DUP_SCENE: copy_scene(v, v->scene); break;
        case HIT_DEL_SCENE: delete_scene(v); gr_panel_damage_all(p); break;
        case HIT_SCENE_UP: case HIT_SCENE_DOWN: shift_scene(v, id == HIT_SCENE_UP); break;
        case HIT_DUP_LAYER: if (v->layer) duplicate_layers(v); else swprintf(P->error, 160, L"Select a layer first"); gr_panel_damage_all(p); break;
        case HIT_FX: run_cmd(v, CMD_L_PROCS); break;
        case HIT_UP: case HIT_DOWN: if (sc) step_layer(v, sc, id == HIT_UP); break;
        case HIT_DEL_LAYER: if (sc) remove_selected(v, sc); break;
        case HIT_GROUP: if (sc) { const GrLayer* gl = gr_layer_get(sc, v->layer, NULL); group_selected(v, sc, v->nsel == 1 && gl && gl->kind == GR_LK_GROUP); } break;
        case HIT_ALIGN_TO: open_align_to(v, gr_hit_rect(p, HIT_ALIGN_TO)); gr_panel_damage_all(p); break;
        case HIT_SEND:
            gr_animate_stop(gr_studio_animator(), P);      /* what is sent is the layers, not how a task has them posed */
            if (gr_scene_send(P, v->scene)) select_layer(v, 0);
            follow_mode(v);
            gr_panel_damage_all(p);
            break;
        case HIT_DISCARD: gr_animate_stop(gr_studio_animator(), P); gr_scene_discard(P, v->scene); select_layer(v, 0); follow_mode(v); gr_panel_damage_all(p); break;
        default: break;
    }
}

/* The right button: a layer's menu (in the list or on the stage), or an effect's */
static void context(GrPanel* p, uint32_t id, float x, float y) {
    Comp* v = comp_of(p);
    GrScene* sc = scene_of(v);
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    const GrRectF at = { x, y, 1.0f, 1.0f };
    gr_popup_close(&v->pop);
    gr_rename_end(&v->ren, p, true);
    P_()->error[0] = 0;
    sc = scene_of(v);
    if ((kind == KIND_SCENE || kind == KIND_GO) && idx < P_()->scenes.count) { pick_scene(v, P_()->scenes.items[idx].id); open_scene_menu(v, at); }
    else if (id == HIT_SCENES) open_empty_menu(v, at, true);
    else if (id == HIT_LAYERS) { v->on_scenes = false; open_empty_menu(v, at, false); }
    else if (kind == KIND_GUIDE && sc && idx < sc->guides.count) open_guide_menu(v, at, (int)idx);
    else if (kind == KIND_PROC || kind == KIND_PROC_EYE || kind == KIND_PROC_BIN) {
        if (sc && (idx >> 4) < sc->layers.count) { v->proc_layer = sc->layers.items[idx >> 4].id; v->proc_at = (int)(idx & 15); open_proc_menu(v, at); }
    } else if ((kind == KIND_LAYER || kind == KIND_EYE || kind == KIND_LOCK || kind == KIND_FOLD) && sc && idx < sc->layers.count) {
        const GrObjId lid = sc->layers.items[idx].id;
        if (!sel_has(v, lid)) select_layer(v, lid); else { v->layer = lid; sel_tell(v); }
        v->on_scenes = false;
        open_layer_menu(v, at);
    } else if ((id == HIT_STAGE || kind == KIND_HANDLE) && sc && v->k > 0.0f) {
        gr_scene_plan(P_(), sc->id, &v->plan);
        const GrObjId leaf = gr_arrange_pick(&v->plan, to_cx(v, x), to_cy(v, y), 3.0f * p->ui.scale / fmaxf(v->k, 1e-6f));
        const GrObjId hit = leaf ? gr_arrange_top(sc, leaf) : 0;
        v->on_scenes = false;
        if (!hit) open_empty_menu(v, at, false);
        else {
            if (sel_has(v, leaf)) v->layer = leaf;
            else if (!sel_has(v, hit)) select_layer(v, hit);
            open_layer_menu(v, at);
        }
    }
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    Comp* v = comp_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    GrScroll* s = gr_rectf_has(v->r_scenes, x, y) ? &v->s_scenes : gr_rectf_has(v->r_layers, x, y) ? &v->s_layers : NULL;
    if (!s || !gr_scroll_by(s, dy)) return false;
    gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Comp* v = comp_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (gr_rename_key(&v->ren, p, vk, ctrl, shift)) return true;
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    if (vk == VK_DELETE || vk == VK_F2 || (ctrl && !shift && wcschr(L"CXVD", (wchar_t)vk))) { P->error[0] = 0; gr_panel_damage_all(p); }
    if (v->on_scenes && sc) {               /* on the list of scenes */
        switch (vk) {
            case VK_DELETE: delete_scene(v); return true;
            case VK_UP: case VK_DOWN: {
                const GrObjId to = scene_beside(v->scene, vk == VK_UP);
                if (to && ctrl) shift_scene(v, vk == VK_UP);
                else if (to) pick_scene(v, to);
                return true;
            }
            case 'C': if (ctrl && !shift) { v->clip_scene = v->scene; return true; } break;
            case 'X': if (ctrl && !shift) return true; break;     /* a scene is copied, or deleted */
            case 'D': if (ctrl) { copy_scene(v, v->scene); return true; } break;
            default: break;
        }
    }
    GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    switch (vk) {
        case VK_RETURN: run_cmd(v, CMD_CUT); return true;
        case VK_SPACE: run_cmd(v, CMD_AUTO); return true;
        case VK_DELETE:
            if (v->shape_pt >= 0 && v->shape_open && bank()) { gr_bank_point_remove(P, bank(), v->shape_pt); v->shape_pt = -1; gr_panel_damage_all(p); return true; }
            if (sc) remove_selected(v, sc);
            return true;
        case 'G': if (ctrl && sc) { group_selected(v, sc, shift); return true; } return false;
        case 'A': if (ctrl && !shift) { select_all(v); return true; } return false;
        case VK_F2: rename_it(v); return true;
        case 'C': if (ctrl && !shift) { copy_layers(v); return true; } return false;
        case 'X': if (ctrl && !shift) { if (copy_layers(v)) remove_selected(v, sc); return true; } return false;
        case VK_ESCAPE: if (v->tool != TOOL_SELECT) v->tool = TOOL_SELECT; else select_layer(v, 0); gr_panel_damage_all(p); return true;
        case 'V': case 'R': case 'E': case 'P': case 'S': case 'T': {
            if (ctrl && vk == 'V' && !shift) { paste(v); return true; }
            if (ctrl) return false;
            static const UINT kKeys[TOOLS] = { 'V', 'R', 'E', 'P', 'S', 'T' };
            for (int t = 0; t < TOOLS; ++t) if (kKeys[t] == vk) v->tool = t;
            gr_panel_damage_all(p);
            return true;
        }
        case 'D': if (ctrl) { if (v->nsel) duplicate_layers(v); else copy_scene(v, v->scene); return true; } return false;
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: {
            if (!l || !sc) return false;
            /* the whole selection, by canvas pixels (each in its own space) */
            const float step = shift ? 10.0f : 1.0f;
            const float dx = vk == VK_LEFT ? -step : vk == VK_RIGHT ? step : 0.0f, dy = vk == VK_UP ? -step : vk == VK_DOWN ? step : 0.0f;
            for (int i = 0; i < v->nsel; ++i) {
                GrLayer* m = gr_layer_get(sc, v->sel[i], NULL);
                if (!m || m->locked) continue;
                bool held = false;
                for (int j = 0; j < v->nsel && !held; ++j) held = j != i && gr_layer_in(sc, m->id, v->sel[j]);
                if (held) continue;
                float lx, ly;
                gr_arrange_delta(sc, m, dx, dy, &lx, &ly);
                set_rect(m, m->x + lx, m->y + ly, m->w, m->h);
            }
            return true;
        }
        default: return false;
    }
}

static bool chr(GrPanel* p, wchar_t c) { return gr_rename_chr(&comp_of(p)->ren, p, c); }

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Comp*)ctx)->panel); }

static void on_pics(void* ctx, const GrEvent* e) {
    (void)e;
    Comp* v = (Comp*)ctx;
    if (v->panel.shown && v->r_stage.w > 0.0f) gr_panel_damage(&v->panel, v->r_stage);
}

static void visible(GrPanel* p, bool on) {
    if (!on) gr_pictures_hide(GR_VIEW_COMPOSER);
    gr_panel_damage_all(p);
}

static void on_sel(void* ctx, const GrEvent* e) {
    Comp* v = (Comp*)ctx;
    (void)e;
    /* Selected elsewhere (a layer from a task's target, a scene): follow it */
    const GrSelection s = gr_selection();
    if (s.kind == GR_SEL_OBJECT && s.obj_type == GR_OBJ_LAYER && s.scene && s.obj != v->layer) {
        v->on_scenes = false;
        /* a draft's layer: that scene, in Preparation */
        const GrScene* sc = gr_scene_get(P_(), s.scene);
        v->prep = sc && sc->draft_of;
        v->scene = sc && sc->draft_of ? sc->draft_of : s.scene;
        v->layer = s.obj;
        v->nsel = 1;
        v->sel[0] = s.obj;
    }
    if (s.kind == GR_SEL_OBJECT && s.obj_type == GR_OBJ_SCENE && s.obj) {
        const GrScene* sc = gr_scene_get(P_(), s.obj);
        const GrObjId id = sc && sc->draft_of ? sc->draft_of : s.obj;
        if (sc && id != v->scene) { v->scene = id; v->layer = 0; v->nsel = 0; }
    }
    gr_panel_damage_all(&v->panel);
}

GrPanel* gr_composer_panel_create(void) {
    Comp* v = (Comp*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->guide_x = v->guide_y = -1.0f;
    v->shape_pt = -1;
    v->margin = v->show_guides = v->snap = v->show_safe = true;
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_sel, v);
    v->sub_pics = gr_event_subscribe(gr_pictures_topic(), on_pics, v);
    GrPanel* p = &v->panel;
    p->id = "composer";
    p->title = L"Scene Composer";
    p->ctx = v;
    p->draw = draw;
    p->visible = visible;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->drop = drop;
    p->context = context;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    return p;
}

void gr_composer_panel_destroy(GrPanel* p) {
    if (!p) return;
    Comp* v = comp_of(p);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_sel);
    gr_event_unsubscribe(v->sub_pics);
    gr_pictures_hide(GR_VIEW_COMPOSER);
    gr_drawlist_free(&v->scratch);
    gr_popup_free(&v->pop);
    gr_layerclip_free(&v->clip);
    gr_panel_free(p);
    free(v);
}
