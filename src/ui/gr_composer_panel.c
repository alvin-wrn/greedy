#include "ui/gr_composer_panel.h"
#include "base/gr_events.h"
#include "base/gr_select.h"
#include "media/gr_preview.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_scenedraw.h"
#include "ui/gr_widgets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_STAGE = 1, HIT_SCENES, HIT_LAYERS, HIT_TASKS, HIT_CUT, HIT_AUTO, HIT_TBAR, HIT_REC, HIT_OUT, HIT_NEW_SCENE, HIT_DUP_SCENE,
       HIT_DEL_SCENE, HIT_NEW_TASK, HIT_ADD_SEL, HIT_ADD_COLOR, HIT_ADD_TITLE, HIT_UP, HIT_DOWN, HIT_DEL_LAYER, HIT_SCROLL_S, HIT_SCROLL_L,
       HIT_DUR = 100 /* stepper: +1 -, +2 + */ };
enum { KIND_SCENE = 1, KIND_TASK, KIND_LAYER, KIND_EYE, KIND_LOCK, KIND_HANDLE, KIND_TRANS };
enum { DRAG_NONE, DRAG_MOVE, DRAG_SIZE, DRAG_TBAR, DRAG_SCENE, DRAG_DUR };

#define BAR_DIP   38.0f
#define SIDE_DIP  210.0f
#define HANDLE_DIP 8.0f
#define SNAP_DIP  7.0f

