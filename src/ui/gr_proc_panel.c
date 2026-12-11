#include "ui/gr_proc_panel.h"
#include "base/gr_events.h"
#include "scene/gr_paint.h"
#include "scene/gr_proc.h"
#include "scene/gr_studio.h"
#include "scene/gr_gradeedit.h"
#include "scene/gr_pictures.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include "ui/gr_gradeui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_ON = 1, HIT_RESET, HIT_SCROLL, HIT_LSCROLL, HIT_PICTURE };
enum { KIND_SLIDER = 1, KIND_DIAL, KIND_SWITCH, KIND_VALUE, KIND_SWATCH, KIND_PICK, KIND_ROW, KIND_CHECK, KIND_DUP, KIND_BIN, KIND_NEW, KIND_POP };
enum { CMD_ON, CMD_DUP, CMD_UP, CMD_DOWN, CMD_RESET, CMD_REMOVE };
/* What is selected, when not one of the layer's effects */
enum { AT_NONE = -1, AT_GRADE = -2 };
#define GRADE_ROW 100u
#define LIST_DIP  210.0f

typedef struct View {
    GrPanel   panel;
    GrObjId   scene, layer;             /* 0: nothing */
    int       at;                       /* the effect selected, or AT_NONE, AT_GRADE */
    int       sub, sub_pics;
    GrScroll  lscroll;                  /* the list's */
    GrRectF   list, set;                /* where the list and the settings are */
    float     rows_y, row_h;            /* the first effect in use's row */
    int       row, row_to;              /* a row being dragged, and where it would go (-1: none) */
    bool      dragging;
    GrGradeUi* grade;                   /* its source's curves, hue and levels */
    bool      pics;                     /* it has the picture kept for them */
    GrRectF   pic;
    wchar_t   title[96];
    GrScroll  scroll;
    GrRectF   body;
    GrRectF   r[GR_PROC_VALUES];        /* each slider's track, or its dial */
    float     px, py, from;             /* a drag: where and what it began at */
    bool      edited;                   /* the drag changed something */
    /* a value being typed */
    int       ed;                       /* which (-1: none) */
    GrTextBox box;
    GrRectF   r_ed;
    /* a colour being picked */
    int       pick;                     /* which (-1: none) */
    float     h, s, val;
    GrColor   was;
    GrRectF   r_sv, r_hue;
    GrPopup   pop;                      /* an effect's menu */
} View;

static View*      g_view;
static GrProcHost g_host;

