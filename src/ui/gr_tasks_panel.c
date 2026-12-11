#include "ui/gr_tasks_panel.h"
#include "base/gr_events.h"
#include "base/gr_select.h"
#include "scene/gr_studio.h"
#include "scene/gr_names.h"
#include "scene/gr_proc.h"
#include "scene/gr_taskedit.h"
#include "engine/gr_signals.h"
#include "scene/gr_paint.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include "ui/gr_rename.h"
#include "ui/gr_widgets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_LANES = 1, HIT_RULER, HIT_RUN, HIT_REC, HIT_NEW, HIT_DEL_TASK, HIT_ADD, HIT_PICK, HIT_ZOOM_IN, HIT_ZOOM_OUT, HIT_FIT, HIT_MORE,
       HIT_VALUE, HIT_REMOVE, HIT_ANIMATE, HIT_SIGNAL, HIT_LOOP, HIT_CANCEL, HIT_SCROLL_T, HIT_SCROLL_L, HIT_HSCROLL, HIT_SCENE, HIT_OPEN_SCENE, HIT_RENAME, HIT_DUP_TASK, HIT_TASKS, HIT_AT = 100, HIT_DUR = 110, HIT_KAT = 120 };
enum { KIND_TASK = 1, KIND_PLAY, KIND_CUE, KIND_CUE_END, KIND_EASE, KIND_POP, KIND_KEY, KIND_TRACK, KIND_TRACK_ON, KIND_TRACK_BIN, KIND_WHO, KIND_WHO_BIN, KIND_LANE, KIND_LANE_BIN, KIND_SIG, KIND_GROUP };
enum { DRAG_NONE, DRAG_CUE, DRAG_END, DRAG_RULER, DRAG_AT, DRAG_DUR, DRAG_KEY, DRAG_KAT, DRAG_TASK };
enum { POP_ACTION = 1, POP_TARGET, POP_PROP, POP_PICK, POP_MORE, POP_POINT, POP_SIG, POP_TASK, POP_SCENE, POP_KEY, POP_STEP, POP_LANES };
/* What was copied */
enum { CLIP_NONE, CLIP_TASK, CLIP_STEP, CLIP_POINT };
/* Actions offered in Add step */
enum { A_CUT = 1, A_AUTO, A_PREVIEW, A_PROGRAM, A_SHOW, A_HIDE, A_FADE_IN, A_FADE_OUT, A_SND_IN, A_SND_OUT, A_MUTE, A_UNMUTE, A_FIELD, A_RUN, A_SET };
enum { CMD_TARGET = 0x1000, CMD_PROP = 0x2000, CMD_TASK = 0x3000, CMD_RUN = 0x4000, CMD_STOP, CMD_REC, CMD_FIT, CMD_ZIN, CMD_ZOUT, CMD_NEW, CMD_ANIMATE, CMD_SIGNAL, CMD_SIG_REMOVE,
       CMD_LISTEN, CMD_ADD, CMD_LOOP, CMD_PICK, CMD_POINT = 0x5000, CMD_AIR = 0x6000, CMD_POINT_MORE = 0x5800,
       CMD_SCENE = 0x7000, CMD_E_RENAME = 0x7900, CMD_E_DUP, CMD_E_COPY, CMD_E_CUT, CMD_E_PASTE, CMD_E_DELETE, CMD_E_SCENE, CMD_E_HERE, CMD_E_OFF, CMD_E_BIN, CMD_E_EASE };

#define BAR_DIP   38.0f
#define STRIP_DIP 28.0f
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
    GrBarGroup bar[9];
    /* Points */
    int        sel_track, sel_key;      /* the selected point (-1: none) */
    struct { uint8_t kind; int at; } rows[192];   /* the lanes as drawn: whose (0), a track (1), steps (2) */
    int        nrows, step_row;         /* step_row: the first lane of steps */
    GR_VEC(GrPosed) could;              /* the properties offered for points: prop, and nothing else of it */
    bool       listening;               /* waiting for a key or a button */
    int        sig;                     /* the signal whose menu is open */
    int        sub_studio, sub_sel;
    int*       lane_of;                 /* each step's lane, grown with the task */
    size_t     lane_cap;
    wchar_t    lanes[128][64];
    int        nlanes;
    /* Editing */
    bool       on_tasks;                /* the keys act on the list of tasks (the last thing pressed), not on the timeline */
    GrRename   ren;
    int        clip;                    /* what was copied, and itself */
    GrObjId    clip_task;
    GrStep     clip_step;
    GrKey      clip_key;
    wchar_t    clip_target[96];
    char       clip_prop[24];
    GrObjId    drag_task, drop_scene, drop_before;  /* a task dragged along the list, and where it would go */
    float      py, drop_y;              /* drop_y < 0: nowhere */
    struct { int task; GrObjId scene; float y, h; } lrows[512];    /* the list as drawn: a scene's heading (task -1) or a task */
    int        nlrows;
    int        menu_track;              /* the lane whose menu is open, and the moment */
    float      menu_ms;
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

/* Where the moment t_off is: a little in from the edge, so that what is at the start shows whole */
static float x_start(const Tasks* v) { return v->r_lanes.x + 12.0f * v->panel.ui.scale; }
static float x_of(Tasks* v, float ms) { return x_start(v) + (ms - v->t_off) * v->k; }
static float ms_of(Tasks* v, float x) { return v->t_off + (x - x_start(v)) / v->k; }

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

static GrAnimator* animating(Tasks* v) { GrAnimator* a = gr_studio_animator(); return a->on && a->task == v->task ? a : NULL; }

/* Is the scene being edited the one the audience sees? */
static bool on_air(void) { return gr_scene_on_air(P_(), gr_studio_edited()); }

/* The scene being edited, as listed (not the draft it is prepared in) */
static GrObjId edited_listed(void) {
    const GrScene* sc = gr_scene_get(P_(), gr_studio_edited());
    return !sc ? 0 : sc->draft_of ? sc->draft_of : sc->id;
}

/* The scene the task is for, when it is not the one being edited; NULL: it can be worked on here */
static const GrScene* elsewhere(const GrTask* t) {
    return t && t->scene && t->scene != edited_listed() ? gr_scene_get(P_(), t->scene) : NULL;
}

/* Can the task be seen without running it: has it points for what is in the scene being edited, off air? */
static bool rehearsable(const GrTask* t) {
    const GrObjId s = gr_studio_edited();
    if (!t || on_air() || elsewhere(t)) return false;
    bool any = false;
    for (size_t i = 0; i < t->tracks.count && !any; ++i) {
        const GrTrack* k = &t->tracks.items[i];
        if (k->off || !k->keys.count) continue;
        GrTargets ts;
        gr_targets(P_(), k->target, s, &ts);
        for (size_t q = 0; q < ts.n; ++q) any |= ts.at[q].type == GR_OBJ_LAYER && ts.at[q].scene == s;
        gr_targets_free(&ts);
    }
    return any;
}

/* The scene as it is at the cursor, and what is changed on it becoming points: never on air */
static GrAnimator* animate(Tasks* v) {
    GrAnimator* a = animating(v);
    if (a) return a;
    if (!task_of(v) || on_air() || elsewhere(task_of(v))) return NULL;
    if (gr_task_running(P_(), v->task, gr_now(), NULL)) return NULL;       /* it runs for real: looking at it doesn't stop it */
    a = gr_studio_animator();
    if (a->on) gr_animate_stop(a, P_());
    return gr_animate_start(a, P_(), v->task, gr_studio_edited(), v->cursor) ? a : NULL;
}

/* Work on another task */
static void pick_task(Tasks* v, GrObjId id);
static void fit(Tasks* v);

static const GrKey* key_sel(Tasks* v, const GrTrack** track) {
    const GrTask* t = task_of(v);
    if (!t || v->sel_track < 0 || (size_t)v->sel_track >= t->tracks.count) return NULL;
    const GrTrack* k = &t->tracks.items[v->sel_track];
    if (v->sel_key < 0 || (size_t)v->sel_key >= k->keys.count) return NULL;
    if (track) *track = k;
    return &k->keys.items[v->sel_key];
}

/* The property a track moves: by what its target is */
static const GrProp* track_prop(const GrTrack* k) {
    GrTargets ts;
    const GrProp* p = NULL;
    gr_targets(P_(), k->target, 0, &ts);
    for (size_t i = 0; i < ts.n && !p; ++i) p = gr_prop_find(ts.at[i].type, k->prop);
    gr_targets_free(&ts);
    return p ? p : gr_prop_find(GR_OBJ_LAYER, k->prop);
}

static void value_text(const GrProp* p, double x, wchar_t* out, int cap) {
    if (p && p->type == GR_P_COLOR) gr_color_text((GrColor)x, out, cap);
    else if (p && p->type == GR_P_BOOL) swprintf(out, (size_t)cap, x != 0.0 ? L"on" : L"off");
    else if (p && p->type == GR_P_ENUM) swprintf(out, (size_t)cap, L"%hs", gr_enum_name(p, (int)x));
    else swprintf(out, (size_t)cap, L"%g", fabs(x) >= 100.0 ? round(x * 10.0) / 10.0 : round(x * 1000.0) / 1000.0);
}

static void select_key(Tasks* v, int track, int key) {
    v->sel = -1;
    v->typing = false;
    v->on_tasks = false;
    v->sel_track = track;
    v->sel_key = key;
    const GrTrack* k = NULL;
    const GrKey* q = key_sel(v, &k);
    if (q) { wchar_t t[64]; value_text(track_prop(k), q->v, t, 64); gr_textbox_set(&v->value, t); }
    gr_panel_damage_all(&v->panel);
}

