#include "ui/gr_gradeui.h"
#include "base/gr_hdr.h"
#include "gfx/gr_gradepass.h"
#include "media/gr_preview.h"
#include "media/gr_colorscope.h"
#include "scene/gr_grade.h"
#include "scene/gr_gradeedit.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_theme.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Only drawing and input here: the grade's editing is scene/gr_gradeedit's, the picture's analysis
   media/gr_colorscope's, the processing gfx/gr_gradepass's. Every tool lies over the picture, which keeps all
   of the stage, so it is watched while it is edited. */

enum { TAB_PICTURE, TAB_CURVES, TAB_HUE, TAB_LEVELS, TAB_SCOPES, TABS };
static const wchar_t* const kTabs[TABS] = { L"Picture", L"Curves", L"Hue", L"Levels", L"Scopes" };
static const wchar_t* const kChans[4] = { L"Luma", L"Red", L"Green", L"Blue" };
static const wchar_t* const kHueModes[3] = { L"Hue vs Hue", L"Hue vs Sat", L"Hue vs Luma" };
static const wchar_t* const kScopes[GR_CSCOPES] = { L"Waveform", L"Parade", L"Vectorscope", L"Histogram" };

/* Hit kinds: from 0x40, so the Preview's own ids (small numbers) never meet them */
enum { K_TAB = 0x41, K_CHAN, K_HUEM, K_SCOPE, K_BTN, K_PLOT, K_SPLIT, K_LEVEL, K_SAT, K_PICK };
enum { BTN_BYPASS, BTN_SPLIT, BTN_RESET, BTN_WB };
enum { DRAG_NONE, DRAG_POINT, DRAG_SPLIT, DRAG_LEVEL, DRAG_SAT, DRAG_TAT };

#define TOOL_H   38.0f

static const uint32_t kChanRgb[4] = { 0xE9E9EF, 0xF0645A, 0x5AD27A, 0x5A9AF0 };

struct GrGradeUi {
    int tab, chan, huem, scope;
    bool told, told_hdr;                        /* gr_gradeui_signal */
    float told_peak;
    bool split;
    bool docked;                                /* in a panel of its own: the tools beside the picture, never over it */
    GrRectF dock, tabs_r;                       /* docked: the tools' area and the tabs' row */
    int rows;                                   /* the strip's rows as last laid: it wraps when narrow */
    bool wb_arm;                                /* the next click on the picture picks what should be neutral */
    float split_k;                              /* where the line is, 0..1 across the picture */
    GrGradePass* pass;
    float lut[GR_LUT_ROWS * GR_LUT_N];
    uint32_t lut_ver;
    GrGrade grade;                              /* as the tables were made from */
    bool have_grade, active, hue;
    GrPreviewSource src;
    ID3D11ShaderResourceView *raw, *graded;
    ID3D11ShaderResourceView* plain;           /* the picture with no grade as shown: raw for SDR, tone mapped for HDR */
    bool hdr;                                  /* the picture is HDR: graded on its PQ signal, scopes in nits */
    float peak;
    int w, h;
    uint64_t frame;
    /* Editing */
    int drag, pt, handle;
    float tat_y, tat_v;                         /* a drag on the picture: where it started, the point's value then */
    /* Where things went, last drawn */
    GrRectF stage, tool, extra, shown, plot, band_in, band_out, sat;
    float mx, my, scale;
    bool over;
    /* The small copy read back, and what is made of it */
    uint64_t probe_key;
    int wait;
    bool have_probe;
    int pw, ph;
    uint32_t *before, *after;                   /* copies: the pass' buffer moves on */
    size_t cap;
    GrColorStats stats;                         /* of before: behind the curves and levels */
    uint32_t* scope_px;
    int scope_w, scope_h;
    ID3D11ShaderResourceView* scope_srv;
    bool scope_dirty;
};

GrGradeUi* gr_gradeui_create(void) {
    GrGradeUi* g = (GrGradeUi*)calloc(1, sizeof *g);
    if (!g) return NULL;
    g->split_k = 0.5f;
    g->pt = -1;
    return g;
}

void gr_gradeui_lost(GrGradeUi* g) {
    if (!g) return;
    gr_gradepass_lost(g->pass);
    g->scope_srv = NULL;
    g->raw = g->graded = NULL;
}

void gr_gradeui_destroy(GrGradeUi* g) {
    if (!g) return;
    gr_gradepass_destroy(g->pass);
    free(g->before);
    free(g->after);
    free(g->scope_px);
    free(g);
}

bool gr_gradeui_owns(uint32_t id) { return gr_id_kind(id) >= K_TAB && gr_id_kind(id) <= K_PICK; }
bool gr_gradeui_fitted(const GrGradeUi* g) { return g->tab != TAB_PICTURE || g->split; }

static bool picked(const GrGradeUi* g, float x, float y, float* value);
static int cur_curve(const GrGradeUi* g) { return g->tab == TAB_HUE ? GR_CURVE_HUE_HUE + g->huem : g->chan; }
/* The source keeping this picture's grade: made the first time something is changed */
static GrObjId target(const GrGradeUi* g, bool make) { return gr_grade_source(gr_studio(), g->src.res, g->src.path, make); }

/* ---- The picture ------------------------------------------------------------------------------------------ */

ID3D11ShaderResourceView* gr_gradeui_picture(GrGradeUi* g, GrUi* ui, const GrPreviewSource* s, ID3D11ShaderResourceView* in,
                                             int w, int h, uint64_t frame, float scale) {
    if (memcmp(&g->src, s, sizeof *s)) { g->src = *s; g->pt = -1; g->have_probe = false; g->probe_key = 0; }
    float peak = 0.0f;
    bool hdr;
    if (g->told) { hdr = g->told_hdr; peak = g->told_peak; } else hdr = gr_preview_hdr(&peak);
    if (hdr != g->hdr || peak != g->peak) { g->hdr = hdr; g->peak = peak; g->have_grade = false; g->probe_key = 0; g->have_probe = false; }
    GrGrade gr;
    gr_grade_of(gr_studio(), target(g, false), &gr);
    if (!g->have_grade || memcmp(&gr, &g->grade, sizeof gr)) {
        g->grade = gr;
        g->have_grade = true;
        if (hdr) gr_grade_luts_pq(&gr, g->lut); else gr_grade_luts(&gr, g->lut);
        g->lut_ver++;
        g->active = !gr_grade_neutral(&gr);
        g->hue = gr_grade_hue_active(&gr);
    }
    if (!g->pass) g->pass = gr_gradepass_create();
    gr_gradepass_signal(g->pass, hdr, peak);
    int level = 0;
    if (scale > 0.0f && scale < 1.0f) level = (int)floorf(log2f(1.0f / scale) + 1e-4f);
    ID3D11ShaderResourceView* out = gr_gradepass_run(g->pass, ui->dev, in, w, h, level, frame, g->active ? g->lut : NULL, g->lut_ver, g->hue,
                                                     g->grade.lv.saturation);
    /* HDR can't be shown as it is: with no grade it is still tone mapped, and so is the split's original */
    g->plain = in;
    if (hdr && (!out || g->split)) {
        ID3D11ShaderResourceView* pl = gr_gradepass_plain(g->pass, ui->dev, in, w, h, level, frame);
        if (pl) g->plain = pl;
        if (!out) out = pl;
    }
    g->raw = in;
    g->graded = out ? out : in;
    g->w = w;
    g->h = h;
    g->frame = frame;
    return g->graded;
}

/* ---- The copy read back ------------------------------------------------------------------------------------ */

