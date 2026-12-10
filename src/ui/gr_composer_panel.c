#include "ui/gr_composer_panel.h"
#include "base/gr_events.h"
#include "base/gr_select.h"
#include "media/gr_preview.h"
#include "scene/gr_compose.h"
#include "scene/gr_layout.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_filepick.h"
#include "ui/gr_popup.h"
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

enum { HIT_STAGE = 1, HIT_SCENES, HIT_LAYERS, HIT_CUT, HIT_AUTO, HIT_TBAR, HIT_OUT, HIT_NEW_SCENE, HIT_ADD, HIT_UP, HIT_DOWN, HIT_DEL_LAYER,
       HIT_SCROLL_S, HIT_SCROLL_L, HIT_MORE, HIT_LAYOUT, HIT_GUIDES, HIT_SAFE, HIT_RULER_TOP, HIT_RULER_LEFT, HIT_PGM, HIT_PVW,
       HIT_DUR = 100 /* stepper: +1 -, +2 + */ };
enum { KIND_SCENE = 1, KIND_LAYER, KIND_EYE, KIND_LOCK, KIND_HANDLE, KIND_TRANS, KIND_GUIDE, KIND_TAB, KIND_SIDETAB, KIND_POP };
enum { DRAG_NONE, DRAG_MOVE, DRAG_SIZE, DRAG_TBAR, DRAG_SCENE, DRAG_DUR, DRAG_GUIDE };
/* What the popup was opened for, and its commands */
enum { POP_ADD = 1, POP_MORE, POP_LAYOUT, POP_GUIDES };
enum { CMD_RES = 0x10000, CMD_FILE_SEL = 0x20000, CMD_BROWSE, CMD_MATTE, CMD_TITLE = 0x20100, CMD_NEST = 0x30000,
       CMD_LAYOUT = 0x40000, CMD_FIT = 0x40100, CMD_FILL, CMD_MARGIN, CMD_SHOW_GUIDES = 0x50000, CMD_SNAP, CMD_CENTRE_GUIDES, CMD_THIRDS_GUIDES,
       CMD_CLEAR_GUIDES, CMD_TRANS = 0x60000, CMD_DUR = 0x60100, CMD_CUT = 0x70000, CMD_AUTO, CMD_OUT, CMD_SAFE };

#define BAR_DIP    38.0f
#define TOOL_DIP   32.0f
#define RULER_DIP  18.0f
#define HANDLE_DIP 8.0f
#define SNAP_DIP   7.0f
#define GUIDE_C    GR_RGB(0x3FC4E8)
#define PGM_C      GR_C_CLOSE
#define PVW_C      GR_RGB(0x2E9E62)

typedef struct Comp {
    GrPanel    panel;
    GrObjId    scene, layer;            /* edited; selected */
    GrScroll   s_scenes, s_layers;
    GrRectF    r_scenes, r_layers, r_stage, r_tbar, r_rtop, r_rleft, r_view;
    float      k;                       /* screen pixels per canvas pixel */
    int        drag, handle;
    float      px, py;                  /* the press, on screen */
    GrLayer    start;                   /* the layer as it was when the drag began */
    GrObjId    drag_scene;
    float      guide_x, guide_y;        /* snap lines on the canvas while dragging (< 0: none) */
    int        guide;                   /* the guide dragged */
    bool       guide_new;
    float      dur_from;
    int        sub_studio, sub_sel;
    int        tab, side_tab;           /* narrow: 0 stage 1 layers 2 scenes; two columns: 0 layers 1 scenes */
    bool       fill, margin, show_guides, snap, show_safe;
    GrPopup    pop;
    GrBarGroup bar_groups[8];
    GrDrawList scratch;
    GrSceneLatency lat;                 /* the stage's latency line, kept until the production changes */
    GrObjId    lat_scene;
    uint32_t   lat_version;
    bool       lat_known;
} Comp;

static Comp* comp_of(GrPanel* p) { return (Comp*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }
static GrProduction* P_(void) { return gr_studio(); }

static GrBank* bank(void) {
    GrProduction* P = P_();
    return P->banks.count ? &P->banks.items[0] : gr_bank_add(P, L"Program");
}

static GrScene* scene_of(Comp* v) {
    GrProduction* P = P_();
    GrScene* sc = gr_scene_get(P, v->scene);
    if (!sc && P->scenes.count) { sc = &P->scenes.items[0]; v->scene = sc->id; }
    return sc;
}

static void select_layer(Comp* v, GrObjId id) {
    v->layer = id;
    if (id) gr_select_object(GR_OBJ_LAYER, id, v->scene);
    gr_panel_damage_all(&v->panel);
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
        if (l->id == v->layer || !l->visible) continue;
        const float e[3] = { x ? l->x : l->y, x ? l->x + l->w * 0.5f : l->y + l->h * 0.5f, x ? l->x + l->w : l->y + l->h };
        for (int k = 0; k < 3; ++k) if (fabsf(e[k] - at) < d) { d = fabsf(e[k] - at); best = e[k]; }
    }
    *guide = d < reach ? best : -1.0f;
    return best;
}