static void select_step(Tasks* v, int i) {
    v->sel = i;
    v->sel_track = v->sel_key = -1;
    v->typing = false;
    v->on_tasks = false;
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

static void pick_task(Tasks* v, GrObjId id) {
    if (id != v->task) gr_animate_stop(gr_studio_animator(), P_());
    v->task = id;
    v->sel = v->sel_track = v->sel_key = -1;
    v->typing = false;
    v->on_tasks = true;
    gr_select_object(GR_OBJ_TASK, id, 0);
    fit(v);
    gr_panel_damage_all(&v->panel);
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
    g[1] = (GrBarGroup){ .w = fmaxf(gr_button_width(ui, L"Run live", GR_ICON_PLAY), gr_button_width(ui, L"Pause", GR_ICON_PAUSE)), .prio = 10 };
    GrAnimator* an = animating(v);
    g[2] = (GrBarGroup){ .w = gr_button_width(ui, L"Add", GR_ICON_PLUS), .prio = 9 };
    g[7] = (GrBarGroup){ .w = gr_button_width(ui, L"Signal", GR_ICON_KEY), .prio = 8 };
    g[8] = (GrBarGroup){ .w = h, .prio = 4 };
    g[3] = (GrBarGroup){ .w = rec ? gr_button_width(ui, L"Stop recording", GR_ICON_STOP) : h, .prio = 11 };
    g[4] = (GrBarGroup){ .w = h * 3.0f + gap * 2.0f, .prio = 3, .right = true };
    g[5] = (GrBarGroup){ .w = gr_px(ui, 70.0f), .prio = 2, .flex = true };
    GrRectF more;
    /* as they go: the task, play, add, signal, round, the rest, zoom, time */
    GrBarGroup o[8] = { g[0], g[1], g[2], g[7], g[8], g[3], g[4], g[5] };
    gr_bar_fit(o, 8, r.x + pad, r.x + r.w - pad, y, h, gap, 0.0f, &more);
    static const int kAt[8] = { 0, 1, 2, 7, 8, 3, 4, 5 };
    for (int i = 0; i < 8; ++i) g[kAt[i]] = o[i];
    if (g[0].r.w > 0 && t && gr_rename_is(&v->ren, GR_OBJ_TASK, t->id)) gr_rename_draw(&v->ren, ui, p, g[0].r);
    else if (g[0].r.w > 0) { gr_button(ui, p, HIT_PICK, g[0].r, name, GR_ICON_CHEVRON_DOWN, false, P->tasks.count > 0); gr_hit_tip(p, L"Task\nChoose the task to edit, or make a new one; right-click: rename, duplicate, delete"); }
    if (g[1].r.w > 0) {
        const bool see = !an && !running && rehearsable(t);
        if (an) gr_button(ui, p, HIT_RUN, g[1].r, an->playing ? L"Pause" : L"Play", an->playing ? GR_ICON_PAUSE : GR_ICON_PLAY, true, true);
        else gr_button(ui, p, HIT_RUN, g[1].r, running ? L"Stop" : see || !t || (!t->steps.count && !t->tracks.count) ? L"Play" : L"Run live", running ? GR_ICON_STOP : GR_ICON_PLAY, true, t && (t->steps.count || t->tracks.count));
        gr_hit_tip(p, an || see ? L"Play (Space)\nSee it move in the scene you are preparing; the audience sees nothing. Its other steps (cuts, texts\x2026) only happen when it runs live" : running ? L"Stop (Space)\nEnds this task's run; what moved stays where it is" : L"Run live (Space)\nRuns it for real, from the start: the audience sees it");
    }
    if (g[7].r.w > 0) { gr_button(ui, p, HIT_SIGNAL, g[7].r, L"Signal", GR_ICON_KEY, v->listening, t != NULL); gr_hit_tip(p, L"Signal\nA key, a combination or a button of any device (pedal, pad, gamepad, MIDI) that runs this task, while the composer is in Live"); }
    if (g[8].r.w > 0) { gr_icon_button(ui, p, HIT_LOOP, g[8].r, GR_ICON_REFRESH, t && t->loop); gr_hit_tip(p, L"Loop\nAt its end the task starts again, until it is stopped"); }
    if (g[2].r.w > 0) { gr_button(ui, p, HIT_ADD, g[2].r, L"Add", GR_ICON_PLUS, false, t != NULL); gr_hit_tip(p, L"Add\nA point for the selected layer (its place, size, opacity, an effect\x2026), a cut, a scene to preview or air, a layer shown, hidden or faded, a sound faded or muted, a title's text, another task, any property: at the cursor"); }
    if (g[3].r.w > 0) {
        if (rec) { gr_button(ui, p, HIT_REC, g[3].r, L"Stop recording", GR_ICON_STOP, true, true); gr_hit_tip(p, L"Stop recording\nWhat you do is becoming steps of this task until you stop"); }
        else { gr_icon_button(ui, p, HIT_MORE, g[3].r, GR_ICON_MORE, false); gr_hit_tip(p, L"More"); }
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
        else { fmt_time(v->cursor, a, 24); swprintf(s, 80, L"%ls of %ls", a, len); }
        GrFont* f = font(ui, 400, 11.0f);
        const float tw = gr_font_width(f, s, -1);
        if (tw <= g[5].r.w) gr_text(ui->canvas, f, g[5].r.x + g[5].r.w - tw, roundf(y + (h + gr_font_cap(f)) * 0.5f), s, running ? GR_C_ACCENT_HI : GR_C_TEXT_DIM, 0.0f);
    }
    gr_canvas_rect(ui->canvas, (GrRectF){ r.x, r.y + r.h - 1.0f, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
}

/* Under the bar: what is being worked on, and the signals that run it */
static void draw_strip(Tasks* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrTask* t = task_of(v);
    const float pad = gr_px(ui, 10.0f), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    GrAnimator* an = animating(v);
    gr_canvas_rect(c, r, an ? GR_RGBA(0xC42B1C, 0x22) : GR_C_PANEL, 0.0f);
    gr_canvas_rect(c, (GrRectF){ r.x, r.y + r.h - line, r.w, line }, GR_C_LINE, 0.0f);
    if (!t) return;
    /* The way out of animating, then the signals, at the right */
    float right = r.x + r.w - pad;
    if (an) {
        const float dh = gr_px(ui, 22.0f), dw = gr_button_width(ui, L"Done", GR_ICON_CHECK);
        right -= dw;
        gr_button(ui, p, HIT_ANIMATE, (GrRectF){ right, roundf(r.y + (r.h - dh) * 0.5f), dw, dh }, L"Done", GR_ICON_CHECK, false, true);
        gr_hit_tip(p, L"Done (Esc)\nThe layers go back to where they were in the scene; the points stay");
        right -= gr_px(ui, 8.0f);
    }
    const float ch = gr_px(ui, 20.0f), cy = roundf(r.y + (r.h - ch) * 0.5f);
    for (size_t i = t->signals.count; i-- > 0;) {
        const float w = gr_chip_width(ui, t->signals.items[i].label, NULL);
        if (right - w < r.x + r.w * 0.45f) break;
        gr_chip(ui, p, gr_id(KIND_SIG, (uint32_t)i), (GrRectF){ right - w, cy, w, ch }, t->signals.items[i].label, NULL, gr_studio_live() && !an);
        gr_hit_tip(p, gr_studio_live() ? L"This runs the task\nClick for more" : L"This runs the task, but not now: the composer is in Preparation\nClick for more");
        right -= w + gr_px(ui, 5.0f);
    }
    const GrScene* sc = gr_scene_get(P, gr_studio_edited()), *mine = t->scene ? gr_scene_get(P, t->scene) : NULL, *other = elsewhere(t);
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fb = font(ui, 600, GR_LABEL_PX);
    float x = r.x + pad;
    /* The scene it is for */
    {
        const float sh = gr_px(ui, 22.0f), y = roundf(r.y + (r.h - sh) * 0.5f);
        const wchar_t* name = mine ? mine->name : L"Any scene";
        const float sw = fminf(gr_button_width(ui, name, GR_ICON_CHEVRON_DOWN), gr_px(ui, 150.0f));
        gr_button(ui, p, HIT_SCENE, (GrRectF){ x, y, sw, sh }, name, GR_ICON_CHEVRON_DOWN, false, true);
        gr_hit_tip(p, L"The scene this task is for\nIt is listed under that scene and animated in it. Another one: what it does to the layers of this one, it does to those of the same name there");
        x += sw + gr_px(ui, 10.0f);
    }
    const float base = roundf(r.y + (r.h + gr_font_cap(f)) * 0.5f);
    wchar_t a[160], tm[24];
#define SAY(fnt, txt, col) do { const float w_ = gr_font_width(fnt, txt, -1); if (x < right - gr_px(ui, 12.0f)) gr_text(c, fnt, x, base, txt, col, right - x); x += w_; } while (0)
    if (an) {
        gr_canvas_rect(c, (GrRectF){ x, r.y + (r.h - gr_px(ui, 8.0f)) * 0.5f, gr_px(ui, 8.0f), gr_px(ui, 8.0f) }, GR_C_CLOSE, gr_px(ui, 4.0f));
        x += gr_px(ui, 14.0f);
        fmt_time(an->at_ms, tm, 24);
        swprintf(a, 160, L"%ls at %ls", sc ? sc->name : L"", tm);
        SAY(fb, a, GR_C_TEXT);
        SAY(f, L"    move or change a layer in the composer: it becomes a point here", GR_C_TEXT_DIM);
    } else if (P->error[0]) {
        SAY(f, P->error, GR_C_WARN);
    } else if (task_of(v) && gr_task_running(P, v->task, gr_now(), NULL)) {
        SAY(fb, L"Running live", GR_RGB(0xFF8A7A));
        SAY(f, L"    Stop it to animate it", GR_C_TEXT_DIM);
    } else if (other) {
        wchar_t open[96];
        swprintf(open, 96, L"Open %ls", other->name);
        const float oh = gr_px(ui, 22.0f), ow = fminf(gr_button_width(ui, open, GR_ICON_COUNT), gr_px(ui, 180.0f));
        if (x + ow < right) {
            gr_button(ui, p, HIT_OPEN_SCENE, (GrRectF){ x, roundf(r.y + (r.h - oh) * 0.5f), ow, oh }, open, GR_ICON_COUNT, true, true);
            gr_hit_tip(p, L"Open its scene in the composer\nWhat is on air stays as it is");
            x += ow + gr_px(ui, 10.0f);
        }
        SAY(f, L"to animate it: the composer is on ", GR_C_TEXT_DIM);
        SAY(fb, sc ? sc->name : L"another", GR_C_TEXT);
    } else if (on_air()) {
        SAY(fb, sc ? sc->name : L"", GR_RGB(0xFF8A7A));
        SAY(f, L" is live: what runs here, the audience sees. To animate it, use Preparation in the composer", GR_C_TEXT_DIM);
    } else {
        SAY(f, L"Click a moment on the timeline, then change a layer of ", GR_C_TEXT_DIM);
        SAY(fb, sc ? sc->name : L"a scene", GR_C_ACCENT_HI);
        SAY(f, L": it becomes a point there", GR_C_TEXT_DIM);
    }
#undef SAY
}

/* The tasks, under the scene each is for */
static void draw_list(Tasks* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 10.0f), hh = gr_px(ui, 24.0f), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fs = font(ui, 400, 10.0f), *fg = font(ui, 600, 10.5f);
    const float y0 = gr_section(ui, r.x + pad, r.y + gr_px(ui, 10.0f), r.w - pad * 2.0f - gr_px(ui, 72.0f), L"TASKS");
    const float bs = gr_px(ui, 22.0f), by = r.y + gr_px(ui, 7.0f);
    gr_icon_button(ui, p, HIT_DEL_TASK, (GrRectF){ r.x + r.w - pad - bs, by, bs, bs }, GR_ICON_TRASH, false);
    gr_hit_tip(p, L"Delete (Del)\nThe task selected; Ctrl+Z brings it back");
    gr_icon_button(ui, p, HIT_DUP_TASK, (GrRectF){ r.x + r.w - pad - bs * 2.0f, by, bs, bs }, GR_ICON_DUPLICATE, false);
    gr_hit_tip(p, L"Duplicate (Ctrl+D)\nA copy of the task selected, without the signals that run it");
    gr_icon_button(ui, p, HIT_NEW, (GrRectF){ r.x + r.w - pad - bs * 3.0f, by, bs, bs }, GR_ICON_PLUS, false);
    gr_hit_tip(p, L"New task\nAn empty timeline, for the scene open in the composer");
    v->r_tasks = (GrRectF){ r.x, y0, r.w, fmaxf(0.0f, r.y + r.h - y0) };
    gr_hit_add(p, HIT_TASKS, v->r_tasks, GR_CURSOR_ARROW);
    /* The rows: each scene with tasks, then theirs; last those for any */
    v->nlrows = 0;
    float content = 0.0f;
    for (size_t s = 0; s <= P->scenes.count; ++s) {
        const GrObjId scene = s < P->scenes.count ? P->scenes.items[s].id : 0;
        if (scene && !gr_scene_listed(&P->scenes.items[s])) continue;
        bool any = false;
        for (size_t i = 0; i < P->tasks.count; ++i) {
            const GrObjId ts = gr_scene_get(P, P->tasks.items[i].scene) ? P->tasks.items[i].scene : 0;
            if (ts != scene || v->nlrows + 2 > (int)GR_COUNT(v->lrows)) continue;
            if (!any) {
                any = true;
                v->lrows[v->nlrows].task = -1; v->lrows[v->nlrows].scene = scene; v->lrows[v->nlrows].y = content; v->lrows[v->nlrows++].h = hh;
                content += hh;
            }
            v->lrows[v->nlrows].task = (int)i; v->lrows[v->nlrows].scene = scene; v->lrows[v->nlrows].y = content; v->lrows[v->nlrows++].h = rh;
            content += rh;
        }
    }
    v->s_tasks.view = v->r_tasks.h;
    v->s_tasks.content = content;
    gr_scroll_clamp(&v->s_tasks);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(v->r_tasks));
    const GrTime now = gr_now();
    for (int k = 0; k < v->nlrows; ++k) {
        const GrRectF row = { r.x, v->r_tasks.y + v->lrows[k].y - v->s_tasks.pos, r.w, v->lrows[k].h };
        if (row.y + row.h < v->r_tasks.y) continue;
        if (row.y > v->r_tasks.y + v->r_tasks.h) break;
        if (v->lrows[k].task < 0) {
            const GrScene* sc = gr_scene_get(P, v->lrows[k].scene);
            const bool open = sc && sc->id == edited_listed();
            const uint32_t gid = gr_id(KIND_GROUP, sc ? sc->id : 0);
            const float base = roundf(row.y + row.h - gr_px(ui, 7.0f));
            gr_hit_add(p, gid, row, sc ? GR_CURSOR_HAND : GR_CURSOR_ARROW);
            gr_hit_tip(p, sc ? L"The scene these tasks are for\nClick to open it in the composer. Drag a task under another scene to make it for that one" : L"Tasks for no scene in particular: they act on whatever they name, wherever it is");
            gr_text(c, fg, row.x + pad, base, sc ? sc->name : L"Any scene", open ? GR_C_ACCENT_HI : p->hot == gid ? GR_C_TEXT : GR_C_TEXT_DIM, row.w - pad * 2.0f);
            continue;
        }
        const uint32_t i = (uint32_t)v->lrows[k].task;
        const GrTask* t = &P->tasks.items[i];
        const uint32_t id = gr_id(KIND_TASK, i);
        if (t->id == v->task) {
            gr_canvas_rect(c, row, GR_C_SELECTED, 0.0f);
            if (v->on_tasks) gr_canvas_rect(c, (GrRectF){ row.x, row.y, line * 2.0f, row.h }, GR_C_ACCENT, 0.0f);     /* the keys are for it */
        }
        else if (p->hot == id) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
        gr_hit_tip(p, L"Edit this task\nDouble-click: rename it \x00B7 Right-click: duplicate, delete, its scene and more \x00B7 Drag it to put it elsewhere in the list");
        const bool on = gr_task_running(P, t->id, now, NULL);
        const float ip = gr_px(ui, 22.0f);
        const GrRectF play = { row.x + pad - gr_px(ui, 4.0f), row.y + (row.h - ip) * 0.5f, ip, ip };
        gr_icon_button(ui, p, gr_id(KIND_PLAY, i), play, on ? GR_ICON_STOP : GR_ICON_PLAY, on);
        gr_hit_tip(p, on ? L"Stop it" : L"Run it now, live: the audience sees it");
        const float tx = play.x + ip + gr_px(ui, 6.0f);
        if (gr_rename_is(&v->ren, GR_OBJ_TASK, t->id)) {
            gr_rename_draw(&v->ren, ui, p, (GrRectF){ tx - gr_px(ui, 6.0f), row.y + (row.h - gr_px(ui, 24.0f)) * 0.5f, row.x + row.w - pad - tx + gr_px(ui, 10.0f), gr_px(ui, 24.0f) });
            continue;
        }
        wchar_t len[24], d[48];
        fmt_time(gr_task_length(t), len, 24);
        size_t pts = 0;
        for (size_t q = 0; q < t->tracks.count; ++q) pts += t->tracks.items[q].keys.count;
        int dn = swprintf(d, 48, L"%ls", len);
        if (pts) dn += swprintf(d + dn, (size_t)(48 - dn), L" \x00B7 %zu point%ls", pts, pts == 1 ? L"" : L"s");
        if (t->steps.count || !pts) swprintf(d + dn, (size_t)(48 - dn), L" \x00B7 %zu step%ls", t->steps.count, t->steps.count == 1 ? L"" : L"s");
        gr_text(c, f, tx, roundf(row.y + row.h * 0.5f - gr_px(ui, 2.0f)), t->name, t->id == gr_studio_recording() ? GR_C_CLOSE : GR_C_TEXT, row.x + row.w - pad - tx);
        gr_text(c, fs, tx, roundf(row.y + row.h * 0.5f + gr_font_cap(fs) + gr_px(ui, 2.0f)), d, GR_C_TEXT_FAINT, row.x + row.w - pad - tx);
    }
    if (v->drag == DRAG_TASK && v->drop_y >= 0.0f) gr_canvas_rect(c, (GrRectF){ r.x, v->r_tasks.y + v->drop_y - v->s_tasks.pos - line, r.w, line * 2.0f }, GR_C_ACCENT, 0.0f);
    if (!P->tasks.count) gr_text(c, font(ui, 400, 11.0f), r.x + pad, y0 + gr_px(ui, 14.0f), L"None yet: + makes one", GR_C_TEXT_FAINT, r.w - pad * 2.0f);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_T, &v->s_tasks, v->r_tasks);
}