static View* view_of(GrPanel* p) { return (View*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }
void gr_proc_panel_host(const GrProcHost* host) { g_host = *host; }

static GrLayer* layer_of(View* v) {
    GrProduction* P = gr_studio();
    GrScene* sc = v->layer ? gr_scene_get(P, v->scene) : NULL;
    GrLayer* l = sc ? gr_layer_get(sc, v->layer, NULL) : NULL;
    /* From Live to Preparation, or back: the same layer, as the draft has it or as it is live */
    GrScene* ed = gr_scene_get(P, gr_studio_edited());
    if (ed && v->scene != ed->id && v->layer) {
        GrObjId to = 0;
        if (l && ed->draft_of == v->scene) { for (size_t i = 0; i < ed->layers.count; ++i) if (ed->layers.items[i].origin == l->id) to = ed->layers.items[i].id; }
        else if (l && sc->draft_of == ed->id) to = l->origin;
        GrLayer* n = to ? gr_layer_get(ed, to, NULL) : NULL;
        if (n) { l = n; v->scene = ed->id; v->layer = to; v->ed = v->pick = -1; }
    }
    if (l && v->at >= gr_proc_count(l)) v->at = AT_NONE;
    return l;
}
static GrProc* proc_of(View* v) { GrLayer* l = layer_of(v); return l && v->at >= 0 ? &l->proc[v->at] : NULL; }

/* Has the layer a picture of a source, whose curves and levels can be set? */
static bool has_grade(const GrLayer* l) {
    GrPreviewSource as;
    const GrSource* s = l && l->kind == GR_LK_SOURCE ? gr_src_live(gr_studio(), l->source) : NULL;
    return s && gr_pictures_source(s, &as);
}
static GrObjId grade_source(const GrLayer* l, bool make) {
    GrPreviewSource as;
    const GrSource* s = gr_src_live(gr_studio(), l->source);
    return s && gr_pictures_source(s, &as) ? gr_grade_source(gr_studio(), as.res, as.path, make) : 0;
}
static bool grade_on(const GrLayer* l) {
    GrGrade g;
    gr_grade_of(gr_studio(), grade_source(l, false), &g);
    return g.lv.on && !gr_grade_neutral(&g);
}

static void name_it(View* v) {
    const GrLayer* l = layer_of(v);
    if (l && l->name[0]) swprintf(v->title, 96, L"Processors \x00B7 %.60ls", l->name);
    else wcscpy(v->title, L"Processors");
    v->panel.title = v->title;
}

static void pick_one(View* v, int at) {
    v->at = at;
    v->ed = v->pick = -1;
    v->scroll.pos = 0.0f;
    gr_panel_damage_all(&v->panel);
}

/* ---- Changing it: as any property, so tasks record it ---- */

static void set_num(View* v, const char* prop, double x) {
    GrLayer* l = layer_of(v);
    const GrProp* pr = gr_prop_find(GR_OBJ_LAYER, prop);
    if (!l || !pr || gr_prop_num(l, pr) == x) return;
    gr_prop_set_num(gr_studio(), GR_OBJ_LAYER, l, pr, x);
    v->edited = true;
}
static void tell(View* v, const char* prop) {
    const GrLayer* l = layer_of(v);
    const GrProp* pr = gr_prop_find(GR_OBJ_LAYER, prop);
    if (!l || !pr || !gr_studio_recording()) return;
    wchar_t path[160], val[64];
    gr_studio_layer_path(v->scene, v->layer, path, 160);
    gr_prop_get(l, pr, val, 64);
    gr_studio_record(GR_ACT_SET, path, pr->name, val);
}
static void set_value(View* v, int i, float x) {
    const GrProc* p = proc_of(v);
    if (!p) return;
    const GrProcValue* pv = &gr_proc_info(p->kind)->v[i];
    char prop[24];
    gr_proc_prop(v->at, i, prop);
    set_num(v, prop, GR_CLAMP(x, pv->lo, pv->hi));
}
static void color_prop(const View* v, int which, char* out) { snprintf(out, 24, "proc%d.%s", v->at + 1, which ? "color2" : "color"); }
static void set_color(View* v, int which, GrColor c) {
    GrLayer* l = layer_of(v);
    char prop[24];
    color_prop(v, which, prop);
    const GrProp* pr = gr_prop_find(GR_OBJ_LAYER, prop);
    wchar_t t[16];
    swprintf(t, 16, L"#%08X", c | 0xFF000000u);
    if (l && pr) { gr_prop_set(gr_studio(), GR_OBJ_LAYER, l, pr, t); v->edited = true; }
}

/* A slider's scale: sizes have more of it for the small ones, ratios are even in steps of how many times */
static float to_pos(const GrProcValue* pv, float x) {
    const float t = GR_CLAMP((x - pv->lo) / (pv->hi - pv->lo), 0.0f, 1.0f);
    if (pv->unit == GR_PU_PX) return sqrtf(t);
    if (pv->unit == GR_PU_X) return logf(fmaxf(x, pv->lo) / pv->lo) / logf(pv->hi / pv->lo);
    return t;
}
static float of_pos(const GrProcValue* pv, float t) {
    t = GR_CLAMP(t, 0.0f, 1.0f);
    float x = pv->unit == GR_PU_X ? pv->lo * powf(pv->hi / pv->lo, t) : pv->lo + (pv->hi - pv->lo) * (pv->unit == GR_PU_PX ? t * t : t);
    /* whole pixels and per cents */
    if (pv->unit == GR_PU_PX) x = pv->hi > 30.0f ? roundf(x) : roundf(x * 10.0f) / 10.0f;
    else if (pv->unit == GR_PU_PCT) x = roundf(x * 100.0f) / 100.0f;
    else if (pv->unit == GR_PU_EV || pv->unit == GR_PU_X) x = roundf(x * 20.0f) / 20.0f;
    else if (pv->unit == GR_PU_DEG) x = roundf(x);
    return GR_CLAMP(x, pv->lo, pv->hi);
}

/* ---- Drawing ---- */

static void value_text(View* v, GrUi* ui, int i, const GrProcValue* pv, float x, GrRectF r, bool dim) {
    GrPanel* p = &v->panel;
    const uint32_t id = gr_id(KIND_VALUE, (uint32_t)i);
    if (v->ed == i) { v->r_ed = r; gr_textbox(ui, p, id, r, &v->box, NULL, GR_ICON_COUNT, true); return; }
    wchar_t t[32];
    gr_proc_value_text(pv, x, t, 32);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (p->hot == id) gr_canvas_rect(ui->canvas, r, GR_C_HOVER, gr_px(ui, 4.0f));
    gr_text(ui->canvas, f, roundf(r.x + r.w - gr_px(ui, 6.0f) - gr_font_width(f, t, -1)), roundf(r.y + (r.h + gr_font_cap(f)) * 0.5f), t, dim ? GR_C_TEXT_DIM : GR_C_TEXT, 0.0f);
    gr_hit_add(p, id, r, GR_CURSOR_IBEAM);
    gr_hit_tip(p, L"Click to type a value");
}

static void slider(View* v, GrUi* ui, uint32_t id, GrRectF r, float pos, float zero, bool dim) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const float th = gr_px(ui, 3.0f), cy = r.y + r.h * 0.5f, knob = gr_px(ui, p->hot == id || p->active == id ? 6.0f : 5.0f);
    const float x0 = r.x + gr_px(ui, 6.0f), w = r.w - gr_px(ui, 12.0f);
    gr_canvas_rect(c, (GrRectF){ x0, roundf(cy - th * 0.5f), w, th }, GR_C_TRACK, th * 0.5f);
    const float a = x0 + w * fminf(pos, zero), b = x0 + w * fmaxf(pos, zero);
    gr_canvas_rect(c, (GrRectF){ a, roundf(cy - th * 0.5f), fmaxf(0.0f, b - a), th }, dim ? GR_C_TEXT_FAINT : GR_C_ACCENT, th * 0.5f);
    const float kx = x0 + w * pos;
    gr_canvas_rect(c, (GrRectF){ kx - knob, cy - knob, knob * 2.0f, knob * 2.0f }, dim ? GR_C_TEXT_DIM : GR_RGB(0xF2F0FA), knob);
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
}

static void dial(View* v, GrUi* ui, uint32_t id, GrRectF r, float deg, bool dim) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const float rad = r.w * 0.5f, a = deg * 3.14159265f / 180.0f, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    const float cx = r.x + rad, cy = r.y + rad;
    gr_canvas_frame(c, r, GR_C_FIELD, rad, line, p->hot == id || p->active == id ? GR_C_ACCENT_HI : GR_C_FIELD_LINE);
    for (int k = 0; k < 4; ++k) {       /* the quarters */
        const float q = (float)k * 1.57079633f, r0 = rad - gr_px(ui, 4.0f), r1 = rad - gr_px(ui, 2.0f);
        gr_canvas_line(c, cx + cosf(q) * r0, cy + sinf(q) * r0, cx + cosf(q) * r1, cy + sinf(q) * r1, line, GR_C_TEXT_FAINT);
    }
    gr_canvas_line(c, cx, cy, cx + cosf(a) * (rad - gr_px(ui, 6.0f)), cy + sinf(a) * (rad - gr_px(ui, 6.0f)), gr_px(ui, 2.0f), dim ? GR_C_TEXT_FAINT : GR_C_ACCENT);
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
}

