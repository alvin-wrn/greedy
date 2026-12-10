#include "ui/gr_tasks_panel.h"
#include "base/gr_events.h"
#include "base/gr_select.h"
#include "scene/gr_studio.h"
#include "scene/gr_taskedit.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include "ui/gr_widgets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_LANES = 1, HIT_RULER, HIT_RUN, HIT_REC, HIT_NEW, HIT_DEL_TASK, HIT_ADD, HIT_PICK, HIT_ZOOM_IN, HIT_ZOOM_OUT, HIT_FIT, HIT_MORE,
       HIT_VALUE, HIT_REMOVE, HIT_SCROLL_T, HIT_SCROLL_L, HIT_HSCROLL, HIT_AT = 100, HIT_DUR = 110 };
enum { KIND_TASK = 1, KIND_PLAY, KIND_CUE, KIND_CUE_END, KIND_EASE, KIND_POP };
enum { DRAG_NONE, DRAG_CUE, DRAG_END, DRAG_RULER, DRAG_AT, DRAG_DUR };
enum { POP_ACTION = 1, POP_TARGET, POP_PROP, POP_PICK, POP_MORE };
/* Actions offered in Add step */
enum { A_CUT = 1, A_AUTO, A_PREVIEW, A_PROGRAM, A_SHOW, A_HIDE, A_FADE_IN, A_FADE_OUT, A_SND_IN, A_SND_OUT, A_MUTE, A_UNMUTE, A_FIELD, A_RUN, A_SET };
enum { CMD_TARGET = 0x1000, CMD_PROP = 0x2000, CMD_TASK = 0x3000, CMD_RUN = 0x4000, CMD_STOP, CMD_REC, CMD_FIT, CMD_ZIN, CMD_ZOUT, CMD_NEW };

#define BAR_DIP   38.0f
#define RULER_DIP 24.0f
#define LANE_DIP  28.0f
#define LIST_DIP  210.0f

typedef struct Target { wchar_t target[96]; char prop[24]; wchar_t value[96]; } Target;

typedef struct Tasks {
    GrPanel    panel;
    GrObjId    task;
    int        sel;                     /* the selected step, -1 */
    float      pps;                     /* DIPs per second on the timeline */
    float      t_off;                   /* ms at the left edge of the lanes */
    float      cursor;                  /* ms: where Add step puts the next step */
    GrScroll   s_tasks, s_lanes;
    GrRectF    r_tasks, r_ruler, r_lanes, r_area, r_value;
    float      label_w, k;              /* k: pixels per ms */
    int        drag;
    float      px, from_at, from_dur, grab;
    GrTextBox  value;
    bool       typing;
    GrPopup    pop;
    int        action;                  /* chosen in the first menu, waiting for its target */
    GR_VEC(Target) targets;
    GrBarGroup bar[8];
    int        sub_studio, sub_sel;
    int*       lane_of;                 /* each step's lane, grown with the task */
    size_t     lane_cap;
    wchar_t    lanes[128][64];
    int        nlanes;
} Tasks;