/* The editor of the selected step: its moment, duration, curve and value, flowing onto more lines when narrow */
static float draw_inspector(Tasks* v, GrUi* ui, GrRectF r, bool measure) {
    GrPanel* p = &v->panel;
    const GrTask* t = task_of(v);
    const GrTrack* kt = NULL;
    const GrKey* key = key_sel(v, &kt);
    if (!t || (!key && (v->sel < 0 || (size_t)v->sel >= t->steps.count))) return 0.0f;
    static const GrStep kNone;
    const GrStep* s = key ? &kNone : &t->steps.items[v->sel];
    const float pad = gr_px(ui, GR_PAD), h = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 10.0f), lh = h + gr_px(ui, 8.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const bool number = s->act == GR_ACT_SET;
    const bool has_value = s->act == GR_ACT_SET || s->act == GR_ACT_FIELD || s->act == GR_ACT_TBAR || s->act == GR_ACT_RUN || s->act == GR_ACT_SPARE || s->act == GR_ACT_REPLAY;
    /* The fields in order, each a label and a control of a width */
    typedef struct { const wchar_t* label; float w; int what; } Field;
    Field fl[6];
    int n = 0;
    if (key) {
        fl[n++] = (Field){ L"At", gr_px(ui, 110.0f), 5 };
        fl[n++] = (Field){ L"Value", gr_px(ui, 110.0f), 3 };
        if ((size_t)v->sel_key + 1 < kt->keys.count) fl[n++] = (Field){ L"To the next", gr_px(ui, 400.0f), 6 };
    } else fl[n++] = (Field){ L"At", gr_px(ui, 110.0f), 0 };
    if (number) fl[n++] = (Field){ L"Over", gr_px(ui, 110.0f), 1 };
    if (number && s->dur_ms > 0.0f) fl[n++] = (Field){ L"Curve", gr_px(ui, 230.0f), 2 };
    if (has_value) fl[n++] = (Field){ L"Value", gr_px(ui, 150.0f), 3 };
    fl[n++] = (Field){ NULL, gr_button_width(ui, L"Remove", GR_ICON_COUNT), 4 };
    float x = r.x + pad, y = r.y + gr_px(ui, 30.0f);
    const float right = r.x + r.w - pad;
    for (int i = 0; i < n; ++i) {
        const float lw = fl[i].label ? gr_font_width(f, fl[i].label, -1) + gr_px(ui, 6.0f) : 0.0f;
        float cw = fl[i].w;
        if (fl[i].what == 3 && !key) cw = fmaxf(cw, fminf(gr_px(ui, 320.0f), right - x - lw));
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
                case 5:
                    fmt_time(key->at_ms, txt, 32);
                    gr_stepper(ui, p, HIT_KAT, cr, txt, true);
                    gr_hit_tip_id(p, HIT_KAT, L"When, from the start\nDrag sideways (10 ms a pixel), or drag the point on the timeline");
                    break;
                case 6: {
                    static const wchar_t* const kEase[] = { L"Linear", L"Ease", L"In", L"Out", L"Hold", L"Over", L"Bounce" };
                    static const wchar_t* const kTip[] = { L"Linear\nThe same speed all the way to the next point", L"Ease\nStarts and ends gently",
                                                           L"Ease in\nStarts slowly, ends at full speed", L"Ease out\nStarts at full speed and settles", L"Hold\nStays, then jumps at the next point",
                                                           L"Over\nGoes a little past the next point and comes back to it", L"Bounce\nFalls on the next point and bounces on it" };
                    gr_segmented(ui, p, KIND_EASE, cr, kEase, 7, key->ease, true);
                    for (int k = 0; k < 7; ++k) gr_hit_tip_id(p, gr_id(KIND_EASE, (uint32_t)k), kTip[k]);
                    break;
                }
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
                    if (key && !v->typing) { wchar_t now[64]; value_text(track_prop(kt), key->v, now, 64); gr_textbox_set(&v->value, now); }   /* moved in the composer meanwhile */
                    gr_textbox(ui, p, HIT_VALUE, cr, &v->value, L"value", GR_ICON_COUNT, v->typing && p->focused);
                    if (key) gr_hit_tip(p, L"Value\nWhat the property is at this point: a number, or a colour as #RRGGBB. Enter applies it");
                    else gr_hit_tip(p, L"Value\nA number, a text, or $name for a parameter given when the task is run; +=n and -=n count from where it is. Enter applies it.");
                    break;
                default:
                    gr_button(ui, p, HIT_REMOVE, cr, L"Remove", GR_ICON_COUNT, false, true);
                    gr_hit_tip(p, key ? L"Remove the point (Delete)" : L"Remove the step (Delete)");
                    break;
            }
        }
        x += lw + cw + gap;
    }
    const float total = y + lh - r.y;
    if (!measure) {
        wchar_t what[200], sum[120];
        if (key) {
            wchar_t who[96], prop[64];
            gr_track_label(P_(), kt, who, 96, prop, 64);
            swprintf(what, 200, L"%ls \x00B7 %ls \x00B7 point %d of %zu", who, prop, v->sel_key + 1, kt->keys.count);
        } else {
            gr_step_summary(s, sum, 120);
            swprintf(what, 200, L"%ls \x00B7 %ls", v->lanes[v->lane_of[v->sel]], sum);
        }
        gr_text(ui->canvas, font(ui, 600, GR_LABEL_PX), r.x + pad, r.y + gr_px(ui, 18.0f), what, GR_C_TEXT, r.w - pad * 2.0f);
    }
    return total;
}

static const GrColor kPoint = 0xFFFFC857u;

/* A lane of points' name: whose it is (heading), or the property, with its value at the cursor */
static void draw_track_head(Tasks* v, GrUi* ui, const GrTask* t, bool head, int i, GrRectF row) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrTrack* k = &t->tracks.items[i];
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fb = font(ui, 600, GR_LABEL_PX), *fs = font(ui, 400, 10.0f);
    wchar_t who[96], what[64];
    gr_track_label(P_(), k, who, 96, what, 64);
    if (head) gr_canvas_rect(c, row, GR_RGBA(0xFFFFFF, 0x0A), 0.0f);
    gr_canvas_rect(c, (GrRectF){ row.x, row.y + row.h - line, row.w, line }, GR_C_LINE, 0.0f);
    const float right = row.x + v->label_w, ip = gr_px(ui, 13.0f);
    if (head) {
        GrTargets ts;
        gr_targets(P_(), k->target, gr_studio_edited(), &ts);
        const bool lost = ts.n == 0;
        gr_targets_free(&ts);
        if (lost) { wchar_t gone[112]; swprintf(gone, 112, L"%ls (gone)", who); wcsncpy(who, gone, 95); who[95] = 0; }
        const uint32_t wid = gr_id(KIND_WHO, (uint32_t)i), wbin = gr_id(KIND_WHO_BIN, (uint32_t)i);
        const bool trash = lost || p->hot == wid || p->hot == wbin;
        gr_text(c, fb, row.x + gr_px(ui, 10.0f), roundf(row.y + (row.h + gr_font_cap(fb)) * 0.5f), who, lost ? GR_C_WARN : GR_C_TEXT, v->label_w - gr_px(ui, trash ? 36.0f : 14.0f));
        gr_hit_add(p, gr_id(KIND_WHO, (uint32_t)i), (GrRectF){ row.x, row.y, v->label_w, row.h }, GR_CURSOR_HAND);
        gr_hit_tip(p, lost ? L"Nothing is called this now: it was removed or renamed\nIts points are kept in case it comes back; the bin removes them" : L"Click to select it");
        if (trash) {
            gr_draw_icon(ui, GR_ICON_TRASH, (GrRectF){ right - gr_px(ui, 8.0f) - ip, row.y + (row.h - ip) * 0.5f, ip, ip }, 13.0f, p->hot == wbin ? GR_C_TEXT : GR_C_TEXT_FAINT);
            gr_hit_add(p, wbin, (GrRectF){ right - gr_px(ui, 12.0f) - ip, row.y, ip + gr_px(ui, 8.0f), row.h }, GR_CURSOR_HAND);
            gr_hit_tip(p, L"Remove all its points from this task");
        }
        return;
    }
    const uint32_t on = gr_id(KIND_TRACK_ON, (uint32_t)i), bin = gr_id(KIND_TRACK_BIN, (uint32_t)i), name = gr_id(KIND_TRACK, (uint32_t)i);
    const bool hot = p->hot == on || p->hot == bin || p->hot == name;
    gr_hit_add(p, name, (GrRectF){ row.x, row.y, v->label_w, row.h }, GR_CURSOR_ARROW);
    gr_hit_tip(p, L"A property with points\nDouble-click its lane to put one; drag them in time");
    float x = row.x + gr_px(ui, 10.0f);
    gr_draw_icon(ui, k->off ? GR_ICON_EYE_OFF : GR_ICON_KEYFRAME, (GrRectF){ x, row.y + (row.h - ip) * 0.5f, ip, ip }, 13.0f, k->off ? GR_C_TEXT_FAINT : kPoint);
    gr_hit_add(p, on, (GrRectF){ x - gr_px(ui, 4.0f), row.y, ip + gr_px(ui, 8.0f), row.h }, GR_CURSOR_HAND);
    gr_hit_tip(p, k->off ? L"Off: these points move nothing\nClick to turn them on" : L"On\nClick to keep the points but not use them");
    x += ip + gr_px(ui, 8.0f);
    float end = right - gr_px(ui, 8.0f);
    if (hot) {
        gr_draw_icon(ui, GR_ICON_TRASH, (GrRectF){ end - ip, row.y + (row.h - ip) * 0.5f, ip, ip }, 13.0f, p->hot == bin ? GR_C_TEXT : GR_C_TEXT_FAINT);
        gr_hit_add(p, bin, (GrRectF){ end - ip - gr_px(ui, 4.0f), row.y, ip + gr_px(ui, 8.0f), row.h }, GR_CURSOR_HAND);
        gr_hit_tip(p, L"Remove this property's points");
        end -= ip + gr_px(ui, 6.0f);
    } else {
        wchar_t val[64];
        const GrProp* pr = track_prop(k);
        bool still = k->keys.count > 1;
        for (size_t q = 1; q < k->keys.count; ++q) still &= k->keys.items[q].v == k->keys.items[0].v;
        if (still) wcscpy(val, L"doesn't change");
        else value_text(pr, gr_track_at(k, pr ? pr->type : GR_P_FLOAT, v->cursor), val, 64);
        const float w = gr_font_width(fs, val, -1);
        gr_text(c, fs, end - w, roundf(row.y + (row.h + gr_font_cap(fs)) * 0.5f), val, GR_C_TEXT_FAINT, 0.0f);
        end -= w + gr_px(ui, 6.0f);
    }
    gr_text(c, f, x, roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f), what, k->off ? GR_C_TEXT_FAINT : GR_C_TEXT_DIM, end - x);
}

static void diamond(GrCanvas* c, float x, float y, float r, GrColor fill) {
    /* two thick strokes crossing would leave a notch: rows of it instead, one pixel each */
    const int n = (int)ceilf(r);
    for (int k = -n; k <= n; ++k) {
        const float w = r - fabsf((float)k);
        if (w > 0.0f) gr_canvas_rect(c, (GrRectF){ x - w, y + (float)k - 0.5f, w * 2.0f, 1.0f }, fill, 0.0f);
    }
}