typedef struct Comp {
    GrPanel    panel;
    GrObjId    scene, layer;            /* edited; selected */
    GrScroll   s_scenes, s_layers;
    GrRectF    r_scenes, r_tasks, r_layers, r_stage, r_tbar;
    float      k;                       /* screen pixels per canvas pixel */
    int        drag, handle;
    float      px, py;                  /* the press, on screen */
    GrLayer    start;                   /* the layer as it was when the drag began */
    GrObjId    drag_scene;
    float      guide_x, guide_y;        /* snap guides on the canvas (< 0: none) */
    float      dur_from;
    int        sub_studio, sub_sel;
    GrDrawList scratch;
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

/* ---- Adding ------------------------------------------------------------------------------------------ */

/* What is selected anywhere in Greedy becomes a source (the same one if it is one already) and a layer on top */
static void add_selected(Comp* v) {
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    const GrSelection s = gr_selection();
    if (!sc) return;
    GrSource* src = NULL;
    if (s.kind == GR_SEL_RESOURCE) {
        GrResInfo r;
        if (!gr_res_get(s.res, &r)) return;
        for (size_t i = 0; i < P->sources.count && !src; ++i)
            if (P->sources.items[i].kind == GR_SRC_DEVICE && P->sources.items[i].res_kind == (int)r.kind && !wcscmp(P->sources.items[i].key, r.key)) src = &P->sources.items[i];
        if (!src) {
            src = gr_src_add(P, GR_SRC_DEVICE, r.name);
            if (!src) return;
            src->res_kind = (int)r.kind;
            wcsncpy(src->key, r.key, GR_COUNT(src->key) - 1);
            int w = 0, h = 0;
            if (swscanf(r.detail, L"%d \x00D7 %d", &w, &h) == 2) { src->w = w; src->h = h; }
            const bool sound = r.kind <= GR_RES_ASIO_BUS;
            if (sound) { src->channels = r.kind == GR_RES_AUDIO_OUT ? r.out_ch : r.in_ch ? r.in_ch : r.out_ch; src->rate = r.rate; }
        }
    } else if (s.kind == GR_SEL_FILE) {
        for (size_t i = 0; i < P->sources.count && !src; ++i) if (P->sources.items[i].kind == GR_SRC_FILE && !_wcsicmp(P->sources.items[i].path, s.path)) src = &P->sources.items[i];
        if (!src) {
            const wchar_t* name = wcsrchr(s.path, L'\\');
            src = gr_src_add(P, GR_SRC_FILE, name ? name + 1 : s.path);
            if (!src) return;
            wcsncpy(src->path, s.path, MAX_PATH - 1);
            const wchar_t* ext = wcsrchr(s.path, L'.');
            static const wchar_t* const kSound[] = { L".wav", L".mp3", L".flac", L".aac", L".m4a", L".wma", L".ogg", L".aiff" };
            for (size_t k = 0; ext && k < GR_COUNT(kSound); ++k) if (!_wcsicmp(ext, kSound[k])) { src->channels = 2; src->rate = 48000; }
        }
    } else {
        return;
    }
    const GrObjId sid = src->id;
    gr_prod_resolve(P);
    sc = scene_of(v);
    GrLayer* l = gr_layer_add(P, sc, sid);
    if (l) select_layer(v, l->id);
}

static void add_made(Comp* v, GrSrcKind kind) {
    GrProduction* P = P_();
    if (!scene_of(v)) return;
    wchar_t name[64];
    for (int n = 1;; ++n) { swprintf(name, 64, kind == GR_SRC_TITLE ? L"Lower third %d" : L"Matte %d", n); if (!gr_src_find(P, name)) break; }
    GrSource* s = gr_src_add(P, kind, name);
    if (!s) return;
    if (kind == GR_SRC_TITLE) {
        s->title = GR_TITLE_LOWER_THIRD;
        gr_src_field(P, s, "name", L"Name Surname");
        gr_src_field(P, s, "title", L"Role or place");
    } else {
        s->color = 0xFF202028u;
    }
    const GrObjId sid = s->id;
    GrLayer* l = gr_layer_add(P, scene_of(v), sid);
    if (l) select_layer(v, l->id);
}

static void nest(Comp* v, GrObjId inner, float cx, float cy) {
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    const GrScene* in = gr_scene_get(P, inner);
    if (!sc || !in || in->id == sc->id) return;
    GrSource* s = NULL;
    for (size_t i = 0; i < P->sources.count && !s; ++i) if (P->sources.items[i].kind == GR_SRC_SCENE && P->sources.items[i].scene == inner) s = &P->sources.items[i];
    if (!s) { s = gr_src_add(P, GR_SRC_SCENE, in->name); if (!s) return; s->scene = inner; }
    const GrObjId sid = s->id;
    sc = scene_of(v);
    GrLayer* l = gr_layer_add(P, sc, sid);
    if (!l) { gr_panel_damage_all(&v->panel); return; }       /* a loop: error says why, shown under the stage */
    /* Half size, centred where it was dropped */
    l->w = roundf(l->w * 0.5f); l->h = roundf(l->h * 0.5f);
    l->x = roundf(GR_CLAMP(cx - l->w * 0.5f, 0.0f, sc->w - l->w));
    l->y = roundf(GR_CLAMP(cy - l->h * 0.5f, 0.0f, sc->h - l->h));
    select_layer(v, l->id);
}

/* ---- The stage: from screen to canvas, snapping -------------------------------------------------------- */

static float to_cx(Comp* v, float x) { return (x - v->r_stage.x) / v->k; }
static float to_cy(Comp* v, float y) { return (y - v->r_stage.y) / v->k; }

/* The nearest of the lines a moving edge can stick to: the canvas' edges and centre, other layers' edges and centres */
static float snap(Comp* v, const GrScene* sc, float at, bool x, float* guide) {
    const float reach = SNAP_DIP * v->panel.ui.scale / v->k;
    float best = at, d = reach;
    const float canvas[3] = { 0.0f, (x ? sc->w : sc->h) * 0.5f, (float)(x ? sc->w : sc->h) };
    for (int i = 0; i < 3; ++i) if (fabsf(canvas[i] - at) < d) { d = fabsf(canvas[i] - at); best = canvas[i]; }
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
static GrRectF handle_rect(Comp* v, const GrUi* ui, GrRectF r, int h) {
    const float s = gr_px(ui, HANDLE_DIP);
    static const float fx[8] = { 0, 1, 1, 0, 0.5f, 1, 0.5f, 0 }, fy[8] = { 0, 0, 1, 1, 0, 0.5f, 1, 0.5f };
    (void)v;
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
    const bool free_snap = GetKeyState(VK_MENU) < 0;           /* Alt: no snapping */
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

/* ---- Drawing -------------------------------------------------------------------------------------------- */

static void pill(GrUi* ui, float x, float base, const wchar_t* s, GrColor bg) {
    GrFont* f = font(ui, 600, 9.0f);
    const float w = gr_font_width(f, s, -1) + gr_px(ui, 8.0f), h = gr_px(ui, 14.0f);
    gr_canvas_rect(ui->canvas, (GrRectF){ x, roundf(base - h * 0.5f - gr_font_cap(f) * 0.5f), w, h }, bg, gr_px(ui, 3.0f));
    gr_text(ui->canvas, f, x + gr_px(ui, 4.0f), base, s, GR_RGB(0xFFFFFF), 0.0f);
}

static void draw_bar(Comp* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrBank* b = bank();
    if (!b) return;
    const float pad = gr_px(ui, GR_PAD), h = gr_px(ui, GR_CONTROL_H), y = roundf(r.y + (r.h - h) * 0.5f);
    float x = r.x + pad;
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fb = font(ui, 600, GR_LABEL_PX);
    const float base = roundf(y + (h + gr_font_cap(f)) * 0.5f);
    /* What is on air and what is next */
    const GrScene* pgm = gr_scene_get(P, b->program), *pvw = gr_scene_get(P, b->preview);
    pill(ui, x, base, L"PGM", GR_C_CLOSE);
    x += gr_px(ui, 36.0f);
    x += gr_text(c, fb, x, base, pgm ? pgm->name : L"\x2014", GR_C_TEXT, gr_px(ui, 110.0f)) + gr_px(ui, 12.0f);
    pill(ui, x, base, L"PVW", GR_RGB(0x2E9E62));
    x += gr_px(ui, 36.0f);
    x += gr_text(c, fb, x, base, pvw ? pvw->name : L"\x2014", GR_C_TEXT, gr_px(ui, 110.0f)) + gr_px(ui, 16.0f);
    float bw = gr_button_width(ui, L"CUT", GR_ICON_COUNT);
    gr_button(ui, p, HIT_CUT, (GrRectF){ x, y, bw, h }, L"CUT", GR_ICON_COUNT, false, pvw != NULL);
    x += bw + gr_px(ui, 6.0f);
    bw = gr_button_width(ui, L"AUTO", GR_ICON_COUNT);
    gr_button(ui, p, HIT_AUTO, (GrRectF){ x, y, bw, h }, L"AUTO", GR_ICON_COUNT, true, pvw != NULL);
    x += bw + gr_px(ui, 10.0f);
    static const wchar_t* const kTrans[] = { L"Cut", L"Mix", L"Dip", L"Wipe", L"Push" };
    const float segw = gr_px(ui, 200.0f);
    if (x + segw < r.x + r.w - pad) { gr_segmented(ui, p, KIND_TRANS, (GrRectF){ x, y, segw, h }, kTrans, 5, GR_MIN((int)b->trans, 4), true); x += segw + gr_px(ui, 8.0f); }
    wchar_t ms[24];
    swprintf(ms, 24, L"%.0f ms", b->trans_ms);
    const float stw = gr_px(ui, 104.0f);
    if (x + stw < r.x + r.w - pad) { gr_stepper(ui, p, HIT_DUR, (GrRectF){ x, y, stw, h }, ms, b->trans != GR_TRANS_CUT); x += stw + gr_px(ui, 10.0f); }
    /* Right side: the output and recording */
    float rx = r.x + r.w - pad;
    bw = gr_button_width(ui, L"Show program", GR_ICON_MONITOR);
    rx -= bw;
    gr_button(ui, p, HIT_OUT, (GrRectF){ rx, y, bw, h }, L"Show program", GR_ICON_MONITOR, false, true);
    const bool rec = gr_studio_recording() != 0;
    bw = gr_button_width(ui, rec ? L"Stop recording" : L"Record task", GR_ICON_COUNT);
    rx -= bw + gr_px(ui, 6.0f);
    gr_button(ui, p, HIT_REC, (GrRectF){ rx, y, bw, h }, rec ? L"Stop recording" : L"Record task", GR_ICON_COUNT, rec, true);
    if (rec) gr_canvas_rect(c, (GrRectF){ rx - gr_px(ui, 12.0f), y + h * 0.5f - gr_px(ui, 3.0f), gr_px(ui, 6.0f), gr_px(ui, 6.0f) }, GR_C_CLOSE, gr_px(ui, 3.0f));
    /* The T-bar takes what is left */
    rx -= gr_px(ui, 18.0f);
    v->r_tbar = (GrRectF){ x, y + gr_px(ui, 4.0f), fmaxf(0.0f, rx - x), h - gr_px(ui, 8.0f) };
    if (v->r_tbar.w > gr_px(ui, 60.0f)) {
        const GrRectF t = v->r_tbar;
        gr_canvas_rect(c, t, GR_C_TRACK, gr_px(ui, 3.0f));
        if (b->running) gr_canvas_rect(c, (GrRectF){ t.x, t.y, t.w * b->pos, t.h }, GR_C_ACCENT_SOFT, gr_px(ui, 3.0f));
        const float hx = t.x + t.w * (b->running ? b->pos : 0.0f);
        gr_canvas_rect(c, (GrRectF){ roundf(hx - gr_px(ui, 3.0f)), t.y - gr_px(ui, 3.0f), gr_px(ui, 6.0f), t.h + gr_px(ui, 6.0f) }, b->running ? GR_C_ACCENT : GR_C_TEXT_DIM, gr_px(ui, 2.0f));
        gr_hit_add(p, HIT_TBAR, (GrRectF){ t.x, y, t.w, h }, GR_CURSOR_HAND);
    }
    gr_canvas_rect(c, (GrRectF){ r.x, r.y + r.h - 1.0f, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
}

static float list_header(Comp* v, GrUi* ui, GrRectF r, float y, const wchar_t* title, uint32_t plus_id) {
    const float ny = gr_section(ui, r.x + gr_px(ui, GR_PAD), y, r.w - gr_px(ui, GR_PAD) * 2.0f - gr_px(ui, 22.0f), title);
    if (plus_id) gr_icon_button(ui, &v->panel, plus_id, (GrRectF){ r.x + r.w - gr_px(ui, GR_PAD) - gr_px(ui, 20.0f), y - gr_px(ui, 2.0f), gr_px(ui, 20.0f), gr_px(ui, 20.0f) }, GR_ICON_PLUS, false);
    return ny;
}

static void draw_left(Comp* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrBank* b = bank();
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 4.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    float y = list_header(v, ui, r, r.y + gr_px(ui, 10.0f), L"SCENES", HIT_NEW_SCENE);
    const float split = roundf(r.y + r.h * 0.6f);
    v->r_scenes = (GrRectF){ r.x, y, r.w, fmaxf(0.0f, split - y) };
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
        const GrColor tally = b && sc->id == b->program ? GR_C_CLOSE : b && sc->id == b->preview ? GR_RGB(0x2E9E62) : 0;
        if (tally) gr_canvas_rect(c, (GrRectF){ row.x, row.y + gr_px(ui, 3.0f), gr_px(ui, 3.0f), row.h - gr_px(ui, 6.0f) }, tally, 0.0f);
        gr_text(c, f, row.x + pad, base, sc->name, GR_C_TEXT, row.w - pad * 2.0f - gr_px(ui, 40.0f));
        wchar_t n[16];
        swprintf(n, 16, L"%zu", sc->layers.count);
        GrFont* fs = font(ui, 400, 10.5f);
        gr_text(c, fs, row.x + row.w - pad - gr_font_width(fs, n, -1), base, n, GR_C_TEXT_FAINT, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_ARROW);
    }
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_S, &v->s_scenes, v->r_scenes);
    y = list_header(v, ui, r, split + gr_px(ui, 8.0f), L"TASKS", HIT_NEW_TASK);
    v->r_tasks = (GrRectF){ r.x, y, r.w, fmaxf(0.0f, r.y + r.h - y) };
    const GrRectI o2 = gr_canvas_clip_push(c, gr_recti_of(v->r_tasks));
    const GrSelection sel = gr_selection();
    for (size_t i = 0; i < P->tasks.count; ++i) {
        const GrTask* t = &P->tasks.items[i];
        const GrRectF row = { r.x, y + rh * (float)i, r.w, rh };
        if (row.y > r.y + r.h) break;
        const uint32_t id = gr_id(KIND_TASK, (uint32_t)i);
        if (sel.kind == GR_SEL_OBJECT && sel.obj == t->id) gr_canvas_rect(c, row, GR_C_SELECTED, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, row, GR_C_HOVER, 0.0f);
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        const float ip = gr_px(ui, 12.0f);
        gr_draw_icon(ui, GR_ICON_PLAY, (GrRectF){ row.x + pad, row.y + (row.h - ip) * 0.5f, ip, ip }, 12.0f, t->id == gr_studio_recording() ? GR_C_CLOSE : GR_C_ACCENT);
        gr_text(c, f, row.x + pad + ip + gr_px(ui, 8.0f), base, t->name, GR_C_TEXT, row.w - pad * 2.0f - ip - gr_px(ui, 50.0f));
        wchar_t n[24];
        swprintf(n, 24, L"%zu step%ls", t->steps.count, t->steps.count == 1 ? L"" : L"s");
        GrFont* fs = font(ui, 400, 10.5f);
        gr_text(c, fs, row.x + row.w - pad - gr_font_width(fs, n, -1), base, n, GR_C_TEXT_FAINT, 0.0f);
        gr_hit_add(p, id, row, GR_CURSOR_HAND);
    }
    if (!P->tasks.count) gr_text(c, font(ui, 400, 11.0f), r.x + pad, y + gr_px(ui, 14.0f), L"Record one, or add one and write its steps", GR_C_TEXT_FAINT, r.w - pad * 2.0f);
    gr_canvas_clip(c, o2);
}

static void draw_right(Comp* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrScene* sc = scene_of(v);
    const float pad = gr_px(ui, GR_PAD), rh = gr_px(ui, GR_ROW_H + 4.0f), h = gr_px(ui, GR_CONTROL_H);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    float y = list_header(v, ui, r, r.y + gr_px(ui, 10.0f), L"LAYERS", 0);
    /* Adding: what is selected in Greedy, a matte, a title */
    const GrSelection sel = gr_selection();
    const bool can_add = sel.kind == GR_SEL_RESOURCE || sel.kind == GR_SEL_FILE;
    const float third = floorf((r.w - pad * 2.0f - gr_px(ui, 8.0f)) / 3.0f);
    gr_button(ui, p, HIT_ADD_SEL, (GrRectF){ r.x + pad, y, third, h }, L"Selected", GR_ICON_COUNT, true, can_add && sc);
    gr_button(ui, p, HIT_ADD_COLOR, (GrRectF){ r.x + pad + third + gr_px(ui, 4.0f), y, third, h }, L"Matte", GR_ICON_COUNT, false, sc != NULL);
    gr_button(ui, p, HIT_ADD_TITLE, (GrRectF){ r.x + pad + (third + gr_px(ui, 4.0f)) * 2.0f, y, third, h }, L"Title", GR_ICON_COUNT, false, sc != NULL);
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
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        /* Shown: a filled dot; locked: the shield lit */
        const float d = gr_px(ui, 8.0f), cx = row.x + pad;
        const GrRectF eye = { cx - gr_px(ui, 4.0f), row.y, d + gr_px(ui, 8.0f), row.h };
        gr_canvas_frame(c, (GrRectF){ cx, row.y + (row.h - d) * 0.5f, d, d }, l->visible ? GR_C_ACCENT : 0, d * 0.5f, fmaxf(1.0f, gr_px(ui, 1.0f)), l->visible ? GR_C_ACCENT : GR_C_TEXT_FAINT);
        gr_hit_add(p, gr_id(KIND_EYE, (uint32_t)i), eye, GR_CURSOR_HAND);
        const float ip = gr_px(ui, 12.0f), lx = cx + d + gr_px(ui, 8.0f);
        gr_draw_icon(ui, GR_ICON_SHIELD, (GrRectF){ lx, row.y + (row.h - ip) * 0.5f, ip, ip }, 12.0f, l->locked ? GR_C_WARN : GR_RGBA(0x62626E, 0x60));
        gr_hit_add(p, gr_id(KIND_LOCK, (uint32_t)i), (GrRectF){ lx - gr_px(ui, 3.0f), row.y, ip + gr_px(ui, 6.0f), row.h }, GR_CURSOR_HAND);
        const float tx = lx + ip + gr_px(ui, 8.0f);
        GrFont* fs = font(ui, 400, 10.0f);
        const wchar_t* kind = !s ? L"?" : s->kind == GR_SRC_TITLE ? L"title" : s->kind == GR_SRC_SCENE ? L"scene" : s->kind == GR_SRC_COLOR ? L"matte" :
                              s->kind == GR_SRC_FILE ? L"file" : s->kind == GR_SRC_REPLAY ? L"replay" : s->using_spare ? L"spare" : !s->res ? L"missing" : L"device";
        const float kw = gr_font_width(fs, kind, -1);
        gr_text(c, f, tx, base, l->name, l->visible ? GR_C_TEXT : GR_C_TEXT_DIM, row.x + row.w - pad - kw - gr_px(ui, 8.0f) - tx);
        gr_text(c, fs, row.x + row.w - pad - kw, base, kind, s && s->kind == GR_SRC_DEVICE && !s->res && !s->using_spare ? GR_C_WARN : GR_C_TEXT_FAINT, 0.0f);
    }
    if (!n) gr_text(c, font(ui, 400, 11.0f), r.x + pad, v->r_layers.y + gr_px(ui, 14.0f), L"Select a device or a file anywhere, then Selected", GR_C_TEXT_FAINT, r.w - pad * 2.0f);
    gr_canvas_clip(c, o);
    gr_scroll_draw(ui, p, HIT_SCROLL_L, &v->s_layers, v->r_layers);
    const float fy = r.y + r.h - foot + gr_px(ui, 8.0f);
    const bool has = gr_layer_get(sc, v->layer, NULL) != NULL;
    gr_button(ui, p, HIT_UP, (GrRectF){ r.x + pad, fy, third, h }, L"Up", GR_ICON_COUNT, false, has);
    gr_button(ui, p, HIT_DOWN, (GrRectF){ r.x + pad + third + gr_px(ui, 4.0f), fy, third, h }, L"Down", GR_ICON_COUNT, false, has);
    gr_button(ui, p, HIT_DEL_LAYER, (GrRectF){ r.x + pad + (third + gr_px(ui, 4.0f)) * 2.0f, fy, third, h }, L"Remove", GR_ICON_COUNT, false, has);
}

static void draw_stage(Comp* v, GrUi* ui, GrRectF r) {
    GrProduction* P = P_();
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrScene* sc = scene_of(v);
    const float pad = gr_px(ui, 20.0f), info_h = gr_px(ui, 26.0f);
    gr_canvas_rect(c, r, GR_C_BG, 0.0f);
    if (!sc) { v->r_stage = (GrRectF){ 0, 0, 0, 0 }; return; }
    const GrRectF box = { r.x + pad, r.y + pad, r.w - pad * 2.0f, r.h - pad * 2.0f - info_h };
    v->r_stage = gr_scene_fit(box, sc->w, sc->h);
    v->k = v->r_stage.w > 0.0f ? v->r_stage.w / (float)sc->w : 1.0f;
    gr_hit_add(p, HIT_STAGE, r, GR_CURSOR_ARROW);
    const GrRectF st = v->r_stage;
    gr_scene_draw(ui, P, sc->id, st, true, 1.0f, &v->scratch);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    /* Safe areas: action 93%, title 90% */
    for (int k = 0; k < 2; ++k) {
        const float f = k ? 0.90f : 0.93f;
        const GrRectF s = { roundf(st.x + st.w * (1.0f - f) * 0.5f), roundf(st.y + st.h * (1.0f - f) * 0.5f), roundf(st.w * f), roundf(st.h * f) };
        gr_canvas_frame(c, s, 0, 0.0f, line, GR_RGBA(0xFFFFFF, k ? 0x22 : 0x14));
    }
    gr_canvas_frame(c, st, 0, 0.0f, line, GR_C_LINE);
    /* The selected layer: its box and handles (a layer of this scene: nested ones are edited in their own) */
    const GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    if (l) {
        const GrRectF lr = layer_screen(v, l);
        gr_canvas_frame(c, lr, 0, 0.0f, line * 1.5f, l->locked ? GR_C_WARN : GR_C_ACCENT);
        if (!l->locked)
            for (int h = 0; h < 8; ++h) {
                const GrRectF hr = handle_rect(v, ui, lr, h);
                gr_canvas_frame(c, hr, GR_RGB(0xFFFFFF), 0.0f, line, GR_C_ACCENT);
                gr_hit_add(p, gr_id(KIND_HANDLE, (uint32_t)h), hr, GR_CURSOR_HAND);
            }
    }
    if (v->drag == DRAG_MOVE || v->drag == DRAG_SIZE) {
        if (v->guide_x >= 0.0f) gr_canvas_rect(c, (GrRectF){ roundf(st.x + v->guide_x * v->k), st.y, line, st.h }, GR_RGB(0xE06CB0), 0.0f);
        if (v->guide_y >= 0.0f) gr_canvas_rect(c, (GrRectF){ st.x, roundf(st.y + v->guide_y * v->k), st.w, line }, GR_RGB(0xE06CB0), 0.0f);
    }
    if (v->drag == DRAG_SCENE) gr_canvas_frame(c, st, GR_C_ACCENT_SOFT, 0.0f, line * 2.0f, GR_C_ACCENT);
    /* What the scene is, and the latency it makes */
    GrTimeList waits = { 0 };
    const GrSceneLatency lat = gr_scene_latency(P, sc->id, gr_frames_to_time(1, sc->fps), &waits);
    gr_vec_free(&waits);
    wchar_t info[200];
    swprintf(info, 200, L"%ls \x00B7 %d \x00D7 %d \x00B7 %.4g fps \x00B7 %zu layer%ls", sc->name, sc->w, sc->h, sc->fps.den ? (double)sc->fps.num / sc->fps.den : 0.0,
             sc->layers.count, sc->layers.count == 1 ? L"" : L"s");
    if (lat.ok && sc->layers.count) swprintf(info + wcslen(info), 200 - wcslen(info), L" \x00B7 out %.1f ms after capture, %.1f ms held to line up", (double)lat.worst / 1e6, (double)lat.induced / 1e6);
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
    const float side = GR_CLAMP(roundf(body.w * 0.18f), gr_px(ui, 170.0f), gr_px(ui, SIDE_DIP + 40.0f));
    const float top = body.y + bar, h = body.h - bar, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    const bool sides = body.w > side * 2.0f + gr_px(ui, 240.0f);
    if (sides) {
        draw_left(v, ui, (GrRectF){ body.x, top, side, h });
        draw_right(v, ui, (GrRectF){ body.x + body.w - side, top, side, h });
        gr_canvas_rect(c, (GrRectF){ body.x + side, top, line, h }, GR_C_LINE, 0.0f);
        gr_canvas_rect(c, (GrRectF){ body.x + body.w - side - line, top, line, h }, GR_C_LINE, 0.0f);
        draw_stage(v, ui, (GrRectF){ body.x + side + line, top, body.w - side * 2.0f - line * 2.0f, h });
    } else {
        draw_stage(v, ui, (GrRectF){ body.x, top, body.w, h });
    }
}

/* ---- Input ---------------------------------------------------------------------------------------------- */

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)shift; (void)ctrl;
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    GrBank* b = bank();
    GrScene* sc = scene_of(v);
    P->error[0] = 0;
    v->px = x; v->py = y;
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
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
    if (kind == KIND_TASK && idx < P->tasks.count) {
        const GrObjId t = P->tasks.items[idx].id;
        gr_select_object(GR_OBJ_TASK, t, 0);
        if (clicks == 2 || x < v->r_tasks.x + gr_px(&p->ui, GR_PAD + 20.0f)) gr_task_run(P, t, NULL, 0, gr_now());   /* the play icon, or a double click */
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
    switch (id) {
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
    if (gr_id_kind(id) == KIND_SCENE && v->drag_scene && fabsf(y - v->py) + fabsf(x - v->px) > gr_px(&p->ui, 6.0f)) { v->drag = DRAG_SCENE; gr_panel_damage_all(p); }
    switch (v->drag) {
        case DRAG_MOVE: case DRAG_SIZE: drag_layer(v, x, y); gr_panel_damage_all(p); break;
        case DRAG_TBAR: { GrBank* b = bank(); if (b) gr_bank_tbar(P, b, (x - v->r_tbar.x) / fmaxf(1.0f, v->r_tbar.w)); break; }
        case DRAG_DUR: {
            GrBank* b = bank();
            if (b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans_ms"), roundf(GR_CLAMP(v->dur_from + (x - v->px) * 10.0f / p->ui.scale, 0.0f, 60000.0f) / 10.0f) * 10.0f);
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
        if (gr_rectf_has(v->r_stage, x, y)) nest(v, dropped, to_cx(v, x), to_cy(v, y));
        gr_panel_damage_all(p);
        return;
    }
    if (dropped && gr_id_kind(id) == KIND_SCENE && inside) {
        /* A click on a scene, not a drag: it is the one edited */
        v->scene = dropped;
        v->layer = 0;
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
        case HIT_CUT: if (b) { gr_bank_cut(P, b); if (gr_studio_recording()) gr_studio_record(GR_ACT_CUT, b->name, "", L""); } break;
        case HIT_AUTO: if (b) { gr_bank_auto(P, b, gr_now()); if (gr_studio_recording()) gr_studio_record(GR_ACT_AUTO, b->name, "", L""); } break;
        case HIT_DUR + 1: case HIT_DUR + 2:
            if (b) gr_prop_set_num(P, GR_OBJ_BANK, b, gr_prop_find(GR_OBJ_BANK, "trans_ms"), GR_MAX(0.0f, b->trans_ms + (id == HIT_DUR + 2 ? 100.0f : -100.0f)));
            break;
        case HIT_REC:
            if (gr_studio_recording()) gr_studio_record_stop();
            else { const GrObjId t = gr_studio_record_start(); gr_select_object(GR_OBJ_TASK, t, 0); }
            gr_panel_damage_all(p);
            break;
        case HIT_OUT: {
            GrPreviewSource s;
            memset(&s, 0, sizeof s);
            s.kind = GR_PREVIEW_SCENE;
            s.ext = 0;                                  /* the bank's program, as on air */
            swprintf(s.name, 128, L"%ls", b ? b->name : L"Program");
            swprintf(s.detail, 128, L"on air");
            gr_preview_show(&s);
            break;
        }
        case HIT_NEW_SCENE: {
            for (int n = 1;; ++n) { swprintf(name, 64, L"Scene %d", n); if (!gr_scene_find(P, name)) break; }
            const GrScene* from = sc;
            GrScene* ns = gr_scene_add(P, name, from ? from->w : 1920, from ? from->h : 1080, from ? from->fps : (GrRate){ 60, 1 });
            if (ns) { v->scene = ns->id; v->layer = 0; gr_select_object(GR_OBJ_SCENE, ns->id, 0); }
            gr_panel_damage_all(p);
            break;
        }
        case HIT_NEW_TASK: {
            for (int n = 1;; ++n) { swprintf(name, 64, L"Task %d", n); if (!gr_task_find(P, name)) break; }
            GrTask* t = gr_task_add(P, name);
            if (t) gr_select_object(GR_OBJ_TASK, t->id, 0);
            break;
        }
        case HIT_ADD_SEL: add_selected(v); break;
        case HIT_ADD_COLOR: add_made(v, GR_SRC_COLOR); break;
        case HIT_ADD_TITLE: add_made(v, GR_SRC_TITLE); break;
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
    GrScroll* s = gr_rectf_has(v->r_scenes, x, y) ? &v->s_scenes : gr_rectf_has(v->r_layers, x, y) ? &v->s_layers : NULL;
    if (!s || !gr_scroll_by(s, dy)) return false;
    gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Comp* v = comp_of(p);
    GrProduction* P = P_();
    GrScene* sc = scene_of(v);
    GrLayer* l = gr_layer_get(sc, v->layer, NULL);
    GrBank* b = bank();
    switch (vk) {
        case VK_RETURN: if (b) { gr_bank_cut(P, b); if (gr_studio_recording()) gr_studio_record(GR_ACT_CUT, b->name, "", L""); } return true;
        case VK_SPACE: if (b) { gr_bank_auto(P, b, gr_now()); if (gr_studio_recording()) gr_studio_record(GR_ACT_AUTO, b->name, "", L""); } return true;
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
    gr_vec_free(&v->scratch);
    gr_panel_free(p);
    free(v);
}