static Tasks* tasks_of(GrPanel* p) { return (Tasks*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }
static GrProduction* P_(void) { return gr_studio(); }

static GrTask* task_of(Tasks* v) {
    GrProduction* P = P_();
    GrTask* t = gr_task_get(P, v->task);
    if (!t && P->tasks.count) { t = &P->tasks.items[0]; v->task = t->id; v->sel = -1; }
    return t;
}

static GrColor cat_color(GrStepCat c) {
    static const GrColor k[GR_CATS] = { 0xFFE0574Au, 0xFF8A69F8u, 0xFF3FC4E8u, 0xFF4CC38Au, 0xFFE5B454u, 0xFFB98AF0u, 0xFF9A9AA6u };
    return k[c < GR_CATS ? c : 0];
}

static void fmt_time(float ms, wchar_t* out, int cap) {
    const float s = ms / 1000.0f;
    if (s < 60.0f) swprintf(out, (size_t)cap, L"%.2f s", s);
    else swprintf(out, (size_t)cap, L"%d:%05.2f", (int)(s / 60.0f), fmodf(s, 60.0f));
}

static float x_of(Tasks* v, float ms) { return v->r_lanes.x + (ms - v->t_off) * v->k; }
static float ms_of(Tasks* v, float x) { return v->t_off + (x - v->r_lanes.x) / v->k; }

/* The tick step in ms so labels are at least min_px apart */
static float tick_step(float k, float min_px) {
    static const float steps[] = { 10, 20, 50, 100, 200, 250, 500, 1000, 2000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000 };
    for (size_t i = 0; i < GR_COUNT(steps); ++i) if (steps[i] * k >= min_px) return steps[i];
    return 600000.0f;
}

static bool lanes_room(Tasks* v, const GrTask* t) {
    if (!t) return false;
    if (t->steps.count + 1 > v->lane_cap) {
        const size_t cap = t->steps.count + 64;
        int* n = (int*)realloc(v->lane_of, cap * sizeof(int));
        if (!n) return false;
        v->lane_of = n;
        v->lane_cap = cap;
    }
    return true;
}

static void select_step(Tasks* v, int i) {
    v->sel = i;
    v->typing = false;
    const GrTask* t = task_of(v);
    if (t && i >= 0 && (size_t)i < t->steps.count) gr_textbox_set(&v->value, t->steps.items[i].value);
    gr_panel_damage_all(&v->panel);
}

static void fit(Tasks* v) {
    const GrTask* t = task_of(v);
    const float len = t ? fmaxf(2000.0f, gr_task_length(t) * 1.15f + 500.0f) : 10000.0f;
    const float w = v->r_lanes.w > 0.0f ? v->r_lanes.w : 600.0f;
    const float scale = v->panel.ui.scale > 0.0f ? v->panel.ui.scale : 1.0f;
    v->pps = GR_CLAMP(w / scale / (len / 1000.0f), 4.0f, 4000.0f);
    v->t_off = 0.0f;
}

/* ---- Drawing ------------------------------------------------------------------------------------------- */

static void draw_bar(Tasks* v, GrUi* ui, GrRectF r, bool list) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    const GrTask* t = task_of(v);
    const float pad = gr_px(ui, 10.0f), h = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 6.0f), y = roundf(r.y + (r.h - h) * 0.5f);
    float at = 0.0f;
    const bool running = t && gr_task_running(P, t->id, gr_now(), &at);
    const bool rec = gr_studio_recording() != 0;
    GrBarGroup* g = v->bar;
    memset(v->bar, 0, sizeof v->bar);
    const wchar_t* name = t ? t->name : L"No task";
    g[0] = (GrBarGroup){ .w = list ? 0.0f : fminf(gr_button_width(ui, name, GR_ICON_CHEVRON_DOWN), gr_px(ui, 180.0f)), .prio = 9 };
    g[1] = (GrBarGroup){ .w = gr_button_width(ui, running ? L"Stop" : L"Run", running ? GR_ICON_PAUSE : GR_ICON_PLAY), .prio = 10 };
    g[2] = (GrBarGroup){ .w = gr_button_width(ui, L"Add step", GR_ICON_PLUS), .prio = 9 };
    g[3] = (GrBarGroup){ .w = gr_button_width(ui, rec ? L"Stop recording" : L"Record", GR_ICON_COUNT), .prio = 5 };
    g[4] = (GrBarGroup){ .w = h * 3.0f + gap * 2.0f, .prio = 3, .right = true };
    g[5] = (GrBarGroup){ .w = gr_px(ui, 70.0f), .prio = 2, .flex = true };
    GrRectF more;
    const bool has_more = gr_bar_fit(g, 6, r.x + pad, r.x + r.w - pad, y, h, gap, h, &more);
    if (g[0].r.w > 0) { gr_button(ui, p, HIT_PICK, g[0].r, name, GR_ICON_CHEVRON_DOWN, false, P->tasks.count > 0); gr_hit_tip(p, L"Task\nChoose the task to edit, or make a new one"); }
    if (g[1].r.w > 0) {
        gr_button(ui, p, HIT_RUN, g[1].r, running ? L"Stop" : L"Run", running ? GR_ICON_PAUSE : GR_ICON_PLAY, !running, t != NULL);
        gr_hit_tip(p, running ? L"Stop (Space)\nEnds this task's run; moves stay where they are" : L"Run (Space)\nRuns the task live from the start, as it would be called on air");
    }
    if (g[2].r.w > 0) { gr_button(ui, p, HIT_ADD, g[2].r, L"Add step", GR_ICON_PLUS, false, t != NULL); gr_hit_tip(p, L"Add step\nA cut, a scene to preview or air, a layer shown, hidden or faded, a sound faded or muted, a title's text, another task, any property: at the cursor"); }
    if (g[3].r.w > 0) {
        gr_button(ui, p, HIT_REC, g[3].r, rec ? L"Stop recording" : L"Record", GR_ICON_COUNT, rec, true);
        gr_hit_tip(p, rec ? L"Stop recording" : L"Record\nA new task from what you do: switching, showing, hiding and setting properties land on its timeline at the moments you did them");
    }
    if (g[4].r.w > 0) {
        const float x = g[4].r.x;
        gr_icon_button(ui, p, HIT_ZOOM_OUT, (GrRectF){ x, y, h, h }, GR_ICON_MINUS, false); gr_hit_tip(p, L"Zoom out (Ctrl+wheel)");
        gr_icon_button(ui, p, HIT_ZOOM_IN, (GrRectF){ x + h + gap, y, h, h }, GR_ICON_PLUS, false); gr_hit_tip(p, L"Zoom in (Ctrl+wheel)");
        gr_button(ui, p, HIT_FIT, (GrRectF){ x + (h + gap) * 2.0f, y, h, h }, L"\x2194", GR_ICON_COUNT, false, true); gr_hit_tip(p, L"Fit\nThe whole task across the timeline");
    }
    if (g[5].r.w > gr_px(ui, 40.0f) && t) {
        wchar_t s[80], a[24], len[24];
        fmt_time(gr_task_length(t), len, 24);
        if (running) { fmt_time(at, a, 24); swprintf(s, 80, L"%ls / %ls", a, len); }
        else { fmt_time(v->cursor, a, 24); swprintf(s, 80, L"Cursor %ls \x00B7 %ls long", a, len); }
        GrFont* f = font(ui, 400, 11.0f);
        const float tw = gr_font_width(f, s, -1);
        if (tw <= g[5].r.w) gr_text(ui->canvas, f, g[5].r.x + g[5].r.w - tw, roundf(y + (h + gr_font_cap(f)) * 0.5f), s, running ? GR_C_ACCENT_HI : GR_C_TEXT_DIM, 0.0f);
    }
    if (has_more) { gr_button(ui, p, HIT_MORE, more, L"\x2026", GR_ICON_COUNT, false, true); gr_hit_tip(p, L"More\nThe controls that don't fit at this width"); }
    gr_canvas_rect(ui->canvas, (GrRectF){ r.x, r.y + r.h - 1.0f, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
}

static void draw_list(Tasks* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 10.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fs = font(ui, 400, 10.0f);
    const float y0 = gr_section(ui, r.x + pad, r.y + gr_px(ui, 10.0f), r.w - pad * 2.0f - gr_px(ui, 46.0f), L"TASKS");
    const float bs = gr_px(ui, 20.0f);
    gr_icon_button(ui, p, HIT_DEL_TASK, (GrRectF){ r.x + r.w - pad - bs * 2.0f - gr_px(ui, 4.0f), r.y + gr_px(ui, 8.0f), bs, bs }, GR_ICON_MINUS, false);
    gr_hit_tip(p, L"Delete the task being edited");
    gr_icon_button(ui, p, HIT_NEW, (GrRectF){ r.x + r.w - pad - bs, r.y + gr_px(ui, 8.0f), bs, bs }, GR_ICON_PLUS, false);
    gr_hit_tip(p, L"New task\nAn empty timeline to add steps to");
    v->r_tasks = (GrRectF){ r.x, y0, r.w, fmaxf(0.0f, r.y + r.h - y0) };
    v->s_tasks.view = v->r_tasks.h;
    v->s_tasks.content = rh * (float)P->tasks.count;
    gr_scroll_clamp(&v->s_tasks);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(v->r_tasks));
    const GrTime now = gr_now();
    for (size_t i = (size_t)(v->s_tasks.pos / rh); i < P->tasks.count; ++i) {
        const GrTask* t = &P->tasks.items[i];
        const GrRectF row = { r.x, v->r_tasks.y + rh * (float)i - v->s_tasks.pos, r.w, rh };
        if (row.y > v->r_tasks.y + v->r_tasks.h) break;
        const uint32_t id = gr_id(KIND_TASK, (uint32_t)i);
        if (t->id == v->task) gr_canvas_rect(c, row, GR_C_SELECTED, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
        gr_hit_tip(p, L"Edit this task\nIts timeline opens on the right; rename it in Properties");
        const bool on = gr_task_running(P, t->id, now, NULL);
        const float ip = gr_px(ui, 22.0f);
        const GrRectF play = { row.x + pad - gr_px(ui, 4.0f), row.y + (row.h - ip) * 0.5f, ip, ip };
        gr_icon_button(ui, p, gr_id(KIND_PLAY, (uint32_t)i), play, on ? GR_ICON_PAUSE : GR_ICON_PLAY, on);
        gr_hit_tip(p, on ? L"Stop it" : L"Run it now, live");
        const float tx = play.x + ip + gr_px(ui, 6.0f);
        wchar_t len[24], d[48];
        fmt_time(gr_task_length(t), len, 24);
        swprintf(d, 48, L"%ls \x00B7 %zu step%ls", len, t->steps.count, t->steps.count == 1 ? L"" : L"s");
        gr_text(c, f, tx, roundf(row.y + row.h * 0.5f - gr_px(ui, 2.0f)), t->name, t->id == gr_studio_recording() ? GR_C_CLOSE : GR_C_TEXT, row.x + row.w - pad - tx);
        gr_text(c, fs, tx, roundf(row.y + row.h * 0.5f + gr_font_cap(fs) + gr_px(ui, 2.0f)), d, GR_C_TEXT_FAINT, row.x + row.w - pad - tx);
    }
    if (!P->tasks.count) gr_text(c, font(ui, 400, 11.0f), r.x + pad, y0 + gr_px(ui, 14.0f), L"None yet: + makes one", GR_C_TEXT_FAINT, r.w - pad * 2.0f);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_T, &v->s_tasks, v->r_tasks);
}