/* The picker: the square and the strip of hues; returns the y below */
static float picker(View* v, GrUi* ui, GrColor col, float x, float y, float w) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    if (col != v->was) { v->was = col; gr_color_hsv(col, &v->h, &v->s, &v->val); }
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f)), rr = gr_px(ui, 6.0f);
    v->r_sv = (GrRectF){ x, y, w, gr_px(ui, 110.0f) };
    gr_canvas_gradient(c, v->r_sv, GR_RGB(0xFFFFFF), gr_color_of_hsv(v->h, 1.0f, 1.0f, 0xFF), gr_px(ui, 4.0f), GR_GRAD_ACROSS_DARKEN);
    const float mx = x + v->s * w, my = y + (1.0f - v->val) * v->r_sv.h;
    gr_canvas_frame(c, (GrRectF){ mx - rr, my - rr, rr * 2.0f, rr * 2.0f }, 0, rr, line * 2.0f, GR_RGB(0xFFFFFF));
    gr_hit_add(p, gr_id(KIND_PICK, 0), v->r_sv, GR_CURSOR_CROSS);
    gr_hit_tip(p, L"Saturation (across) and brightness (down)");
    y += v->r_sv.h + gr_px(ui, 8.0f);
    v->r_hue = (GrRectF){ roundf(x), y, roundf(w), gr_px(ui, 14.0f) };
    for (int s = 0; s < 6; ++s) {
        const float a = roundf(v->r_hue.x + v->r_hue.w * (float)s / 6.0f), b = roundf(v->r_hue.x + v->r_hue.w * (float)(s + 1) / 6.0f);
        gr_canvas_gradient(c, (GrRectF){ a, y, b - a, v->r_hue.h }, gr_color_of_hsv(60.0f * (float)s, 1, 1, 0xFF), gr_color_of_hsv(60.0f * (float)(s + 1), 1, 1, 0xFF), 0.0f, GR_GRAD_ACROSS);
    }
    const float hx = v->r_hue.x + v->r_hue.w * v->h / 360.0f;
    gr_canvas_frame(c, (GrRectF){ hx - gr_px(ui, 3.0f), y - line * 2.0f, gr_px(ui, 6.0f), v->r_hue.h + line * 4.0f }, 0, gr_px(ui, 2.0f), line * 2.0f, GR_RGB(0xFFFFFF));
    gr_hit_add(p, gr_id(KIND_PICK, 1), v->r_hue, GR_CURSOR_SIZEWE);
    gr_hit_tip(p, L"Hue");
    return y + v->r_hue.h + gr_px(ui, 12.0f);
}

/* ---- The list ---- */

static void check_box(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, bool on, const wchar_t* tip) {
    const float s = gr_px(ui, 15.0f);
    const GrRectF b = { roundf(r.x + (r.w - s) * 0.5f), roundf(r.y + (r.h - s) * 0.5f), s, s };
    gr_canvas_frame(ui->canvas, b, on ? GR_C_ACCENT : GR_C_FIELD, gr_px(ui, 3.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), p->hot == id ? GR_C_ACCENT_HI : on ? GR_C_ACCENT : GR_C_FIELD_LINE);
    if (on) gr_draw_icon(ui, GR_ICON_CHECK, b, 11.0f, GR_RGB(0xFFFFFF));
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
    gr_hit_tip(p, tip);
}

/* One row: its box, its name and, for those in use, what can be done with it */
static void list_row(View* v, GrUi* ui, GrRectF r, uint32_t row, uint32_t check, const wchar_t* label, const wchar_t* tip, bool on, bool sel, int at) {
    GrPanel* p = &v->panel;
    const uint32_t dup = gr_id(KIND_DUP, (uint32_t)GR_MAX(at, 0)), bin = gr_id(KIND_BIN, (uint32_t)GR_MAX(at, 0));
    const bool hot = p->hot == row || p->hot == check || (at >= 0 && (p->hot == dup || p->hot == bin));
    if (sel) gr_canvas_rect(ui->canvas, r, GR_C_SELECTED, 0.0f);
    else if (hot) gr_canvas_rect(ui->canvas, r, GR_C_HOVER, 0.0f);
    gr_hit_add(p, row, r, GR_CURSOR_HAND);
    gr_hit_tip(p, tip);
    const float pad = gr_px(ui, 8.0f), bw = gr_px(ui, 22.0f);
    check_box(ui, p, check, (GrRectF){ r.x + pad - gr_px(ui, 4.0f), r.y, bw, r.h }, on, on ? L"On\nUntick to see the layer without it (its settings are kept)" : L"Tick to use it");
    float right = r.x + r.w - pad;
    if (at >= 0 && (hot || sel)) {
        right -= bw;
        gr_icon_button(ui, p, bin, (GrRectF){ right, r.y + (r.h - bw) * 0.5f, bw, bw }, GR_ICON_TRASH, false);
        gr_hit_tip(p, L"Remove\nTakes it off the layer, with its settings");
        right -= bw;
        gr_icon_button(ui, p, dup, (GrRectF){ right, r.y + (r.h - bw) * 0.5f, bw, bw }, GR_ICON_PLUS, false);
        gr_hit_tip(p, L"Duplicate\nThe same one again right after it, with its settings");
    }
    GrFont* f = font(ui, sel ? 600 : 400, GR_LABEL_PX);
    const float x = r.x + pad + bw + gr_px(ui, 2.0f);
    gr_text(ui->canvas, f, x, roundf(r.y + (r.h + gr_font_cap(f)) * 0.5f), label, on || sel ? GR_C_TEXT : GR_C_TEXT_DIM, right - x - gr_px(ui, 4.0f));
}

static void list_head(GrUi* ui, GrRectF r, float* y, const wchar_t* t) {
    GrFont* f = font(ui, 600, 10.0f);
    gr_text(ui->canvas, f, r.x + gr_px(ui, 10.0f), roundf(*y + gr_px(ui, 18.0f)), t, GR_C_TEXT_FAINT, r.w - gr_px(ui, 20.0f));
    *y += gr_px(ui, 26.0f);
}