static void probe(GrGradeUi* g, GrUi* ui, GrPanel* p) {
    const uint64_t key = g->frame * 1000003u ^ ((uint64_t)g->lut_ver << 40) ^ (uint64_t)(uintptr_t)g->raw ^ (uint64_t)g->scope << 60;
    if (key != g->probe_key) { g->probe_key = key; g->wait = 4; }
    if (g->wait <= 0 || !g->raw) return;
    const uint32_t *b = NULL, *a = NULL;
    int pw = 0, ph = 0;
    if (gr_gradepass_probe(g->pass, ui->dev, g->raw, g->w, g->h, &b, &a, &pw, &ph)) {
        const size_t n = (size_t)pw * ph;
        if (n > g->cap) {
            uint32_t* nb = (uint32_t*)realloc(g->before, n * 4);
            if (nb) g->before = nb;
            uint32_t* na = (uint32_t*)realloc(g->after, n * 4);
            if (na) g->after = na;
            if (nb && na) g->cap = n;
        }
        if (n <= g->cap) {
            memcpy(g->before, b, n * 4);
            memcpy(g->after, a, n * 4);
            g->pw = pw;
            g->ph = ph;
            g->have_probe = true;
            gr_color_stats(g->before, (int)n, &g->stats);
            if (g->tab == TAB_SCOPES) {
                int sw, sh;
                gr_cscope_size((GrCScope)g->scope, &sw, &sh);
                if (sw * sh > g->scope_w * g->scope_h || !g->scope_px) { free(g->scope_px); g->scope_px = (uint32_t*)malloc((size_t)sw * sh * 4); g->scope_w = g->scope_h = 0; }
                if (g->scope_px) {
                    gr_cscope_render((GrCScope)g->scope, g->after, pw, ph, g->scope_px);
                    g->scope_w = sw;
                    g->scope_h = sh;
                    g->scope_dirty = true;
                }
            }
        }
        g->wait--;
    }
    if (g->wait > 0) gr_panel_damage(p, g->shown);          /* copies still on their way back: another frame */
}

/* ---- Tabs and layout --------------------------------------------------------------------------------------- */

static GrFont* label_font(GrUi* ui) { return gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale); }
static GrFont* small_font(GrUi* ui) { return gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.0f * ui->scale); }

float gr_gradeui_tabs_width(GrGradeUi* g, GrUi* ui) {
    (void)g;
    GrFont* f = label_font(ui);
    float w = 0.0f;
    for (int i = 0; i < TABS; ++i) w += roundf((f ? gr_font_width(f, kTabs[i], -1) : 40.0f) + gr_px(ui, 20.0f));
    return w;
}

void gr_gradeui_tabs(GrGradeUi* g, GrUi* ui, GrPanel* p, GrRectF r) {
    /* Docked there is no clean-picture tab: the Preview is the clean picture */
    static const wchar_t* const kTips[TABS] = {
        L"Picture\nThe source as it is, clean",
        L"Curves\nTone: the luma curve and each channel's. Click to add a point, drag it, double-click to remove; drag on the picture to bend the curve at that tone",
        L"Hue\nHue against hue, saturation or luma: turn, saturate or brighten one range of colours without touching the rest",
        L"Levels\nBlack and white points, gamma, output range, saturation, and a neutral picked on the picture for white balance",
        L"Scopes\nWaveform, RGB parade, vectorscope and histogram of the processed picture: measure, don't trust the eye" };
    const int first = g->docked ? 1 : 0;
    gr_tabs(ui, p, K_TAB, r, kTabs + first, TABS - first, g->tab - first);
    for (int i = first; i < TABS; ++i) gr_hit_tip_id(p, gr_id(K_TAB, (uint32_t)(i - first)), kTips[i]);
}

void gr_gradeui_signal(GrGradeUi* g, bool hdr, float peak_nits) { g->told = true; g->told_hdr = hdr; g->told_peak = peak_nits; }

void gr_gradeui_dock(GrGradeUi* g) {
    g->docked = true;
    if (g->tab == TAB_PICTURE) g->tab = TAB_CURVES;
}

GrRectF gr_gradeui_layout_docked(GrGradeUi* g, GrUi* ui, GrRectF b) {
    const float th = gr_px(ui, GR_TAB_H) + gr_px(ui, 6.0f), tool = gr_px(ui, TOOL_H), m = gr_px(ui, 8.0f);
    g->tabs_r = (GrRectF){ b.x + m, b.y + gr_px(ui, 4.0f), fminf(b.w - m * 2.0f, gr_gradeui_tabs_width(g, ui)), gr_px(ui, GR_TAB_H) };
    const float tool_h = tool * (float)GR_MAX(1, g->rows);
    g->tool = (GrRectF){ b.x, b.y + th, b.w, tool_h };
    const GrRectF rest = { b.x, b.y + th + tool_h, b.w, fmaxf(0.0f, b.h - th - tool_h) };
    g->stage = rest;
    /* The picture and the tool side by side when there is width, one above the other otherwise; the tool's
       share follows its shape (a square curve, a wide levels strip, a scope) */
    const bool hue = g->tab == TAB_HUE, lev = g->tab == TAB_LEVELS;
    const float aspect = g->tab == TAB_SCOPES ? (g->scope == GR_CSCOPE_VECTOR ? 1.0f : g->scope == GR_CSCOPE_PARADE ? 1.9f : 1.5f) : hue ? 2.0f : lev ? 2.4f : 1.0f;
    GrRectF pic;
    if (rest.w > rest.h * 1.25f) {
        const float tw = fminf(rest.w * 0.5f, fmaxf(rest.w * 0.36f, fminf(rest.h - m * 2.0f, gr_px(ui, 560.0f)) * aspect + m * 2.0f));
        g->dock = (GrRectF){ rest.x + rest.w - tw, rest.y, tw, rest.h };
        pic = (GrRectF){ rest.x, rest.y, rest.w - tw, rest.h };
    } else {
        const float thh = fminf(rest.h * 0.55f, fmaxf(rest.h * 0.36f, (rest.w - m * 2.0f) / aspect + m * 2.0f));
        g->dock = (GrRectF){ rest.x, rest.y + rest.h - thh, rest.w, thh };
        pic = (GrRectF){ rest.x, rest.y, rest.w, rest.h - thh };
    }
    return pic;
}

GrRectF gr_gradeui_tabs_rect(const GrGradeUi* g) { return g->tabs_r; }

GrRectF gr_gradeui_layout(GrGradeUi* g, GrUi* ui, GrRectF s) {
    g->tool = (GrRectF){ 0 };
    g->stage = s;
    if (g->tab == TAB_PICTURE && !g->split) return s;
    const float th = gr_px(ui, TOOL_H);
    if (s.h >= th * 3.0f) g->tool = (GrRectF){ s.x, s.y, s.w, th };      /* over the top of the stage */
    return s;
}

/* The part of the picture the tools can use: below the strip */
static GrRectF usable(const GrGradeUi* g) {
    const GrRectF s = g->shown;
    const float top = fmaxf(s.y, g->tool.y + g->tool.h);
    return (GrRectF){ s.x, top, s.w, fmaxf(0.0f, s.y + s.h - top) };
}

/* A card in a corner of the picture, of a given shape, as big as the stage allows without hiding most of it:
   the picture stays clean around it */