/* The editor of the selected step: its moment, duration, curve and value, flowing onto more lines when narrow */
static float draw_inspector(Tasks* v, GrUi* ui, GrRectF r, bool measure) {
    GrPanel* p = &v->panel;
    const GrTask* t = task_of(v);
    if (!t || v->sel < 0 || (size_t)v->sel >= t->steps.count) return 0.0f;
    const GrStep* s = &t->steps.items[v->sel];
    const float pad = gr_px(ui, GR_PAD), h = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 10.0f), lh = h + gr_px(ui, 8.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const bool number = s->act == GR_ACT_SET;
    const bool has_value = s->act == GR_ACT_SET || s->act == GR_ACT_FIELD || s->act == GR_ACT_TBAR || s->act == GR_ACT_RUN || s->act == GR_ACT_SPARE || s->act == GR_ACT_REPLAY;
    /* The fields in order, each a label and a control of a width */
    typedef struct { const wchar_t* label; float w; int what; } Field;
    Field fl[6];
    int n = 0;
    fl[n++] = (Field){ L"At", gr_px(ui, 110.0f), 0 };
    if (number) fl[n++] = (Field){ L"Over", gr_px(ui, 110.0f), 1 };
    if (number && s->dur_ms > 0.0f) fl[n++] = (Field){ L"Curve", gr_px(ui, 230.0f), 2 };
    if (has_value) fl[n++] = (Field){ L"Value", gr_px(ui, 150.0f), 3 };
    fl[n++] = (Field){ NULL, gr_button_width(ui, L"Remove", GR_ICON_COUNT), 4 };
    float x = r.x + pad, y = r.y + gr_px(ui, 30.0f);
    const float right = r.x + r.w - pad;
    for (int i = 0; i < n; ++i) {
        const float lw = fl[i].label ? gr_font_width(f, fl[i].label, -1) + gr_px(ui, 6.0f) : 0.0f;
        float cw = fl[i].w;
        if (fl[i].what == 3) cw = fmaxf(cw, fminf(gr_px(ui, 320.0f), right - x - lw));
        if (x + lw + cw > right && x > r.x + pad) { x = r.x + pad; y += lh; }
        cw = fminf(cw, right - x - lw);
        if (!measure && cw > gr_px(ui, 20.0f)) {
            const float base = roundf(y + (h + gr_font_cap(f)) * 0.5f);
            if (fl[i].label) gr_text(ui->canvas, f, x, base, fl[i].label, GR_C_TEXT_DIM, 0.0f);
            const GrRectF cr = { x + lw, y, cw, h };
            wchar_t txt[32];
            switch (fl[i].what) {
                case 0:
                    fmt_time(s->at_ms, txt, 32);
                    gr_stepper(ui, p, HIT_AT, cr, txt, true);
                    gr_hit_tip_id(p, HIT_AT, L"When it happens, from the start\nDrag sideways (10 ms a pixel), \x2212 and + move it 100 ms; or drag the step on the timeline");
                    break;
                case 1:
                    if (s->dur_ms > 0.0f) fmt_time(s->dur_ms, txt, 32); else wcscpy(txt, L"at once");
                    gr_stepper(ui, p, HIT_DUR, cr, txt, true);
                    gr_hit_tip_id(p, HIT_DUR, L"How long the move takes\n0: the value is set at once. Or drag the step's right end on the timeline.");
                    break;
                case 2: {
                    static const wchar_t* const kEase[] = { L"Linear", L"Ease", L"In", L"Out", L"Hold" };
                    static const wchar_t* const kTip[] = { L"Linear\nThe same speed all the way", L"Ease\nStarts and ends gently: the natural move for fades and pushes",
                                                           L"Ease in\nStarts slowly, ends at full speed", L"Ease out\nStarts at full speed and settles", L"Hold\nStays, then jumps at the end" };
                    gr_segmented(ui, p, KIND_EASE, cr, kEase, 5, s->ease, true);
                    for (int k = 0; k < 5; ++k) gr_hit_tip_id(p, gr_id(KIND_EASE, (uint32_t)k), kTip[k]);
                    break;
                }
                case 3:
                    v->r_value = cr;
                    gr_textbox(ui, p, HIT_VALUE, cr, &v->value, L"value", GR_ICON_COUNT, v->typing && p->focused);
                    gr_hit_tip(p, L"Value\nA number, a text, or $name for a parameter given when the task is run; +=n and -=n count from where it is. Enter applies it.");
                    break;
                default:
                    gr_button(ui, p, HIT_REMOVE, cr, L"Remove", GR_ICON_COUNT, false, true);
                    gr_hit_tip(p, L"Remove the step (Delete)");
                    break;
            }
        }
        x += lw + cw + gap;
    }
    const float total = y + lh - r.y;
    if (!measure) {
        wchar_t what[200], sum[120];
        gr_step_summary(s, sum, 120);
        swprintf(what, 200, L"%ls \x00B7 %ls", v->lanes[v->lane_of[v->sel]], sum);
        gr_text(ui->canvas, font(ui, 600, GR_LABEL_PX), r.x + pad, r.y + gr_px(ui, 18.0f), what, GR_C_TEXT, r.w - pad * 2.0f);
    }
    return total;
}