/* A lane's points: a property's with the way between them, or all of one thing's together, faint */
static void draw_points(Tasks* v, GrUi* ui, const GrTask* t, bool head, int i, float y, float lane) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const float cy = roundf(y + lane * 0.5f) + 0.5f, line = fmaxf(1.0f, gr_px(ui, 1.0f)), left = v->r_lanes.x - gr_px(ui, 10.0f), right = v->r_lanes.x + v->r_lanes.w + gr_px(ui, 10.0f);
    if (head) {
        for (size_t q = (size_t)i; q < t->tracks.count && !wcscmp(t->tracks.items[q].target, t->tracks.items[i].target); ++q)
            for (size_t k = 0; k < t->tracks.items[q].keys.count; ++k) {
                const float x = roundf(x_of(v, t->tracks.items[q].keys.items[k].at_ms));
                if (x > left && x < right) diamond(c, x, cy, roundf(gr_px(ui, 3.0f)), GR_C_TEXT_FAINT);
            }
        return;
    }
    const GrTrack* k = &t->tracks.items[i];
    gr_hit_add(p, gr_id(KIND_TRACK, (uint32_t)i), (GrRectF){ v->r_lanes.x, y, v->r_lanes.w, lane }, GR_CURSOR_ARROW);
    gr_hit_tip(p, L"Double-click: a point here");
    const GrColor way = k->off ? GR_C_FIELD_LINE : GR_RGBA(0xFFC857, 0x80);
    double lo = 0.0, hi = 0.0;
    const GrProp* pr = track_prop(k);
    const bool curve = pr && (pr->type == GR_P_FLOAT || pr->type == GR_P_INT);
    for (size_t q = 0; q < k->keys.count; ++q) { const double x = k->keys.items[q].v; if (!q || x < lo) lo = x; if (!q || x > hi) hi = x; }
    for (size_t q = 0; q + 1 < k->keys.count; ++q) {
        const GrKey* a = &k->keys.items[q], *b = a + 1;
        const float x0 = x_of(v, a->at_ms), x1 = x_of(v, b->at_ms);
        if (x1 < left || x0 > right) continue;
        if (!curve || hi <= lo) { gr_canvas_rect(c, (GrRectF){ x0, cy - line * 0.5f, x1 - x0, line }, way, 0.0f); continue; }
        /* as the value goes: a fade reads as one at a glance */
        const int segs = GR_CLAMP((int)((x1 - x0) / gr_px(ui, 6.0f)), 1, 48);
        const float top = y + gr_px(ui, 6.0f), h = lane - gr_px(ui, 12.0f);
        float py = 0.0f;
        for (int s = 0; s <= segs; ++s) {
            const float u = (float)s / (float)segs;
            const double val = a->v + (b->v - a->v) * gr_ease((GrEase)a->ease, u);
            const float yy = top + h * (1.0f - (float)GR_CLAMP((val - lo) / (hi - lo), -0.2, 1.2));
            if (s) gr_canvas_line(c, x0 + (x1 - x0) * (float)(s - 1) / (float)segs, py, x0 + (x1 - x0) * u, yy, line, way);
            py = yy;
        }
    }
    for (size_t q = 0; q < k->keys.count && q < 0xFFF; ++q) {
        const float x = roundf(x_of(v, k->keys.items[q].at_ms));
        if (x < left || x > right) continue;
        const uint32_t id = gr_id(KIND_KEY, (uint32_t)i << 12 | (uint32_t)q);
        const bool sel = v->sel_track == i && v->sel_key == (int)q, hot = p->hot == id || p->active == id;
        const GrColor col = pr && pr->type == GR_P_COLOR ? (GrColor)k->keys.items[q].v | 0xFF000000u : k->off ? GR_C_TEXT_FAINT : kPoint;
        diamond(c, x, cy, roundf(gr_px(ui, hot || sel ? 7.0f : 6.0f)), sel ? GR_RGB(0xFFFFFF) : GR_C_BG);
        diamond(c, x, cy, roundf(gr_px(ui, hot || sel ? 5.0f : 4.5f)), col);
        gr_hit_add(p, id, (GrRectF){ x - gr_px(ui, 7.0f), y, gr_px(ui, 14.0f), lane }, GR_CURSOR_HAND);
        gr_hit_tip(p, L"A point\nDrag it in time; click to edit its value and how it goes to the next; right-click: copy, delete and more");
    }
}

/* Does a step act on something that is not there? */
static bool step_lost(const GrStep* s) {
    const GrStepCat cat = gr_step_cat(s);
    if (!s->target[0] || cat == GR_CAT_SWITCHER || cat == GR_CAT_TASKS) return false;
    GrTargets ts;
    gr_targets(P_(), s->target, 0, &ts);
    const bool lost = ts.n == 0;
    gr_targets_free(&ts);
    return lost;
}

/* A text in as many lines as it needs, the ones after the first a little in; the y of what comes next */
static float para(GrUi* ui, GrFont* f, float x, float y, float w, const wchar_t* s, GrColor col) {
    const float lh = gr_px(ui, 18.0f), step = s[0] >= L'0' && s[0] <= L'9' ? gr_px(ui, 18.0f) : 0.0f;
    bool first = true;
    while (*s) {
        const float in = first ? 0.0f : step;
        int n = 0, word = 0;
        for (; s[n]; ++n) {
            if (s[n] == L' ') word = n;
            if (n && gr_font_width(f, s, n + 1) > w - in) break;
        }
        if (s[n] && word) n = word;
        wchar_t t[200];
        n = GR_MIN(n, 199);
        wcsncpy(t, s, (size_t)n);
        t[n] = 0;
        gr_text(ui->canvas, f, x + in, y, t, col, 0.0f);
        y += lh;
        s += n;
        while (*s == L' ') s++;
        first = false;
    }
    return y + gr_px(ui, 2.0f);
}

static void draw_timeline(Tasks* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrTask* t = task_of(v);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_rect(c, r, GR_C_BG, 0.0f);
    if (!t) {
        static const wchar_t* const kWhat[] = { L"Here things move: a title that slides in, a camera that grows, a fade.", L"Each task is one of those moves, made with points in time,", L"and run live with a key, a pedal or a click." };
        for (int k = 0; k < 3; ++k) gr_text(c, font(ui, 400, 12.0f), r.x + gr_px(ui, 20.0f), r.y + gr_px(ui, 32.0f + 20.0f * (float)k), kWhat[k], GR_C_TEXT_DIM, r.w - gr_px(ui, 40.0f));
        gr_button(ui, p, HIT_NEW, (GrRectF){ r.x + gr_px(ui, 20.0f), r.y + gr_px(ui, 92.0f), gr_button_width(ui, L"New task", GR_ICON_PLUS), gr_px(ui, GR_CONTROL_H) }, L"New task", GR_ICON_PLUS, true, true);
        return;
    }
    if (!lanes_room(v, t)) return;
    v->nlanes = gr_task_lanes(t, v->lane_of, v->lanes, 128);
    /* The lanes: whose, its tracks; then the next one's; then the steps' */
    v->nrows = 0;
    for (size_t i = 0; i < t->tracks.count && v->nrows + 2 < 192 - v->nlanes; ++i) {
        if (!i || wcscmp(t->tracks.items[i].target, t->tracks.items[i - 1].target)) { v->rows[v->nrows].kind = 0; v->rows[v->nrows++].at = (int)i; }
        v->rows[v->nrows].kind = 1;
        v->rows[v->nrows++].at = (int)i;
    }
    v->step_row = v->nrows;
    for (int i = 0; i < v->nlanes; ++i) { v->rows[v->nrows].kind = 2; v->rows[v->nrows++].at = i; }
    GrAnimator* an = animating(v);
    if (an) v->cursor = an->at_ms;
    /* The inspector, when a step is selected, takes what it needs at the bottom */
    const float insp = draw_inspector(v, ui, (GrRectF){ r.x, 0, r.w, 0 }, true);
    const float ih = insp > 0.0f ? insp + gr_px(ui, 6.0f) : gr_px(ui, 26.0f);
    const GrRectF area = { r.x, r.y, r.w, fmaxf(gr_px(ui, 60.0f), r.h - ih) };
    v->r_area = area;
    v->label_w = GR_CLAMP(roundf(r.w * 0.26f), gr_px(ui, 104.0f), gr_px(ui, 220.0f));
    const float rh = gr_px(ui, RULER_DIP), lane = gr_px(ui, LANE_DIP);
    v->r_ruler = (GrRectF){ area.x + v->label_w, area.y, area.w - v->label_w, rh };
    v->r_lanes = (GrRectF){ area.x + v->label_w, area.y + rh, area.w - v->label_w, area.h - rh };
    if (v->pps <= 0.0f) fit(v);
    v->k = v->pps * ui->scale / 1000.0f;
    v->s_lanes.view = v->r_lanes.h;
    v->s_lanes.content = lane * (float)GR_MAX(v->nrows, 1);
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
    gr_hit_tip(p, L"Time\nClick or drag: the scene shows as it is at that moment, and what you change on it becomes a point there. Ctrl+wheel zooms, Shift+wheel scrolls.");
    /* Lanes: labels on the left, steps on the right */
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fs = font(ui, 400, 10.5f);
    const GrRectI ol = gr_canvas_clip_push(c, gr_recti_of((GrRectF){ area.x, v->r_lanes.y, area.w, v->r_lanes.h }));
    gr_hit_add(p, HIT_LANES, v->r_lanes, GR_CURSOR_ARROW);
    for (int q = 0; q < v->nrows; ++q) {
        const float y = v->r_lanes.y + lane * (float)q - v->s_lanes.pos;
        if (y + lane < v->r_lanes.y || y > v->r_lanes.y + v->r_lanes.h) continue;
        const int i = v->rows[q].at;
        if (v->rows[q].kind < 2) { draw_track_head(v, ui, t, v->rows[q].kind == 0, i, (GrRectF){ area.x, y, area.w, lane }); continue; }
        if (q % 2) gr_canvas_rect(c, (GrRectF){ area.x, y, area.w, lane }, GR_RGBA(0xFFFFFF, 0x05), 0.0f);
        const uint32_t lid = gr_id(KIND_LANE, (uint32_t)i), lbin = gr_id(KIND_LANE_BIN, (uint32_t)i);
        gr_canvas_rect(c, (GrRectF){ area.x, y + lane - line, area.w, line }, GR_C_LINE, 0.0f);
        /* The lane's category colour as a strip, then its name */
        int first = 0;
        while (first < (int)t->steps.count && v->lane_of[first] != i) first++;
        const GrStepCat cat = first < (int)t->steps.count ? gr_step_cat(&t->steps.items[first]) : GR_CAT_TASKS;
        gr_canvas_rect(c, (GrRectF){ area.x, y + gr_px(ui, 4.0f), gr_px(ui, 3.0f), lane - gr_px(ui, 8.0f) }, cat_color(cat), 0.0f);
        const bool gone = first < (int)t->steps.count && step_lost(&t->steps.items[first]), trash = gone || p->hot == lid || p->hot == lbin;
        wchar_t nm[80];
        swprintf(nm, 80, gone ? L"%ls (gone)" : L"%ls", v->lanes[i]);
        gr_text(c, f, area.x + gr_px(ui, 10.0f), roundf(y + (lane + gr_font_cap(f)) * 0.5f), nm, gone ? GR_C_WARN : GR_C_TEXT_DIM, v->label_w - gr_px(ui, trash ? 36.0f : 14.0f));
        gr_hit_add(p, lid, (GrRectF){ area.x, y, v->label_w, lane }, GR_CURSOR_ARROW);
        gr_hit_tip(p, gone ? L"Nothing is called this now: it was removed or renamed\nThese steps do nothing; the bin removes them" : L"What these steps act on");
        if (trash) {
            const float ip = gr_px(ui, 13.0f), right = area.x + v->label_w;
            gr_draw_icon(ui, GR_ICON_TRASH, (GrRectF){ right - gr_px(ui, 8.0f) - ip, y + (lane - ip) * 0.5f, ip, ip }, 13.0f, p->hot == lbin ? GR_C_TEXT : GR_C_TEXT_FAINT);
            gr_hit_add(p, lbin, (GrRectF){ right - gr_px(ui, 12.0f) - ip, y, ip + gr_px(ui, 8.0f), lane }, GR_CURSOR_HAND);
            gr_hit_tip(p, L"Remove all the steps of this lane");
        }
    }
    gr_canvas_rect(c, (GrRectF){ v->r_lanes.x - line, v->r_lanes.y, line, v->r_lanes.h }, GR_C_LINE, 0.0f);
    gr_canvas_clip(c, ol);
    const GrRectI os = gr_canvas_clip_push(c, gr_recti_of(v->r_lanes));
    for (int q = 0; q < v->step_row; ++q) {
        const float y = v->r_lanes.y + lane * (float)q - v->s_lanes.pos;
        if (y + lane < v->r_lanes.y || y > v->r_lanes.y + v->r_lanes.h) continue;
        draw_points(v, ui, t, v->rows[q].kind == 0, v->rows[q].at, y, lane);
    }
    for (size_t i = 0; i < t->steps.count; ++i) {
        const GrStep* s = &t->steps.items[i];
        const int ln = v->lane_of[i];
        const float y = v->r_lanes.y + lane * (float)(ln + v->step_row) - v->s_lanes.pos;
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
            gr_hit_tip(p, L"A step at a moment\nDrag to move it in time; click to edit it below; right-click: copy, delete and more");
        }
    }
    /* The cursor, and where the task is while it runs */
    const float cx = roundf(x_of(v, v->cursor));
    gr_canvas_rect(c, (GrRectF){ cx, v->r_lanes.y, line, v->r_lanes.h }, an ? GR_C_CLOSE : GR_RGBA(0x8A69F8, 0xA0), 0.0f);
    float at = 0.0f;
    const bool running = gr_task_running(P, t->id, gr_now(), &at);
    if (running) {
        const float hx = roundf(x_of(v, at));
        gr_canvas_rect(c, (GrRectF){ hx, v->r_lanes.y, fmaxf(2.0f, gr_px(ui, 2.0f)), v->r_lanes.h }, GR_C_CLOSE, 0.0f);
    }
    if (!t->steps.count && !t->tracks.count) {
        const bool away = elsewhere(t) != NULL, air = on_air() && !away;
        const wchar_t* const how[] = { away ? L"This task is for another scene. Open it first, with the button above" : air ? L"This scene is live. Choose Preparation in the composer first, so that the audience doesn't see you work" : L"To make something move:",
                                       L"1   Click the ruler above at 0 s, and in the composer put the layer where it starts", L"2   Click the ruler where it should end, and move the layer there",
                                       L"3   Play. The layer travels from one point to the other", L"Then Signal gives it a key or a pedal to run it live. Add: fades, cuts, texts, other tasks" };
        const float gx = roundf(x_of(v, 0.0f)) + gr_px(ui, 14.0f);
        float ty = v->r_lanes.y + gr_px(ui, 26.0f);
        for (int k = 0; k < 5; ++k) {
            if (k == 4) ty += gr_px(ui, 8.0f);
            ty = para(ui, font(ui, k ? 400 : 600, 12.0f), gx, ty, v->r_lanes.x + v->r_lanes.w - gx - gr_px(ui, 10.0f), how[k], !k ? air || away ? GR_C_WARN : GR_C_TEXT : k < 4 ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT);
        }
    }
    gr_canvas_clip(c, os);
    /* Cursor and playhead marks on the ruler */
    const GrRectI orl2 = gr_canvas_clip_push(c, gr_recti_of(v->r_ruler));
    gr_canvas_rect(c, (GrRectF){ cx - gr_px(ui, 4.0f), v->r_ruler.y + v->r_ruler.h - gr_px(ui, 6.0f), gr_px(ui, 9.0f), gr_px(ui, 6.0f) }, an ? GR_C_CLOSE : GR_C_ACCENT, gr_px(ui, 2.0f));
    if (running) gr_canvas_rect(c, (GrRectF){ roundf(x_of(v, at)), v->r_ruler.y, fmaxf(2.0f, gr_px(ui, 2.0f)), v->r_ruler.h }, GR_C_CLOSE, 0.0f);
    gr_canvas_clip(c, orl2);
    gr_scroll_draw(ui, p, HIT_SCROLL_L, &v->s_lanes, v->r_lanes);
    /* Below: the selected step's editor, or a hint */
    const GrRectF ir = { r.x, area.y + area.h, r.w, r.h - area.h };
    gr_canvas_rect(c, ir, GR_C_PANEL, 0.0f);
    gr_canvas_rect(c, (GrRectF){ ir.x, ir.y, ir.w, line }, GR_C_LINE, 0.0f);
    if (insp > 0.0f) draw_inspector(v, ui, ir, false);
    else gr_text(c, font(ui, 400, 11.0f), ir.x + gr_px(ui, GR_PAD), roundf(ir.y + ir.h * 0.5f + gr_px(ui, 4.0f)), t->tracks.count ? L"Click a point to edit it \x00B7 double-click a lane for a new one \x00B7 Space plays" : !t->steps.count ? L"" : L"Click a step to edit it \x00B7 Space plays", GR_C_TEXT_FAINT, ir.w - gr_px(ui, GR_PAD) * 2.0f);
}