static GrRectF card(const GrGradeUi* g, GrUi* ui, float aspect, bool right) {
    if (g->docked) {
        /* In its own area beside the picture: as large as the area allows, kept to its shape, centred */
        const float m = gr_px(ui, 12.0f);
        const GrRectF d = g->dock;
        float w = d.w - m * 2.0f, h = w / aspect;
        if (h > d.h - m * 2.0f) { h = d.h - m * 2.0f; w = h * aspect; }
        if (w < 60.0f || h < 40.0f) return (GrRectF){ 0 };
        return (GrRectF){ roundf(d.x + (d.w - w) * 0.5f), roundf(d.y + (d.h - h) * 0.5f), roundf(w), roundf(h) };
    }
    /* Laid in all of the stage below the strip, bars included: on a small one it covers more of the picture
       rather than shrink past use */
    const GrRectF s = g->stage;
    const float top = fmaxf(s.y, g->tool.y + g->tool.h);
    const GrRectF u = { s.x, top, s.w, s.y + s.h - top };
    const float m = gr_px(ui, 12.0f);
    float w = fminf(fmaxf(fminf(g->shown.w, u.w) * 0.42f, gr_px(ui, 280.0f)), gr_px(ui, 520.0f));
    float h = w / aspect;
    const float hmax = u.h - m * 2.0f;
    if (h > hmax) { h = hmax; w = h * aspect; }
    w = fminf(w, u.w - m * 2.0f);
    h = fminf(h, w / aspect);
    if (w < 60.0f || h < 40.0f) return (GrRectF){ 0 };
    return (GrRectF){ roundf(right ? u.x + u.w - m - w : u.x + m), roundf(u.y + u.h - m - h), roundf(w), roundf(h) };
}

/* ---- Drawing ------------------------------------------------------------------------------------------------ */

static float seg_width(GrUi* ui, const wchar_t* const* labels, int n) {
    GrFont* f = label_font(ui);
    float w = 0.0f;
    for (int i = 0; i < n; ++i) w = fmaxf(w, f ? gr_font_width(f, labels[i], -1) : 50.0f);
    return roundf((w + gr_px(ui, 20.0f)) * (float)n);
}