static GrRectF layer_screen(Comp* v, const GrLayer* l) { return (GrRectF){ v->r_stage.x + l->x * v->k, v->r_stage.y + l->y * v->k, l->w * v->k, l->h * v->k }; }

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
    const bool free_snap = !v->snap || GetKeyState(VK_MENU) < 0;           /* Alt: no snapping */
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
        set_rect(l, nx, ny, s.w, s.h);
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

static float tally_w(GrUi* ui, const wchar_t* name) {
    GrFont* fb = font(ui, 600, GR_LABEL_PX), *fp = font(ui, 600, 9.0f);
    return gr_font_width(fp, L"PGM", -1) + gr_px(ui, 8.0f) + gr_px(ui, 6.0f) + fminf(gr_font_width(fb, name, -1), gr_px(ui, 110.0f));
}

/* A tally: a coloured pill (PGM red, PVW green) and the scene's name */
static void tally(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* tag, const wchar_t* name, GrColor bg, const wchar_t* tip) {
    GrFont* fp = font(ui, 600, 9.0f), *fb = font(ui, 600, GR_LABEL_PX);
    const float pw = gr_font_width(fp, tag, -1) + gr_px(ui, 8.0f), ph = gr_px(ui, 15.0f);
    const float base = roundf(r.y + (r.h + gr_font_cap(fb)) * 0.5f);
    gr_canvas_rect(ui->canvas, (GrRectF){ r.x, roundf(r.y + (r.h - ph) * 0.5f), pw, ph }, bg, gr_px(ui, 3.0f));
    gr_text(ui->canvas, fp, r.x + gr_px(ui, 4.0f), roundf(r.y + (r.h + gr_font_cap(fp)) * 0.5f), tag, GR_RGB(0xFFFFFF), 0.0f);
    gr_text(ui->canvas, fb, r.x + pw + gr_px(ui, 6.0f), base, name, GR_C_TEXT, r.w - pw - gr_px(ui, 6.0f));
    gr_hit_add(p, id, r, GR_CURSOR_ARROW);
    gr_hit_tip(p, tip);
}