static void draw_list(View* v, GrUi* ui, GrRectF r) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrLayer* l = layer_of(v);
    v->list = r;
    v->rows_y = 0.0f;
    gr_canvas_rect(c, r, GR_C_CHROME, 0.0f);
    if (!l) return;
    const float rh = v->row_h = gr_px(ui, 28.0f);
    const int n = gr_proc_count(l);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(r));
    float y = r.y + gr_px(ui, 4.0f) - v->lscroll.pos;
    if (has_grade(l)) {
        list_row(v, ui, (GrRectF){ r.x, y, r.w, rh }, gr_id(KIND_ROW, GRADE_ROW), gr_id(KIND_CHECK, GRADE_ROW), L"Curves, hue and levels",
                 L"Curves, hue and levels\nThe colour of the source itself, before everything else: it changes wherever the source is used", grade_on(l), v->at == AT_GRADE, -1);
        y += rh;
    }
    wchar_t tip[260];
    if (n) {
        list_head(ui, r, &y, n > 1 ? L"IN USE, FIRST TO LAST" : L"IN USE");
        v->rows_y = y;
        for (int i = 0; i < n; ++i, y += rh) {
            const GrProcInfo* k = gr_proc_info(l->proc[i].kind);
            swprintf(tip, 260, L"%ls\n%ls. Drag it up or down to change when the picture goes through it", k->label, k->tip);
            list_row(v, ui, (GrRectF){ r.x, y, r.w, rh }, gr_id(KIND_ROW, (uint32_t)i), gr_id(KIND_CHECK, (uint32_t)i), k->label, tip, l->proc[i].on, v->at == i, i);
        }
        if (v->dragging && v->row >= 0 && v->row_to >= 0 && v->row_to != v->row) {
            const float line = fmaxf(2.0f, gr_px(ui, 2.0f));
            gr_canvas_rect(c, (GrRectF){ r.x, v->rows_y + rh * (float)(v->row_to + (v->row_to > v->row)) - line * 0.5f, r.w, line }, GR_C_ACCENT, 0.0f);
        }
    }
    list_head(ui, r, &y, n >= GR_PROCS ? L"NO ROOM FOR MORE THAN 8" : L"PROCESSORS");
    for (int k = GR_PROC_NONE + 1; k < GR_PROC_KINDS; ++k) {
        bool used = false;
        for (int i = 0; i < n; ++i) used |= l->proc[i].kind == k;
        if (used) continue;
        const GrProcInfo* pi = gr_proc_info(k);
        swprintf(tip, 260, L"%ls\n%ls. Click to use it", pi->label, pi->tip);
        list_row(v, ui, (GrRectF){ r.x, y, r.w, rh }, gr_id(KIND_NEW, (uint32_t)k), gr_id(KIND_NEW, (uint32_t)k | 0x100u), pi->label, tip, false, false, -1);
        y += rh;
    }
    v->lscroll.view = r.h;
    v->lscroll.content = y + gr_px(ui, 6.0f) + v->lscroll.pos - r.y;
    gr_scroll_clamp(&v->lscroll);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_LSCROLL, &v->lscroll, r);
}

/* ---- The source's curves, with its picture ---- */

static void centered(GrUi* ui, GrRectF r, const wchar_t* a, const wchar_t* b) {
    GrFont* fa = font(ui, 600, 13.0f), *fb = font(ui, 400, 11.5f);
    const float m = gr_px(ui, 16.0f), cy = r.y + r.h * 0.5f;
    const float wa = fminf(gr_font_width(fa, a, -1), r.w - m * 2.0f), wb = fminf(gr_font_width(fb, b, -1), r.w - m * 2.0f);
    gr_text(ui->canvas, fa, roundf(r.x + (r.w - wa) * 0.5f), roundf(cy - gr_px(ui, 4.0f)), a, GR_C_TEXT_DIM, r.w - m * 2.0f);
    gr_text(ui->canvas, fb, roundf(r.x + (r.w - wb) * 0.5f), roundf(cy + gr_px(ui, 16.0f)), b, GR_C_TEXT_FAINT, r.w - m * 2.0f);
}

static void draw_grade(View* v, GrUi* ui, GrRectF r) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrProduction* P = gr_studio();
    const GrLayer* l = layer_of(v);
    v->pics = true;
    gr_pictures_begin(GR_VIEW_PROCESSORS);
    gr_pictures_use(P, l->source);
    gr_pictures_end();
    GrRawPicture raw;
    ID3D11ShaderResourceView* srv = gr_pictures_raw(P, l->source, ui->dev, &raw);
    if (!srv || raw.w <= 0 || raw.h <= 0) { centered(ui, r, l->name, L"Waiting for its picture\x2026"); return; }
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(r));
    const GrRectF pic = gr_gradeui_layout_docked(v->grade, ui, r), tr = gr_gradeui_tabs_rect(v->grade);
    gr_gradeui_tabs(v->grade, ui, p, tr);
    gr_canvas_rect(c, (GrRectF){ r.x, tr.y + tr.h, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
    v->pic = pic;
    gr_canvas_rect(c, pic, GR_RGB(0x0B0B0E), 0.0f);
    const float k = fminf(pic.w / (float)raw.w, pic.h / (float)raw.h), w = floorf((float)raw.w * k), h = floorf((float)raw.h * k);
    gr_gradeui_signal(v->grade, raw.hdr, raw.peak);
    ID3D11ShaderResourceView* shown = gr_gradeui_picture(v->grade, ui, &raw.as, srv, raw.w, raw.h, raw.frame, k);
    const GrRectF at = { roundf(pic.x + (pic.w - w) * 0.5f), roundf(pic.y + (pic.h - h) * 0.5f), w, h };
    if (w > 1.0f && h > 1.0f) {
        gr_canvas_image(c, at, shown, (GrRectF){ 0, 0, 1, 1 }, 1.0f);
        gr_hit_add(p, HIT_PICTURE, at, GR_CURSOR_CROSS);    /* under the tools' hits: the picture itself */
    }
    gr_gradeui_draw(v->grade, ui, p, at);
    gr_canvas_clip(c, o);
}

static void let_go(View* v) { if (v->pics) { v->pics = false; gr_pictures_hide(GR_VIEW_PROCESSORS); } }

static void draw_settings(View* v, GrUi* ui, GrRectF body);

static void draw_body(GrPanel* p, GrUi* ui, GrRectF body);

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    draw_body(p, ui, body);
    gr_popup_draw(&view_of(p)->pop, ui, p, body);
}