static void draw_timeline(Tasks* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrTask* t = task_of(v);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_rect(c, r, GR_C_BG, 0.0f);
    if (!t) {
        gr_text(c, font(ui, 400, 12.0f), r.x + gr_px(ui, 20.0f), r.y + gr_px(ui, 30.0f), L"Make a task with + (or New in the task menu), or record one: then add its steps here.", GR_C_TEXT_DIM, r.w - gr_px(ui, 40.0f));
        return;
    }
    if (!lanes_room(v, t)) return;
    v->nlanes = gr_task_lanes(t, v->lane_of, v->lanes, 128);
    /* The inspector, when a step is selected, takes what it needs at the bottom */
    const float insp = draw_inspector(v, ui, (GrRectF){ r.x, 0, r.w, 0 }, true);
    const float ih = insp > 0.0f ? insp + gr_px(ui, 6.0f) : gr_px(ui, 26.0f);
    const GrRectF area = { r.x, r.y, r.w, fmaxf(gr_px(ui, 60.0f), r.h - ih) };
    v->r_area = area;
    v->label_w = GR_CLAMP(roundf(r.w * 0.22f), gr_px(ui, 96.0f), gr_px(ui, 200.0f));
    const float rh = gr_px(ui, RULER_DIP), lane = gr_px(ui, LANE_DIP);
    v->r_ruler = (GrRectF){ area.x + v->label_w, area.y, area.w - v->label_w, rh };
    v->r_lanes = (GrRectF){ area.x + v->label_w, area.y + rh, area.w - v->label_w, area.h - rh };
    if (v->pps <= 0.0f) fit(v);
    v->k = v->pps * ui->scale / 1000.0f;
    v->s_lanes.view = v->r_lanes.h;
    v->s_lanes.content = lane * (float)GR_MAX(v->nlanes, 1);
    gr_scroll_clamp(&v->s_lanes);
    /* Ruler */
    gr_canvas_rect(c, (GrRectF){ area.x, area.y, area.w, rh }, GR_C_CHROME, 0.0f);
    GrFont* f9 = font(ui, 400, 9.5f);
    const float step = tick_step(v->k, gr_px(ui, 70.0f));
    const float minor = step / 5.0f;
    const GrRectI orl = gr_canvas_clip_push(c, gr_recti_of(v->r_ruler));
    for (float ms = floorf(v->t_off / minor) * minor; ms <= ms_of(v, v->r_ruler.x + v->r_ruler.w); ms += minor) {
        const float x = roundf(x_of(v, ms));
        const bool major = fmodf(ms + 0.5f, step) < 1.0f;
        gr_canvas_rect(c, (GrRectF){ x, area.y + rh - (major ? rh * 0.45f : rh * 0.2f), line, major ? rh * 0.45f : rh * 0.2f }, major ? GR_C_TEXT_FAINT : GR_C_LINE, 0.0f);
        if (major) { wchar_t n[24]; fmt_time(ms, n, 24); gr_text(c, f9, x + gr_px(ui, 3.0f), area.y + gr_font_cap(f9) + gr_px(ui, 4.0f), n, GR_C_TEXT_FAINT, 0.0f); }
    }
    gr_canvas_clip(c, orl);
    gr_hit_add(p, HIT_RULER, v->r_ruler, GR_CURSOR_SIZEWE);
    gr_hit_tip(p, L"Time\nClick or drag to place the cursor, where Add step puts the next step. Ctrl+wheel zooms, Shift+wheel scrolls.");
    /* Lanes: labels on the left, steps on the right */
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fs = font(ui, 400, 10.5f);
    const GrRectI ol = gr_canvas_clip_push(c, gr_recti_of((GrRectF){ area.x, v->r_lanes.y, area.w, v->r_lanes.h }));
    gr_hit_add(p, HIT_LANES, v->r_lanes, GR_CURSOR_ARROW);
    for (int i = 0; i < v->nlanes; ++i) {
        const float y = v->r_lanes.y + lane * (float)i - v->s_lanes.pos;
        if (y + lane < v->r_lanes.y || y > v->r_lanes.y + v->r_lanes.h) continue;
        if (i % 2) gr_canvas_rect(c, (GrRectF){ area.x, y, area.w, lane }, GR_RGBA(0xFFFFFF, 0x05), 0.0f);
        gr_canvas_rect(c, (GrRectF){ area.x, y + lane - line, area.w, line }, GR_C_LINE, 0.0f);
        /* The lane's category colour as a strip, then its name */
        int first = 0;
        while (first < (int)t->steps.count && v->lane_of[first] != i) first++;
        const GrStepCat cat = first < (int)t->steps.count ? gr_step_cat(&t->steps.items[first]) : GR_CAT_TASKS;
        gr_canvas_rect(c, (GrRectF){ area.x, y + gr_px(ui, 4.0f), gr_px(ui, 3.0f), lane - gr_px(ui, 8.0f) }, cat_color(cat), 0.0f);
        gr_text(c, f, area.x + gr_px(ui, 10.0f), roundf(y + (lane + gr_font_cap(f)) * 0.5f), v->lanes[i], GR_C_TEXT_DIM, v->label_w - gr_px(ui, 14.0f));
    }
    gr_canvas_rect(c, (GrRectF){ v->r_lanes.x - line, v->r_lanes.y, line, v->r_lanes.h }, GR_C_LINE, 0.0f);
    gr_canvas_clip(c, ol);
    const GrRectI os = gr_canvas_clip_push(c, gr_recti_of(v->r_lanes));
    for (size_t i = 0; i < t->steps.count; ++i) {
        const GrStep* s = &t->steps.items[i];
        const int ln = v->lane_of[i];
        const float y = v->r_lanes.y + lane * (float)ln - v->s_lanes.pos;
        if (y + lane < v->r_lanes.y || y > v->r_lanes.y + v->r_lanes.h) continue;
        const GrColor cc = cat_color(gr_step_cat(s));
        const bool sel = (int)i == v->sel, hot = p->hot == gr_id(KIND_CUE, (uint32_t)i);
        const float x0 = roundf(x_of(v, s->at_ms));
        const float bh = lane - gr_px(ui, 8.0f), by = y + gr_px(ui, 4.0f);
        wchar_t sum[120];
        gr_step_summary(s, sum, 120);
        GrRectF br;
        if (s->act == GR_ACT_SET && s->dur_ms > 0.0f) {
            /* A move: a bar over its duration, with a grip at its end */
            const float w = fmaxf(gr_px(ui, 6.0f), s->dur_ms * v->k);
            br = (GrRectF){ x0, by, w, bh };
            gr_canvas_frame(c, br, (cc & 0x00FFFFFFu) | (sel ? 0x80000000u : hot ? 0x60000000u : 0x48000000u), gr_px(ui, 4.0f), line, sel ? GR_RGB(0xFFFFFF) : cc);
            /* The curve drawn inside it, so a fade reads as one at a glance */
            const int segs = 16;
            for (int k = 0; k < segs; ++k) {
                const float a = gr_ease((GrEase)s->ease, (float)k / segs), b = gr_ease((GrEase)s->ease, (float)(k + 1) / segs);
                gr_canvas_line(c, br.x + br.w * k / segs, br.y + br.h - gr_px(ui, 3.0f) - (br.h - gr_px(ui, 6.0f)) * a,
                               br.x + br.w * (k + 1) / segs, br.y + br.h - gr_px(ui, 3.0f) - (br.h - gr_px(ui, 6.0f)) * b, line, (cc & 0x00FFFFFFu) | 0xB0000000u);
            }
            gr_text(c, fs, br.x + gr_px(ui, 6.0f), roundf(by + (bh + gr_font_cap(fs)) * 0.5f), sum, GR_C_TEXT, br.w - gr_px(ui, 10.0f));
            gr_hit_add(p, gr_id(KIND_CUE, (uint32_t)i), br, GR_CURSOR_HAND);
            gr_hit_tip(p, L"A move\nDrag to change when it starts; drag its right end to change how long it takes; click to edit below");
            gr_hit_add(p, gr_id(KIND_CUE_END, (uint32_t)i), (GrRectF){ br.x + br.w - gr_px(ui, 5.0f), br.y, gr_px(ui, 8.0f), br.h }, GR_CURSOR_SIZEWE);
            gr_hit_tip(p, L"Duration\nDrag to make the move longer or shorter");
        } else {
            /* A moment: a marker, and its summary beside it while there is room */
            const float mw = gr_px(ui, 8.0f);
            br = (GrRectF){ x0 - mw * 0.5f, by, mw, bh };
            gr_canvas_frame(c, br, sel ? GR_RGB(0xFFFFFF) : cc, gr_px(ui, 2.0f), line, sel ? cc : GR_RGBA(0x000000, 0x60));
            float room = gr_px(ui, 160.0f);
            for (size_t j = i + 1; j < t->steps.count; ++j) if (v->lane_of[j] == ln) { room = fminf(room, x_of(v, t->steps.items[j].at_ms) - x0 - gr_px(ui, 12.0f)); break; }
            if (room > gr_px(ui, 24.0f)) gr_text(c, fs, x0 + mw, roundf(by + (bh + gr_font_cap(fs)) * 0.5f), sum, hot || sel ? GR_C_TEXT : GR_C_TEXT_DIM, room);
            const GrRectF hr = { br.x - gr_px(ui, 3.0f), br.y, br.w + gr_px(ui, 6.0f) + fmaxf(0.0f, fminf(room, gr_font_width(fs, sum, -1))), br.h };
            gr_hit_add(p, gr_id(KIND_CUE, (uint32_t)i), hr, GR_CURSOR_HAND);
            gr_hit_tip(p, L"A step at a moment\nDrag to move it in time; click to edit it below");
        }
    }
    /* The cursor, and where the task is while it runs */
    const float cx = roundf(x_of(v, v->cursor));
    gr_canvas_rect(c, (GrRectF){ cx, v->r_lanes.y, line, v->r_lanes.h }, GR_RGBA(0x8A69F8, 0xA0), 0.0f);
    float at = 0.0f;
    const bool running = gr_task_running(P, t->id, gr_now(), &at);
    if (running) {
        const float hx = roundf(x_of(v, at));
        gr_canvas_rect(c, (GrRectF){ hx, v->r_lanes.y, fmaxf(2.0f, gr_px(ui, 2.0f)), v->r_lanes.h }, GR_C_CLOSE, 0.0f);
    }
    if (!t->steps.count)
        gr_text(c, font(ui, 400, 11.5f), v->r_lanes.x + gr_px(ui, 14.0f), v->r_lanes.y + gr_px(ui, 22.0f), L"Empty: Add step puts the first step at the cursor (the violet line)", GR_C_TEXT_FAINT, v->r_lanes.w - gr_px(ui, 28.0f));
    gr_canvas_clip(c, os);
    /* Cursor and playhead marks on the ruler */
    const GrRectI orl2 = gr_canvas_clip_push(c, gr_recti_of(v->r_ruler));
    gr_canvas_rect(c, (GrRectF){ cx - gr_px(ui, 4.0f), v->r_ruler.y + v->r_ruler.h - gr_px(ui, 6.0f), gr_px(ui, 9.0f), gr_px(ui, 6.0f) }, GR_C_ACCENT, gr_px(ui, 2.0f));
    if (running) gr_canvas_rect(c, (GrRectF){ roundf(x_of(v, at)), v->r_ruler.y, fmaxf(2.0f, gr_px(ui, 2.0f)), v->r_ruler.h }, GR_C_CLOSE, 0.0f);
    gr_canvas_clip(c, orl2);
    gr_scroll_draw(ui, p, HIT_SCROLL_L, &v->s_lanes, v->r_lanes);
    /* Below: the selected step's editor, or a hint */
    const GrRectF ir = { r.x, area.y + area.h, r.w, r.h - area.h };
    gr_canvas_rect(c, ir, GR_C_PANEL, 0.0f);
    gr_canvas_rect(c, (GrRectF){ ir.x, ir.y, ir.w, line }, GR_C_LINE, 0.0f);
    if (insp > 0.0f) draw_inspector(v, ui, ir, false);
    else gr_text(c, font(ui, 400, 11.0f), ir.x + gr_px(ui, GR_PAD), roundf(ir.y + ir.h * 0.5f + gr_px(ui, 4.0f)), L"Click a step to edit it \x00B7 click the time ruler to place the cursor \x00B7 Space runs the task", GR_C_TEXT_FAINT, ir.w - gr_px(ui, GR_PAD) * 2.0f);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Tasks* v = tasks_of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    const bool list = body.w >= gr_px(ui, 620.0f);
    const float bar = gr_px(ui, BAR_DIP);
    draw_bar(v, ui, (GrRectF){ body.x, body.y, body.w, bar }, list);
    const float top = body.y + bar, h = body.h - bar, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    v->r_tasks = (GrRectF){ 0, 0, 0, 0 };
    if (list) {
        const float lw = gr_px(ui, LIST_DIP);
        draw_list(v, ui, (GrRectF){ body.x, top, lw, h });
        gr_canvas_rect(c, (GrRectF){ body.x + lw, top, line, h }, GR_C_LINE, 0.0f);
        draw_timeline(v, ui, (GrRectF){ body.x + lw + line, top, body.w - lw - line, h });
    } else {
        draw_timeline(v, ui, (GrRectF){ body.x, top, body.w, h });
    }
    gr_popup_draw(&v->pop, ui, p, body);
}

