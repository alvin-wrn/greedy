#include "ui/gr_scenedraw.h"
#include "ui/gr_controls.h"
#include "gfx/gr_design.h"
#include "scene/gr_pictures.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <time.h>
#include <wchar.h>

static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, fmaxf(4.0f, px)); }

GrRectF gr_scene_fit(GrRectF box, int w, int h) {
    if (w <= 0 || h <= 0 || box.w <= 0.0f || box.h <= 0.0f) return (GrRectF){ box.x, box.y, 0, 0 };
    const float k = fminf(box.w / (float)w, box.h / (float)h);
    const float sw = floorf(w * k), sh = floorf(h * k);
    return (GrRectF){ roundf(box.x + (box.w - sw) * 0.5f), roundf(box.y + (box.h - sh) * 0.5f), sw, sh };
}

/* The colour a kind of source is drawn with in the layout */
static GrColor kind_color(const GrSource* s) {
    switch (s->kind) {
        case GR_SRC_DEVICE: return GR_RGB(0x5AA9E6);
        case GR_SRC_FILE:   return GR_RGB(0x4CC38A);
        case GR_SRC_SCENE:  return GR_RGB(0xE5B454);
        case GR_SRC_COLOR:  return s->color | 0xFF000000u;
        case GR_SRC_TITLE:  return GR_C_ACCENT;
        default:            return GR_RGB(0xE06C75);
    }
}

static void text_in(GrUi* ui, GrRectF r, const wchar_t* s, float px, int weight, GrColor c, bool center) {
    if (!s || !s[0] || r.w < 8.0f || r.h < px * 0.8f) return;
    GrFont* f = font(ui, weight, px);
    const float w = fminf(gr_font_width(f, s, -1), r.w);
    const float x = center ? r.x + (r.w - w) * 0.5f : r.x;
    gr_text(ui->canvas, f, roundf(x), roundf(r.y + (r.h + gr_font_cap(f)) * 0.5f), s, c, r.w);
}

/* A title as it would go on air, from its template and its fields */
static void draw_title(GrUi* ui, const GrSource* s, GrRectF r, float a) {
    GrCanvas* c = ui->canvas;
    const GrColor accent = gr_color_alpha(s->color | 0xFF000000u, a), panel = gr_color_alpha(GR_RGBA(0x101016, 0xE6), a), white = gr_color_alpha(GR_RGB(0xFFFFFF), a);
    const GrColor dim = gr_color_alpha(GR_RGB(0xC8C8D2), a);
    switch (s->title) {
        case GR_TITLE_LOWER_THIRD: {
            const float bar = fmaxf(2.0f, roundf(r.w * 0.012f));
            gr_canvas_rect(c, r, panel, 0.0f);
            gr_canvas_rect(c, (GrRectF){ r.x, r.y, bar, r.h }, accent, 0.0f);
            const GrRectF in = { r.x + bar * 3.0f, r.y + r.h * 0.12f, r.w - bar * 4.0f, r.h * 0.76f };
            text_in(ui, (GrRectF){ in.x, in.y, in.w, in.h * 0.58f }, gr_src_field_get(s, "name")[0] ? gr_src_field_get(s, "name") : s->name, in.h * 0.42f, 600, white, false);
            text_in(ui, (GrRectF){ in.x, in.y + in.h * 0.58f, in.w, in.h * 0.42f }, gr_src_field_get(s, "title"), in.h * 0.26f, 400, dim, false);
            break;
        }
        case GR_TITLE_FULL:
            gr_canvas_rect(c, r, panel, 0.0f);
            text_in(ui, (GrRectF){ r.x, r.y + r.h * 0.38f, r.w, r.h * 0.14f }, gr_src_field_get(s, "title")[0] ? gr_src_field_get(s, "title") : s->name, r.h * 0.09f, 600, white, true);
            text_in(ui, (GrRectF){ r.x, r.y + r.h * 0.52f, r.w, r.h * 0.08f }, gr_src_field_get(s, "subtitle"), r.h * 0.045f, 400, dim, true);
            break;
        case GR_TITLE_TICKER: {
            const float tag = fminf(r.w * 0.16f, r.h * 4.0f);
            gr_canvas_rect(c, r, panel, 0.0f);
            gr_canvas_rect(c, (GrRectF){ r.x, r.y, tag, r.h }, accent, 0.0f);
            text_in(ui, (GrRectF){ r.x, r.y, tag, r.h }, gr_src_field_get(s, "tag")[0] ? gr_src_field_get(s, "tag") : L"LIVE", r.h * 0.5f, 600, white, true);
            text_in(ui, (GrRectF){ r.x + tag + r.h * 0.4f, r.y, r.w - tag - r.h * 0.8f, r.h }, gr_src_field_get(s, "text"), r.h * 0.5f, 400, white, false);
            break;
        }
        case GR_TITLE_SCORE: {
            gr_canvas_rect(c, r, panel, 0.0f);
            const float cw = r.w / 5.0f;
            text_in(ui, (GrRectF){ r.x, r.y, cw * 2.0f, r.h }, gr_src_field_get(s, "home"), r.h * 0.42f, 600, white, true);
            gr_canvas_rect(c, (GrRectF){ r.x + cw * 2.0f, r.y, cw, r.h }, accent, 0.0f);
            wchar_t sc[48];
            swprintf(sc, 48, L"%ls\x2013%ls", gr_src_field_get(s, "home_score")[0] ? gr_src_field_get(s, "home_score") : L"0", gr_src_field_get(s, "away_score")[0] ? gr_src_field_get(s, "away_score") : L"0");
            text_in(ui, (GrRectF){ r.x + cw * 2.0f, r.y, cw, r.h }, sc, r.h * 0.42f, 600, white, true);
            text_in(ui, (GrRectF){ r.x + cw * 3.0f, r.y, cw * 2.0f, r.h }, gr_src_field_get(s, "away"), r.h * 0.42f, 600, white, true);
            break;
        }
        case GR_TITLE_CLOCK: {
            gr_canvas_rect(c, r, panel, 0.0f);
            wchar_t t[16];
            time_t now = time(NULL);
            struct tm lt;
            localtime_s(&lt, &now);
            swprintf(t, 16, L"%02d:%02d:%02d", lt.tm_hour, lt.tm_min, lt.tm_sec);
            text_in(ui, r, t, r.h * 0.5f, 600, white, true);
            break;
        }
        default:
            gr_canvas_rect(c, r, gr_color_alpha(accent, 0.85f), r.h * 0.18f);
            text_in(ui, r, gr_src_field_get(s, "text")[0] ? gr_src_field_get(s, "text") : s->name, r.h * 0.34f, 600, white, true);
            break;
    }
}