/* Waiting for the signal */
static void draw_listen(Tasks* v, GrUi* ui, GrRectF body) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    gr_canvas_rect(c, body, GR_RGBA(0x0A0A0D, 0xC0), 0.0f);
    gr_hit_add(p, HIT_CANCEL, body, GR_CURSOR_ARROW);
    const float w = fminf(gr_px(ui, 380.0f), body.w - gr_px(ui, 20.0f)), h = gr_px(ui, 128.0f), pad = gr_px(ui, 18.0f);
    const GrRectF r = { roundf(body.x + (body.w - w) * 0.5f), roundf(body.y + fmaxf(gr_px(ui, 8.0f), (body.h - h) * 0.5f)), w, h };
    gr_canvas_frame(c, r, GR_C_POPUP, gr_px(ui, 8.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_ACCENT);
    const GrTask* t = task_of(v);
    wchar_t s[120];
    swprintf(s, 120, L"What should run \x201C%ls\x201D?", t ? t->name : L"");
    GrFont* fb = font(ui, 600, 14.0f), *f = font(ui, 400, GR_LABEL_PX);
    gr_text(c, fb, r.x + pad, r.y + gr_px(ui, 34.0f), s, GR_C_TEXT, w - pad * 2.0f);
    gr_text(c, f, r.x + pad, r.y + gr_px(ui, 58.0f), L"Press a key, a combination, or a button of any device.", GR_C_TEXT_DIM, w - pad * 2.0f);
    gr_text(c, f, r.x + pad, r.y + gr_px(ui, 78.0f), L"It works while the composer is in Live.", GR_C_TEXT_FAINT, w - pad * 2.0f);
    const wchar_t* midi = gr_signals_devices();
    gr_text(c, font(ui, 400, 10.5f), r.x + pad, r.y + gr_px(ui, 110.0f), midi, GR_C_TEXT_FAINT, w - pad * 2.0f - gr_px(ui, 80.0f));
    const float bw = gr_button_width(ui, L"Cancel", GR_ICON_COUNT), bh = gr_px(ui, GR_CONTROL_H);
    gr_button(ui, p, HIT_CANCEL, (GrRectF){ r.x + w - pad - bw, r.y + h - pad * 0.7f - bh, bw, bh }, L"Cancel", GR_ICON_COUNT, false, true);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Tasks* v = tasks_of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    if (v->ren.on && !p->focused) gr_rename_end(&v->ren, p, true);
    const bool list = body.w >= gr_px(ui, 620.0f);
    const float bar = gr_px(ui, BAR_DIP);
    draw_bar(v, ui, (GrRectF){ body.x, body.y, body.w, bar }, list);
    const float strip = gr_px(ui, STRIP_DIP);
    draw_strip(v, ui, (GrRectF){ body.x, body.y + bar, body.w, strip });
    const float top = body.y + bar + strip, h = body.h - bar - strip, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    v->r_tasks = (GrRectF){ 0, 0, 0, 0 };
    if (list) {
        const float lw = gr_px(ui, LIST_DIP);
        draw_list(v, ui, (GrRectF){ body.x, top, lw, h });
        gr_canvas_rect(c, (GrRectF){ body.x + lw, top, line, h }, GR_C_LINE, 0.0f);
        draw_timeline(v, ui, (GrRectF){ body.x + lw + line, top, body.w - lw - line, h });
    } else {
        draw_timeline(v, ui, (GrRectF){ body.x, top, body.w, h });
    }
    if (v->listening) draw_listen(v, ui, body);
    gr_popup_draw(&v->pop, ui, p, body);
}

/* ---- Points --------------------------------------------------------------------------------------------- */

/* The layer selected, with the scene it is in */
static GrLayer* layer_selected(GrScene** scene) {
    const GrSelection s = gr_selection();
    if (s.kind != GR_SEL_OBJECT || s.obj_type != GR_OBJ_LAYER) return NULL;
    GrScene* sc = gr_scene_get(P_(), s.scene);
    if (scene) *scene = sc;
    return sc ? gr_layer_get(sc, s.obj, NULL) : NULL;
}

static void offer(Tasks* v, GrPopup* m, const GrLayer* l, const char* prop, const wchar_t* label, int cmd) {
    const GrProp* p = gr_prop_find(GR_OBJ_LAYER, prop);
    if (!p || !gr_animate_prop(p)) return;
    GrPosed q;
    memset(&q, 0, sizeof q);
    q.prop = p;
    if (!gr_vec_push(&v->could, q)) return;
    GrPopItem* it = gr_popup_add(m, label, cmd + (int)v->could.count - 1, true);
    if (it) { it->icon = GR_ICON_KEYFRAME; if (l) value_text(p, gr_prop_num(l, p), it->detail, 47); }
}

/* Points for the selected layer, in the Add menu */
static void offer_points(Tasks* v, GrPopup* m) {
    const GrLayer* l = layer_selected(NULL);
    gr_vec_clear(&v->could);
    if (!l) { gr_popup_heading(m, L"POINT"); gr_popup_add(m, L"Select a layer in the composer first", -1, false); return; }
    wchar_t h[64];
    swprintf(h, 64, L"POINT FOR %.48ls", l->name[0] ? l->name : L"THE LAYER");
    gr_popup_heading(m, h);
    offer(v, m, l, "x", L"Place", CMD_POINT);
    offer(v, m, l, "w", L"Size", CMD_POINT);
    offer(v, m, l, "opacity", L"Opacity", CMD_POINT);
    offer(v, m, l, "rot", L"Rotation", CMD_POINT);
    if (l->kind == GR_LK_SOURCE) offer(v, m, l, "gain_db", L"Sound level", CMD_POINT);
    else offer(v, m, l, "fill.color", L"Colour", CMD_POINT);
    for (int k = 0; k < gr_proc_count(l); ++k) {
        const GrProcInfo* pi = gr_proc_info(l->proc[k].kind);
        for (int i = 0; i < GR_PROC_VALUES && pi->v[i].label; ++i) {
            char prop[24];
            wchar_t lab[64];
            gr_proc_prop(k, i, prop);
            if (gr_proc_prop_label(l, prop, lab, 64)) offer(v, m, l, prop, lab, CMD_POINT);
        }
    }
    gr_popup_add(m, L"Another property\x2026", CMD_POINT_MORE, true);
}

static void open_more_points(Tasks* v, GrRectF anchor) {
    const GrLayer* l = layer_selected(NULL);
    if (!l) return;
    GrPopup* m = &v->pop;
    gr_vec_clear(&v->could);
    gr_popup_open(m, KIND_POP, anchor, POP_POINT);
    gr_popup_heading(m, L"PROPERTY");
    int n;
    const GrProp* ps = gr_props(GR_OBJ_LAYER, &n);
    for (int i = 0; i < n; ++i) {
        if (!strncmp(ps[i].name, "proc", 4) && ps[i].name[4] - '1' >= gr_proc_count(l)) continue;
        wchar_t lab[64];
        if (!gr_proc_prop_label(l, ps[i].name, lab, 64)) {
            const wchar_t* nice = gr_prop_label(ps[i].name);
            if (nice) swprintf(lab, 64, L"%ls", nice); else swprintf(lab, 64, L"%hs", ps[i].name);
        }
        offer(v, m, l, ps[i].name, lab, CMD_POINT);
    }
}

/* A point for a property of the selected layer, at the cursor, as it is now */
static void point_for(Tasks* v, const char* prop) {
    GrProduction* P = P_();
    GrScene* sc = NULL;
    GrLayer* l = layer_selected(&sc);
    if (!l) return;
    wchar_t target[96];
    gr_target_text(P, GR_OBJ_LAYER, l->id, sc->id, target, 96);
    const int tr = gr_track_of(P, v->task, target, prop, true);
    const int k = tr >= 0 ? gr_key_put(P, v->task, tr, v->cursor, gr_prop_num(l, gr_prop_find(GR_OBJ_LAYER, prop))) : -1;
    if (k >= 0) select_key(v, tr, k);
}

/* A point in a track where it has none, as the track is there */
static void point_on(Tasks* v, int track, float ms) {
    const GrTask* t = task_of(v);
    if (!t || track < 0 || (size_t)track >= t->tracks.count) return;
    const GrTrack* k = &t->tracks.items[track];
    const GrProp* p = track_prop(k);
    const int i = gr_key_put(P_(), v->task, track, ms, gr_track_at(k, p ? p->type : GR_P_FLOAT, ms));
    if (i >= 0) select_key(v, track, i);
}

static void place_cursor(Tasks* v, float ms) {
    v->cursor = ms;
    GrAnimator* an = animate(v);
    if (an) { an->playing = false; gr_animate_seek(an, P_(), ms); }
}

static void done_animating(void) { if (gr_studio_animator()->on) gr_animate_stop(gr_studio_animator(), P_()); }

/* ---- Signals -------------------------------------------------------------------------------------------- */

static void heard(void* ctx, const GrSignal* s) {
    Tasks* v = (Tasks*)ctx;
    v->listening = false;
    GrTask* t = task_of(v);
    if (s && t) {
        bool had = false;
        for (size_t i = 0; i < t->signals.count; ++i) had |= gr_signal_same(&t->signals.items[i], s);
        if (!had) { gr_vec_push(&t->signals, *s); gr_prod_touch(P_(), GR_OBJ_TASK, t->id); }
    }
    gr_panel_damage_all(&v->panel);
}

static void listen(Tasks* v, bool on) {
    if (on == v->listening) return;
    v->listening = on;
    gr_signals_capture(on ? heard : NULL, v);
    gr_panel_damage_all(&v->panel);
}

/* What may set it off: a key or a button, or a scene going on air */
static void open_signals(Tasks* v, GrRectF anchor) {
    GrProduction* P = P_();
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_SIG);
    gr_popup_heading(m, L"RUN THIS TASK WITH");
    GrPopItem* it = gr_popup_add(m, L"A key or a button\x2026", CMD_LISTEN, true);
    if (it) { it->icon = GR_ICON_KEY; wcscpy(it->tip, L"Press the key, the combination or the button of any device that will run it"); }
    gr_popup_heading(m, L"WHEN A SCENE GOES ON AIR");
    for (size_t i = 0; i < P->scenes.count && i < 0x800; ++i) if (gr_scene_listed(&P->scenes.items[i])) gr_popup_add(m, P->scenes.items[i].name, CMD_AIR + (int)i, true);
}

static void add_air(Tasks* v, size_t i) {
    GrProduction* P = P_();
    if (i >= P->scenes.count) return;
    GrSignal s;
    memset(&s, 0, sizeof s);
    s.kind = GR_SIG_AIR;
    s.a = P->scenes.items[i].id;
    swprintf(s.label, 48, L"%.30ls on air", P->scenes.items[i].name);
    heard(v, &s);
}

/* ---- Adding steps ---------------------------------------------------------------------------------------- */