static void draw_body(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    const GrLayer* l = layer_of(v);
    v->pic = (GrRectF){ 0, 0, 0, 0 };
    if (!l) {
        let_go(v);
        v->list = (GrRectF){ 0, 0, 0, 0 };
        v->set = body;
        centered(ui, body, v->layer ? L"This layer is gone" : L"No layer", L"Right-click a layer in the Scene Composer, then Processors");
        return;
    }
    if (v->at == AT_GRADE && !has_grade(l)) v->at = AT_NONE;
    /* The list at the left; narrow, above */
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f)), lw = gr_px(ui, LIST_DIP);
    GrRectF a = body, b = body;
    if (body.w >= lw + gr_px(ui, 240.0f)) {
        a.w = lw;
        b.x += lw + line; b.w -= lw + line;
        gr_canvas_rect(c, (GrRectF){ a.x + a.w, body.y, line, body.h }, GR_C_LINE, 0.0f);
    } else {
        a.h = roundf(body.h * 0.45f);
        b.y += a.h + line; b.h -= a.h + line;
        gr_canvas_rect(c, (GrRectF){ body.x, a.y + a.h, body.w, line }, GR_C_LINE, 0.0f);
    }
    v->set = b;
    draw_list(v, ui, a);
    if (v->at == AT_GRADE) { draw_grade(v, ui, b); return; }
    let_go(v);
    draw_settings(v, ui, b);
}

/* ---- The settings ---- */

static void draw_settings(View* v, GrUi* ui, GrRectF body) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    v->body = body;
    const GrProc* q = proc_of(v);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const float pad = gr_px(ui, GR_PAD), ch = gr_px(ui, GR_CONTROL_H);
    if (!q) { centered(ui, body, L"Tick a processor", L"Its settings show here"); return; }
    const GrProcInfo* k = gr_proc_info(q->kind);
    const bool dim = !q->on;
    const float x = body.x + pad, w = body.w - pad * 2.0f;
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(body));
    float y = body.y + gr_px(ui, 10.0f) - v->scroll.pos;
    gr_switch_row(ui, p, HIT_ON, (GrRectF){ x, y, w, ch }, k->label, q->on, true);
    gr_hit_tip(p, L"On\nOff, the picture passes through this effect as it came (the eye in the layer list)");
    y += ch + gr_px(ui, 2.0f);
    gr_text(c, font(ui, 400, 10.5f), x, roundf(y + gr_px(ui, 10.0f)), k->tip, GR_C_TEXT_FAINT, w);
    y += gr_px(ui, 26.0f);
    for (int i = 0; i < GR_PROC_VALUES && k->v[i].label; ++i) {
        const GrProcValue* pv = &k->v[i];
        wchar_t tip[240];
        swprintf(tip, 240, L"%ls\n%ls", pv->label, pv->tip);
        if (pv->unit == GR_PU_SWITCH) {
            gr_switch_row(ui, p, gr_id(KIND_SWITCH, (uint32_t)i), (GrRectF){ x, y, w, ch }, pv->label, q->v[i] >= 0.5f, q->on);
            gr_hit_tip(p, tip);
            y += ch + gr_px(ui, 6.0f);
            continue;
        }
        const float vw = gr_px(ui, 76.0f);
        if (pv->unit == GR_PU_DEG) {
            /* An angle: a dial, its value beside it */
            const float d = gr_px(ui, 44.0f);
            v->r[i] = (GrRectF){ x, y, d, d };
            dial(v, ui, gr_id(KIND_DIAL, (uint32_t)i), v->r[i], q->v[i], dim);
            swprintf(tip, 240, L"%ls\n%ls. Drag around; Shift: steps of 15\x00B0; double-click: back to the start", pv->label, pv->tip);
            gr_hit_tip(p, tip);
            gr_text(c, f, x + d + gr_px(ui, 12.0f), roundf(y + (d + gr_font_cap(f)) * 0.5f), pv->label, dim ? GR_C_TEXT_FAINT : GR_C_TEXT_DIM, w - d - vw - gr_px(ui, 16.0f));
            value_text(v, ui, i, pv, q->v[i], (GrRectF){ x + w - vw, y + (d - ch) * 0.5f, vw, ch }, dim);
            y += d + gr_px(ui, 10.0f);
            continue;
        }
        const float h = gr_px(ui, 20.0f);
        gr_text(c, f, x, roundf(y + (h + gr_font_cap(f)) * 0.5f), pv->label, dim ? GR_C_TEXT_FAINT : GR_C_TEXT_DIM, w - vw);
        value_text(v, ui, i, pv, q->v[i], (GrRectF){ x + w - vw, y, vw, h }, dim);
        y += h;
        /* filled from where it changes nothing */
        const float neutral = pv->lo < 0.0f ? 0.0f : pv->unit == GR_PU_X || (pv->unit == GR_PU_PCT && pv->def == 1.0f && pv->hi > 1.0f) ? 1.0f : pv->lo;
        v->r[i] = (GrRectF){ x - gr_px(ui, 6.0f), y, w + gr_px(ui, 12.0f), gr_px(ui, 18.0f) };
        slider(v, ui, gr_id(KIND_SLIDER, (uint32_t)i), v->r[i], to_pos(pv, q->v[i]), to_pos(pv, neutral), dim);
        swprintf(tip, 240, L"%ls\n%ls. Shift: slower; wheel: small steps; double-click: back to the start", pv->label, pv->tip);
        gr_hit_tip(p, tip);
        y += v->r[i].h + gr_px(ui, 8.0f);
    }
    for (int i = 0; i < 2; ++i) {
        if (!k->color[i]) continue;
        gr_text(c, f, x, roundf(y + (ch + gr_font_cap(f)) * 0.5f), k->color[i], dim ? GR_C_TEXT_FAINT : GR_C_TEXT_DIM, w * 0.5f);
        const float sw = gr_px(ui, 76.0f);
        const uint32_t id = gr_id(KIND_SWATCH, (uint32_t)i);
        const GrRectF r = { x + w - sw, y + gr_px(ui, 2.0f), sw, ch - gr_px(ui, 4.0f) };
        gr_canvas_frame(c, r, q->c[i] | 0xFF000000u, gr_px(ui, 4.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), p->hot == id || v->pick == i ? GR_C_ACCENT_HI : GR_C_FIELD_LINE);
        gr_hit_add(p, id, r, GR_CURSOR_HAND);
        gr_hit_tip(p, L"Click to pick the colour");
        y += ch + gr_px(ui, 6.0f);
        if (v->pick == i) y = picker(v, ui, q->c[i] | 0xFF000000u, x, y, w);
    }
    const float rw = gr_button_width(ui, L"Reset", GR_ICON_REFRESH);
    gr_button(ui, p, HIT_RESET, (GrRectF){ x + w - rw, y + gr_px(ui, 4.0f), rw, ch }, L"Reset", GR_ICON_REFRESH, false, true);
    gr_hit_tip(p, L"Reset\nEvery value back to where this effect starts");
    y += ch + gr_px(ui, 14.0f);
    v->scroll.view = body.h;
    v->scroll.content = y + v->scroll.pos - body.y;
    gr_scroll_clamp(&v->scroll);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, body);
}