/* ---- Design elements: drawn on the card (gfx/gr_design) in runs, between what the canvas draws itself ---- */

static GrDesign*       s_design;
static bool            s_design_failed;
static GrDrawList      s_run;          /* a run whose sources stand in as plain rectangles */
static GR_VEC(GrLayer) s_stand;        /* those rectangles' looks */
static GR_VEC(GrDesignPic) s_pics;     /* and their pictures */

void gr_scene_draw_lost(void) { gr_design_lost(s_design); }

void gr_scene_draw_free(void) {
    gr_design_destroy(s_design);
    s_design = NULL;
    free(s_run.items);
    memset(&s_run, 0, sizeof s_run);
    gr_vec_free(&s_stand);
    gr_vec_free(&s_pics);
}

/* What a source looks like until the card composes its picture: its colour, or a dark slate */
static GrColor stand_color(const GrSource* s) {
    if (s && s->kind == GR_SRC_COLOR) return s->color | 0xFF000000u;
    return GR_RGB(0x1A1A21);
}

/* Items [a, b) of L drawn on the card into the visible part of stage, at alpha. under: what is beneath the
   first item (the scene's background, or nothing). */
static void draw_run(GrUi* ui, GrProduction* P, const GrDrawList* L, size_t a, size_t b, GrRectF stage, float k, GrColor under, float alpha) {
    if (a >= b || !ui->dev) return;
    if (!s_design && !s_design_failed) {
        if (!gr_design_wait(3000)) { s_design_failed = true; return; }
        s_design = gr_design_create();
        if (!s_design) { s_design_failed = true; return; }
    }
    if (!s_design) return;
    GrCanvas* c = ui->canvas;
    const GrRectI st = gr_recti_of(stage);
    GrRectI cut = gr_canvas_cut(c);
    const GrRectI vis = { GR_MAX(cut.x0, st.x0), GR_MAX(cut.y0, st.y0), GR_MIN(cut.x1, st.x1), GR_MIN(cut.y1, st.y1) };
    if (vis.x1 <= vis.x0 || vis.y1 <= vis.y0) return;
    /* sources inside the run stand in as rectangles, with their pictures */
    const GrDrawList* list = L;
    size_t from = a, to = b, sources = 0;
    for (size_t i = a; i < b; ++i) if (L->items[i].op == GR_OP_ITEM && L->items[i].kind == GR_LK_SOURCE && !(L->items[i].flags & GR_ITEM_FRAME)) sources++;
    if (sources) {
        s_run.count = 0;
        s_stand.count = 0;
        if (!gr_vec_reserve(&s_run, b - a) || !gr_vec_reserve(&s_stand, sources) || !gr_vec_reserve(&s_pics, b - a)) return;
        for (size_t i = a; i < b; ++i) {
            GrDrawItem it = L->items[i];
            GrDesignPic pic = { NULL, false };
            if (it.op == GR_OP_ITEM && it.kind == GR_LK_SOURCE && !(it.flags & GR_ITEM_FRAME)) {
                GrLayer* r = &s_stand.items[s_stand.count++];
                memset(r, 0, sizeof *r);
                r->kind = GR_LK_RECT;
                r->visible = true;
                r->w = it.lw; r->h = it.lh;
                r->opacity = 1.0f;
                r->fill.kind = GR_PAINT_SOLID;
                r->fill.color = stand_color(gr_src_get(P, it.source));
                if (it.look) {                              /* its styles, corners and key are its layer's */
                    memcpy(r->fx, it.look->fx, sizeof r->fx);
                    memcpy(r->radius, it.look->radius, sizeof r->radius);
                    r->blur = it.look->blur;
                    memcpy(r->proc, it.look->proc, sizeof r->proc);
                    r->key_color = it.look->key_color;
                    r->key_tol = it.look->key_tol;
                }
                /* (how large a picture's pixel shows: asked of the picture itself first) */
                int pw = 0, ph = 0;
                float ps = 1.0f;
                for (int t = 0; t < 2; ++t) {
                    pic.srv = it.state & GR_ITEM_HIDDEN ? NULL : gr_pictures_get(P, it.source, ui->dev, ps, &pw, &ph, &pic.opaque);
                    if (!pic.srv || pw <= 0 || ph <= 0) break;
                    const float cw = fmaxf(1e-3f, 1.0f - it.crop_l - it.crop_r), ch = fmaxf(1e-3f, 1.0f - it.crop_t - it.crop_b);
                    const float s2 = fmaxf(it.w * k / ((float)pw * cw), it.h * k / ((float)ph * ch));
                    if (s2 >= ps) break;
                    ps = s2;
                }
                it.kind = GR_LK_RECT;
                it.look = r;
            }
            s_pics.items[s_run.count] = pic;
            s_run.items[s_run.count++] = it;
        }
        list = &s_run;
        from = 0;
        to = s_run.count;
    }
    const int slot = gr_design_slot(s_design, gr_canvas_serial(c));
    if (slot < 0) return;
    const GrDesignView v = { vis.x1 - vis.x0, vis.y1 - vis.y0, k, ((float)vis.x0 - stage.x) / k, ((float)vis.y0 - stage.y) / k };
    ID3D11ShaderResourceView* srv = gr_design_draw(s_design, ui->dev, list, sources ? s_pics.items : NULL, from, to, &v, under, slot);
    if (!srv) return;
    float u, w;
    gr_design_uv(s_design, slot, &u, &w);
    gr_canvas_image_sharp(c, (GrRectF){ (float)vis.x0, (float)vis.y0, (float)v.w, (float)v.h }, srv, (GrRectF){ 0, 0, u, w }, alpha);
}

