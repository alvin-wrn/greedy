#include "ui/gr_videoproc_panel.h"
#include "base/gr_events.h"
#include "media/gr_preview.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_gradeui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Proc {
    GrPanel         panel;
    GrPreviewSource src;
    GrGradeUi*      grade;
    int             sub, sub_studio;
    bool            watching;
    GrRectF         pic;
} Proc;

static Proc* proc_of(GrPanel* p) { return (Proc*)p->ctx; }

static bool is_picture(int kind) {
    return kind == GR_PREVIEW_SCREEN || kind == GR_PREVIEW_WINDOW || kind == GR_PREVIEW_CAMERA || kind == GR_PREVIEW_VIDEO || kind == GR_PREVIEW_IMAGE;
}

static void follow(Proc* v) {
    const bool on = v->panel.shown;
    if (on != v->watching) { v->watching = on; gr_preview_watch(on); }
}

static void on_preview(void* ctx, const GrEvent* e) {
    Proc* v = (Proc*)ctx;
    if (e->a == GR_PREVIEW_SOURCE) { gr_preview_get(&v->src); gr_panel_damage_all(&v->panel); }
    else if (is_picture(v->src.kind)) gr_panel_damage(&v->panel, v->pic);
}

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Proc*)ctx)->panel); }

static void centered(GrUi* ui, GrRectF r, const wchar_t* title, const wchar_t* text) {
    GrFont* fb = gr_font_get(ui->fonts, GR_FONT_UI, 600, 13.0f * ui->scale), *f = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.5f * ui->scale);
    if (!fb || !f) return;
    const float cy = r.y + r.h * 0.5f, m = gr_px(ui, 20.0f);
    const float w1 = fminf(gr_font_width(fb, title, -1), r.w - m * 2.0f), w2 = fminf(gr_font_width(f, text, -1), r.w - m * 2.0f);
    gr_text(ui->canvas, fb, roundf(r.x + (r.w - w1) * 0.5f), roundf(cy - gr_px(ui, 4.0f)), title, GR_C_TEXT_DIM, r.w - m * 2.0f);
    gr_text(ui->canvas, f, roundf(r.x + (r.w - w2) * 0.5f), roundf(cy + gr_px(ui, 16.0f)), text, GR_C_TEXT_FAINT, r.w - m * 2.0f);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Proc* v = proc_of(p);
    GrCanvas* c = ui->canvas;
    follow(v);
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    int pw = 0, ph = 0;
    ID3D11ShaderResourceView* srv = is_picture(v->src.kind) ? gr_preview_picture(ui->dev, &pw, &ph) : NULL;
    if (!is_picture(v->src.kind)) {
        centered(ui, body, L"No picture source", L"Double-click a picture in I/O or Media");
        return;
    }
    if (!srv || pw <= 0 || ph <= 0) { centered(ui, body, v->src.name, L"Waiting for the picture\x2026"); return; }
    /* The source's name above the tabs' row, on the right of it */
    const GrRectF pic = gr_gradeui_layout_docked(v->grade, ui, body);
    const GrRectF tr = gr_gradeui_tabs_rect(v->grade);
    gr_gradeui_tabs(v->grade, ui, p, tr);
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.0f * ui->scale);
    const float nx = tr.x + tr.w + gr_px(ui, 14.0f), room = body.x + body.w - gr_px(ui, 10.0f) - nx;
    if (f && room > gr_px(ui, 40.0f)) {
        const float tw = fminf(gr_font_width(f, v->src.name, -1), room);
        gr_text(c, f, body.x + body.w - gr_px(ui, 10.0f) - tw, roundf(tr.y + (tr.h + gr_font_cap(f)) * 0.5f), v->src.name, GR_C_TEXT_FAINT, room);
    }
    gr_canvas_rect(c, (GrRectF){ body.x, tr.y + tr.h, body.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
    /* The picture, fitted in its part, processed at the size it shows */
    v->pic = pic;
    gr_canvas_rect(c, pic, GR_RGB(0x0B0B0E), 0.0f);
    const float k = fminf(pic.w / (float)pw, pic.h / (float)ph);
    GrPreviewStats st;
    gr_preview_stats(&st);
    ID3D11ShaderResourceView* shown = gr_gradeui_picture(v->grade, ui, &v->src, srv, pw, ph, st.frames, k);
    const float w = floorf(pw * k), h = floorf(ph * k);
    const GrRectF at = { roundf(pic.x + (pic.w - w) * 0.5f), roundf(pic.y + (pic.h - h) * 0.5f), w, h };
    if (w > 1.0f && h > 1.0f) {
        gr_canvas_image(c, at, shown, (GrRectF){ 0, 0, 1, 1 }, 1.0f);
        gr_hit_add(p, gr_id(0x3F, 0), at, GR_CURSOR_CROSS);    /* under the tools' hits: the picture itself */
    }
    gr_gradeui_draw(v->grade, ui, p, at);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)shift;
    Proc* v = proc_of(p);
    if (gr_gradeui_owns(id)) gr_gradeui_press(v->grade, p, id, x, y, clicks, ctrl);
    gr_panel_damage_all(p);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) { Proc* v = proc_of(p); if (gr_gradeui_owns(id)) gr_gradeui_drag(v->grade, p, id, x, y); }
static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) { (void)id; (void)x; (void)y; (void)inside; gr_gradeui_release(proc_of(p)->grade); gr_panel_damage_all(p); }
static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) { (void)ctrl; (void)shift; return gr_gradeui_key(proc_of(p)->grade, p, vk); }
static void move(GrPanel* p, float x, float y, bool inside) { Proc* v = proc_of(p); if (gr_gradeui_move(v->grade, x, y, inside)) gr_panel_damage_all(p); }
static void visible(GrPanel* p, bool on) { follow(proc_of(p)); if (on) gr_panel_damage_all(p); }

GrPanel* gr_videoproc_panel_create(void) {
    Proc* v = (Proc*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->grade = gr_gradeui_create();
    if (!v->grade) { free(v); return NULL; }
    gr_gradeui_dock(v->grade);
    gr_preview_get(&v->src);
    v->sub = gr_event_subscribe(gr_preview_topic(), on_preview, v);
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    GrPanel* p = &v->panel;
    p->id = "videoproc";
    p->title = L"Video Processing";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->key = key;
    p->move = move;
    p->visible = visible;
    return p;
}

void gr_videoproc_panel_destroy(GrPanel* p) {
    if (!p) return;
    Proc* v = proc_of(p);
    gr_event_unsubscribe(v->sub);
    gr_event_unsubscribe(v->sub_studio);
    if (v->watching) gr_preview_watch(false);
    gr_gradeui_destroy(v->grade);
    gr_panel_free(p);
    free(v);
}