/* ---- Input ---- */

static void set_on(View* v, int at, bool on) {
    const int keep = v->at;
    char prop[24];
    v->at = at;
    snprintf(prop, sizeof prop, "proc%d.on", at + 1);
    set_num(v, prop, on);
    tell(v, prop);
    v->at = keep;
}

static void add_kind(View* v, int kind) {
    GrLayer* l = layer_of(v);
    const int at = l ? gr_proc_add(gr_studio(), l, (GrProcKind)kind) : -1;
    if (at >= 0) pick_one(v, at);
}

static void remove_at(View* v, int at) {
    GrLayer* l = layer_of(v);
    if (!l) return;
    gr_proc_remove(gr_studio(), l, at);
    gr_proc_panel_moved(v->layer, at, -1);
}

static void toggle_grade(View* v) {
    GrLayer* l = layer_of(v);
    if (!l) return;
    const bool on = grade_on(l);
    const GrObjId s = grade_source(l, true);
    if (s) gr_grade_set_bypass(gr_studio(), s, on);
    if (!on) pick_one(v, AT_GRADE);
}

static void pick_at(View* v, int part, float x, float y) {
    if (v->pick < 0) return;
    if (part == 0) {
        v->s = GR_CLAMP((x - v->r_sv.x) / fmaxf(1.0f, v->r_sv.w), 0.0f, 1.0f);
        v->val = GR_CLAMP(1.0f - (y - v->r_sv.y) / fmaxf(1.0f, v->r_sv.h), 0.0f, 1.0f);
    } else v->h = GR_CLAMP((x - v->r_hue.x) / fmaxf(1.0f, v->r_hue.w), 0.0f, 0.9999f) * 360.0f;
    v->was = gr_color_of_hsv(v->h, v->s, v->val, 0xFF);     /* a grey keeps its hue */
    set_color(v, v->pick, v->was);
    gr_panel_damage_all(&v->panel);
}

static void commit(View* v) {
    if (v->ed < 0) return;
    const int i = v->ed;
    v->ed = -1;
    const GrProc* q = proc_of(v);
    wchar_t* end;
    float x = (float)wcstod(v->box.text, &end);
    if (q && end != v->box.text) {
        char prop[24];
        if (gr_proc_info(q->kind)->v[i].unit == GR_PU_PCT) x /= 100.0f;
        set_value(v, i, x);
        gr_proc_prop(v->at, i, prop);
        tell(v, prop);
    }
    gr_panel_damage_all(&v->panel);
}

static void slide_to(View* v, int i, float x) {
    const GrProc* q = proc_of(v);
    if (!q || i >= GR_PROC_VALUES) return;
    const GrProcValue* pv = &gr_proc_info(q->kind)->v[i];
    const float m = gr_px(&v->panel.ui, 6.0f), w = fmaxf(1.0f, v->r[i].w - m * 2.0f);
    float t = (x - v->r[i].x - m) / w;
    if (GetKeyState(VK_SHIFT) < 0) t = to_pos(pv, v->from) + (x - v->px) / w * 0.15f;      /* slower, from where it was */
    else if (pv->lo < 0.0f && fabsf(t - to_pos(pv, 0.0f)) * w < gr_px(&v->panel.ui, 3.0f)) t = to_pos(pv, 0.0f);   /* zero is sticky */
    set_value(v, i, of_pos(pv, t));
}

/* ---- An effect's menu ---- */

static void shift_to(View* v, int to) {
    GrLayer* l = layer_of(v);
    const int from = v->at;
    if (!l || from < 0 || to < 0 || to >= gr_proc_count(l)) return;
    gr_proc_move(gr_studio(), l, from, to);
    gr_proc_panel_moved(v->layer, from, to);
}

static void run(View* v, int cmd) {
    GrLayer* l = layer_of(v);
    if (!l || v->at < 0) return;
    switch (cmd) {
        case CMD_ON: set_on(v, v->at, !l->proc[v->at].on); break;
        case CMD_DUP: { const int at = gr_proc_dup(gr_studio(), l, v->at); if (at >= 0) pick_one(v, at); break; }
        case CMD_UP: shift_to(v, v->at - 1); break;
        case CMD_DOWN: shift_to(v, v->at + 1); break;
        case CMD_RESET: gr_proc_reset(gr_studio(), l, v->at); break;
        case CMD_REMOVE: remove_at(v, v->at); break;
        default: break;
    }
}