/* ---- Adding steps ---------------------------------------------------------------------------------------- */

static void open_actions(Tasks* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_ACTION);
    struct { int a; const wchar_t* label; const wchar_t* tip; int cat; } k[] = {
        { 0, L"SWITCHER", NULL, 0 },
        { A_CUT, L"Cut", L"Cut\nWhat is in preview goes on air at once", 0 },
        { A_AUTO, L"Auto", L"Auto\nWhat is in preview goes on air with the switcher's transition", 0 },
        { A_PREVIEW, L"Put a scene in preview\x2026", L"A scene ready to go on air next", 0 },
        { A_PROGRAM, L"Put a scene straight on air\x2026", L"A scene on air at once, without a transition", 0 },
        { 0, L"LAYERS", NULL, 0 },
        { A_SHOW, L"Show a layer\x2026", NULL, 0 }, { A_HIDE, L"Hide a layer\x2026", NULL, 0 },
        { A_FADE_IN, L"Fade a layer in\x2026", L"Fade in\nShown from transparent to full over a second (eased)", 0 },
        { A_FADE_OUT, L"Fade a layer out\x2026", L"Fade out\nTo transparent over a second, then hidden and made opaque again for next time", 0 },
        { 0, L"SOUND", NULL, 0 },
        { A_SND_IN, L"Fade a layer's sound in\x2026", L"Sound in\nIts gain up to 0 dB over two seconds", 0 },
        { A_SND_OUT, L"Fade a layer's sound out\x2026", L"Sound out\nIts gain down to \x2212" L"60 dB over two seconds", 0 },
        { A_MUTE, L"Mute a layer\x2026", NULL, 0 }, { A_UNMUTE, L"Unmute a layer\x2026", NULL, 0 },
        { 0, L"MORE", NULL, 0 },
        { A_FIELD, L"Set a title's text\x2026", L"A text of a graphic (a name, a score); $name takes a parameter given at run time", 0 },
        { A_RUN, L"Run another task\x2026", NULL, 0 },
        { A_SET, L"Set any property\x2026", L"Any property of anything: set at once, or moved over a duration along a curve", 0 },
    };
    for (size_t i = 0; i < GR_COUNT(k); ++i) {
        if (!k[i].a) { gr_popup_heading(m, k[i].label); continue; }
        GrPopItem* it = gr_popup_add(m, k[i].label, k[i].a, true);
        if (it && k[i].tip) wcsncpy(it->tip, k[i].tip, 199);
    }
}

static void add_target(Tasks* v, const wchar_t* target, const char* prop, const wchar_t* value) {
    Target t;
    memset(&t, 0, sizeof t);
    wcsncpy(t.target, target, 95);
    if (prop) strncpy(t.prop, prop, 23);
    if (value) wcsncpy(t.value, value, 95);
    gr_vec_push(&v->targets, t);
}

/* The second menu: what the chosen action acts on */
static void open_targets(Tasks* v, int action, GrRectF anchor) {
    GrProduction* P = P_();
    GrPopup* m = &v->pop;
    v->action = action;
    gr_vec_clear(&v->targets);
    gr_popup_open(m, KIND_POP, anchor, POP_TARGET);
    if (action == A_PREVIEW || action == A_PROGRAM) {
        gr_popup_heading(m, L"SCENE");
        for (size_t i = 0; i < P->scenes.count; ++i) { if (!gr_scene_listed(&P->scenes.items[i])) continue; add_target(v, P->scenes.items[i].name, NULL, NULL); gr_popup_add(m, P->scenes.items[i].name, CMD_TARGET + (int)v->targets.count - 1, true); }
    } else if (action == A_RUN) {
        gr_popup_heading(m, L"TASK");
        for (size_t i = 0; i < P->tasks.count; ++i) {
            if (P->tasks.items[i].id == v->task) continue;
            add_target(v, P->tasks.items[i].name, NULL, NULL);
            gr_popup_add(m, P->tasks.items[i].name, CMD_TARGET + (int)v->targets.count - 1, true);
        }
    } else if (action == A_FIELD) {
        gr_popup_heading(m, L"TITLE \x00B7 TEXT");
        for (size_t i = 0; i < P->sources.count; ++i) {
            const GrSource* s = &P->sources.items[i];
            if (s->kind != GR_SRC_TITLE) continue;
            for (size_t f = 0; f < s->fields.count; ++f) {
                wchar_t lab[64], key[24];
                swprintf(key, 24, L"%hs", s->fields.items[f].key);
                swprintf(lab, 64, L"%ls \x00B7 %ls", s->name, key);
                add_target(v, s->name, s->fields.items[f].key, s->fields.items[f].value);
                GrPopItem* it = gr_popup_add(m, lab, CMD_TARGET + (int)v->targets.count - 1, true);
                if (it) wcsncpy(it->detail, s->fields.items[f].value, 47);
            }
        }
    } else if (action == A_SET) {
        gr_popup_heading(m, L"LAYERS");
        for (size_t i = 0; i < P->scenes.count; ++i)
            for (size_t j = 0; j < (gr_scene_listed(&P->scenes.items[i]) ? P->scenes.items[i].layers.count : 0); ++j) {
                wchar_t path[96];
                swprintf(path, 96, L"%ls/%ls", P->scenes.items[i].name, P->scenes.items[i].layers.items[j].name);
                add_target(v, path, NULL, NULL);
                gr_popup_add(m, path, CMD_TARGET + (int)v->targets.count - 1, true);
            }
        gr_popup_heading(m, L"SOURCES");
        for (size_t i = 0; i < P->sources.count; ++i) { add_target(v, P->sources.items[i].name, NULL, NULL); gr_popup_add(m, P->sources.items[i].name, CMD_TARGET + (int)v->targets.count - 1, true); }
        gr_popup_heading(m, L"SWITCHERS");
        for (size_t i = 0; i < P->banks.count; ++i) { add_target(v, P->banks.items[i].name, NULL, NULL); gr_popup_add(m, P->banks.items[i].name, CMD_TARGET + (int)v->targets.count - 1, true); }
    } else {
        /* Layers, as "Scene/Layer" */
        gr_popup_heading(m, L"LAYER");
        for (size_t i = 0; i < P->scenes.count; ++i)
            for (size_t j = 0; j < (gr_scene_listed(&P->scenes.items[i]) ? P->scenes.items[i].layers.count : 0); ++j) {
                wchar_t path[96];
                swprintf(path, 96, L"%ls/%ls", P->scenes.items[i].name, P->scenes.items[i].layers.items[j].name);
                add_target(v, path, NULL, NULL);
                gr_popup_add(m, path, CMD_TARGET + (int)v->targets.count - 1, true);
            }
    }
    if (!v->targets.count) gr_popup_add(m, L"Nothing to choose from yet", -1, false);
}