static void draw_bar(Comp* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrBank* b = bank();
    if (!b) return;
    const float pad = gr_px(ui, 10.0f), h = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 8.0f), y = roundf(r.y + (r.h - h) * 0.5f);
    const GrScene* pgm = gr_scene_get(P, b->program), *pvw = gr_scene_get(P, b->preview);
    const wchar_t* pgm_n = pgm ? pgm->name : L"\x2014", *pvw_n = pvw ? pvw->name : L"\x2014";
    const bool rec = gr_studio_recording() != 0;
    (void)rec;
    /* Groups, by how much they matter when room runs out: taking to air first, then what's on air */
    GrBarGroup* g = v->bar_groups;
    memset(g, 0, sizeof v->bar_groups);
    g[0] = (GrBarGroup){ .w = tally_w(ui, pgm_n), .prio = 7 };
    g[1] = (GrBarGroup){ .w = tally_w(ui, pvw_n), .prio = 6 };
    g[2] = (GrBarGroup){ .w = gr_button_width(ui, L"CUT", GR_ICON_COUNT) + gr_px(ui, 6.0f) + gr_button_width(ui, L"AUTO", GR_ICON_COUNT), .prio = 9 };
    g[3] = (GrBarGroup){ .w = gr_px(ui, 200.0f), .prio = 3 };
    g[4] = (GrBarGroup){ .w = gr_px(ui, 104.0f), .prio = 2 };
    g[5] = (GrBarGroup){ .w = gr_px(ui, 70.0f), .prio = 4, .flex = true };
    g[6] = (GrBarGroup){ .w = gr_button_width(ui, L"Show program", GR_ICON_MONITOR), .prio = 5, .right = true };
    GrRectF more;
    const bool has_more = gr_bar_fit(g, 7, r.x + pad, r.x + r.w - pad, y, h, gap, h, &more);
    if (g[0].r.w > 0) tally(ui, p, HIT_PGM, g[0].r, L"PGM", pgm_n, PGM_C, L"Program (PGM)\nThe scene on air: what the audience sees now. Its row in the scene list has a red tally.");
    if (g[1].r.w > 0) tally(ui, p, HIT_PVW, g[1].r, L"PVW", pvw_n, PVW_C, L"Preview (PVW)\nThe scene ready to go on air next. Double-click a scene to put it here; Cut or Auto takes it to air.");
    if (g[2].r.w > 0) {
        float bw = gr_button_width(ui, L"CUT", GR_ICON_COUNT);
        gr_button(ui, p, HIT_CUT, (GrRectF){ g[2].r.x, y, bw, h }, L"CUT", GR_ICON_COUNT, false, pvw != NULL);
        gr_hit_tip(p, L"Cut (Enter)\nPreview goes on air at once; what was on air goes back to preview");
        const float x2 = g[2].r.x + bw + gr_px(ui, 6.0f);
        bw = gr_button_width(ui, L"AUTO", GR_ICON_COUNT);
        gr_button(ui, p, HIT_AUTO, (GrRectF){ x2, y, bw, h }, L"AUTO", GR_ICON_COUNT, true, pvw != NULL);
        gr_hit_tip(p, L"Auto (Space)\nPreview goes on air with the chosen transition, over its duration");
    }
    if (g[3].r.w > 0) {
        gr_segmented(ui, p, KIND_TRANS, g[3].r, kTrans, 5, GR_MIN((int)b->trans, 4), true);
        for (int i = 0; i < 5; ++i) gr_hit_tip_id(p, gr_id(KIND_TRANS, (uint32_t)i), kTransTip[i]);
    }
    if (g[4].r.w > 0) {
        wchar_t ms[24];
        swprintf(ms, 24, L"%.0f ms", b->trans_ms);
        gr_stepper(ui, p, HIT_DUR, g[4].r, ms, b->trans != GR_TRANS_CUT);
        gr_hit_tip_id(p, HIT_DUR, L"Transition duration\nDrag sideways to change it, or use \x2212 and + (100 ms)");
        gr_hit_tip_id(p, HIT_DUR + 1, L"100 ms shorter");
        gr_hit_tip_id(p, HIT_DUR + 2, L"100 ms longer");
    }
    v->r_tbar = (GrRectF){ 0, 0, 0, 0 };
    if (g[5].r.w > 0) {
        const GrRectF t = { g[5].r.x, y + gr_px(ui, 7.0f), g[5].r.w, h - gr_px(ui, 14.0f) };
        v->r_tbar = t;
        gr_canvas_rect(c, t, GR_C_TRACK, gr_px(ui, 3.0f));
        if (b->running) gr_canvas_rect(c, (GrRectF){ t.x, t.y, t.w * b->pos, t.h }, GR_C_ACCENT_SOFT, gr_px(ui, 3.0f));
        const float hx = t.x + t.w * (b->running ? b->pos : 0.0f);
        gr_canvas_rect(c, (GrRectF){ roundf(hx - gr_px(ui, 3.0f)), y + gr_px(ui, 2.0f), gr_px(ui, 6.0f), h - gr_px(ui, 4.0f) }, b->running ? GR_C_ACCENT : GR_C_TEXT_DIM, gr_px(ui, 2.0f));
        gr_hit_add(p, HIT_TBAR, g[5].r, GR_CURSOR_SIZEWE);
        gr_hit_tip(p, L"T-bar\nDrag to run the transition by hand, at your own pace; let go at the end to finish it");
    }
    if (g[6].r.w > 0) {
        gr_button(ui, p, HIT_OUT, g[6].r, L"Show program", GR_ICON_MONITOR, false, true);
        gr_hit_tip(p, L"Show program\nShows this switcher's output, as it goes on air, in the Preview window");
    }
    if (has_more) {
        gr_button(ui, p, HIT_MORE, more, L"\x2026", GR_ICON_COUNT, false, true);
        gr_hit_tip(p, L"More\nThe switcher's controls that don't fit at this width");
    }
    gr_canvas_rect(c, (GrRectF){ r.x, r.y + r.h - 1.0f, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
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
    float y = header ? list_header(v, ui, r, r.y + gr_px(ui, 10.0f), L"SCENES", HIT_NEW_SCENE, L"New scene\nThe same size and rate as the one being edited")
                     : r.y + gr_px(ui, 4.0f);
    v->r_scenes = (GrRectF){ r.x, y, r.w, fmaxf(0.0f, r.y + r.h - y) };
    v->s_scenes.view = v->r_scenes.h;
    v->s_scenes.content = rh * (float)P->scenes.count;
    gr_scroll_clamp(&v->s_scenes);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(v->r_scenes));
    for (size_t i = (size_t)(v->s_scenes.pos / rh); i < P->scenes.count; ++i) {
        const GrScene* sc = &P->scenes.items[i];
        const GrRectF row = { r.x, v->r_scenes.y + rh * (float)i - v->s_scenes.pos, r.w, rh };
        if (row.y > v->r_scenes.y + v->r_scenes.h) break;
        const uint32_t id = gr_id(KIND_SCENE, (uint32_t)i);
        if (sc->id == v->scene) gr_canvas_rect(c, row, GR_C_SELECTED, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        /* On air red, next green, at the left edge as tally lights */
        const bool on = b && sc->id == b->program, next = b && sc->id == b->preview;
        if (on || next) gr_canvas_rect(c, (GrRectF){ row.x, row.y + gr_px(ui, 3.0f), gr_px(ui, 3.0f), row.h - gr_px(ui, 6.0f) }, on ? PGM_C : PVW_C, 0.0f);
        gr_text(c, f, row.x + pad, base, sc->name, GR_C_TEXT, row.w - pad * 2.0f - gr_px(ui, 40.0f));
        wchar_t n[16];
        swprintf(n, 16, L"%zu", sc->layers.count);
        GrFont* fs = font(ui, 400, 10.5f);
        gr_text(c, fs, row.x + row.w - pad - gr_font_width(fs, n, -1), base, n, GR_C_TEXT_FAINT, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
        wchar_t tip[200];
        swprintf(tip, 200, L"%ls%ls\nClick: edit it \x00B7 Double-click: put it in Preview \x00B7 Drag onto the stage: nest it in the scene being edited",
                 sc->name, on ? L" (on air)" : next ? L" (in preview)" : L"");
        gr_hit_tip(p, tip);
    }
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_S, &v->s_scenes, v->r_scenes);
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

static void draw_layers(Comp* v, GrUi* ui, GrRectF r, bool header) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrScene* sc = scene_of(v);
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 4.0f), h = gr_px(ui, GR_CONTROL_H);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    float y = header ? list_header(v, ui, r, r.y + gr_px(ui, 10.0f), L"LAYERS", 0, NULL) : r.y + gr_px(ui, 6.0f);
    /* Adding is one button: everything that can go into a scene, in one list */
    gr_button(ui, p, HIT_ADD, (GrRectF){ r.x + pad, y, r.w - pad * 2.0f, h }, L"Add to scene", GR_ICON_PLUS, true, sc != NULL);
    gr_hit_tip(p, L"Add to this scene\nScreens, windows, cameras, microphones and other sound, files, Greedy's graphics (lower thirds, scores, clocks...) and other scenes");
    y += h + gr_px(ui, 8.0f);
    const float foot = h + gr_px(ui, 16.0f);
    v->r_layers = (GrRectF){ r.x, y, r.w, fmaxf(0.0f, r.y + r.h - foot - y) };
    const size_t n = sc ? sc->layers.count : 0;
    v->s_layers.view = v->r_layers.h;
    v->s_layers.content = rh * (float)n;
    gr_scroll_clamp(&v->s_layers);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(v->r_layers));
    /* Top layer first, as in image editors */
    for (size_t row_i = (size_t)(v->s_layers.pos / rh); row_i < n; ++row_i) {
        const size_t i = n - 1 - row_i;
        const GrLayer* l = &sc->layers.items[i];
        const GrSource* s = gr_src_get(P, l->source);
        const GrRectF row = { r.x, v->r_layers.y + rh * (float)row_i - v->s_layers.pos, r.w, rh };
        if (row.y > v->r_layers.y + v->r_layers.h) break;
        const uint32_t id = gr_id(KIND_LAYER, (uint32_t)i);
        if (l->id == v->layer) gr_canvas_rect(c, row, GR_C_SELECTED, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
        gr_hit_tip(p, L"Select the layer\nThen drag it on the stage to move it, or its handles to resize it (Shift frees the shape, Alt stops snapping). Arrow keys nudge it.");
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        /* Shown: a filled dot; locked: the shield lit */
        const float d = gr_px(ui, 8.0f), cx = row.x + pad;
        const GrRectF eye = { cx - gr_px(ui, 4.0f), row.y, d + gr_px(ui, 8.0f), row.h };
        gr_canvas_frame(c, (GrRectF){ cx, row.y + (row.h - d) * 0.5f, d, d }, l->visible ? GR_C_ACCENT : 0, d * 0.5f, fmaxf(1.0f, gr_px(ui, 1.0f)), l->visible ? GR_C_ACCENT : GR_C_TEXT_FAINT);
        gr_hit_add(p, gr_id(KIND_EYE, (uint32_t)i), eye, GR_CURSOR_HAND);
        gr_hit_tip(p, l->visible ? L"Shown\nClick to hide this layer (it stays in the scene)" : L"Hidden\nClick to show this layer");
        const float ip = gr_px(ui, 12.0f), lx = cx + d + gr_px(ui, 8.0f);
        gr_draw_icon(ui, GR_ICON_SHIELD, (GrRectF){ lx, row.y + (row.h - ip) * 0.5f, ip, ip }, 12.0f, l->locked ? GR_C_WARN : GR_RGBA(0x62626E, 0x60));
        gr_hit_add(p, gr_id(KIND_LOCK, (uint32_t)i), (GrRectF){ lx - gr_px(ui, 3.0f), row.y, ip + gr_px(ui, 6.0f), row.h }, GR_CURSOR_HAND);
        gr_hit_tip(p, l->locked ? L"Locked\nIt can't be moved or resized on the stage; click to unlock" : L"Unlocked\nClick to lock it in place");
        const float tx = lx + ip + gr_px(ui, 8.0f);
        GrFont* fs = font(ui, 400, 10.0f);
        const wchar_t* kind = kind_label(P, s);
        const float kw = gr_font_width(fs, kind, -1);
        gr_text(c, f, tx, base, l->name, l->visible ? GR_C_TEXT : GR_C_TEXT_DIM, row.x + row.w - pad - kw - gr_px(ui, 8.0f) - tx);
        gr_text(c, fs, row.x + row.w - pad - kw, base, kind, s && s->kind == GR_SRC_DEVICE && !s->res && !s->using_spare ? GR_C_WARN : GR_C_TEXT_FAINT, 0.0f);
    }
    if (!n) gr_text(c, font(ui, 400, 11.0f), r.x + pad, v->r_layers.y + gr_px(ui, 14.0f), L"Empty: use Add to scene above", GR_C_TEXT_FAINT, r.w - pad * 2.0f);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_L, &v->s_layers, v->r_layers);
    const float fy = r.y + r.h - foot + gr_px(ui, 8.0f);
    const bool has = gr_layer_get(sc, v->layer, NULL) != NULL;
    const float third = floorf((r.w - pad * 2.0f - gr_px(ui, 8.0f)) / 3.0f);
    /* Named while they fit, arrows and a cross when the column is narrow */
    const bool words = third >= gr_button_width(ui, L"Remove", GR_ICON_COUNT);
    gr_button(ui, p, HIT_UP, (GrRectF){ r.x + pad, fy, third, h }, words ? L"Up" : L"\x2191", GR_ICON_COUNT, false, has);
    gr_hit_tip(p, L"Up\nThe selected layer one step nearer the top (drawn over more)");
    gr_button(ui, p, HIT_DOWN, (GrRectF){ r.x + pad + third + gr_px(ui, 4.0f), fy, third, h }, words ? L"Down" : L"\x2193", GR_ICON_COUNT, false, has);
    gr_hit_tip(p, L"Down\nThe selected layer one step nearer the bottom");
    gr_button(ui, p, HIT_DEL_LAYER, (GrRectF){ r.x + pad + (third + gr_px(ui, 4.0f)) * 2.0f, fy, third, h }, words ? L"Remove" : L"", words ? GR_ICON_COUNT : GR_ICON_CLOSE, false, has);
    gr_hit_tip(p, L"Remove (Delete)\nTakes the layer out of this scene; its source stays for other scenes");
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
    GrPanel* p = &v->panel;
    const float pad = gr_px(ui, 10.0f), h = gr_px(ui, GR_CONTROL_H), y = roundf(r.y + (r.h - h) * 0.5f);
    GrBarGroup g[4];
    memset(g, 0, sizeof g);
    g[0] = (GrBarGroup){ .w = gr_button_width(ui, L"Layout", GR_ICON_CHEVRON_DOWN), .prio = 9 };
    g[1] = (GrBarGroup){ .w = gr_button_width(ui, L"Guides", GR_ICON_CHEVRON_DOWN), .prio = 8 };
    g[2] = (GrBarGroup){ .w = gr_button_width(ui, L"Safe areas", GR_ICON_COUNT), .prio = 6 };
    g[3] = (GrBarGroup){ .w = gr_px(ui, 60.0f), .prio = 1, .flex = true };
    gr_bar_fit(g, 4, r.x + pad, r.x + r.w - pad, y, h, gr_px(ui, 6.0f), 0.0f, NULL);
    if (g[0].r.w > 0) { gr_button(ui, p, HIT_LAYOUT, g[0].r, L"Layout", GR_ICON_CHEVRON_DOWN, false, sc != NULL); gr_hit_tip(p, L"Layouts\nArrange this scene's pictures at once: side by side, insets in a corner, a main picture with others, a grid"); }
    if (g[1].r.w > 0) { gr_button(ui, p, HIT_GUIDES, g[1].r, L"Guides", GR_ICON_CHEVRON_DOWN, v->show_guides && sc && sc->guides.count, sc != NULL); gr_hit_tip(p, L"Guides\nShow, snap to, add (centre, thirds) or clear the lines layers line up on. New ones: drag from a ruler."); }
    if (g[2].r.w > 0) { gr_button(ui, p, HIT_SAFE, g[2].r, L"Safe areas", GR_ICON_COUNT, v->show_safe, true); gr_hit_tip(p, L"Safe areas\nAction safe (93%) and title safe (90%): keep text inside the inner one so no screen crops it"); }
    if (g[3].r.w > gr_px(ui, 40.0f) && sc) {
        wchar_t info[120];
        swprintf(info, 120, L"%d \x00D7 %d \x00B7 %.4g fps \x00B7 %zu layer%ls", sc->w, sc->h, sc->fps.den ? (double)sc->fps.num / sc->fps.den : 0.0, sc->layers.count, sc->layers.count == 1 ? L"" : L"s");
        GrFont* f = font(ui, 400, 11.0f);
        const float tw = gr_font_width(f, info, -1);
        if (tw <= g[3].r.w) gr_text(ui->canvas, f, g[3].r.x + g[3].r.w - tw, roundf(y + (h + gr_font_cap(f)) * 0.5f), info, GR_C_TEXT_DIM, 0.0f);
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
    gr_scene_draw(ui, P, sc->id, st, true, 1.0f, &v->scratch);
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
            swprintf(tip, 120, L"Guide at %.0f px\nDrag to move it; drag it back onto its ruler to remove it", g->at);
            gr_hit_tip(p, tip);
        }
    /* The selected layer: its box and handles (a layer of this scene: nested ones are edited in their own) */
    const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    if (l) {
        const GrRectF lr = layer_screen(v, l);
        gr_canvas_frame(c, lr, 0, 0.0f, line * 1.5f, l->locked ? GR_C_WARN : GR_C_ACCENT);
        if (!l->locked)
            for (int h = 0; h < 8; ++h) {
                const GrRectF hr = handle_rect(ui, lr, h);
                gr_canvas_frame(c, hr, GR_RGB(0xFFFFFF), 0.0f, line, GR_C_ACCENT);
                gr_hit_add(p, gr_id(KIND_HANDLE, (uint32_t)h), hr, h == 4 || h == 6 ? GR_CURSOR_SIZENS : h == 5 || h == 7 ? GR_CURSOR_SIZEWE : GR_CURSOR_CROSS);
                gr_hit_tip(p, L"Resize\nCorners keep the shape (Shift frees it); Alt stops snapping");
            }
    }
    if (v->drag == DRAG_MOVE || v->drag == DRAG_SIZE) {
        if (v->guide_x >= 0.0f) gr_canvas_rect(c, (GrRectF){ roundf(st.x + v->guide_x * v->k), st.y, line, st.h }, GR_RGB(0xE06CB0), 0.0f);
        if (v->guide_y >= 0.0f) gr_canvas_rect(c, (GrRectF){ st.x, roundf(st.y + v->guide_y * v->k), st.w, line }, GR_RGB(0xE06CB0), 0.0f);
    }
    if (v->drag == DRAG_SCENE) gr_canvas_frame(c, st, GR_C_ACCENT_SOFT, 0.0f, line * 2.0f, GR_C_ACCENT);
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
    const float bar = gr_px(ui, BAR_DIP);
    draw_bar(v, ui, (GrRectF){ body.x, body.y, body.w, bar });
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
        const GrRectF rest = { body.x, top + th, body.w, h - th };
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
            if (P->scenes.items[i].id == v->scene) continue;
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
    if (g[2].r.w <= 0) { gr_popup_add(m, L"Cut", CMD_CUT, b && b->preview); gr_popup_add(m, L"Auto", CMD_AUTO, b && b->preview); }
    if (g[3].r.w <= 0) {
        gr_popup_heading(m, L"TRANSITION");
        for (int i = 0; i < 5; ++i) { GrPopItem* it = gr_popup_add(m, kTrans[i], CMD_TRANS + i, true); if (it) { it->checked = b && (int)b->trans == i; wcsncpy(it->tip, kTransTip[i], 199); } }
    }
    if (g[4].r.w <= 0) {
        gr_popup_heading(m, L"DURATION");
        static const int kMs[] = { 250, 500, 1000, 1500, 2000, 3000 };
        for (size_t i = 0; i < GR_COUNT(kMs); ++i) {
            wchar_t n[16]; swprintf(n, 16, L"%d ms", kMs[i]);
            GrPopItem* it = gr_popup_add(m, n, CMD_DUR + kMs[i] / 50, true);
            if (it) it->checked = b && fabsf(b->trans_ms - (float)kMs[i]) < 1.0f;
        }
    }
    if (g[6].r.w <= 0) gr_popup_add(m, L"Show program", CMD_OUT, true);
}