static void context(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    GrLayer* l = layer_of(v);
    const uint32_t kind = gr_id_kind(id), i = gr_id_index(id);
    gr_popup_close(&v->pop);
    gr_panel_damage_all(p);
    if (!l || (kind != KIND_ROW && kind != KIND_CHECK && kind != KIND_DUP && kind != KIND_BIN) || i == GRADE_ROW || (int)i >= gr_proc_count(l)) return;
    pick_one(v, (int)i);
    gr_popup_open(&v->pop, KIND_POP, (GrRectF){ x, y, 1.0f, 1.0f }, 0);
    GrPopItem* it = gr_popup_add(&v->pop, L"On", CMD_ON, true);
    if (it) it->checked = l->proc[i].on;
    it = gr_popup_add(&v->pop, L"Duplicate", CMD_DUP, true);
    if (it) { it->icon = GR_ICON_DUPLICATE; wcscpy(it->detail, L"Ctrl+D"); }
    it = gr_popup_add(&v->pop, L"Up", CMD_UP, i > 0);
    if (it) { it->icon = GR_ICON_ARROW_UP; wcscpy(it->detail, L"Ctrl+\x2191"); }
    it = gr_popup_add(&v->pop, L"Down", CMD_DOWN, (int)i + 1 < gr_proc_count(l));
    if (it) { it->icon = GR_ICON_ARROW_DOWN; wcscpy(it->detail, L"Ctrl+\x2193"); }
    it = gr_popup_add(&v->pop, L"Reset", CMD_RESET, true);
    if (it) it->icon = GR_ICON_REFRESH;
    it = gr_popup_add(&v->pop, L"Delete", CMD_REMOVE, true);
    if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->detail, L"Del"); }
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    View* v = view_of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run(v, cmd); gr_panel_damage_all(p); return; }
    const uint32_t kind = gr_id_kind(id);
    v->row = v->row_to = -1;
    v->dragging = false;
    if (gr_gradeui_owns(id)) { if (layer_of(v)) gr_gradeui_press(v->grade, p, id, x, y, clicks, ctrl); gr_panel_damage_all(p); return; }
    if (id == HIT_LSCROLL) { gr_scroll_press(&v->lscroll, &p->ui, v->list, y); return; }
    if (kind == KIND_ROW) {
        if (v->ed >= 0) commit(v);
        const uint32_t r = gr_id_index(id);
        pick_one(v, r == GRADE_ROW ? AT_GRADE : (int)r);
        v->py = y;
        if (r != GRADE_ROW) v->row = (int)r;
        return;
    }
    const GrProc* q = proc_of(v);
    if (!q) return;
    const int i = (int)gr_id_index(id);
    if (v->ed >= 0 && !(kind == KIND_VALUE && i == v->ed)) commit(v);
    v->px = x; v->py = y;
    v->edited = false;
    const GrProcInfo* k = gr_proc_info(q->kind);
    if (id == HIT_SCROLL) { gr_scroll_press(&v->scroll, &p->ui, v->body, y); return; }
    if ((kind == KIND_SLIDER || kind == KIND_DIAL) && i < GR_PROC_VALUES) {
        if (clicks == 2) {
            char prop[24];
            set_value(v, i, k->v[i].def);
            p->active = GR_HIT_NONE;                        /* not dragged on from there */
            gr_proc_prop(v->at, i, prop);
            tell(v, prop);
            return;
        }
        v->from = q->v[i];
        if (kind == KIND_SLIDER && !shift) slide_to(v, i, x);
        return;
    }
    if (kind == KIND_VALUE && i < GR_PROC_VALUES) {
        if (v->ed == i) { gr_textbox_click(&v->box, &p->ui, v->r_ed, x, shift, clicks); gr_panel_damage_all(p); return; }
        wchar_t t[32];
        swprintf(t, 32, L"%g", k->v[i].unit == GR_PU_PCT ? roundf(q->v[i] * 1000.0f) / 10.0f : q->v[i]);
        gr_textbox_set(&v->box, t);
        v->box.anchor = 0;
        v->box.caret = v->box.len;
        v->ed = i;
        gr_panel_damage_all(p);
        return;
    }
    if (kind == KIND_PICK) pick_at(v, i, x, y);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    const uint32_t kind = gr_id_kind(id);
    const int i = (int)gr_id_index(id);
    if (gr_gradeui_owns(id)) { gr_gradeui_drag(v->grade, p, id, x, y); return; }
    if (id == HIT_SCROLL) { if (gr_scroll_drag(&v->scroll, &p->ui, v->body, y)) gr_panel_damage_all(p); return; }
    if (id == HIT_LSCROLL) { if (gr_scroll_drag(&v->lscroll, &p->ui, v->list, y)) gr_panel_damage_all(p); return; }
    if (kind == KIND_ROW && v->row >= 0) {
        const GrLayer* l = layer_of(v);
        if (!l || (!v->dragging && fabsf(y - v->py) < gr_px(&p->ui, 5.0f))) return;
        v->dragging = true;
        /* the row's middle decides which place it is over */
        v->row_to = GR_CLAMP((int)floorf((y - v->rows_y) / fmaxf(1.0f, v->row_h)), 0, gr_proc_count(l) - 1);
        gr_panel_damage_all(p);
        return;
    }
    if (kind == KIND_SLIDER) slide_to(v, i, x);
    else if (kind == KIND_PICK) pick_at(v, i, x, y);
    else if (kind == KIND_DIAL && i < GR_PROC_VALUES) {
        const float cx = v->r[i].x + v->r[i].w * 0.5f, cy = v->r[i].y + v->r[i].h * 0.5f;
        if (fabsf(x - v->px) + fabsf(y - v->py) < gr_px(&p->ui, 3.0f) && !v->edited) return;
        float a = roundf(atan2f(y - cy, x - cx) * 180.0f / 3.14159265f);
        if (GetKeyState(VK_SHIFT) < 0) a = roundf(a / 15.0f) * 15.0f;
        set_value(v, i, a);
    }
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    View* v = view_of(p);
    (void)x; (void)y;
    GrLayer* l = layer_of(v);
    const uint32_t kind = gr_id_kind(id);
    const int i = (int)gr_id_index(id);
    char prop[24];
    if (gr_gradeui_owns(id)) { gr_gradeui_release(v->grade); gr_panel_damage_all(p); return; }
    if (v->dragging) {
        if (l && v->row_to >= 0 && v->row_to != v->row) { gr_proc_move(gr_studio(), l, v->row, v->row_to); gr_proc_panel_moved(v->layer, v->row, v->row_to); }
        v->dragging = false;
        v->row = v->row_to = -1;
        gr_panel_damage_all(p);
        return;
    }
    v->row = -1;
    if (v->edited && (kind == KIND_SLIDER || kind == KIND_DIAL)) { gr_proc_prop(v->at, i, prop); tell(v, prop); }
    if (v->edited && kind == KIND_PICK) { color_prop(v, v->pick, prop); tell(v, prop); }
    v->edited = false;
    if (!inside || !l) return;
    if (kind == KIND_CHECK) { if ((uint32_t)i == GRADE_ROW) toggle_grade(v); else if (i < gr_proc_count(l)) { set_on(v, i, !l->proc[i].on); if (l->proc[i].on) pick_one(v, i); } }
    else if (kind == KIND_NEW) add_kind(v, i & 0xFF);
    else if (kind == KIND_DUP) { const int at = gr_proc_dup(gr_studio(), l, i); if (at >= 0) pick_one(v, at); }
    else if (kind == KIND_BIN) remove_at(v, i);
    else if (v->at < 0) ;
    else if (id == HIT_ON) { snprintf(prop, sizeof prop, "proc%d.on", v->at + 1); set_num(v, prop, !l->proc[v->at].on); tell(v, prop); }
    else if (id == HIT_RESET) gr_proc_reset(gr_studio(), l, v->at);
    else if (kind == KIND_SWITCH && i < GR_PROC_VALUES) { gr_proc_prop(v->at, i, prop); set_num(v, prop, l->proc[v->at].v[i] < 0.5f); tell(v, prop); }
    else if (kind == KIND_SWATCH) { v->pick = v->pick == i ? -1 : i; v->was = 0; }
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    View* v = view_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    const uint32_t id = gr_hit_at(p, x, y, NULL), kind = gr_id_kind(id);
    const GrProc* q = proc_of(v);
    const int i = (int)gr_id_index(id);
    if (q && (kind == KIND_SLIDER || kind == KIND_DIAL || kind == KIND_VALUE) && i < GR_PROC_VALUES) {
        const GrProcValue* pv = &gr_proc_info(q->kind)->v[i];
        const float step = pv->unit == GR_PU_PX ? (pv->hi > 30.0f ? 1.0f : 0.1f) : pv->unit == GR_PU_DEG ? 1.0f : pv->unit == GR_PU_EV || pv->unit == GR_PU_X ? 0.05f : 0.01f;
        set_value(v, i, roundf((q->v[i] + (dy > 0 ? -step : step)) / step) * step);
        return true;
    }
    if (!gr_scroll_by(gr_rectf_has(v->list, x, y) ? &v->lscroll : &v->scroll, dy)) return false;
    gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    View* v = view_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (v->ed < 0) {
        if (v->at == AT_GRADE && gr_gradeui_key(v->grade, p, vk)) return true;
        GrLayer* l = layer_of(v);
        if (!l) return false;
        if (vk == VK_DELETE && v->at >= 0) { remove_at(v, v->at); return true; }
        if (vk == 'D' && ctrl && v->at >= 0) { const int at = gr_proc_dup(gr_studio(), l, v->at); if (at >= 0) pick_one(v, at); return true; }
        if (ctrl && (vk == VK_UP || vk == VK_DOWN) && v->at >= 0) { shift_to(v, v->at + (vk == VK_UP ? -1 : 1)); return true; }
        if (vk == VK_UP && v->at > 0) { pick_one(v, v->at - 1); return true; }
        if (vk == VK_DOWN && v->at >= 0 && v->at + 1 < gr_proc_count(l)) { pick_one(v, v->at + 1); return true; }
        return false;
    }
    if (vk == VK_RETURN) { commit(v); return true; }
    if (vk == VK_ESCAPE) { v->ed = -1; gr_panel_damage_all(p); return true; }
    bool moved = false;
    if (gr_textbox_key(&v->box, vk, ctrl, shift, &moved) || moved) gr_panel_damage_all(p);
    return true;
}
static bool chr(GrPanel* p, wchar_t c) {
    View* v = view_of(p);
    if (v->ed < 0) return false;
    if (gr_textbox_char(&v->box, c)) gr_panel_damage_all(p);
    return true;
}