/* A third menu for Set: the properties of what was chosen */
static void open_props(Tasks* v, const wchar_t* target, GrRectF anchor) {
    GrProduction* P = P_();
    GrObjType type = GR_OBJ_LAYER;
    if (gr_layer_find(P, target, NULL)) type = GR_OBJ_LAYER;
    else if (gr_src_find(P, target)) type = GR_OBJ_SOURCE;
    else if (gr_bank_find(P, target)) type = GR_OBJ_BANK;
    int n;
    const GrProp* props = gr_props(type, &n);
    GrPopup* m = &v->pop;
    wchar_t keep[96];
    wcsncpy(keep, target, 95);
    keep[95] = 0;
    gr_vec_clear(&v->targets);
    gr_popup_open(m, KIND_POP, anchor, POP_PROP);
    gr_popup_heading(m, L"PROPERTY");
    for (int i = 0; i < n; ++i) {
        if (props[i].type == GR_P_ID || props[i].type == GR_P_TEXT) continue;
        wchar_t lab[48];
        swprintf(lab, 48, L"%hs", props[i].name);
        add_target(v, keep, props[i].name, NULL);
        GrPopItem* it = gr_popup_add(m, lab, CMD_PROP + (int)v->targets.count - 1, true);
        if (it && (props[i].type == GR_P_FLOAT || props[i].type == GR_P_INT)) wcscpy(it->detail, L"can move");
    }
}

static void put(Tasks* v, GrActKind act, const wchar_t* target, const char* prop, const wchar_t* value, float at, float dur, GrEase ease) {
    GrStep s;
    memset(&s, 0, sizeof s);
    s.act = act;
    if (target) wcsncpy(s.target, target, 95);
    if (prop) strncpy(s.prop, prop, 23);
    if (value) wcsncpy(s.value, value, 159);
    s.at_ms = at;
    s.dur_ms = dur;
    s.ease = (uint8_t)ease;
    const int i = gr_task_add_at(P_(), v->task, &s);
    if (i >= 0 && lanes_room(v, task_of(v))) { v->nlanes = gr_task_lanes(task_of(v), v->lane_of, v->lanes, 128); select_step(v, i); }
}

static void chose_target(Tasks* v, const Target* t) {
    const float at = v->cursor;
    const wchar_t* tg = t->target;
    switch (v->action) {
        case A_PREVIEW: put(v, GR_ACT_PREVIEW, tg, NULL, NULL, at, 0, 0); break;
        case A_PROGRAM: put(v, GR_ACT_PROGRAM, tg, NULL, NULL, at, 0, 0); break;
        case A_SHOW: put(v, GR_ACT_SHOW, tg, NULL, NULL, at, 0, 0); break;
        case A_HIDE: put(v, GR_ACT_HIDE, tg, NULL, NULL, at, 0, 0); break;
        case A_FADE_IN:
            put(v, GR_ACT_SET, tg, "opacity", L"0", at, 0, 0);
            put(v, GR_ACT_SHOW, tg, NULL, NULL, at, 0, 0);
            put(v, GR_ACT_SET, tg, "opacity", L"1", at, 1000.0f, GR_EASE_INOUT);
            break;
        case A_FADE_OUT:
            put(v, GR_ACT_SET, tg, "opacity", L"0", at, 1000.0f, GR_EASE_INOUT);
            put(v, GR_ACT_HIDE, tg, NULL, NULL, at + 1000.0f, 0, 0);
            put(v, GR_ACT_SET, tg, "opacity", L"1", at + 1000.0f, 0, 0);
            break;
        case A_SND_IN: put(v, GR_ACT_SET, tg, "gain_db", L"0", at, 2000.0f, GR_EASE_OUT); break;
        case A_SND_OUT: put(v, GR_ACT_SET, tg, "gain_db", L"-60", at, 2000.0f, GR_EASE_IN); break;
        case A_MUTE: put(v, GR_ACT_SET, tg, "mute", L"1", at, 0, 0); break;
        case A_UNMUTE: put(v, GR_ACT_SET, tg, "mute", L"0", at, 0, 0); break;
        case A_FIELD: put(v, GR_ACT_FIELD, tg, t->prop, t->value, at, 0, 0); break;
        case A_RUN: put(v, GR_ACT_RUN, tg, NULL, NULL, at, 0, 0); break;
        case A_SET: {
            /* Its value now, to start from */
            GrProduction* P = P_();
            GrObjType type = GR_OBJ_LAYER;
            void* o = gr_layer_find(P, tg, NULL);
            if (!o) { o = gr_src_find(P, tg); type = GR_OBJ_SOURCE; }
            if (!o) { o = gr_bank_find(P, tg); type = GR_OBJ_BANK; }
            const GrProp* pr = o ? gr_prop_find(type, t->prop) : NULL;
            wchar_t val[96] = L"";
            if (pr) gr_prop_get(o, pr, val, 96);
            put(v, GR_ACT_SET, tg, t->prop, val, at, 0, 0);
            v->typing = true;
            break;
        }
        default: break;
    }
}

static void open_pick(Tasks* v, GrRectF anchor) {
    GrProduction* P = P_();
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_PICK);
    for (size_t i = 0; i < P->tasks.count; ++i) {
        GrPopItem* it = gr_popup_add(m, P->tasks.items[i].name, CMD_TASK + (int)i, true);
        if (it) it->checked = P->tasks.items[i].id == v->task;
    }
    GrPopItem* it = gr_popup_add(m, L"New task", CMD_NEW, true);
    if (it) it->icon = GR_ICON_PLUS;
}