static void show_program(void) {
    GrBank* b = bank();
    GrPreviewSource s;
    memset(&s, 0, sizeof s);
    s.kind = GR_PREVIEW_SCENE;
    s.ext = 0;                                  /* the bank's program, as on air */
    swprintf(s.name, 128, L"%ls", b ? b->name : L"Program");
    swprintf(s.detail, 128, L"on air");
    gr_preview_show(&s);
}

static void add_guide(GrScene* sc, bool vertical, float at) {
    for (size_t i = 0; i < sc->guides.count; ++i) if (sc->guides.items[i].vertical == vertical && fabsf(sc->guides.items[i].at - at) < 0.5f) return;
    GrGuide g = { vertical, roundf(at) };
    gr_vec_push(&sc->guides, g);
}

static void run_cmd(Comp* v, int cmd) {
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
        case CMD_CUT: if (b) { gr_bank_cut(P, b); if (gr_studio_recording()) gr_studio_record(GR_ACT_CUT, b->name, "", L""); } break;
        case CMD_AUTO: if (b) { gr_bank_auto(P, b, gr_now()); if (gr_studio_recording()) gr_studio_record(GR_ACT_AUTO, b->name, "", L""); } break;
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
    (void)shift; (void)ctrl;
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    GrBank* b = bank();
    GrScene* sc = scene_of(v);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run_cmd(v, cmd); gr_panel_damage_all(p); return; }
    P->error[0] = 0;
    v->px = x; v->py = y;
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    if (kind == KIND_TAB) { v->tab = (int)idx; gr_panel_damage_all(p); return; }
    if (kind == KIND_SIDETAB) { v->side_tab = (int)idx; gr_panel_damage_all(p); return; }
    if (kind == KIND_SCENE && idx < P->scenes.count) {
        if (clicks == 2 && b) {     /* to preview, ready to take */
            gr_bank_preview(P, b, P->scenes.items[idx].id);
            if (gr_studio_recording()) gr_studio_record(GR_ACT_PREVIEW, P->scenes.items[idx].name, "", L"");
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
    if (kind == KIND_LAYER && sc && idx < sc->layers.count) { select_layer(v, sc->layers.items[idx].id); return; }
    if (kind == KIND_TRANS && b) { const GrProp* pr = gr_prop_find(GR_OBJ_BANK, "trans"); gr_prop_set_num(P, GR_OBJ_BANK, b, pr, idx); return; }
    if (kind == KIND_HANDLE && sc) {
        const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
        if (l) { v->drag = DRAG_SIZE; v->handle = (int)idx; v->start = *l; }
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
            if (!sc || !gr_rectf_has(v->r_stage, x, y)) { v->layer = 0; gr_select_object(GR_OBJ_SCENE, v->scene, 0); gr_panel_damage_all(p); return; }
            /* The top layer under the press; a second click on a stack goes to the one below */
            const float cx = to_cx(v, x), cy = to_cy(v, y);
            GrObjId hit = 0;
            for (size_t i = sc->layers.count; i-- > 0;) {
                const GrLayer* l = &sc->layers.items[i];
                if (!l->visible || cx < l->x || cy < l->y || cx >= l->x + l->w || cy >= l->y + l->h) continue;
                if (!hit) hit = l->id;
                if (clicks == 2 && l->id == v->layer) { hit = 0; continue; }
                if (clicks == 2 && !hit) { hit = l->id; break; }
                if (clicks != 2) break;
            }
            if (hit != v->layer) select_layer(v, hit);
            const GrLayer* l = gr_layer_get(sc, hit, NULL);
            if (l && !l->locked) { v->drag = DRAG_MOVE; v->start = *l; }
            if (!hit) gr_select_object(GR_OBJ_SCENE, v->scene, 0);
            return;
        }
        case HIT_TBAR: if (b && b->preview) { v->drag = DRAG_TBAR; gr_bank_tbar(P, b, (x - v->r_tbar.x) / fmaxf(1.0f, v->r_tbar.w)); } return;
        case HIT_DUR: if (b) { v->drag = DRAG_DUR; v->dur_from = b->trans_ms; } return;
        case HIT_SCROLL_S: gr_scroll_press(&v->s_scenes, &p->ui, v->r_scenes, y); return;
        case HIT_SCROLL_L: gr_scroll_press(&v->s_layers, &p->ui, v->r_layers, y); return;
        default: return;
    }
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    if (gr_id_kind(id) == KIND_SCENE && v->drag_scene && fabsf(y - v->py) + fabsf(x - v->px) > gr_px(&p->ui, 6.0f)) {
        v->drag = DRAG_SCENE;
        if (v->tab == 2) v->tab = 0;
        gr_panel_damage_all(p);
    }
    switch (v->drag) {
        case DRAG_MOVE: case DRAG_SIZE: drag_layer(v, x, y); gr_panel_damage_all(p); break;
        case DRAG_TBAR: { GrBank* b = bank(); if (b) gr_bank_tbar(P, b, (x - v->r_tbar.x) / fmaxf(1.0f, v->r_tbar.w)); break; }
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
    const int was = v->drag;
    v->drag = DRAG_NONE;
    v->guide_x = v->guide_y = -1.0f;
    const GrObjId dropped = v->drag_scene;
    v->drag_scene = 0;
    if (was == DRAG_SCENE) {
        if (gr_rectf_has(v->r_stage, x, y) && sc) added(v, gr_compose_nest(P, sc->id, dropped, to_cx(v, x), to_cy(v, y)));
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
    if (dropped && gr_id_kind(id) == KIND_SCENE && inside) {
        /* A click on a scene, not a drag: it is the one edited */
        v->scene = dropped;
        v->layer = 0;
        if (v->tab == 2) v->tab = 0;
        gr_select_object(GR_OBJ_SCENE, dropped, 0);
        gr_panel_damage_all(p);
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
    if (was == DRAG_TBAR) { if (gr_studio_recording() && b) { wchar_t n[16]; swprintf(n, 16, L"%g", b->running ? b->pos : 1.0); gr_studio_record(GR_ACT_TBAR, b->name, "", n); } return; }
    if (was == DRAG_DUR) return;
    if (!inside) return;
    wchar_t name[64];
    switch (id) {
        case HIT_CUT: run_cmd(v, CMD_CUT); break;
        case HIT_AUTO: run_cmd(v, CMD_AUTO); break;
        case HIT_DUR + 1: case HIT_DUR + 2:
            if (b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans_ms"), GR_MAX(0.0f, b->trans_ms + (id == HIT_DUR + 2 ? 100.0f : -100.0f)));
            break;
        case HIT_OUT: show_program(); break;
        case HIT_MORE: open_more(v, gr_hit_rect(p, HIT_MORE)); gr_panel_damage_all(p); break;
        case HIT_ADD: if (sc) { open_add(v, gr_hit_rect(p, HIT_ADD)); gr_panel_damage_all(p); } break;
        case HIT_LAYOUT: if (sc) { open_layout(v, gr_hit_rect(p, HIT_LAYOUT)); gr_panel_damage_all(p); } break;
        case HIT_GUIDES: if (sc) { open_guides(v, gr_hit_rect(p, HIT_GUIDES)); gr_panel_damage_all(p); } break;
        case HIT_SAFE: v->show_safe = !v->show_safe; gr_panel_damage_all(p); break;
        case HIT_NEW_SCENE: {
            for (int n = 1;; ++n) { swprintf(name, 64, L"Scene %d", n); if (!gr_scene_find(P, name)) break; }
            const GrScene* from = sc;
            GrScene* ns = gr_scene_add(P, name, from ? from->w : 1920, from ? from->h : 1080, from ? from->fps : (GrRate){ 60, 1 });
            if (ns) { v->scene = ns->id; v->layer = 0; gr_select_object(GR_OBJ_SCENE, ns->id, 0); }
            gr_panel_damage_all(p);
            break;
        }
        case HIT_UP: case HIT_DOWN: {
            size_t i;
            if (sc && gr_layer_get(sc, v->layer, &i)) gr_layer_move(P, sc, v->layer, (int)i + (id == HIT_UP ? 1 : -1));
            break;
        }
        case HIT_DEL_LAYER: if (sc && v->layer) { gr_layer_remove(P, sc, v->layer); v->layer = 0; gr_select_clear(); } break;
        default: break;
    }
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
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    switch (vk) {
        case VK_RETURN: run_cmd(v, CMD_CUT); return true;
        case VK_SPACE: run_cmd(v, CMD_AUTO); return true;
        case VK_DELETE: if (sc && l) { gr_layer_remove(P, sc, l->id); v->layer = 0; gr_select_clear(); } return true;
        case 'D': if (ctrl && sc) { GrScene* d = gr_scene_dup(P, sc->id); if (d) { v->scene = d->id; v->layer = 0; } gr_panel_damage_all(p); return true; } return false;
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: {
            if (!l || l->locked) return false;
            const float step = shift ? 10.0f : 1.0f;
            v->start = *l;
            set_rect(l, l->x + (vk == VK_LEFT ? -step : vk == VK_RIGHT ? step : 0.0f), l->y + (vk == VK_UP ? -step : vk == VK_DOWN ? step : 0.0f), l->w, l->h);
            return true;
        }
        default: return false;
    }
}

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Comp*)ctx)->panel); }

static void on_sel(void* ctx, const GrEvent* e) {
    Comp* v = (Comp*)ctx;
    (void)e;
    /* Selected elsewhere (a layer from a task's target, a scene): follow it */
    const GrSelection s = gr_selection();
    if (s.kind == GR_SEL_OBJECT && s.obj_type == GR_OBJ_LAYER && s.scene) { v->scene = s.scene; v->layer = s.obj; }
    gr_panel_damage_all(&v->panel);
}

GrPanel* gr_composer_panel_create(void) {
    Comp* v = (Comp*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->guide_x = v->guide_y = -1.0f;
    v->margin = v->show_guides = v->snap = v->show_safe = true;
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_sel, v);
    GrPanel* p = &v->panel;
    p->id = "composer";
    p->title = L"Scene Composer";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    return p;
}

void gr_composer_panel_destroy(GrPanel* p) {
    if (!p) return;
    Comp* v = comp_of(p);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_sel);
    gr_drawlist_free(&v->scratch);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