void gr_scene_draw(GrUi* ui, GrProduction* P, GrObjId scene, GrRectF stage, bool layout, float alpha, GrDrawList* scratch) {
    GrCanvas* c = ui->canvas;
    const GrScene* sc = gr_scene_get(P, scene);
    if (!sc || stage.w <= 0.0f || !gr_canvas_visible(c, stage)) { gr_pictures_skip(); return; }
    const float k = stage.w / (float)sc->w;
    gr_canvas_rect(c, stage, gr_color_alpha(sc->bg | 0xFF000000u, alpha), 0.0f);
    /* Drawn at k screen pixels per canvas pixel: what would be under half a screen pixel is never flattened */
    /* and a view on the window's thread draws a frame's worth at most: the topmost, with a word that it is simplified */
    bool cut = false;
    gr_scene_flatten_at(P, scene, scratch, layout, 0.5f / fmaxf(k, 1e-6f), GR_SCENE_DRAW_MAX, &cut);
    for (size_t i = 0; i < scratch->count; ++i) if (scratch->items[i].op == GR_OP_ITEM && scratch->items[i].kind == GR_LK_SOURCE) gr_pictures_use(P, scratch->items[i].source);
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(stage));
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    /* Runs of elements (with what sits inside groups and clipping sets drawn apart) go to the card; at the top
       level, what the canvas draws itself breaks them: titles */
    size_t run = 0;                             /* where the run being gathered began */
    int marks = 0;                              /* groups and sets open */
    bool first = true;
    for (size_t i = 0; i <= scratch->count; ++i) {
        const GrDrawItem* it = i < scratch->count ? &scratch->items[i] : NULL;
        bool canvas_item = false;
        const GrSource* s = NULL;
        if (it) {
            if (it->op == GR_OP_BEGIN) { marks++; continue; }
            if (it->op == GR_OP_END) { if (marks) marks--; continue; }
            if (it->kind != GR_LK_SOURCE || (it->flags & GR_ITEM_FRAME) || marks) continue;
            s = gr_src_get(P, it->source);
            canvas_item = !s || s->kind == GR_SRC_TITLE;
            if (!canvas_item) continue;
        }
        /* the run so far, then this item on the canvas */
        if (i > run) {
            draw_run(ui, P, scratch, run, i, stage, k, first ? (sc->bg | 0xFF000000u) : 0, alpha);
            first = false;
            /* names over the slates (no picture yet, or why there is none); in the layout, what is hidden or
               missing as a ghost, so it can still be found and taken */
            for (size_t j = run; j < i; ++j) {
                const GrDrawItem* sl = &scratch->items[j];
                if (sl->op != GR_OP_ITEM || sl->kind != GR_LK_SOURCE || (sl->flags & GR_ITEM_FRAME) || j + GR_SCENE_LABEL_MAX < scratch->count) continue;
                const GrSource* ss = gr_src_get(P, sl->source);
                if (!ss || ss->kind == GR_SRC_COLOR) continue;
                const bool ghost = layout && (sl->state & (GR_ITEM_HIDDEN | GR_ITEM_MISSING));
                const GrRectF r = { stage.x + sl->x * k, stage.y + sl->y * k, sl->w * k, sl->h * k };
                if (!gr_canvas_visible(c, r)) continue;
                int pw, ph;
                bool op;
                if (ghost) {
                    const GrColor kc = sl->state & GR_ITEM_MISSING ? GR_C_WARN : kind_color(ss);
                    gr_canvas_frame(c, r, gr_color_alpha(kc, 0.06f * alpha), 0.0f, line, gr_color_alpha(kc, 0.45f * alpha));
                } else if (gr_pictures_get(P, sl->source, ui->dev, 0.0f, &pw, &ph, &op)) continue;
                if (r.w < gr_px(ui, 24.0f) || r.h < gr_px(ui, 14.0f)) continue;
                const float lp = GR_CLAMP(r.h * 0.08f, gr_px(ui, 9.0f), gr_px(ui, 18.0f)), a = alpha * (ghost ? 0.5f : sl->opacity);
                wchar_t why[96];
                const wchar_t* w = sl->state & GR_ITEM_MISSING ? L"Missing, and no spare to take over" : ghost ? NULL : gr_pictures_why(P, sl->source, why, 96);
                text_in(ui, (GrRectF){ r.x, r.y + r.h * 0.5f - lp, r.w, lp * 1.6f }, ss->name, lp, 600, gr_color_alpha(GR_C_TEXT_DIM, a), true);
                if (w && r.h > lp * 4.0f) text_in(ui, (GrRectF){ r.x, r.y + r.h * 0.5f + lp * 0.8f, r.w, lp * 1.4f }, w, lp * 0.8f, 400, gr_color_alpha(GR_C_WARN, a), true);
            }
        }
        run = i + 1;
        if (!it || !s) continue;
        first = false;
        const GrRectF r = { stage.x + it->x * k, stage.y + it->y * k, it->w * k, it->h * k };
        if (!gr_canvas_visible(c, r)) continue;
        GrRectI inner = outer;
        if (it->clip_w > 0.0f) inner = gr_canvas_clip_push(c, gr_recti_of((GrRectF){ stage.x + it->clip_x * k, stage.y + it->clip_y * k, it->clip_w * k, it->clip_h * k }));
        if (s->kind == GR_SRC_TITLE) draw_title(ui, s, r, alpha * (it->state & GR_ITEM_HIDDEN ? 0.3f : it->opacity));
        if (it->clip_w > 0.0f) gr_canvas_clip(c, inner);
    }
    /* A nested scene is no item of its own: its box is drawn over what it holds, so it can be found and taken */
    if (layout)
        for (size_t i = 0; i < sc->layers.count; ++i) {
            const GrLayer* l = &sc->layers.items[i];
            const GrSource* s = gr_src_get(P, l->source);
            if (!s || s->kind != GR_SRC_SCENE) continue;
            const GrRectF r = { stage.x + l->x * k, stage.y + l->y * k, l->w * k, l->h * k };
            const float a = alpha * (l->visible ? 1.0f : 0.35f);
            gr_canvas_frame(c, r, 0, 0.0f, line, gr_color_alpha(kind_color(s), 0.9f * a));
            const float lp = GR_CLAMP(r.h * 0.14f, gr_px(ui, 9.0f), gr_px(ui, 12.0f));
            text_in(ui, (GrRectF){ r.x + gr_px(ui, 5.0f), r.y + r.h - lp * 1.6f, r.w - gr_px(ui, 10.0f), lp * 1.4f }, s->name, lp, 600, gr_color_alpha(kind_color(s), a), false);
        }
    if (cut) {
        const float lp = gr_px(ui, 10.0f);
        const GrRectF badge = { stage.x + gr_px(ui, 4.0f), stage.y + stage.h - lp * 2.2f, fminf(stage.w - gr_px(ui, 8.0f), lp * 17.0f), lp * 1.8f };
        gr_canvas_rect(c, badge, gr_color_alpha(GR_RGB(0x101014), 0.85f * alpha), gr_px(ui, 3.0f));
        text_in(ui, badge, L"Simplified: too many layers to show here", lp, 600, gr_color_alpha(GR_C_WARN, alpha), true);
    }
    gr_canvas_clip(c, outer);
}