static void open_more(Tasks* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_MORE);
    const bool rec = gr_studio_recording() != 0;
    if (v->bar[3].r.w <= 0) gr_popup_add(m, rec ? L"Stop recording" : L"Record a task", CMD_REC, true);
    if (v->bar[4].r.w <= 0) { gr_popup_add(m, L"Zoom in", CMD_ZIN, true); gr_popup_add(m, L"Zoom out", CMD_ZOUT, true); gr_popup_add(m, L"Fit the task", CMD_FIT, true); }
}

static void new_task(Tasks* v) {
    GrProduction* P = P_();
    wchar_t name[64];
    for (int n = 1;; ++n) { swprintf(name, 64, L"Task %d", n); if (!gr_task_find(P, name)) break; }
    GrTask* t = gr_task_add(P, name);
    if (t) { v->task = t->id; v->sel = -1; v->cursor = 0.0f; gr_select_object(GR_OBJ_TASK, t->id, 0); fit(v); }
}

static void zoom_at(Tasks* v, float factor, float x) {
    const float ms = ms_of(v, x);
    v->pps = GR_CLAMP(v->pps * factor, 4.0f, 4000.0f);
    v->k = v->pps * v->panel.ui.scale / 1000.0f;
    v->t_off = fmaxf(0.0f, ms - (x - v->r_lanes.x) / v->k);
}

static void toggle_run(Tasks* v) {
    GrProduction* P = P_();
    const GrTask* t = task_of(v);
    if (!t) return;
    if (gr_task_running(P, t->id, gr_now(), NULL)) gr_task_stop(P, t->id);
    else gr_task_run(P, t->id, NULL, 0, gr_now());
}

static void run_cmd(Tasks* v, int owner, int cmd) {
    GrProduction* P = P_();
    if (owner == POP_ACTION) {
        if (cmd == A_CUT) put(v, GR_ACT_CUT, L"", NULL, NULL, v->cursor, 0, 0);
        else if (cmd == A_AUTO) put(v, GR_ACT_AUTO, L"", NULL, NULL, v->cursor, 0, 0);
        else open_targets(v, cmd, v->pop.anchor);
        return;
    }
    if (owner == POP_TARGET && cmd >= CMD_TARGET && cmd < CMD_PROP) {
        const size_t i = (size_t)(cmd - CMD_TARGET);
        if (i >= v->targets.count) return;
        if (v->action == A_SET) { const Target t = v->targets.items[i]; open_props(v, t.target, v->pop.anchor); }
        else chose_target(v, &v->targets.items[i]);
        return;
    }
    if (owner == POP_PROP && cmd >= CMD_PROP && cmd < CMD_TASK) {
        const size_t i = (size_t)(cmd - CMD_PROP);
        if (i < v->targets.count) chose_target(v, &v->targets.items[i]);
        return;
    }
    if (cmd >= CMD_TASK && cmd < CMD_RUN) {
        const size_t i = (size_t)(cmd - CMD_TASK);
        if (i < P->tasks.count) { v->task = P->tasks.items[i].id; v->sel = -1; gr_select_object(GR_OBJ_TASK, v->task, 0); fit(v); }
        return;
    }
    switch (cmd) {
        case CMD_NEW: new_task(v); break;
        case CMD_REC:
            if (gr_studio_recording()) gr_studio_record_stop();
            else { const GrObjId t = gr_studio_record_start(); v->task = t; v->sel = -1; gr_select_object(GR_OBJ_TASK, t, 0); }
            break;
        case CMD_ZIN: zoom_at(v, 1.5f, v->r_lanes.x + v->r_lanes.w * 0.5f); break;
        case CMD_ZOUT: zoom_at(v, 1.0f / 1.5f, v->r_lanes.x + v->r_lanes.w * 0.5f); break;
        case CMD_FIT: fit(v); break;
        default: break;
    }
}

/* ---- Input ---------------------------------------------------------------------------------------------- */

static float snap_ms(Tasks* v, float ms, int skip) {
    if (GetKeyState(VK_MENU) < 0) return fmaxf(0.0f, roundf(ms));
    /* To the cursor and the other steps' starts and ends within a few pixels; otherwise to the minor tick */
    const float reach = gr_px(&v->panel.ui, 6.0f) / v->k;
    const GrTask* t = task_of(v);
    float best = ms, d = reach;
    if (fabsf(v->cursor - ms) < d) { d = fabsf(v->cursor - ms); best = v->cursor; }
    for (size_t i = 0; t && i < t->steps.count; ++i) {
        if ((int)i == skip) continue;
        const float e[2] = { t->steps.items[i].at_ms, t->steps.items[i].at_ms + t->steps.items[i].dur_ms };
        for (int k = 0; k < 2; ++k) if (fabsf(e[k] - ms) < d) { d = fabsf(e[k] - ms); best = e[k]; }
    }
    if (d < reach) return fmaxf(0.0f, best);
    const float grid = tick_step(v->k, gr_px(&v->panel.ui, 70.0f)) / 10.0f;
    return fmaxf(0.0f, roundf(ms / grid) * grid);
}