static void open_actions(Tasks* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_ACTION);
    offer_points(v, m);
    struct { int a; const wchar_t* label; const wchar_t* tip; int cat; } k[] = {
        { 0, L"SCENES", NULL, 0 },
        { A_CUT, L"Cut to the next scene", L"Cut\nThe scene chosen as next goes live at once", 0 },
        { A_AUTO, L"Transition to the next scene", L"The scene chosen as next goes live with the composer's transition", 0 },
        { A_PREVIEW, L"Choose the next scene\x2026", L"The scene that the next cut or transition will put live", 0 },
        { A_PROGRAM, L"Put a scene live\x2026", L"A scene live at once, without a transition", 0 },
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

/* Ids and classes, as what an action acts on */
static void name_targets(Tasks* v, GrPopup* m) {
    GrNameList nl = { 0 };
    gr_names_list(P_(), &nl);
    if (nl.count) gr_popup_heading(m, L"IDS & CLASSES");
    for (size_t i = 0; i < nl.count; ++i) {
        wchar_t t[40];
        swprintf(t, 40, L"%ls%ls", nl.items[i].cls ? L"." : L"#", nl.items[i].name);
        add_target(v, t, NULL, NULL);
        GrPopItem* it = gr_popup_add(m, t, CMD_TARGET + (int)v->targets.count - 1, true);
        if (it) swprintf(it->detail, 48, L"%d", nl.items[i].uses);
    }
    gr_vec_free(&nl);
}

/* The layers, as "Scene/Layer": those of the scene it is for (or the one being edited) first */
static void layer_targets(Tasks* v, GrPopup* m) {
    GrProduction* P = P_();
    const GrTask* t = task_of(v);
    const GrObjId first = t && t->scene ? t->scene : edited_listed();
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < P->scenes.count; ++i) {
            const GrScene* sc = &P->scenes.items[i];
            if (!gr_scene_listed(sc) || (sc->id == first) == (pass != 0) || !sc->layers.count) continue;
            gr_popup_heading(m, sc->name);
            for (size_t j = 0; j < sc->layers.count; ++j) {
                wchar_t path[96];
                swprintf(path, 96, L"%ls/%ls", sc->name, sc->layers.items[j].name);
                add_target(v, path, NULL, NULL);
                gr_popup_add(m, sc->layers.items[j].name, CMD_TARGET + (int)v->targets.count - 1, true);
            }
        }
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
        name_targets(v, m);
        layer_targets(v, m);
        gr_popup_heading(m, L"SOURCES");
        for (size_t i = 0; i < P->sources.count; ++i) { add_target(v, P->sources.items[i].name, NULL, NULL); gr_popup_add(m, P->sources.items[i].name, CMD_TARGET + (int)v->targets.count - 1, true); }
        gr_popup_heading(m, L"SWITCHERS");
        for (size_t i = 0; i < P->banks.count; ++i) { add_target(v, P->banks.items[i].name, NULL, NULL); gr_popup_add(m, P->banks.items[i].name, CMD_TARGET + (int)v->targets.count - 1, true); }
    } else {
        /* Layers, as "Scene/Layer" */
        name_targets(v, m);
        layer_targets(v, m);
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
    const GrTask* t = task_of(v);
    if (!t) return;
    /* and what there is below the list where it fits */
    v->sel = v->sel_track = v->sel_key = -1;
    v->on_tasks = true;
    gr_popup_heading(m, t->name);
    it = gr_popup_add(m, L"Rename", CMD_E_RENAME, true);
    if (it) { it->icon = GR_ICON_PENCIL; wcscpy(it->detail, L"F2"); }
    it = gr_popup_add(m, L"Duplicate", CMD_E_DUP, true);
    if (it) { it->icon = GR_ICON_DUPLICATE; wcscpy(it->detail, L"Ctrl+D"); }
    it = gr_popup_add(m, L"Delete", CMD_E_DELETE, true);
    if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->detail, L"Del"); }
}

static void open_more(Tasks* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_MORE);
    const bool rec = gr_studio_recording() != 0;
    const GrTask* t = task_of(v);
    if (v->bar[0].r.w <= 0) gr_popup_add(m, L"Choose a task\x2026", CMD_PICK, true);
    if (v->bar[2].r.w <= 0) gr_popup_add(m, L"Add\x2026", CMD_ADD, t != NULL);
    if (v->bar[8].r.w <= 0) { GrPopItem* it = gr_popup_add(m, L"Loop", CMD_LOOP, t != NULL); if (it) it->checked = t && t->loop; }
    if (v->bar[7].r.w <= 0) gr_popup_add(m, L"Signal\x2026", CMD_SIGNAL, task_of(v) != NULL);
    gr_popup_add(m, L"Run it live now", CMD_RUN, t && (t->steps.count || t->tracks.count));
    GrPopItem* it = gr_popup_add(m, rec ? L"Stop recording" : L"Record what I do as a new task", CMD_REC, true);
    if (it) wcscpy(it->tip, L"Record\nEvery scene you change, layer you show or hide and value you set becomes a step, at the moment you do it, until you stop");
    if (v->bar[4].r.w <= 0) { gr_popup_add(m, L"Zoom in", CMD_ZIN, true); gr_popup_add(m, L"Zoom out", CMD_ZOUT, true); gr_popup_add(m, L"Fit the task", CMD_FIT, true); }
}

static void new_task(Tasks* v) {
    GrProduction* P = P_();
    wchar_t name[64];
    for (int n = 1;; ++n) { swprintf(name, 64, L"Task %d", n); if (!gr_task_find(P, name)) break; }
    GrTask* t = gr_task_add(P, name);
    if (!t) return;
    t->scene = edited_listed();
    v->cursor = 0.0f;
    pick_task(v, t->id);
}

static void zoom_at(Tasks* v, float factor, float x) {
    const float ms = ms_of(v, x);
    v->pps = GR_CLAMP(v->pps * factor, 4.0f, 4000.0f);
    v->k = v->pps * v->panel.ui.scale / 1000.0f;
    v->t_off = fmaxf(0.0f, ms - (x - x_start(v)) / v->k);
}

static void toggle_run(Tasks* v) {
    GrProduction* P = P_();
    const GrTask* t = task_of(v);
    if (!t) return;
    const bool running = gr_task_running(P, t->id, gr_now(), NULL);
    GrAnimator* an = animating(v);
    if (!an && !running && rehearsable(t)) an = animate(v);
    if (an) { gr_animate_play(an, P, gr_now()); return; }
    if (running) { gr_task_stop(P, t->id); return; }
    done_animating();
    gr_task_run(P, t->id, NULL, 0, gr_now());
}

/* ---- Tasks, points and steps: copied, pasted, named, deleted, moved ---- */

static void rename_task(Tasks* v) {
    if (task_of(v)) gr_rename_start(&v->ren, &v->panel, HIT_RENAME, GR_OBJ_TASK, v->task, 0);
}

static void delete_task(Tasks* v) {
    GrProduction* P = P_();
    const GrTask* t = task_of(v);
    if (!t) return;
    if (gr_studio_recording() == t->id) gr_studio_record_stop();
    /* the one listed after it is next, or before it */
    GrObjId next = 0;
    for (int i = 0; i < v->nlrows; ++i) {
        if (v->lrows[i].task < 0 || (size_t)v->lrows[i].task >= P->tasks.count) continue;
        const GrObjId id = P->tasks.items[v->lrows[i].task].id;
        if (id == t->id) { for (int k = i + 1; k < v->nlrows; ++k) if (v->lrows[k].task >= 0 && (size_t)v->lrows[k].task < P->tasks.count) { next = P->tasks.items[v->lrows[k].task].id; break; } break; }
    }
    for (int i = 0; !next && i < v->nlrows; ++i) {
        if (v->lrows[i].task < 0 || (size_t)v->lrows[i].task >= P->tasks.count) continue;
        const GrObjId id = P->tasks.items[v->lrows[i].task].id;
        if (id == t->id) break;
        bool last = true;
        for (int k = i + 1; k < v->nlrows && last; ++k) { if (v->lrows[k].task < 0) continue; last = (size_t)v->lrows[k].task < P->tasks.count && P->tasks.items[v->lrows[k].task].id == t->id; break; }
        if (last) next = id;
    }
    gr_animate_stop(gr_studio_animator(), P);
    gr_task_stop(P, t->id);
    gr_task_remove(P, t->id);
    v->task = 0;
    v->sel = v->sel_track = v->sel_key = -1;
    if (!next && P->tasks.count) next = P->tasks.items[0].id;
    if (next) pick_task(v, next);
    else gr_select_clear();
    gr_panel_damage_all(&v->panel);
}

static bool copy(Tasks* v) {
    const GrTask* t = task_of(v);
    const GrTrack* tr = NULL;
    const GrKey* k = key_sel(v, &tr);
    if (!t) return false;
    if (k) {
        v->clip = CLIP_POINT;
        v->clip_key = *k;
        wcscpy(v->clip_target, tr->target);
        strcpy(v->clip_prop, tr->prop);
    } else if (v->sel >= 0 && (size_t)v->sel < t->steps.count) {
        v->clip = CLIP_STEP;
        v->clip_step = t->steps.items[v->sel];
    } else if (v->on_tasks) {
        v->clip = CLIP_TASK;
        v->clip_task = t->id;
    } else return false;
    return true;
}

static void paste(Tasks* v) {
    GrProduction* P = P_();
    if (v->clip == CLIP_TASK) {
        const GrTask* d = gr_task_dup(P, v->clip_task);
        if (d) pick_task(v, d->id); else swprintf(P->error, 160, L"The task copied is not there any more");
    } else if (v->clip == CLIP_STEP && task_of(v)) {
        GrStep s = v->clip_step;
        s.at_ms = v->cursor;
        const int i = gr_task_add_at(P, v->task, &s);
        if (i >= 0 && lanes_room(v, task_of(v))) { v->nlanes = gr_task_lanes(task_of(v), v->lane_of, v->lanes, 128); select_step(v, i); }
    } else if (v->clip == CLIP_POINT && task_of(v)) {
        const int tr = gr_track_of(P, v->task, v->clip_target, v->clip_prop, true);
        const int k = tr >= 0 ? gr_key_put(P, v->task, tr, v->cursor, v->clip_key.v) : -1;
        if (k >= 0) { gr_key_set(P, v->task, tr, k, -1.0f, v->clip_key.v, v->clip_key.ease); select_key(v, tr, k); }
    } else swprintf(P->error, 160, L"Nothing has been copied yet");
    gr_panel_damage_all(&v->panel);
}

/* Again: a point or a step at the cursor, or the whole task */
static void duplicate(Tasks* v) {
    const int clip = v->clip;
    const GrObjId task = v->clip_task;
    const GrStep step = v->clip_step;
    const GrKey kk = v->clip_key;
    wchar_t target[96];
    char prop[24];
    wcscpy(target, v->clip_target);
    strcpy(prop, v->clip_prop);
    if (copy(v)) paste(v);
    /* what had been copied still is */
    v->clip = clip; v->clip_task = task; v->clip_step = step; v->clip_key = kk;
    wcscpy(v->clip_target, target);
    strcpy(v->clip_prop, prop);
}

/* What the Delete key removes: the point, the step, or the task */
static void remove_selected(Tasks* v) {
    const GrTask* t = task_of(v);
    if (key_sel(v, NULL)) { gr_key_remove(P_(), v->task, v->sel_track, v->sel_key); v->sel_track = v->sel_key = -1; }
    else if (t && v->sel >= 0 && (size_t)v->sel < t->steps.count) { gr_task_remove_step(P_(), v->task, v->sel); v->sel = -1; }
    else if (v->on_tasks) delete_task(v);
    gr_panel_damage_all(&v->panel);
}

/* A task dragged along the list: before which one it would go, and for which scene it would be */
static void task_over(Tasks* v, float x, float y) {
    GrProduction* P = P_();
    v->drop_y = -1.0f;
    v->drop_before = 0;
    if (!v->nlrows || x < v->r_tasks.x - v->r_tasks.w || x > v->r_tasks.x + v->r_tasks.w * 2.0f) return;
    const float at = y - v->r_tasks.y + v->s_tasks.pos;
    v->drop_scene = v->lrows[0].scene;
    v->drop_y = v->lrows[v->nlrows - 1].y + v->lrows[v->nlrows - 1].h;
    for (int i = 0; i < v->nlrows; ++i) {
        if (i && at < v->lrows[i].y + v->lrows[i].h * 0.5f) {
            v->drop_y = v->lrows[i].y;
            if (v->lrows[i].task >= 0 && (size_t)v->lrows[i].task < P->tasks.count) { v->drop_before = P->tasks.items[v->lrows[i].task].id; v->drop_scene = v->lrows[i].scene; }
            return;
        }
        v->drop_scene = v->lrows[i].scene;
    }
}

