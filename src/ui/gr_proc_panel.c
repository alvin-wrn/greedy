#include "ui/gr_proc_panel.h"
#include "base/gr_events.h"
#include "scene/gr_paint.h"
#include "scene/gr_proc.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_ON = 1, HIT_RESET, HIT_SCROLL };
enum { KIND_SLIDER = 1, KIND_DIAL, KIND_SWITCH, KIND_VALUE, KIND_SWATCH, KIND_PICK };

typedef struct View {
    GrPanel   panel;
    GrObjId   scene, layer;             /* 0: nothing */
    int       at;                       /* the effect */
    uint32_t  shown;                    /* when it was last given something to show */
    int       sub;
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
} View;

static View*      g_views[GR_PROC_PANELS];
static GrProcHost g_host;
static uint32_t   g_count;

static View* view_of(GrPanel* p) { return (View*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }
void gr_proc_panel_host(const GrProcHost* host) { g_host = *host; }

static GrLayer* layer_of(View* v) {
    GrScene* sc = v->layer ? gr_scene_get(gr_studio(), v->scene) : NULL;
    GrLayer* l = sc ? gr_layer_get(sc, v->layer, NULL) : NULL;
    return l && v->at < gr_proc_count(l) ? l : NULL;
}
static GrProc* proc_of(View* v) { GrLayer* l = layer_of(v); return l ? &l->proc[v->at] : NULL; }

static void name_it(View* v) {
    const GrLayer* l = layer_of(v);
    if (l) swprintf(v->title, 96, l->name[0] ? L"%ls \x00B7 %.60ls" : L"%ls", gr_proc_info(l->proc[v->at].kind)->label, l->name);
    else wcscpy(v->title, L"Effect");
    v->panel.title = v->title;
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

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    v->body = body;
    const GrProc* q = proc_of(v);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const float pad = gr_px(ui, GR_PAD), ch = gr_px(ui, GR_CONTROL_H);
    if (!q) {
        gr_text(c, f, body.x + pad, body.y + gr_px(ui, 26.0f), L"Nothing to show", GR_C_TEXT_DIM, body.w - pad * 2.0f);
        gr_text(c, f, body.x + pad, body.y + gr_px(ui, 44.0f), L"Click an effect under a layer to open it.", GR_C_TEXT_FAINT, body.w - pad * 2.0f);
        return;
    }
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

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    View* v = view_of(p);
    (void)ctrl;
    const GrProc* q = proc_of(v);
    if (!q) return;
    const uint32_t kind = gr_id_kind(id);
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
    if (id == HIT_SCROLL) { if (gr_scroll_drag(&v->scroll, &p->ui, v->body, y)) gr_panel_damage_all(p); return; }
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
    if (v->edited && (kind == KIND_SLIDER || kind == KIND_DIAL)) { gr_proc_prop(v->at, i, prop); tell(v, prop); }
    if (v->edited && kind == KIND_PICK) { color_prop(v, v->pick, prop); tell(v, prop); }
    v->edited = false;
    if (!inside || !l) return;
    if (id == HIT_ON) { snprintf(prop, sizeof prop, "proc%d.on", v->at + 1); set_num(v, prop, !l->proc[v->at].on); tell(v, prop); }
    else if (id == HIT_RESET) gr_proc_reset(gr_studio(), l, v->at);
    else if (kind == KIND_SWITCH && i < GR_PROC_VALUES) { gr_proc_prop(v->at, i, prop); set_num(v, prop, l->proc[v->at].v[i] < 0.5f); tell(v, prop); }
    else if (kind == KIND_SWATCH) { v->pick = v->pick == i ? -1 : i; v->was = 0; }
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    View* v = view_of(p);
    const uint32_t id = gr_hit_at(p, x, y, NULL), kind = gr_id_kind(id);
    const GrProc* q = proc_of(v);
    const int i = (int)gr_id_index(id);
    if (q && (kind == KIND_SLIDER || kind == KIND_DIAL || kind == KIND_VALUE) && i < GR_PROC_VALUES) {
        const GrProcValue* pv = &gr_proc_info(q->kind)->v[i];
        const float step = pv->unit == GR_PU_PX ? (pv->hi > 30.0f ? 1.0f : 0.1f) : pv->unit == GR_PU_DEG ? 1.0f : pv->unit == GR_PU_EV || pv->unit == GR_PU_X ? 0.05f : 0.01f;
        set_value(v, i, roundf((q->v[i] + (dy > 0 ? -step : step)) / step) * step);
        return true;
    }
    if (!gr_scroll_by(&v->scroll, dy)) return false;
    gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    View* v = view_of(p);
    if (v->ed < 0) return false;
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

static void visible(GrPanel* p, bool on) { if (!on) view_of(p)->ed = -1; }

/* ---- The windows ---- */

/* As draw lays it out, with its tab and, for a colour, room for its picker */
static float height_of(View* v) {
    const GrProc* q = proc_of(v);
    if (!q) return 200.0f;
    const GrProcInfo* k = gr_proc_info(q->kind);
    float h = GR_TAB_H + 10.0f + GR_CONTROL_H + 2.0f + 26.0f + GR_CONTROL_H + 14.0f + 12.0f;
    for (int i = 0; i < GR_PROC_VALUES && k->v[i].label; ++i) h += k->v[i].unit == GR_PU_SWITCH ? GR_CONTROL_H + 6.0f : k->v[i].unit == GR_PU_DEG ? 54.0f : 46.0f;
    for (int i = 0; i < 2; ++i) if (k->color[i]) h += GR_CONTROL_H + 6.0f;
    if (k->color[0] || k->color[1]) h += 144.0f;
    return h;
}

static bool is_open(View* v) { return g_host.is_open && g_host.is_open(g_host.ctx, &v->panel); }

void gr_proc_panel_show(GrObjId scene, GrObjId layer, int at) {
    View* best = NULL;
    uint32_t best_age = 0;
    for (int i = 0; i < GR_PROC_PANELS; ++i) {
        View* v = g_views[i];
        if (!v) continue;
        const bool open = is_open(v);
        if (open && v->layer == layer && v->at == at) { best = v; break; }
        const uint32_t age = open ? v->shown + 1u : 0u;         /* a closed one first, then the oldest */
        if (!best || age < best_age) { best = v; best_age = age; }
    }
    if (!best) return;
    best->scene = scene;
    best->layer = layer;
    best->at = at;
    best->ed = best->pick = -1;
    best->scroll.pos = 0.0f;
    best->shown = ++g_count;
    name_it(best);
    if (g_host.open) g_host.open(g_host.ctx, &best->panel, true, height_of(best));
    gr_panel_damage_all(&best->panel);
}

void gr_proc_panel_moved(GrObjId layer, int from, int to) {
    for (int i = 0; i < GR_PROC_PANELS; ++i) {
        View* v = g_views[i];
        if (!v || v->layer != layer) continue;
        if (v->at == from) {
            if (to >= 0) v->at = to;
            else { v->layer = 0; if (g_host.open && is_open(v)) g_host.open(g_host.ctx, &v->panel, false, 0.0f); }
        }
        else if (v->at > from && (to < 0 || v->at <= to)) v->at--;
        else if (to >= 0 && v->at < from && v->at >= to) v->at++;
        name_it(v);
    }
}

GrPanel* gr_proc_panel_create(int i) {
    static const char* const kIds[GR_PROC_PANELS] = { "effect1", "effect2", "effect3", "effect4" };
    if (i < 0 || i >= GR_PROC_PANELS) return NULL;
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->ed = v->pick = -1;
    v->sub = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    GrPanel* p = &v->panel;
    p->id = kIds[i];
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->visible = visible;
    g_views[i] = v;
    name_it(v);
    return p;
}

void gr_proc_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    for (int i = 0; i < GR_PROC_PANELS; ++i) if (g_views[i] == v) g_views[i] = NULL;
    gr_event_unsubscribe(v->sub);
    gr_panel_free(p);
    free(v);
}