static void apply_value(Tasks* v) {
    GrTask* t = task_of(v);
    if (!t || v->sel < 0 || (size_t)v->sel >= t->steps.count) return;
    GrStep s = t->steps.items[v->sel];
    wcsncpy(s.value, v->value.text, 159);
    s.value[159] = 0;
    const int i = gr_task_set_step(P_(), v->task, v->sel, &s);
    v->sel = i;
    v->typing = false;
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl;
    Tasks* v = tasks_of(p);
    GrProduction* P = P_();
    bool mine;
    const int owner = v->pop.owner;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run_cmd(v, owner, cmd); gr_panel_damage_all(p); return; }
    if (v->typing && id != HIT_VALUE) apply_value(v);
    v->px = x;
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    GrTask* t = task_of(v);
    if (kind == KIND_TASK && idx < P->tasks.count) { v->task = P->tasks.items[idx].id; v->sel = -1; gr_select_object(GR_OBJ_TASK, v->task, 0); fit(v); gr_panel_damage_all(p); return; }
    if (kind == KIND_PLAY && idx < P->tasks.count) {
        const GrObjId tid = P->tasks.items[idx].id;
        if (gr_task_running(P, tid, gr_now(), NULL)) gr_task_stop(P, tid); else gr_task_run(P, tid, NULL, 0, gr_now());
        gr_panel_damage_all(p);
        return;
    }
    if ((kind == KIND_CUE || kind == KIND_CUE_END) && t && idx < t->steps.count) {
        select_step(v, (int)idx);
        v->drag = kind == KIND_CUE ? DRAG_CUE : DRAG_END;
        v->from_at = t->steps.items[idx].at_ms;
        v->from_dur = t->steps.items[idx].dur_ms;
        return;
    }
    if (kind == KIND_EASE && t && v->sel >= 0 && (size_t)v->sel < t->steps.count) {
        GrStep s = t->steps.items[v->sel];
        s.ease = (uint8_t)idx;
        v->sel = gr_task_set_step(P, v->task, v->sel, &s);
        gr_panel_damage_all(p);
        return;
    }
    switch (id) {
        case HIT_RULER: v->cursor = snap_ms(v, ms_of(v, x), -1); v->drag = DRAG_RULER; gr_panel_damage_all(p); return;
        case HIT_LANES: v->cursor = snap_ms(v, ms_of(v, x), -1); select_step(v, -1); return;
        case HIT_AT: if (v->sel >= 0) { v->drag = DRAG_AT; v->from_at = t->steps.items[v->sel].at_ms; } return;
        case HIT_DUR: if (v->sel >= 0) { v->drag = DRAG_DUR; v->from_dur = t->steps.items[v->sel].dur_ms; } return;
        case HIT_VALUE: v->typing = true; gr_textbox_click(&v->value, &p->ui, v->r_value, x, shift, clicks); gr_panel_damage_all(p); return;
        case HIT_SCROLL_T: gr_scroll_press(&v->s_tasks, &p->ui, v->r_tasks, y); return;
        case HIT_SCROLL_L: gr_scroll_press(&v->s_lanes, &p->ui, v->r_lanes, y); return;
        default: return;
    }
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Tasks* v = tasks_of(p);
    GrTask* t = task_of(v);
    const float dms = (x - v->px) / v->k;
    switch (v->drag) {
        case DRAG_CUE: if (t && v->sel >= 0) v->sel = gr_task_retime(P_(), v->task, v->sel, snap_ms(v, v->from_at + dms, v->sel), v->from_dur); break;
        case DRAG_END: if (t && v->sel >= 0) v->sel = gr_task_retime(P_(), v->task, v->sel, v->from_at, fmaxf(0.0f, snap_ms(v, v->from_at + v->from_dur + dms, v->sel) - v->from_at)); break;
        case DRAG_RULER: v->cursor = snap_ms(v, ms_of(v, x), -1); break;
        case DRAG_AT: if (t && v->sel >= 0) v->sel = gr_task_retime(P_(), v->task, v->sel, roundf((v->from_at + (x - v->px) * 10.0f / p->ui.scale) / 10.0f) * 10.0f, t->steps.items[v->sel].dur_ms); break;
        case DRAG_DUR: if (t && v->sel >= 0) v->sel = gr_task_retime(P_(), v->task, v->sel, t->steps.items[v->sel].at_ms, roundf((v->from_dur + (x - v->px) * 10.0f / p->ui.scale) / 10.0f) * 10.0f); break;
        default:
            if (id == HIT_VALUE) gr_textbox_drag(&v->value, &p->ui, v->r_value, x);
            else if (id == HIT_SCROLL_T) gr_scroll_drag(&v->s_tasks, &p->ui, v->r_tasks, y);
            else if (id == HIT_SCROLL_L) gr_scroll_drag(&v->s_lanes, &p->ui, v->r_lanes, y);
            break;
    }
    gr_panel_damage_all(p);
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)x; (void)y;
    Tasks* v = tasks_of(p);
    GrProduction* P = P_();
    GrTask* t = task_of(v);
    const int was = v->drag;
    v->drag = DRAG_NONE;
    if (was != DRAG_NONE && was != DRAG_AT && was != DRAG_DUR) return;
    if (!inside) return;
    switch (id) {
        case HIT_AT + 1: case HIT_AT + 2: if (t && v->sel >= 0) v->sel = gr_task_retime(P, v->task, v->sel, t->steps.items[v->sel].at_ms + (id == HIT_AT + 2 ? 100.0f : -100.0f), t->steps.items[v->sel].dur_ms); break;
        case HIT_DUR + 1: case HIT_DUR + 2: if (t && v->sel >= 0) v->sel = gr_task_retime(P, v->task, v->sel, t->steps.items[v->sel].at_ms, t->steps.items[v->sel].dur_ms + (id == HIT_DUR + 2 ? 100.0f : -100.0f)); break;
        case HIT_RUN: toggle_run(v); break;
        case HIT_REC: run_cmd(v, 0, CMD_REC); break;
        case HIT_NEW: new_task(v); break;
        case HIT_DEL_TASK: if (t) { gr_task_remove(P, t->id); v->task = 0; v->sel = -1; } break;
        case HIT_ADD: if (t) open_actions(v, gr_hit_rect(p, HIT_ADD)); break;
        case HIT_PICK: open_pick(v, gr_hit_rect(p, HIT_PICK)); break;
        case HIT_MORE: open_more(v, gr_hit_rect(p, HIT_MORE)); break;
        case HIT_ZOOM_IN: run_cmd(v, 0, CMD_ZIN); break;
        case HIT_ZOOM_OUT: run_cmd(v, 0, CMD_ZOUT); break;
        case HIT_FIT: fit(v); break;
        case HIT_REMOVE: if (t && v->sel >= 0) { gr_task_remove_step(P, v->task, v->sel); v->sel = -1; } break;
        default: break;
    }
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    Tasks* v = tasks_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    if (gr_rectf_has(v->r_tasks, x, y)) { if (gr_scroll_by(&v->s_tasks, dy)) gr_panel_damage_all(p); return true; }
    if (!gr_rectf_has(v->r_area, x, y)) return false;
    if (GetKeyState(VK_CONTROL) < 0) zoom_at(v, dy > 0.0f ? 1.0f / 1.25f : 1.25f, fmaxf(x, v->r_lanes.x));
    else if (GetKeyState(VK_SHIFT) < 0) v->t_off = fmaxf(0.0f, v->t_off + dy / v->k);
    else gr_scroll_by(&v->s_lanes, dy);
    gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Tasks* v = tasks_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    GrTask* t = task_of(v);
    if (v->typing) {
        if (vk == VK_RETURN) { apply_value(v); gr_panel_damage_all(p); return true; }
        if (vk == VK_ESCAPE) { v->typing = false; select_step(v, v->sel); return true; }
        bool moved;
        gr_textbox_key(&v->value, vk, ctrl, shift, &moved);
        gr_panel_damage_all(p);
        return true;
    }
    switch (vk) {
        case VK_SPACE: toggle_run(v); gr_panel_damage_all(p); return true;
        case VK_DELETE: if (t && v->sel >= 0) { gr_task_remove_step(P_(), v->task, v->sel); v->sel = -1; gr_panel_damage_all(p); } return true;
        case 'D':
            if (ctrl && t && v->sel >= 0 && (size_t)v->sel < t->steps.count) { GrStep s = t->steps.items[v->sel]; s.at_ms = v->cursor; const int i = gr_task_add_at(P_(), v->task, &s); select_step(v, i); return true; }
            return false;
        case VK_LEFT: case VK_RIGHT:
            if (t && v->sel >= 0 && (size_t)v->sel < t->steps.count) {
                const float step = shift ? 1000.0f : 100.0f;
                v->sel = gr_task_retime(P_(), v->task, v->sel, t->steps.items[v->sel].at_ms + (vk == VK_RIGHT ? step : -step), t->steps.items[v->sel].dur_ms);
                gr_panel_damage_all(p);
                return true;
            }
            return false;
        default: return false;
    }
}

static bool chr(GrPanel* p, wchar_t c) {
    Tasks* v = tasks_of(p);
    if (!v->typing) return false;
    gr_textbox_char(&v->value, c);
    gr_panel_damage_all(p);
    return true;
}

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Tasks*)ctx)->panel); }

static void on_sel(void* ctx, const GrEvent* e) {
    Tasks* v = (Tasks*)ctx;
    (void)e;
    const GrSelection s = gr_selection();
    if (s.kind == GR_SEL_OBJECT && s.obj_type == GR_OBJ_TASK && s.obj && s.obj != v->task) { v->task = s.obj; v->sel = -1; v->pps = 0.0f; }
    gr_panel_damage_all(&v->panel);
}

GrPanel* gr_tasks_panel_create(void) {
    Tasks* v = (Tasks*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->sel = -1;
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_sel, v);
    GrPanel* p = &v->panel;
    p->id = "tasks";
    p->title = L"Tasks";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    return p;
}

void gr_tasks_panel_destroy(GrPanel* p) {
    if (!p) return;
    Tasks* v = tasks_of(p);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_sel);
    gr_popup_free(&v->pop);
    gr_vec_free(&v->targets);
    free(v->lane_of);
    gr_panel_free(p);
    free(v);
}