static void on_studio(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    name_it(v);
    if (v->panel.shown) gr_panel_damage_all(&v->panel);
}

static void on_pictures(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (v->panel.shown && v->at == AT_GRADE) gr_panel_damage(&v->panel, v->pic.w > 0.0f ? v->pic : v->set);
}

static void visible(GrPanel* p, bool on) {
    View* v = view_of(p);
    if (on) { gr_panel_damage_all(p); return; }
    v->ed = -1;
    let_go(v);
}

static void move(GrPanel* p, float x, float y, bool inside) {
    View* v = view_of(p);
    if (v->at == AT_GRADE && gr_gradeui_move(v->grade, x, y, inside)) gr_panel_damage_all(p);
}

/* ---- The window ---- */

void gr_proc_panel_show(GrObjId scene, GrObjId layer, int at) {
    View* v = g_view;
    if (!v) return;
    const bool same = v->layer == layer && v->scene == scene;
    v->scene = scene;
    v->layer = layer;
    if (at >= 0) pick_one(v, at);
    else if (!same) {
        const GrLayer* l = layer_of(v);
        v->lscroll.pos = 0.0f;
        pick_one(v, l && gr_proc_count(l) ? 0 : AT_NONE);
    }
    name_it(v);
    if (g_host.open) g_host.open(g_host.ctx, &v->panel, true);
    gr_panel_damage_all(&v->panel);
}

void gr_proc_panel_moved(GrObjId layer, int from, int to) {
    View* v = g_view;
    if (!v || v->layer != layer || v->at < 0) return;
    if (v->at == from) v->at = to >= 0 ? to : AT_NONE;
    else if (v->at > from && (to < 0 || v->at <= to)) v->at--;
    else if (to >= 0 && v->at < from && v->at >= to) v->at++;
    v->ed = v->pick = -1;
    gr_panel_damage_all(&v->panel);
}

GrPanel* gr_proc_panel_create(void) {
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->grade = gr_gradeui_create();
    if (!v->grade) { free(v); return NULL; }
    gr_gradeui_dock(v->grade);
    v->ed = v->pick = v->row = v->row_to = -1;
    v->at = AT_NONE;
    v->sub = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_pics = gr_event_subscribe(gr_pictures_topic(), on_pictures, v);
    GrPanel* p = &v->panel;
    p->id = "processors";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->visible = visible;
    p->move = move;
    p->context = context;
    g_view = v;
    name_it(v);
    return p;
}

void gr_proc_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    if (g_view == v) g_view = NULL;
    gr_event_unsubscribe(v->sub);
    gr_event_unsubscribe(v->sub_pics);
    let_go(v);
    gr_gradeui_destroy(v->grade);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