void gr_bank_draw(GrUi* ui, GrProduction* P, const GrBank* b, GrRectF box, GrDrawList* scratch) {
    GrCanvas* c = ui->canvas;
    const GrScene* on = gr_scene_get(P, b->running ? b->from : b->program);
    const GrScene* next = b->running ? gr_scene_get(P, b->to) : NULL;
    const GrScene* shape = on ? on : next;
    if (!shape) return;
    const GrRectF st = gr_scene_fit(box, shape->w, shape->h);
    gr_canvas_rect(c, st, GR_RGB(0x000000), 0.0f);
    if (!next) { if (on) gr_scene_draw(ui, P, on->id, st, false, 1.0f, scratch); return; }
    const float t = GR_CLAMP(b->pos, 0.0f, 1.0f);
    switch (b->trans) {
        case GR_TRANS_DIP:
            /* Down to the colour, then up into the next scene */
            if (t < 0.5f) { if (on) gr_scene_draw(ui, P, on->id, st, false, 1.0f, scratch); gr_canvas_rect(c, st, gr_color_alpha(b->dip | 0xFF000000u, t * 2.0f), 0.0f); }
            else { gr_scene_draw(ui, P, next->id, st, false, 1.0f, scratch); gr_canvas_rect(c, st, gr_color_alpha(b->dip | 0xFF000000u, (1.0f - t) * 2.0f), 0.0f); }
            break;
        case GR_TRANS_WIPE: {
            if (on) gr_scene_draw(ui, P, on->id, st, false, 1.0f, scratch);
            const GrRectI o = gr_canvas_clip_push(c, gr_recti_of((GrRectF){ st.x, st.y, st.w * t, st.h }));
            gr_scene_draw(ui, P, next->id, st, false, 1.0f, scratch);
            gr_canvas_clip(c, o);
            break;
        }
        case GR_TRANS_PUSH: {
            const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(st));
            if (on) gr_scene_draw(ui, P, on->id, (GrRectF){ st.x - st.w * t, st.y, st.w, st.h }, false, 1.0f, scratch);
            gr_scene_draw(ui, P, next->id, (GrRectF){ st.x + st.w * (1.0f - t), st.y, st.w, st.h }, false, 1.0f, scratch);
            gr_canvas_clip(c, o);
            break;
        }
        default:            /* mix, and a stinger's cut point under its overlay */
            if (on) gr_scene_draw(ui, P, on->id, st, false, 1.0f, scratch);
            gr_scene_draw(ui, P, next->id, st, false, t, scratch);
            break;
    }
}