static void drop_task(Tasks* v) {
    GrProduction* P = P_();
    const GrTask* t = gr_task_get(P, v->drag_task);
    v->drag_task = 0;
    if (!t || v->drop_y < 0.0f) return;
    const GrObjId id = t->id;
    if (v->drop_scene != t->scene) { gr_animate_stop(gr_studio_animator(), P); gr_task_rescene(P, id, v->drop_scene); }
    if (v->drop_before != id) gr_task_place(P, id, v->drop_before);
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

static const wchar_t* clip_label(const Tasks* v) {
    return v->clip == CLIP_TASK ? L"Paste the task" : v->clip == CLIP_STEP ? L"Paste the step here" : v->clip == CLIP_POINT ? L"Paste the point here" : L"Paste";
}

/* The scene it is for */
static void open_scenes(Tasks* v, GrRectF anchor) {
    GrProduction* P = P_();
    const GrTask* t = task_of(v);
    if (!t) return;
    GrPopup* m = &v->pop;
    gr_popup_open(m, KIND_POP, anchor, POP_SCENE);
    gr_popup_heading(m, L"THIS TASK IS FOR");
    for (size_t i = 0; i < P->scenes.count && i < 0x700; ++i) {
        const GrScene* sc = &P->scenes.items[i];
        if (!gr_scene_listed(sc)) continue;
        GrPopItem* it = gr_popup_add(m, sc->name, CMD_SCENE + 1 + (int)i, true);
        if (!it) continue;
        it->checked = t->scene == sc->id;
        if (t->scene && t->scene != sc->id) wcscpy(it->tip, L"For this scene instead\nWhat it does to the layers of the scene it is for now, it will do to those of the same name in this one");
    }
    GrPopItem* it = gr_popup_add(m, L"Any scene", CMD_SCENE, true);
    if (it) { it->checked = !t->scene; wcscpy(it->tip, L"Any scene\nIt acts on whatever it names, wherever it is"); }
}

static void open_task_menu(Tasks* v, GrRectF anchor) {
    const GrTask* t = task_of(v);
    if (!t) return;
    GrPopup* m = &v->pop;
    const bool running = gr_task_running(P_(), t->id, gr_now(), NULL);
    gr_popup_open(m, KIND_POP, anchor, POP_TASK);
    if (running) item(m, L"Stop", CMD_STOP, true, GR_ICON_STOP, NULL, NULL);
    else item(m, L"Run live", CMD_RUN, t->steps.count || t->tracks.count, GR_ICON_PLAY, NULL, L"Run live\nFor real, from the start: the audience sees it");
    item(m, L"Scene\x2026", CMD_E_SCENE, true, GR_ICON_COUNT, NULL, L"The scene this task is for");
    item(m, L"Signal\x2026", CMD_SIGNAL, true, GR_ICON_KEY, NULL, L"Signal\nA key, a button or a scene going on air that runs it");
    GrPopItem* it = item(m, L"Loop", CMD_LOOP, true, GR_ICON_REFRESH, NULL, L"Loop\nAt its end it starts again, until it is stopped");
    if (it) it->checked = t->loop;
    gr_popup_heading(m, L"TASK");
    item(m, L"Rename", CMD_E_RENAME, true, GR_ICON_PENCIL, L"F2", NULL);
    item(m, L"Duplicate", CMD_E_DUP, true, GR_ICON_DUPLICATE, L"Ctrl+D", L"Duplicate\nA copy, without the signals that run it");
    item(m, L"Copy", CMD_E_COPY, true, GR_ICON_COUNT, L"Ctrl+C", NULL);
    item(m, clip_label(v), CMD_E_PASTE, v->clip != CLIP_NONE, GR_ICON_COUNT, L"Ctrl+V", NULL);
    item(m, L"New task", CMD_NEW, true, GR_ICON_PLUS, NULL, NULL);
    item(m, L"Delete", CMD_E_DELETE, true, GR_ICON_TRASH, L"Del", L"Delete\nThe whole task; Ctrl+Z brings it back");
}

/* A point's or a step's */
static void open_cue_menu(Tasks* v, GrRectF anchor) {
    GrPopup* m = &v->pop;
    const GrTrack* tr = NULL;
    const GrKey* k = key_sel(v, &tr);
    gr_popup_open(m, KIND_POP, anchor, k ? POP_KEY : POP_STEP);
    gr_popup_heading(m, k ? L"POINT" : L"STEP");
    item(m, L"Duplicate at the cursor", CMD_E_DUP, true, GR_ICON_DUPLICATE, L"Ctrl+D", NULL);
    item(m, L"Cut", CMD_E_CUT, true, GR_ICON_COUNT, L"Ctrl+X", NULL);
    item(m, L"Copy", CMD_E_COPY, true, GR_ICON_COUNT, L"Ctrl+C", L"Copy\nTo paste at another moment, or in another task");
    item(m, clip_label(v), CMD_E_PASTE, v->clip == CLIP_STEP || v->clip == CLIP_POINT, GR_ICON_COUNT, L"Ctrl+V", NULL);
    item(m, L"Delete", CMD_E_DELETE, true, GR_ICON_TRASH, L"Del", NULL);
    if (k && (size_t)v->sel_key + 1 < tr->keys.count) {
        static const wchar_t* const kEase[] = { L"Linear", L"Ease", L"In", L"Out", L"Hold", L"Over", L"Bounce" };
        gr_popup_heading(m, L"TO THE NEXT POINT");
        for (int i = 0; i < 7; ++i) { GrPopItem* it = gr_popup_add(m, kEase[i], CMD_E_EASE + i, true); if (it) it->checked = k->ease == i; }
    }
}

/* Where there is nothing, at a moment; on a property's lane (track >= 0) */
static void open_lane_menu(Tasks* v, GrRectF anchor, int track) {
    GrPopup* m = &v->pop;
    const GrTask* t = task_of(v);
    v->menu_track = track;
    gr_popup_open(m, KIND_POP, anchor, POP_LANES);
    if (t && track >= 0 && (size_t)track < t->tracks.count) {
        item(m, L"A point here", CMD_E_HERE, true, GR_ICON_KEYFRAME, NULL, NULL);
        item(m, t->tracks.items[track].off ? L"Turn these points on" : L"Turn these points off", CMD_E_OFF, true, GR_ICON_COUNT, NULL, L"Off, they are kept but move nothing");
        item(m, L"Remove these points", CMD_E_BIN, true, GR_ICON_TRASH, NULL, NULL);
    }
    item(m, L"Add\x2026", CMD_ADD, t != NULL, GR_ICON_PLUS, NULL, L"Add\nA point for the selected layer, a cut, a fade, a text and more, at the cursor");
    item(m, clip_label(v), CMD_E_PASTE, v->clip == CLIP_STEP || v->clip == CLIP_POINT, GR_ICON_COUNT, L"Ctrl+V", NULL);
}

/* True: it was one of these */
static bool edit_cmd(Tasks* v, int cmd) {
    GrProduction* P = P_();
    const GrTask* t = task_of(v);
    if (cmd >= CMD_SCENE && cmd < CMD_E_RENAME) {
        const size_t i = (size_t)(cmd - CMD_SCENE);
        if (!t || i > P->scenes.count) return true;
        gr_animate_stop(gr_studio_animator(), P);
        gr_task_rescene(P, t->id, i ? P->scenes.items[i - 1].id : 0);
        return true;
    }
    if (cmd >= CMD_E_EASE && cmd < CMD_E_EASE + 7) { const GrKey* k = key_sel(v, NULL); if (k) gr_key_set(P, v->task, v->sel_track, v->sel_key, -1.0f, k->v, cmd - CMD_E_EASE); return true; }
    switch (cmd) {
        case CMD_STOP: if (t) gr_task_stop(P, t->id); return true;
        case CMD_E_RENAME: rename_task(v); return true;
        case CMD_E_DUP: duplicate(v); return true;
        case CMD_E_COPY: copy(v); return true;
        case CMD_E_CUT: if (copy(v) && v->clip != CLIP_TASK) remove_selected(v); return true;
        case CMD_E_PASTE: paste(v); return true;
        case CMD_E_DELETE: remove_selected(v); return true;
        case CMD_E_SCENE: open_scenes(v, v->pop.anchor); return true;
        case CMD_E_HERE: point_on(v, v->menu_track, v->menu_ms); return true;
        case CMD_E_OFF: if (t && (size_t)v->menu_track < t->tracks.count) gr_track_off(P, v->task, v->menu_track, !t->tracks.items[v->menu_track].off); return true;
        case CMD_E_BIN: if (t && (size_t)v->menu_track < t->tracks.count) { gr_track_remove(P, v->task, v->menu_track); v->sel_track = v->sel_key = -1; } return true;
        default: return false;
    }
}

static void run_cmd(Tasks* v, int owner, int cmd) {
    GrProduction* P = P_();
    if (edit_cmd(v, cmd)) return;
    if (cmd >= CMD_POINT && cmd < CMD_POINT_MORE) {
        const size_t i = (size_t)(cmd - CMD_POINT);
        if (i >= v->could.count) return;
        const char* prop = v->could.items[i].prop->name;
        point_for(v, prop);
        /* a place is two things, and so is a size */
        if (owner == POP_ACTION && !strcmp(prop, "x")) point_for(v, "y");
        if (owner == POP_ACTION && !strcmp(prop, "w")) point_for(v, "h");
        return;
    }
    if (cmd >= CMD_AIR) { add_air(v, (size_t)(cmd - CMD_AIR)); return; }
    if (cmd == CMD_POINT_MORE) { open_more_points(v, v->pop.anchor); return; }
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
        if (i < P->tasks.count) pick_task(v, P->tasks.items[i].id);
        return;
    }
    switch (cmd) {
        case CMD_NEW: new_task(v); break;
        case CMD_RUN: if (task_of(v)) { done_animating(); gr_task_run(P, v->task, NULL, 0, gr_now()); } break;
        case CMD_SIGNAL: open_signals(v, v->pop.anchor); break;
        case CMD_LISTEN: listen(v, true); break;
        case CMD_ADD: open_actions(v, v->pop.anchor); break;
        case CMD_PICK: open_pick(v, v->pop.anchor); break;
        case CMD_LOOP: { GrTask* t = task_of(v); if (t) gr_prop_set_num(P, GR_OBJ_TASK, t, gr_prop_find(GR_OBJ_TASK, "loop"), !t->loop); break; }
        case CMD_SIG_REMOVE: { GrTask* t = task_of(v); if (t && v->sig >= 0 && (size_t)v->sig < t->signals.count) { gr_vec_remove(&t->signals, (size_t)v->sig); gr_prod_touch(P, GR_OBJ_TASK, t->id); } break; }
        case CMD_REC:
            if (gr_studio_recording()) gr_studio_record_stop();
            else { const GrObjId t = gr_studio_record_start(); pick_task(v, t); }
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
    if (v->drag != DRAG_KEY && fabsf(v->cursor - ms) < d) { d = fabsf(v->cursor - ms); best = v->cursor; }
    for (size_t i = 0; t && i < t->steps.count; ++i) {
        if ((int)i == skip) continue;
        const float e[2] = { t->steps.items[i].at_ms, t->steps.items[i].at_ms + t->steps.items[i].dur_ms };
        for (int k = 0; k < 2; ++k) if (fabsf(e[k] - ms) < d) { d = fabsf(e[k] - ms); best = e[k]; }
    }
    for (size_t i = 0; t && i < t->tracks.count; ++i)
        for (size_t k = 0; k < t->tracks.items[i].keys.count; ++k) {
            if (v->drag == DRAG_KEY && (int)i == v->sel_track && (int)k == v->sel_key) continue;
            const float e = t->tracks.items[i].keys.items[k].at_ms;
            if (fabsf(e - ms) < d) { d = fabsf(e - ms); best = e; }
        }
    if (d < reach) return fmaxf(0.0f, best);
    const float grid = tick_step(v->k, gr_px(&v->panel.ui, 70.0f)) / 10.0f;
    return fmaxf(0.0f, roundf(ms / grid) * grid);
}

static void apply_value(Tasks* v) {
    GrTask* t = task_of(v);
    const GrTrack* kt = NULL;
    const GrKey* key = key_sel(v, &kt);
    if (key) {
        const GrProp* p = track_prop(kt);
        GrColor col;
        double x = key->v;
        wchar_t* end = v->value.text;
        if (p && p->type == GR_P_COLOR) { if (gr_color_parse(v->value.text, &col)) x = (double)col; }
        else if (p && p->type == GR_P_BOOL) x = !_wcsicmp(v->value.text, L"on") || !_wcsicmp(v->value.text, L"true") || !wcscmp(v->value.text, L"1");
        else if (p && p->type == GR_P_ENUM) { for (int i = 0; i < p->count; ++i) { wchar_t w[32]; swprintf(w, 32, L"%hs", p->names[i]); if (!_wcsicmp(w, v->value.text)) x = i; } }
        else { const double n = wcstod(v->value.text, &end); if (end != v->value.text) x = p && p->hi > p->lo ? GR_CLAMP(n, (double)p->lo, (double)p->hi) : n; }
        gr_key_set(P_(), v->task, v->sel_track, v->sel_key, -1.0f, x, -1);
        GrAnimator* an = animating(v);
        if (an) gr_animate_seek(an, P_(), an->at_ms);
        select_key(v, v->sel_track, v->sel_key);
        return;
    }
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
    P->error[0] = 0;
    if (gr_rename_press(&v->ren, p, id, x, clicks, shift)) return;
    if (v->typing && id != HIT_VALUE) apply_value(v);
    v->px = x;
    v->py = y;
    v->drag_task = 0;
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    GrTask* t = task_of(v);
    if (id == HIT_CANCEL) { listen(v, false); return; }
    if (kind == KIND_KEY && t && (idx >> 12) < t->tracks.count) {
        select_key(v, (int)(idx >> 12), (int)(idx & 0xFFF));
        const GrKey* q = key_sel(v, NULL);
        if (q) { const float at = q->at_ms; place_cursor(v, at); v->drag = DRAG_KEY; v->from_at = at; gr_panel_damage_all(p); }
        return;
    }
    if (kind == KIND_TRACK) {
        if (x < v->r_lanes.x) return;
        const float ms = snap_ms(v, ms_of(v, x), -1);
        if (clicks == 2) point_on(v, (int)idx, ms);
        place_cursor(v, ms);
        if (clicks != 2) select_step(v, -1);
        gr_panel_damage_all(p);
        return;
    }
    if (id == HIT_TASKS) { v->on_tasks = true; gr_panel_damage_all(p); return; }
    if (kind == KIND_TASK && idx < P->tasks.count) {
        const GrObjId tid = P->tasks.items[idx].id;
        pick_task(v, tid);
        if (clicks == 2) rename_task(v); else v->drag_task = tid;       /* dragged far enough, it moves in the list */
        return;
    }
    if (kind == KIND_PLAY && idx < P->tasks.count) {
        const GrObjId tid = P->tasks.items[idx].id;
        if (gr_task_running(P, tid, gr_now(), NULL)) gr_task_stop(P, tid);
        else { done_animating(); gr_task_run(P, tid, NULL, 0, gr_now()); }      /* for real: nothing is left posed meanwhile */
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
    if (kind == KIND_EASE && key_sel(v, NULL)) {
        gr_key_set(P, v->task, v->sel_track, v->sel_key, -1.0f, key_sel(v, NULL)->v, (int)idx);
        gr_panel_damage_all(p);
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
        case HIT_RULER: place_cursor(v, snap_ms(v, ms_of(v, x), -1)); v->drag = DRAG_RULER; gr_panel_damage_all(p); return;
        case HIT_KAT: if (key_sel(v, NULL)) { v->drag = DRAG_KAT; v->from_at = key_sel(v, NULL)->at_ms; } return;
        case HIT_LANES: place_cursor(v, snap_ms(v, ms_of(v, x), -1)); select_step(v, -1); return;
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
    const float dms = v->k > 0.0f ? (x - v->px) / v->k : 0.0f;
    if (gr_rename_drag(&v->ren, p, id, x)) return;
    if (v->drag_task && v->drag == DRAG_NONE && fabsf(y - v->py) > gr_px(&p->ui, 6.0f)) v->drag = DRAG_TASK;
    switch (v->drag) {
        case DRAG_TASK: task_over(v, x, y); break;
        case DRAG_CUE: if (t && v->sel >= 0) v->sel = gr_task_retime(P_(), v->task, v->sel, snap_ms(v, v->from_at + dms, v->sel), v->from_dur); break;
        case DRAG_END: if (t && v->sel >= 0) v->sel = gr_task_retime(P_(), v->task, v->sel, v->from_at, fmaxf(0.0f, snap_ms(v, v->from_at + v->from_dur + dms, v->sel) - v->from_at)); break;
        case DRAG_RULER: place_cursor(v, snap_ms(v, ms_of(v, x), -1)); break;
        case DRAG_KEY: case DRAG_KAT: {
            const GrKey* q = key_sel(v, NULL);
            if (!q || (v->drag == DRAG_KEY && fabsf(x - v->px) < gr_px(&p->ui, 3.0f) && q->at_ms == v->from_at)) break;
            gr_key_set(P_(), v->task, v->sel_track, v->sel_key, v->drag == DRAG_KEY ? snap_ms(v, v->from_at + dms, -1) : fmaxf(0.0f, roundf((v->from_at + (x - v->px) * 10.0f / p->ui.scale) / 10.0f) * 10.0f), q->v, -1);
            q = key_sel(v, NULL);
            if (q) place_cursor(v, q->at_ms);       /* the cursor goes with its point */
            break;
        }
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
    if (was == DRAG_TASK) { drop_task(v); gr_panel_damage_all(p); return; }
    v->drag_task = 0;
    if (was != DRAG_NONE && was != DRAG_AT && was != DRAG_DUR && was != DRAG_KAT) return;
    if (!inside) return;
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    const GrKey* key = key_sel(v, NULL);
    if (kind == KIND_GROUP && gr_scene_get(P, idx)) gr_select_object(GR_OBJ_SCENE, idx, 0);
    if (kind == KIND_TRACK_ON && t && idx < t->tracks.count) gr_track_off(P, v->task, (int)idx, !t->tracks.items[idx].off);
    if (kind == KIND_TRACK_BIN && t && idx < t->tracks.count) { gr_track_remove(P, v->task, (int)idx); v->sel_track = v->sel_key = -1; }
    if (kind == KIND_WHO_BIN && t && idx < t->tracks.count) {
        wchar_t whose[96];
        wcscpy(whose, t->tracks.items[idx].target);
        for (size_t i = t->tracks.count; i-- > 0;) if (!wcscmp(t->tracks.items[i].target, whose)) gr_track_remove(P, v->task, (int)i);
        v->sel_track = v->sel_key = -1;
    }
    if (kind == KIND_LANE_BIN && t) {
        for (size_t i = t->steps.count; i-- > 0;) if (v->lane_of[i] == (int)idx) gr_task_remove_step(P, v->task, (int)i);
        v->sel = -1;
    }
    if (kind == KIND_WHO && t && idx < t->tracks.count) {
        GrTargets ts;
        gr_targets(P, t->tracks.items[idx].target, gr_studio_edited(), &ts);
        if (ts.n) gr_select_object(ts.at[0].type, ts.at[0].id, ts.at[0].scene);
        gr_targets_free(&ts);
    }
    if (kind == KIND_SIG && t && idx < t->signals.count) {
        v->sig = (int)idx;
        gr_popup_open(&v->pop, KIND_POP, gr_hit_rect(p, id), POP_SIG);
        gr_popup_heading(&v->pop, t->signals.items[idx].label);
        gr_popup_add(&v->pop, L"Another signal\x2026", CMD_SIGNAL, true);
        gr_popup_add(&v->pop, L"Remove this one", CMD_SIG_REMOVE, true);
    }
    switch (id) {
        case HIT_AT + 1: case HIT_AT + 2: if (t && v->sel >= 0) v->sel = gr_task_retime(P, v->task, v->sel, t->steps.items[v->sel].at_ms + (id == HIT_AT + 2 ? 100.0f : -100.0f), t->steps.items[v->sel].dur_ms); break;
        case HIT_DUR + 1: case HIT_DUR + 2: if (t && v->sel >= 0) v->sel = gr_task_retime(P, v->task, v->sel, t->steps.items[v->sel].at_ms, t->steps.items[v->sel].dur_ms + (id == HIT_DUR + 2 ? 100.0f : -100.0f)); break;
        case HIT_KAT + 1: case HIT_KAT + 2: if (key) gr_key_set(P, v->task, v->sel_track, v->sel_key, fmaxf(0.0f, key->at_ms + (id == HIT_KAT + 2 ? 100.0f : -100.0f)), key->v, -1); break;
        case HIT_ANIMATE: done_animating(); break;
        case HIT_SIGNAL: if (t) open_signals(v, gr_hit_rect(p, HIT_SIGNAL)); break;
        case HIT_LOOP: if (t) { gr_prop_set_num(P, GR_OBJ_TASK, t, gr_prop_find(GR_OBJ_TASK, "loop"), !t->loop); } break;
        case HIT_RUN: toggle_run(v); break;
        case HIT_REC: run_cmd(v, 0, CMD_REC); break;
        case HIT_NEW: new_task(v); break;
        case HIT_DEL_TASK: delete_task(v); break;
        case HIT_DUP_TASK: v->on_tasks = true; duplicate(v); break;
        case HIT_SCENE: open_scenes(v, gr_hit_rect(p, HIT_SCENE)); break;
        case HIT_OPEN_SCENE: if (t && t->scene) gr_select_object(GR_OBJ_SCENE, t->scene, 0); break;
        case HIT_ADD: if (t) open_actions(v, gr_hit_rect(p, HIT_ADD)); break;
        case HIT_PICK: open_pick(v, gr_hit_rect(p, HIT_PICK)); break;
        case HIT_MORE: open_more(v, gr_hit_rect(p, HIT_MORE)); break;
        case HIT_ZOOM_IN: run_cmd(v, 0, CMD_ZIN); break;
        case HIT_ZOOM_OUT: run_cmd(v, 0, CMD_ZOUT); break;
        case HIT_FIT: fit(v); break;
        case HIT_REMOVE: if (key) { gr_key_remove(P, v->task, v->sel_track, v->sel_key); v->sel_track = v->sel_key = -1; } else if (t && v->sel >= 0) { gr_task_remove_step(P, v->task, v->sel); v->sel = -1; } break;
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
    if (gr_rename_key(&v->ren, p, vk, ctrl, shift)) return true;
    GrTask* t = task_of(v);
    if (v->typing) {
        if (vk == VK_RETURN) { apply_value(v); gr_panel_damage_all(p); return true; }
        if (vk == VK_ESCAPE) { v->typing = false; if (key_sel(v, NULL)) select_key(v, v->sel_track, v->sel_key); else select_step(v, v->sel); return true; }
        bool moved;
        gr_textbox_key(&v->value, vk, ctrl, shift, &moved);
        gr_panel_damage_all(p);
        return true;
    }
    switch (vk) {
        case VK_SPACE: toggle_run(v); gr_panel_damage_all(p); return true;
        case VK_ESCAPE: if (animating(v)) { done_animating(); gr_panel_damage_all(p); return true; } return false;
        case VK_DELETE: remove_selected(v); return true;
        case VK_F2: rename_task(v); return true;
        case 'D': if (ctrl) { duplicate(v); return true; } return false;
        case 'C': if (ctrl && !shift) { copy(v); return true; } return false;
        case 'X': if (ctrl && !shift) { if (copy(v) && v->clip != CLIP_TASK) remove_selected(v); return true; } return false;
        case 'V': if (ctrl && !shift) { paste(v); return true; } return false;
        case VK_UP: case VK_DOWN:
            if (!v->on_tasks) return false;
            for (int i = 0; i < v->nlrows; ++i) {
                if (v->lrows[i].task < 0 || (size_t)v->lrows[i].task >= P_()->tasks.count || P_()->tasks.items[v->lrows[i].task].id != v->task) continue;
                const int d = vk == VK_UP ? -1 : 1;
                for (int k = i + d; k >= 0 && k < v->nlrows; k += d)
                    if (v->lrows[k].task >= 0 && (size_t)v->lrows[k].task < P_()->tasks.count) { pick_task(v, P_()->tasks.items[v->lrows[k].task].id); break; }
                break;
            }
            return true;
        case VK_LEFT: case VK_RIGHT:
            if (key_sel(v, NULL)) {
                const GrKey* q = key_sel(v, NULL);
                gr_key_set(P_(), v->task, v->sel_track, v->sel_key, fmaxf(0.0f, q->at_ms + (vk == VK_RIGHT ? 1.0f : -1.0f) * (shift ? 1000.0f : 100.0f)), q->v, -1);
                gr_panel_damage_all(p);
                return true;
            }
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
    if (gr_rename_chr(&v->ren, p, c)) return true;
    if (!v->typing) return false;
    gr_textbox_char(&v->value, c);
    gr_panel_damage_all(p);
    return true;
}

/* The right button: a menu for what is under it */
static void context(GrPanel* p, uint32_t id, float x, float y) {
    Tasks* v = tasks_of(p);
    GrProduction* P = P_();
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    const GrRectF at = { x, y, 1.0f, 1.0f };
    gr_popup_close(&v->pop);
    if (v->listening) return;
    gr_rename_end(&v->ren, p, true);
    if (v->typing) apply_value(v);
    P->error[0] = 0;
    const GrTask* t = task_of(v);
    if ((kind == KIND_TASK || kind == KIND_PLAY) && idx < P->tasks.count) { pick_task(v, P->tasks.items[idx].id); open_task_menu(v, at); }
    else if (id == HIT_PICK && t) { v->on_tasks = true; v->sel = v->sel_track = v->sel_key = -1; open_task_menu(v, at); }
    else if (id == HIT_TASKS || kind == KIND_GROUP) {
        v->on_tasks = true;
        gr_popup_open(&v->pop, KIND_POP, at, POP_TASK);
        item(&v->pop, L"New task", CMD_NEW, true, GR_ICON_PLUS, NULL, NULL);
        item(&v->pop, L"Paste the task", CMD_E_PASTE, v->clip == CLIP_TASK, GR_ICON_COUNT, L"Ctrl+V", NULL);
    }
    else if (kind == KIND_KEY && t && (idx >> 12) < t->tracks.count) { select_key(v, (int)(idx >> 12), (int)(idx & 0xFFF)); if (key_sel(v, NULL)) open_cue_menu(v, at); }
    else if ((kind == KIND_CUE || kind == KIND_CUE_END) && t && idx < t->steps.count) { select_step(v, (int)idx); open_cue_menu(v, at); }
    else if ((kind == KIND_TRACK || id == HIT_LANES) && t) {
        v->menu_ms = v->cursor;
        if (x >= v->r_lanes.x && v->k > 0.0f) { v->menu_ms = fmaxf(0.0f, snap_ms(v, ms_of(v, x), -1)); place_cursor(v, v->menu_ms); }
        select_step(v, -1);
        open_lane_menu(v, at, kind == KIND_TRACK ? (int)idx : -1);
    }
    gr_panel_damage_all(p);
}

/* Closed, nothing is left posed where nobody can see why */
static void visible(GrPanel* p, bool on) { if (!on) { if (animating(tasks_of(p))) done_animating(); } else gr_panel_damage_all(p); }

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Tasks*)ctx)->panel); }

static void on_sel(void* ctx, const GrEvent* e) {
    Tasks* v = (Tasks*)ctx;
    (void)e;
    const GrSelection s = gr_selection();
    if (s.kind == GR_SEL_OBJECT && s.obj_type == GR_OBJ_TASK && s.obj && s.obj != v->task) { gr_animate_stop(gr_studio_animator(), P_()); v->task = s.obj; v->sel = v->sel_track = v->sel_key = -1; v->pps = 0.0f; }
    gr_panel_damage_all(&v->panel);
}

GrPanel* gr_tasks_panel_create(void) {
    Tasks* v = (Tasks*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->sel = v->sel_track = v->sel_key = -1;
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_sel, v);
    GrPanel* p = &v->panel;
    p->id = "tasks";
    p->title = L"Timeline";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->visible = visible;
    p->context = context;
    return p;
}

void gr_tasks_panel_destroy(GrPanel* p) {
    if (!p) return;
    Tasks* v = tasks_of(p);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_sel);
    gr_popup_free(&v->pop);
    if (v->listening) gr_signals_capture(NULL, NULL);
    gr_vec_free(&v->targets);
    gr_vec_free(&v->could);
    free(v->lane_of);
    gr_panel_free(p);
    free(v);
}