static uint32_t hue_rgb(float h, float chroma, float luma) {
    float c[3];
    gr_hue_color(h, chroma, luma, c);
    uint32_t o = 0;
    for (int k = 0; k < 3; ++k) o |= (uint32_t)(GR_CLAMP(c[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
    return o;
}

static void readout(const GrGradeUi* g, wchar_t* t, int cap, float x, float y) {
    if (g->tab == TAB_CURVES && g->hdr) swprintf(t, cap, L"In %.4g nits  \x2192  Out %.4g nits", gr_pq_decode(x), gr_pq_decode(y));
    else if (g->tab == TAB_CURVES) swprintf(t, cap, L"In %d  \x2192  Out %d", (int)lrintf(x * 255.0f), (int)lrintf(y * 255.0f));
    else if (g->huem == 0) swprintf(t, cap, L"Hue %.0f\x00B0  \x00B7  turn %+.0f\x00B0", x * 360.0f, (y - 0.5f) * 360.0f);
    else if (g->huem == 1) swprintf(t, cap, L"Hue %.0f\x00B0  \x00B7  saturation \x00D7%.2f", x * 360.0f, y * 2.0f);
    else swprintf(t, cap, L"Hue %.0f\x00B0  \x00B7  luma %+.3f", x * 360.0f, y - 0.5f);
}

static void draw_hist(GrCanvas* c, GrRectF r, const float* h, uint32_t rgb, uint32_t alpha) {
    float top = 1.0f;
    for (int i = 1; i < GR_CSCOPE_BINS - 1; ++i) top = fmaxf(top, h[i]);   /* the two ends clip often: they don't set the scale */
    const float bw = r.w / GR_CSCOPE_BINS;
    for (int i = 0; i < GR_CSCOPE_BINS; ++i) {
        const float k = fminf(1.0f, sqrtf(h[i] / top));
        if (k <= 0.0f) continue;
        const float x0 = roundf(r.x + bw * i), x1 = roundf(r.x + bw * (i + 1)), hh = roundf(r.h * k);
        gr_canvas_rect(c, (GrRectF){ x0, r.y + r.h - hh, fmaxf(1.0f, x1 - x0), hh }, GR_RGBA(rgb, alpha), 0.0f);
    }
}

static void draw_curve(GrCanvas* c, GrRectF r, const GrCurve* k, bool periodic, uint32_t rgb, float width, uint32_t alpha, bool outline) {
    /* The dark edge all along first, then the line over it: segment by segment, each edge would cover the line
       before it */
    enum { MAXN = 600 };
    float xs[MAXN + 1], ys[MAXN + 1];
    const int n = GR_CLAMP((int)(r.w / 3.0f), 32, MAXN);
    for (int i = 0; i <= n; ++i) {
        const float x = (float)i / n, y = gr_curve_eval(k, periodic, x);
        xs[i] = r.x + x * r.w;
        ys[i] = r.y + (1.0f - GR_CLAMP(y, 0.0f, 1.0f)) * r.h;
    }
    if (outline) for (int i = 1; i <= n; ++i) gr_canvas_line(c, xs[i - 1], ys[i - 1], xs[i], ys[i], width + 2.5f, GR_RGBA(0x000000, 0xB0));
    for (int i = 1; i <= n; ++i) gr_canvas_line(c, xs[i - 1], ys[i - 1], xs[i], ys[i], width, GR_RGBA(rgb, alpha));
}

static void draw_toolbar(GrGradeUi* g, GrUi* ui, GrPanel* p) {
    GrCanvas* c = ui->canvas;
    const GrRectF t = g->tool;
    if (t.w <= 0.0f) return;
    gr_canvas_rect(c, t, GR_RGBA(0x0B0B0E, 0xB8), 0.0f);
    const float pad = gr_px(ui, 10.0f), bh = gr_px(ui, 24.0f), row = gr_px(ui, TOOL_H);
    float by = roundf(t.y + (row - bh) * 0.5f);
    float x = t.x + pad;
    int rows = 1;
    /* Each control goes after the last, or starts a new row when it doesn't fit: nothing overlaps when narrow */
#define FLOW(cw_) do { if (x > t.x + pad && x + (cw_) > t.x + t.w - pad) { x = t.x + pad; by += row; rows++; } } while (0)
    if (g->tab == TAB_CURVES || g->tab == TAB_HUE || g->tab == TAB_SCOPES) {
        const wchar_t* const* labels = g->tab == TAB_CURVES ? kChans : g->tab == TAB_HUE ? kHueModes : kScopes;
        const int n = g->tab == TAB_CURVES ? 4 : g->tab == TAB_HUE ? 3 : GR_CSCOPES;
        const int sel = g->tab == TAB_CURVES ? g->chan : g->tab == TAB_HUE ? g->huem : g->scope;
        const float w = fminf(seg_width(ui, labels, n), t.w - pad * 2.0f);
        FLOW(w);
        gr_segmented(ui, p, g->tab == TAB_CURVES ? K_CHAN : g->tab == TAB_HUE ? K_HUEM : K_SCOPE, (GrRectF){ x, by, w, bh }, labels, n, sel, true);
        x += w + gr_px(ui, 10.0f);
    } else if (g->tab == TAB_LEVELS) {
        /* Saturation, all of it: a slider, a notch and double-click at 100% */
        GrFont* f = small_font(ui);
        wchar_t s[32];
        swprintf(s, 32, L"Saturation %.0f%%", g->grade.lv.saturation * 100.0f);
        FLOW((f ? gr_font_width(f, s, -1) : 0.0f) + gr_px(ui, 160.0f));
        if (f) x += gr_text(c, f, x, roundf(by + bh * 0.5f + gr_font_cap(f) * 0.5f), s, GR_C_TEXT_DIM, 0.0f) + gr_px(ui, 10.0f);
        const float sw = gr_px(ui, 150.0f), th = gr_px(ui, 4.0f);
        g->sat = (GrRectF){ x, by, sw, bh };
        gr_hit_add(p, gr_id(K_SAT, 0), g->sat, GR_CURSOR_SIZEWE);
        const float cy = roundf(by + bh * 0.5f), k = GR_CLAMP(g->grade.lv.saturation / 2.0f, 0.0f, 1.0f);
        gr_canvas_rect(c, (GrRectF){ x, cy - th * 0.5f, sw, th }, GR_C_TRACK, th * 0.5f);
        gr_canvas_rect(c, (GrRectF){ x + sw * 0.5f - 0.5f, cy - th, 1.0f, th * 2.0f }, GR_C_TEXT_FAINT, 0.0f);
        gr_canvas_rect(c, (GrRectF){ x, cy - th * 0.5f, roundf(sw * k), th }, GR_C_ACCENT, th * 0.5f);
        const float kw = gr_px(ui, 10.0f);
        gr_canvas_rect(c, (GrRectF){ roundf(x + sw * k - kw * 0.5f), cy - kw * 0.5f, kw, kw }, GR_C_TEXT, kw * 0.5f);
        x += sw + gr_px(ui, 14.0f);
        const float ww = gr_button_width(ui, L"Pick neutral", GR_ICON_COUNT);
        FLOW(ww);
        gr_button(ui, p, gr_id(K_BTN, BTN_WB), (GrRectF){ x, by, ww, bh }, L"Pick neutral", GR_ICON_COUNT, g->wb_arm, true);
        gr_hit_tip(p, L"Pick neutral\nThen click something on the picture that should be grey or white: the balance is set from it. Double-click: no balance");
        x += ww + gr_px(ui, 10.0f);
    }
    if (g->tab != TAB_SCOPES) {
        const float wb = gr_button_width(ui, L"Bypass", GR_ICON_COUNT), ws = gr_button_width(ui, L"Split", GR_ICON_COUNT), wr = gr_button_width(ui, L"Reset", GR_ICON_COUNT);
        FLOW(wb);
        gr_button(ui, p, gr_id(K_BTN, BTN_BYPASS), (GrRectF){ x, by, wb, bh }, L"Bypass", GR_ICON_COUNT, !g->grade.lv.on, true);
        gr_hit_tip(p, L"Bypass\nThe source without its processing, everywhere it is used, until turned back on");
        x += wb + gr_px(ui, 6.0f);
        FLOW(ws);
        gr_button(ui, p, gr_id(K_BTN, BTN_SPLIT), (GrRectF){ x, by, ws, bh }, L"Split", GR_ICON_COUNT, g->split, true);
        gr_hit_tip(p, L"Split\nBefore on the left of a line, after on its right; drag the line");
        x += ws + gr_px(ui, 6.0f);
        if (g->tab != TAB_PICTURE) {
            FLOW(wr);
            gr_button(ui, p, gr_id(K_BTN, BTN_RESET), (GrRectF){ x, by, wr, bh }, L"Reset", GR_ICON_COUNT, false, true);
            gr_hit_tip(p, L"Reset\nThis tab's adjustment back to neutral");
            x += wr + gr_px(ui, 6.0f);
        }
    }
    /* The readout, at the right: the point held, or under the pointer */
#undef FLOW
    if (rows != g->rows) { g->rows = rows; if (g->docked) gr_panel_damage_all(p); }
    GrFont* f = small_font(ui);
    if (!f) return;
    wchar_t s[112] = L"";
    const GrRectF pl = g->plot;
    if ((g->tab == TAB_CURVES || g->tab == TAB_HUE) && pl.w > 0.0f) {
        const int id = cur_curve(g);
        const GrCurve* k = &g->grade.curve[id];
        if ((g->drag == DRAG_POINT || g->drag == DRAG_TAT) && g->pt >= 0 && g->pt < k->n) readout(g, s, 112, k->x[g->pt], k->y[g->pt]);
        else if (g->over && gr_rectf_has(pl, g->mx, g->my)) {
            const float px = GR_CLAMP((g->mx - pl.x) / pl.w, 0.0f, 1.0f);
            readout(g, s, 112, px, gr_curve_eval(k, gr_curve_periodic(id), px));
        } else swprintf(s, 112, L"Click the curve: a point  \x00B7  Double-click: remove  \x00B7  Drag on the picture: bend it there");
    } else if (g->tab == TAB_SCOPES && g->hdr) {
        swprintf(s, 112, L"HDR \x00B7 PQ signal \x00B7 mastered to %.0f nits (violet line)", g->peak);
    } else if (g->tab == TAB_LEVELS) {
        const GrLevels* l = &g->grade.lv;
        const int n = swprintf(s, 112, L"Input %d \x00B7 %.2f \x00B7 %d    Output %d \x00B7 %d", (int)lrintf(l->in_black * 255.0f), l->gamma,
                               (int)lrintf(l->in_white * 255.0f), (int)lrintf(l->out_black * 255.0f), (int)lrintf(l->out_white * 255.0f));
        if (g->wb_arm) swprintf(s, 112, L"Click something that should be grey or white  \x00B7  Esc: cancel");
        else if (n > 0 && (l->wb_r != 1.0f || l->wb_g != 1.0f || l->wb_b != 1.0f)) {
            float temp, tint;
            const float gains[3] = { l->wb_r, l->wb_g, l->wb_b };
            gr_balance_describe(gains, &temp, &tint);
            swprintf(s + n, 112 - n, L"    Balance %.2f stop %ls, %.2f %ls", fabsf(temp), temp >= 0.0f ? L"cooler" : L"warmer", fabsf(tint),
                     tint >= 0.0f ? L"magenta" : L"green");
        }
    }
    const float tw = gr_font_width(f, s, -1);
    if (s[0] && t.x + t.w - pad - tw > x) gr_text(c, f, t.x + t.w - pad - tw, roundf(by + bh * 0.5f + gr_font_cap(f) * 0.5f), s, GR_C_TEXT_DIM, 0.0f);
}

static void draw_plot(GrGradeUi* g, GrUi* ui, GrPanel* p) {
    GrCanvas* c = ui->canvas;
    const int id = cur_curve(g);
    const bool hue = gr_curve_periodic(id);
    /* Tone curves square, so the diagonal is unity at a glance; hue curves wide, the wheel laid out along them */
    const GrRectF cd = card(g, ui, hue ? 2.0f : 1.0f, false);
    const float in = gr_px(ui, 10.0f);
    const GrRectF r = { cd.x + in, cd.y + in, cd.w - in * 2.0f, cd.h - in * 2.0f };
    g->plot = r;
    g->extra = cd;
    /* The picture around the card: drag on it to bend the curve at that pixel's value */
    gr_hit_add(p, gr_id(K_PICK, 0), usable(g), GR_CURSOR_SIZENS);
    if (r.w < 40.0f || r.h < 40.0f) return;
    gr_canvas_rect(c, cd, GR_RGBA(0x0B0B0E, 0xB0), gr_px(ui, 6.0f));
    gr_hit_add(p, gr_id(K_PLOT, 0), cd, GR_CURSOR_CROSS);
    if (g->have_probe) {
        const GrColorStats* st = &g->stats;
        if (hue) draw_hist(c, r, st->hue, 0xFFFFFF, 0x30);
        else draw_hist(c, r, g->chan == 0 ? st->luma : g->chan == 1 ? st->r : g->chan == 2 ? st->g : st->b, kChanRgb[g->chan], 0x38);
    }
    const GrColor grid = GR_RGBA(0xFFFFFF, 0x1C);
    for (int i = 1; i < 4; ++i) {
        gr_canvas_rect(c, (GrRectF){ roundf(r.x + r.w * i / 4.0f), r.y, 1.0f, r.h }, grid, 0.0f);
        gr_canvas_rect(c, (GrRectF){ r.x, roundf(r.y + r.h * i / 4.0f), r.w, 1.0f }, grid, 0.0f);
    }
    gr_canvas_frame(c, r, 0, 0.0f, 1.0f, GR_RGBA(0xFFFFFF, 0x28));
    if (hue) {
        /* The wheel along the bottom, and the neutral line */
        const float bh = gr_px(ui, 6.0f);
        const int n = 120;
        for (int i = 0; i < n; ++i) {
            const float x0 = roundf(r.x + r.w * i / n), x1 = roundf(r.x + r.w * (i + 1) / n);
            gr_canvas_rect(c, (GrRectF){ x0, r.y + r.h - bh, x1 - x0, bh }, GR_RGB(hue_rgb((i + 0.5f) / n, 0.16f, 0.55f)), 0.0f);
        }
        gr_canvas_line(c, r.x, roundf(r.y + r.h * 0.5f), r.x + r.w, roundf(r.y + r.h * 0.5f), 1.0f, GR_RGBA(0xFFFFFF, 0x50));
    } else {
        gr_canvas_line(c, r.x, r.y + r.h, r.x + r.w, r.y, 1.0f, GR_RGBA(0xFFFFFF, 0x40));
        /* The other tone curves in use, faint, so all of the grade is in sight */
        for (int k = 0; k < 4; ++k)
            if (k != g->chan && g->grade.curve[k].n) draw_curve(c, r, &g->grade.curve[k], false, kChanRgb[k], 1.0f, 0x80, true);
    }
    const GrCurve* k = &g->grade.curve[id];
    const uint32_t col = hue ? 0xE9E9EF : kChanRgb[g->chan];
    draw_curve(c, r, k, hue, col, fmaxf(1.5f, gr_px(ui, 1.6f)), 0xFF, true);
    for (int i = 0; i < k->n; ++i) {
        const float sx = roundf(r.x + k->x[i] * r.w), sy = roundf(r.y + (1.0f - k->y[i]) * r.h);
        /* Its own colour always, so it can be told which one it is; the one selected is larger, with a white ring */
        const bool sel = i == g->pt;
        const float ps = gr_px(ui, sel ? 15.0f : 10.0f);
        const GrColor fill = hue ? GR_RGB(hue_rgb(k->x[i], 0.16f, 0.6f)) : GR_RGB(col);
        if (sel) gr_canvas_frame(c, (GrRectF){ sx - ps * 0.5f - 1.0f, sy - ps * 0.5f - 1.0f, ps + 2.0f, ps + 2.0f }, 0, ps * 0.5f + 1.0f, 1.0f, GR_RGBA(0x000000, 0xC0));
        gr_canvas_frame(c, (GrRectF){ sx - ps * 0.5f, sy - ps * 0.5f, ps, ps }, fill, ps * 0.5f, fmaxf(1.0f, gr_px(ui, sel ? 2.0f : 1.5f)), sel ? GR_RGB(0xFFFFFF) : GR_RGBA(0x000000, 0xC0));
    }
    /* Over the picture: where the pixel under the pointer sits on the curve, so a drag there is foreseen */
    float pv;
    if (g->over && (g->drag == DRAG_NONE || g->drag == DRAG_TAT) && !gr_rectf_has(cd, g->mx, g->my) && gr_rectf_has(g->shown, g->mx, g->my) &&
        picked(g, g->mx, g->my, &pv)) {
        const float sx = roundf(r.x + pv * r.w), sy = roundf(r.y + (1.0f - GR_CLAMP(gr_curve_eval(k, hue, pv), 0.0f, 1.0f)) * r.h);
        gr_canvas_rect(c, (GrRectF){ sx, r.y, 1.0f, r.h }, GR_RGBA(0xFFFFFF, 0x50), 0.0f);
        gr_canvas_frame(c, (GrRectF){ sx - 4.0f, sy - 4.0f, 8.0f, 8.0f }, GR_RGBA(0x8A69F8, 0xFF), 4.0f, 1.0f, GR_RGBA(0x000000, 0xC0));
    }
    /* The pointer's place on the curve */
    if (g->over && g->drag == DRAG_NONE && gr_rectf_has(r, g->mx, g->my)) {
        const float y = gr_curve_eval(k, hue, (g->mx - r.x) / r.w);
        const float sy = roundf(r.y + (1.0f - GR_CLAMP(y, 0.0f, 1.0f)) * r.h);
        gr_canvas_rect(c, (GrRectF){ roundf(g->mx), r.y, 1.0f, r.h }, GR_RGBA(0xFFFFFF, 0x28), 0.0f);
        gr_canvas_frame(c, (GrRectF){ roundf(g->mx) - 3.0f, sy - 3.0f, 6.0f, 6.0f }, 0, 3.0f, 1.0f, GR_RGBA(0xFFFFFF, 0xA0));
    }
}

static void handle(GrCanvas* c, GrUi* ui, GrPanel* p, uint32_t id, float x, float y, GrColor fill) {
    const float w = gr_px(ui, 10.0f), h = gr_px(ui, 12.0f);
    const GrRectF r = { roundf(x - w * 0.5f), y, w, h };
    gr_hit_add(p, id, (GrRectF){ r.x - 4.0f, r.y - 4.0f, r.w + 8.0f, r.h + 8.0f }, GR_CURSOR_SIZEWE);
    gr_canvas_frame(c, r, fill, gr_px(ui, 2.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_RGBA(0x000000, 0xC0));
    gr_canvas_rect(c, (GrRectF){ roundf(x) - 0.5f, y - gr_px(ui, 4.0f), 1.0f, gr_px(ui, 4.0f) }, fill, 0.0f);
}

static void draw_levels(GrGradeUi* g, GrUi* ui, GrPanel* p) {
    GrCanvas* c = ui->canvas;
    if (g->wb_arm) gr_hit_add(p, gr_id(K_PICK, 1), g->shown, GR_CURSOR_CROSS);
    /* A card in the corner like the curves', wide for the histogram: the picture stays clean around it */
    g->extra = card(g, ui, 2.4f, false);
    const GrRectF e = g->extra;
    if (e.w <= 0.0f || e.h < gr_px(ui, 100.0f)) { g->band_in = g->band_out = (GrRectF){ 0 }; return; }
    gr_canvas_rect(c, e, GR_RGBA(0x0B0B0E, 0xD8), gr_px(ui, 6.0f));
    GrFont* f = small_font(ui);
    const float lw = gr_px(ui, 64.0f), pad = gr_px(ui, 14.0f);
    const float bx = e.x + lw, bw = fmaxf(10.0f, e.w - lw - pad * 2.0f);
    const float ih = fmaxf(gr_px(ui, 16.0f), e.h - gr_px(ui, 86.0f));
    g->band_in = (GrRectF){ bx, e.y + gr_px(ui, 12.0f), bw, ih };
    g->band_out = (GrRectF){ bx, g->band_in.y + ih + gr_px(ui, 30.0f), bw, gr_px(ui, 10.0f) };
    const GrRectF bi = g->band_in, bo = g->band_out;
    if (f) {
        gr_text(c, f, e.x + pad, roundf(bi.y + bi.h * 0.5f + gr_font_cap(f) * 0.5f), L"Input", GR_C_TEXT_DIM, 0.0f);
        gr_text(c, f, e.x + pad, roundf(bo.y + bo.h * 0.5f + gr_font_cap(f) * 0.5f), L"Output", GR_C_TEXT_DIM, 0.0f);
    }
    gr_hit_add(p, gr_id(K_LEVEL, 99), e, GR_CURSOR_ARROW);                 /* the band itself: nothing under it is clicked */
    gr_canvas_rect(c, bi, GR_RGBA(0x000000, 0x50), 0.0f);
    if (g->have_probe) {
        draw_hist(c, bi, g->stats.r, kChanRgb[1], 0x30);
        draw_hist(c, bi, g->stats.g, kChanRgb[2], 0x30);
        draw_hist(c, bi, g->stats.b, kChanRgb[3], 0x30);
        draw_hist(c, bi, g->stats.luma, 0xFFFFFF, 0x50);
    }
    const GrLevels* l = &g->grade.lv;
    /* What is cut: shaded outside the input range */
    gr_canvas_rect(c, (GrRectF){ bi.x, bi.y, roundf(bi.w * l->in_black), bi.h }, GR_RGBA(0x000000, 0x90), 0.0f);
    const float wx = roundf(bi.x + bi.w * l->in_white);
    gr_canvas_rect(c, (GrRectF){ wx, bi.y, bi.x + bi.w - wx, bi.h }, GR_RGBA(0x000000, 0x90), 0.0f);
    gr_canvas_frame(c, bi, 0, 0.0f, 1.0f, GR_C_LINE);
    const float gx = l->in_black + (l->in_white - l->in_black) * gr_level_gamma_pos(l->gamma);
    const float hy = bi.y + bi.h + gr_px(ui, 4.0f);
    handle(c, ui, p, gr_id(K_LEVEL, GR_LEVEL_IN_BLACK), bi.x + bi.w * l->in_black, hy, GR_RGB(0x101010));
    handle(c, ui, p, gr_id(K_LEVEL, GR_LEVEL_GAMMA), bi.x + bi.w * gx, hy, GR_RGB(0x808080));
    handle(c, ui, p, gr_id(K_LEVEL, GR_LEVEL_IN_WHITE), bi.x + bi.w * l->in_white, hy, GR_RGB(0xF4F4F4));
    const int n = 64;
    for (int i = 0; i < n; ++i) {
        const uint32_t v = (uint32_t)(255.0f * (i + 0.5f) / n);
        const float x0 = roundf(bo.x + bo.w * i / n), x1 = roundf(bo.x + bo.w * (i + 1) / n);
        gr_canvas_rect(c, (GrRectF){ x0, bo.y, x1 - x0, bo.h }, GR_RGB(v * 0x010101u), 0.0f);
    }
    gr_canvas_frame(c, bo, 0, 0.0f, 1.0f, GR_C_LINE);
    handle(c, ui, p, gr_id(K_LEVEL, GR_LEVEL_OUT_BLACK), bo.x + bo.w * l->out_black, bo.y + bo.h + gr_px(ui, 4.0f), GR_RGB(0x101010));
    handle(c, ui, p, gr_id(K_LEVEL, GR_LEVEL_OUT_WHITE), bo.x + bo.w * l->out_white, bo.y + bo.h + gr_px(ui, 4.0f), GR_RGB(0xF4F4F4));
}

static void draw_scope(GrGradeUi* g, GrUi* ui) {
    GrCanvas* c = ui->canvas;
    const GrRectF e = card(g, ui, g->scope == GR_CSCOPE_VECTOR ? 1.0f : g->scope == GR_CSCOPE_PARADE ? 1.9f : 1.5f, true);
    g->extra = e;
    if (e.w <= 0.0f || e.h <= 0.0f) return;
    GrFont* f = small_font(ui);
    if (!g->have_probe || !g->scope_px || !g->scope_w) { if (f) gr_text(c, f, e.x + gr_px(ui, 14.0f), e.y + gr_px(ui, 24.0f), L"Reading the picture\x2026", GR_C_TEXT_DIM, 0.0f); return; }
    if (g->scope_dirty || !g->scope_srv) {
        g->scope_srv = gr_gradepass_image(g->pass, ui->dev, 0, g->scope_px, g->scope_w, g->scope_h);
        g->scope_dirty = false;
    }
    if (!g->scope_srv) return;
    /* A card dark enough for faint traces to read whatever the picture is; the picture stays clean around it */
    gr_canvas_rect(c, e, GR_RGBA(0x08080A, 0xE6), gr_px(ui, 6.0f));
    const float pad = gr_px(ui, 10.0f), lab = g->scope == GR_CSCOPE_VECTOR || g->scope == GR_CSCOPE_HISTOGRAM ? 0.0f : gr_px(ui, 22.0f);
    GrRectF r = { e.x + pad + lab, e.y + pad, e.w - pad * 2.0f - lab, e.h - pad * 2.0f };
    if (g->scope == GR_CSCOPE_VECTOR) {
        const float s = fminf(r.w, r.h);
        r = (GrRectF){ roundf(r.x + (r.w - s) * 0.5f), roundf(r.y + (r.h - s) * 0.5f), s, s };
    }
    if (r.w < 20.0f || r.h < 20.0f) return;
    gr_canvas_image(c, r, g->scope_srv, (GrRectF){ 0, 0, 1, 1 }, 1.0f);
    const GrColor grat = GR_RGBA(0xE5B454, 0x60);
    wchar_t t[16];
    if (g->scope == GR_CSCOPE_VECTOR) {
        /* The graticule: rings, the six colours at 75%, the skin tone line */
        const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, k = r.w * gr_cscope_vector_k;
        for (int ring = 1; ring <= 2; ++ring) {
            const float rad = k * 0.25f * ring;
            float px = cx + rad, py = cy;
            for (int i = 1; i <= 72; ++i) {
                const float a = 6.2831853f * i / 72.0f, x = cx + cosf(a) * rad, y = cy - sinf(a) * rad;
                gr_canvas_line(c, px, py, x, y, 1.0f, grat);
                px = x; py = y;
            }
        }
        gr_canvas_line(c, cx - r.w * 0.5f, cy, cx + r.w * 0.5f, cy, 1.0f, GR_RGBA(0xE5B454, 0x30));
        gr_canvas_line(c, cx, cy - r.h * 0.5f, cx, cy + r.h * 0.5f, 1.0f, GR_RGBA(0xE5B454, 0x30));
        static const float kPrim[6][3] = { { 1, 0, 0 }, { 1, 0, 1 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 0 }, { 1, 1, 0 } };
        static const wchar_t* const kNames[6] = { L"R", L"Mg", L"B", L"Cy", L"G", L"Yl" };
        for (int i = 0; i < 6; ++i) {
            const float rr = kPrim[i][0] * 0.75f, gg = kPrim[i][1] * 0.75f, bb = kPrim[i][2] * 0.75f;
            const float y = 0.2126f * rr + 0.7152f * gg + 0.0722f * bb, cb = (bb - y) / 1.8556f, cr = (rr - y) / 1.5748f;
            const float x = cx + cb * k, yy = cy - cr * k, bs = gr_px(ui, 8.0f);
            gr_canvas_frame(c, (GrRectF){ roundf(x - bs * 0.5f), roundf(yy - bs * 0.5f), bs, bs }, 0, 0.0f, 1.0f, GR_RGBA(0xE5B454, 0xC0));
            if (f) gr_text(c, f, roundf(x + bs * 0.7f), roundf(yy - bs * 0.5f), kNames[i], GR_RGBA(0xE5B454, 0xD0), 0.0f);
        }
        const float a = 123.0f * 3.14159265f / 180.0f;                   /* where faces fall, whatever their colour */
        gr_canvas_line(c, cx, cy, cx + cosf(a) * k * 0.55f, cy - sinf(a) * k * 0.55f, 1.0f, GR_RGBA(0xE5B454, 0x90));
        return;
    }
    if (g->hdr && g->scope != GR_CSCOPE_HISTOGRAM) {
        /* HDR: the PQ signal, marked in nits where they fall; reference white (203) stronger */
        static const float kNits[] = { 1.0f, 10.0f, 100.0f, 203.0f, 1000.0f, 4000.0f, 10000.0f };
        static const wchar_t* const kLab[] = { L"1", L"10", L"100", L"203", L"1k", L"4k", L"10k" };
        for (int i = 0; i < 7; ++i) {
            const float y = roundf(r.y + r.h * (1.0f - gr_pq_encode(kNits[i])));
            gr_canvas_rect(c, (GrRectF){ r.x, y, r.w, 1.0f }, kNits[i] == 203.0f ? GR_RGBA(0xE5B454, 0xA0) : grat, 0.0f);
            if (f) gr_text(c, f, r.x - gr_px(ui, 6.0f) - gr_font_width(f, kLab[i], -1), roundf(y + gr_font_cap(f) * 0.5f), kLab[i], GR_RGBA(0xE5B454, 0xC0), 0.0f);
        }
        if (g->peak > 0.0f) {
            const float y = roundf(r.y + r.h * (1.0f - gr_pq_encode(g->peak)));
            gr_canvas_rect(c, (GrRectF){ r.x, y, r.w, 1.0f }, GR_RGBA(0x8A69F8, 0xB0), 0.0f);
        }
        if (g->scope == GR_CSCOPE_PARADE)
            for (int i = 1; i < 3; ++i) gr_canvas_rect(c, (GrRectF){ roundf(r.x + r.w * i / 3.0f), r.y, 1.0f, r.h }, grat, 0.0f);
        return;
    }
    for (int i = 0; i <= 4; ++i) {
        const float y = roundf(r.y + r.h * (1.0f - i / 4.0f));
        gr_canvas_rect(c, (GrRectF){ r.x, y, r.w, 1.0f }, grat, 0.0f);
        if (f && g->scope != GR_CSCOPE_HISTOGRAM) {
            swprintf(t, 16, L"%d", i * 25);
            gr_text(c, f, r.x - gr_px(ui, 6.0f) - gr_font_width(f, t, -1), roundf(y + gr_font_cap(f) * 0.5f), t, GR_RGBA(0xE5B454, 0xC0), 0.0f);
        }
    }
    if (g->scope == GR_CSCOPE_PARADE)
        for (int i = 1; i < 3; ++i) gr_canvas_rect(c, (GrRectF){ roundf(r.x + r.w * i / 3.0f), r.y, 1.0f, r.h }, grat, 0.0f);
}

/* The original on the left of the line, the grade on its right: under the tools */
static void draw_split_picture(GrGradeUi* g, GrUi* ui) {
    const GrRectF s = g->shown;
    if (!g->split || s.w <= 0.0f || !g->raw) return;
    const float x = roundf(s.x + s.w * GR_CLAMP(g->split_k, 0.0f, 1.0f));
    if (x > s.x) gr_canvas_image(ui->canvas, (GrRectF){ s.x, s.y, x - s.x, s.h }, g->plain ? g->plain : g->raw, (GrRectF){ 0, 0, (x - s.x) / s.w, 1 }, 1.0f);
}

/* The line itself, over the tools, so it can be taken anywhere */
static void draw_split(GrGradeUi* g, GrUi* ui, GrPanel* p) {
    GrCanvas* c = ui->canvas;
    const GrRectF s = g->shown, u = usable(g);
    if (!g->split || s.w <= 0.0f || !g->raw) return;
    const float x = roundf(s.x + s.w * GR_CLAMP(g->split_k, 0.0f, 1.0f));
    gr_canvas_rect(c, (GrRectF){ x - 1.0f, s.y, 2.0f, s.h }, GR_RGBA(0xFFFFFF, 0xD0), 0.0f);
    const float hw = gr_px(ui, 14.0f);
    gr_hit_add(p, gr_id(K_SPLIT, 0), (GrRectF){ x - hw * 0.5f, u.y, hw, u.h }, GR_CURSOR_SIZEWE);
    const float kn = gr_px(ui, 18.0f);
    gr_canvas_frame(c, (GrRectF){ x - kn * 0.5f, roundf(u.y + u.h * 0.5f - kn * 0.5f), kn, kn }, GR_RGBA(0x16161B, 0xE0), kn * 0.5f, 1.0f, GR_RGBA(0xFFFFFF, 0xD0));
    GrFont* f = small_font(ui);
    if (!f) return;
    const float m = gr_px(ui, 8.0f), bh = gr_px(ui, 20.0f);
    const float wb = gr_font_width(f, L"Before", -1) + gr_px(ui, 12.0f), wa = gr_font_width(f, L"After", -1) + gr_px(ui, 12.0f);
    /* Named at the top, beside the line */
    const float ty = u.y + m, base = roundf(ty + bh * 0.5f + gr_font_cap(f) * 0.5f);
    if (x - s.x > wb + m * 2.0f) {
        gr_canvas_rect(c, (GrRectF){ x - m - wb, ty, wb, bh }, GR_RGBA(0x0B0B0E, 0xD0), gr_px(ui, 4.0f));
        gr_text(c, f, x - m - wb + gr_px(ui, 6.0f), base, L"Before", GR_C_TEXT, 0.0f);
    }
    if (s.x + s.w - x > wa + m * 2.0f) {
        gr_canvas_rect(c, (GrRectF){ x + m, ty, wa, bh }, GR_RGBA(0x0B0B0E, 0xD0), gr_px(ui, 4.0f));
        gr_text(c, f, x + m + gr_px(ui, 6.0f), base, L"After", GR_C_TEXT, 0.0f);
    }
}

void gr_gradeui_draw(GrGradeUi* g, GrUi* ui, GrPanel* p, GrRectF shown) {
    g->shown = shown;
    g->scale = ui->scale;
    g->plot = g->extra = (GrRectF){ 0 };
    if (g->tab != TAB_PICTURE) probe(g, ui, p);
    draw_split_picture(g, ui);
    if (g->tab == TAB_CURVES || g->tab == TAB_HUE) draw_plot(g, ui, p);
    else if (g->tab == TAB_LEVELS) draw_levels(g, ui, p);
    else if (g->tab == TAB_SCOPES) draw_scope(g, ui);
    draw_split(g, ui, p);
    draw_toolbar(g, ui, p);
}

/* ---- Input: turned into edits of scene/gr_gradeedit ----------------------------------------------------------- */

static void plot_xy(const GrGradeUi* g, float x, float y, float* px, float* py) {
    const GrRectF r = g->plot;
    *px = GR_CLAMP((x - r.x) / r.w, 0.0f, 1.0f);
    *py = GR_CLAMP(1.0f - (y - r.y) / r.h, 0.0f, 1.0f);
}

/* The colour under a point of the picture shown, from the copy read back, as the edited curve takes it */
static bool picked(const GrGradeUi* g, float x, float y, float* value) {
    if (!g->have_probe || g->shown.w <= 0.0f) return false;
    const int ix = GR_CLAMP((int)((x - g->shown.x) / g->shown.w * g->pw), 0, g->pw - 1), iy = GR_CLAMP((int)((y - g->shown.y) / g->shown.h * g->ph), 0, g->ph - 1);
    float c[3];
    gr_color_px(g->before[(size_t)iy * g->pw + ix], c);
    if (g->tab == TAB_HUE) { *value = gr_hue_of(c[0], c[1], c[2], NULL, NULL); return true; }
    const float v[4] = { 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], c[0], c[1], c[2] };
    *value = v[g->chan];
    return true;
}

/* The light of the picture as it came, averaged over 5 x 5 pixels of the copy read back (each already the
   mean of many of the picture's) around a point of the picture shown */
static bool avg_under(const GrGradeUi* g, float x, float y, float rgb[3]) {
    if (!g->have_probe || g->shown.w <= 0.0f || !gr_rectf_has(g->shown, x, y)) return false;
    const int cx = (int)((x - g->shown.x) / g->shown.w * g->pw), cy = (int)((y - g->shown.y) / g->shown.h * g->ph);
    float acc[3] = { 0 };
    int n = 0;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            const int px = cx + dx, py = cy + dy;
            if (px < 0 || py < 0 || px >= g->pw || py >= g->ph) continue;
            float c[3];
            gr_color_px(g->before[(size_t)py * g->pw + px], c);
            for (int k = 0; k < 3; ++k) acc[k] += g->hdr ? gr_pq_decode(c[k]) : gr_srgb_decode(c[k]);   /* averaged as light, not as code values */
            n++;
        }
    if (!n) return false;
    for (int k = 0; k < 3; ++k) rgb[k] = acc[k] / n;                 /* linear light (nits for HDR) */
    return true;
}

static void level_at(GrGradeUi* g, int which, float x) {
    const GrRectF b = which >= GR_LEVEL_OUT_BLACK ? g->band_out : g->band_in;
    const float v = GR_CLAMP((x - b.x) / b.w, 0.0f, 1.0f);
    GrProduction* P = gr_studio();
    const GrObjId s = target(g, true);
    if (which == GR_LEVEL_GAMMA) {
        const GrLevels* l = &g->grade.lv;
        gr_grade_set_level(P, s, GR_LEVEL_GAMMA, gr_level_gamma_at((v - l->in_black) / fmaxf(l->in_white - l->in_black, 1e-3f)));
    } else gr_grade_set_level(P, s, (GrLevel)which, v);
}

static void sat_at(GrGradeUi* g, float x) {
    float v = GR_CLAMP((x - g->sat.x) / g->sat.w, 0.0f, 1.0f) * 2.0f;
    if (fabsf(v - 1.0f) < 0.02f) v = 1.0f;                          /* a notch at 100% */
    gr_grade_set_level(gr_studio(), target(g, true), GR_LEVEL_SATURATION, v);
}

void gr_gradeui_press(GrGradeUi* g, GrPanel* p, uint32_t id, float x, float y, int clicks, bool ctrl) {
    (void)ctrl;
    const uint32_t kind = gr_id_kind(id), i = gr_id_index(id);
    GrProduction* P = gr_studio();
    g->drag = DRAG_NONE;
    switch (kind) {
        case K_TAB:
            if ((int)i + (g->docked ? 1 : 0) != g->tab) { g->tab = (int)i + (g->docked ? 1 : 0); g->pt = -1; g->probe_key = 0; g->wb_arm = false; }
            break;
        case K_CHAN: g->chan = (int)i; g->pt = -1; break;
        case K_HUEM: g->huem = (int)i; g->pt = -1; break;
        case K_SCOPE: g->scope = (int)i; g->probe_key = 0; break;
        case K_BTN:
            if (i == BTN_WB) {
                if (clicks == 2) { const float one[3] = { 1, 1, 1 }; gr_grade_set_balance(P, target(g, true), one); g->wb_arm = false; }
                else g->wb_arm = !g->wb_arm;
            } else if (i == BTN_SPLIT) g->split = !g->split;
            else if (i == BTN_BYPASS) gr_grade_set_bypass(P, target(g, true), g->grade.lv.on);
            else if (g->tab == TAB_LEVELS) gr_grade_reset_levels(P, target(g, true));
            else { gr_grade_reset_curve(P, target(g, true), cur_curve(g)); g->pt = -1; }
            break;
        case K_SPLIT: g->drag = DRAG_SPLIT; break;
        case K_SAT:
            if (clicks == 2) { gr_grade_set_level(P, target(g, true), GR_LEVEL_SATURATION, 1.0f); break; }
            g->drag = DRAG_SAT;
            sat_at(g, x);
            break;
        case K_LEVEL:
            if (i >= GR_LEVEL_SATURATION) break;
            if (clicks == 2) {
                static const float kStart[5] = { 0.0f, 1.0f, 1.0f, 0.0f, 1.0f };   /* back to where it starts */
                gr_grade_set_level(P, target(g, true), (GrLevel)i, kStart[i]);
                break;
            }
            g->drag = DRAG_LEVEL;
            g->handle = (int)i;
            break;
        case K_PICK: {
            if (i == 1) {
                /* White balance: what is under the pointer, a few pixels around, of the picture as it came */
                float rgb[3];
                if (avg_under(g, x, y, rgb)) gr_grade_balance_pick_light(P, target(g, true), rgb);
                g->wb_arm = false;
                break;
            }
            /* The value under the pointer gets a point (or takes the one already there), and dragging up or down
               bends the curve there: the picture is the control */
            if (g->plot.w <= 0.0f) break;
            const int cid = cur_curve(g);
            const GrCurve* k = &g->grade.curve[cid];
            float v;
            if (!picked(g, x, y, &v)) break;
            int hit = -1;
            for (int j = 0; j < k->n; ++j) {
                float d = fabsf(k->x[j] - v);
                if (gr_curve_periodic(cid)) d = fminf(d, 1.0f - d);
                if (d < 0.015f) hit = j;
            }
            g->tat_v = hit >= 0 ? k->y[hit] : gr_curve_eval(k, gr_curve_periodic(cid), v);
            g->pt = hit >= 0 ? hit : gr_grade_point_add(P, target(g, true), cid, v, g->tat_v);
            g->tat_y = y;
            if (g->pt >= 0) g->drag = DRAG_TAT;
            break;
        }
        case K_PLOT: {
            if (g->plot.w <= 0.0f) break;
            const int cid = cur_curve(g);
            const GrCurve* k = &g->grade.curve[cid];

            /* A point near the pointer is taken; otherwise one is made there */
            int hit = -1;
            float best = 10.0f * g->scale;
            best *= best;
            for (int j = 0; j < k->n; ++j) {
                const float dx = g->plot.x + k->x[j] * g->plot.w - x, dy = g->plot.y + (1.0f - k->y[j]) * g->plot.h - y, d = dx * dx + dy * dy;
                if (d < best) { best = d; hit = j; }
            }
            if (hit >= 0 && clicks == 2) { gr_grade_point_remove(P, target(g, true), cid, hit); g->pt = -1; break; }
            if (hit >= 0) { g->pt = hit; g->drag = DRAG_POINT; break; }
            float px, py;
            plot_xy(g, x, y, &px, &py);
            g->pt = gr_grade_point_add(P, target(g, true), cid, px, py);
            if (g->pt >= 0) g->drag = DRAG_POINT;
            break;
        }
        default: break;
    }
    gr_panel_damage_all(p);
}

void gr_gradeui_drag(GrGradeUi* g, GrPanel* p, uint32_t id, float x, float y) {
    (void)id;
    if (g->drag == DRAG_SPLIT && g->shown.w > 0.0f) g->split_k = GR_CLAMP((x - g->shown.x) / g->shown.w, 0.0f, 1.0f);
    else if (g->drag == DRAG_SAT) sat_at(g, x);
    else if (g->drag == DRAG_LEVEL) level_at(g, g->handle, x);
    else if (g->drag == DRAG_TAT && g->plot.h > 0.0f) {
        const int cid = cur_curve(g);
        const GrCurve* k = &g->grade.curve[cid];
        if (g->pt < 0 || g->pt >= k->n) return;
        /* Half a plot's height of travel is a full swing: fine enough to land on a value */
        const float yv = GR_CLAMP(g->tat_v - (y - g->tat_y) / (g->plot.h * 2.0f), 0.0f, 1.0f);
        g->pt = gr_grade_point_move(gr_studio(), target(g, true), cid, g->pt, k->x[g->pt], yv);
    }
    else if (g->drag == DRAG_POINT && g->plot.w > 0.0f) {
        float px, py;
        plot_xy(g, x, y, &px, &py);
        g->pt = gr_grade_point_move(gr_studio(), target(g, true), cur_curve(g), g->pt, px, py);
    } else return;
    g->mx = x;
    g->my = y;
    gr_panel_damage_all(p);
}

void gr_gradeui_release(GrGradeUi* g) { g->drag = DRAG_NONE; }

bool gr_gradeui_move(GrGradeUi* g, float x, float y, bool inside) {
    const bool was = g->over;
    g->over = inside;
    g->mx = x;
    g->my = y;
    return (g->tab == TAB_CURVES || g->tab == TAB_HUE) && (inside || was);
}

bool gr_gradeui_key(GrGradeUi* g, GrPanel* p, UINT vk) {
    if (vk == VK_ESCAPE && g->wb_arm) { g->wb_arm = false; gr_panel_damage_all(p); return true; }
    if ((vk == VK_DELETE || vk == VK_BACK) && (g->tab == TAB_CURVES || g->tab == TAB_HUE) && g->pt >= 0) {
        gr_grade_point_remove(gr_studio(), target(g, true), cur_curve(g), g->pt);
        g->pt = -1;
        gr_panel_damage_all(p);
        return true;
    }
    return false;
}
