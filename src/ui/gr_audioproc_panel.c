#include "ui/gr_audioproc_panel.h"
#include "base/gr_events.h"
#include "media/gr_fxmon.h"
#include "media/gr_preview.h"
#include "scene/gr_gradeedit.h"
#include "scene/gr_studio.h"
#include "scene/gr_sound.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include "ui/gr_widgets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { TAB_NR, TAB_GATE, TAB_EQ, TAB_COMP, TAB_LIM, TABS };
enum { K_TAB = 1, K_NRMODE, K_PRESET, K_GATEMODE, K_BAND, K_BANDTYPE, K_SLOPE, K_PARAM, K_SWITCH, K_NODE, K_POP };
enum { HIT_ON = 1, HIT_STAGE, HIT_LEARN, HIT_RESET, HIT_GRAPH, HIT_TRIM, HIT_SCROLL };
enum { SC_LIN, SC_LOG, SC_SQ };

typedef struct Param { const char* prop; const wchar_t* label; float lo, hi; int scale; const wchar_t* unit; int dec; const wchar_t* tip; } Param;
typedef struct Switch { const char* prop; const wchar_t* label; const wchar_t* tip; } Switch;

static const wchar_t* const kTabs[TABS] = { L"Noise", L"Gate", L"EQ", L"Compressor", L"Limiter" };
static const char* const kStageOn[TABS] = { "fx.nr.on", "fx.gate.on", "fx.eq.on", "fx.comp.on", "fx.lim.on" };
static const wchar_t* const kTabTips[TABS] = {
    L"Noise reduction\nTakes steady noise away (hiss, room tone, air conditioning, fans, mains hum) and keeps the voice. Learn it from a few seconds of the noise, pick a preset when there's no time, or let it adapt",
    L"Gate, expander, ducker\nCloses a microphone between words, gently lowers what is under a level, or ducks this sound under another (voice over music)",
    L"EQ\nEight bands: low and high cut, shelves, bells, notch. Drag a point on the curve: across for frequency, up and down for gain, the wheel for width",
    L"Compressor\nEvens out the level: above the threshold, the ratio says how much less it rises. Auto release follows the programme",
    L"Limiter\nNothing passes the ceiling, measured as true peak (between samples, as broadcasters require)" };

static const Param kNr[] = {
    { "fx.nr.reduction", L"Reduction", 0, 40, SC_LIN, L"dB", 1, L"Reduction\nThe most the noise is pulled down. 10-15 dB sounds natural; more can make the voice watery" },
    { "fx.nr.sensitivity", L"Sensitivity", -12, 12, SC_LIN, L"dB", 1, L"Sensitivity\nHow far above the noise a sound must be to be kept. Up: more noise taken, more risk to quiet words" },
    { "fx.nr.smoothing", L"Smoothing", 0, 1, SC_LIN, L"", 2, L"Smoothing\nAgainst 'musical noise' (twinkling): higher is smoother, slower to follow" },
    { "fx.nr.hum_hz", L"Hum", 40, 70, SC_LIN, L"Hz", 2, L"Hum frequency\nThe mains: 50 Hz in Europe, most of Asia and Africa, 60 Hz in the Americas. Fine-tune it to the hum heard" },
    { "fx.nr.hum_harmonics", L"Harmonics", 1, 40, SC_LIN, L"", 0, L"Harmonics\nHow many multiples of the hum are notched (buzz has many)" },
};
static const Param kNrLevel = { "fx.nr.level", L"Noise level", -150, -20, SC_LIN, L"dBFS", 0,
    L"Noise level\nHow loud the preset noise is. Auto (all the way left) fits it to the noise floor heard, continuously: right for when there's no time to measure" };
static const Param kGate[] = {
    { "fx.gate.threshold", L"Threshold", -90, 0, SC_LIN, L"dB", 1, L"Threshold\nIt opens above this level" },
    { "fx.gate.hysteresis", L"Hysteresis", 0, 30, SC_LIN, L"dB", 1, L"Hysteresis\nIt closes this much below the threshold, so it doesn't chatter on a level near it" },
    { "fx.gate.range", L"Range", -120, 0, SC_LIN, L"dB", 1, L"Range\nHow far it turns down when closed (the ducker's depth). -10 to -20 dB keeps a natural room" },
    { "fx.gate.ratio", L"Ratio", 1, 20, SC_LOG, L":1", 1, L"Ratio\nExpander: how much faster than the input the output falls below the threshold" },
    { "fx.gate.attack", L"Attack", 0.05f, 500, SC_LOG, L"ms", 2, L"Attack\nHow fast it opens" },
    { "fx.gate.hold", L"Hold", 0, 5000, SC_SQ, L"ms", 0, L"Hold\nIt stays open this long after the level drops, so word endings aren't cut" },
    { "fx.gate.release", L"Release", 1, 5000, SC_LOG, L"ms", 0, L"Release\nHow slowly it closes" },
    { "fx.gate.sc_hpf", L"Key high-pass", 0, 2000, SC_SQ, L"Hz", 0, L"Key high-pass\nRumble and bass (footsteps, a table) don't open it. 0: off" },
};
static const Param kComp[] = {
    { "fx.comp.threshold", L"Threshold", -60, 0, SC_LIN, L"dB", 1, L"Threshold\nAbove this level it starts to reduce" },
    { "fx.comp.ratio", L"Ratio", 1, 100, SC_LOG, L":1", 1, L"Ratio\n3:1: 3 dB more in gives 1 dB more out. 2-4 for voice; 10 and up acts as a limiter" },
    { "fx.comp.knee", L"Knee", 0, 24, SC_LIN, L"dB", 1, L"Knee\nA soft knee eases into compression around the threshold" },
    { "fx.comp.attack", L"Attack", 0.01f, 500, SC_LOG, L"ms", 2, L"Attack\nHow fast it reduces. Slower lets the start of words through" },
    { "fx.comp.release", L"Release", 1, 5000, SC_LOG, L"ms", 0, L"Release\nHow fast it lets go (with auto release, the base it adapts from)" },
    { "fx.comp.makeup", L"Makeup", -24, 40, SC_LIN, L"dB", 1, L"Makeup\nGain after the compressor, to bring the level back up" },
    { "fx.comp.lookahead", L"Look-ahead", 0, 20, SC_LIN, L"ms", 1, L"Look-ahead\nSees peaks coming and catches them cleanly; adds this much delay" },
    { "fx.comp.sc_hpf", L"Key high-pass", 0, 2000, SC_SQ, L"Hz", 0, L"Key high-pass\nBass doesn't drive it, so the voice doesn't pump with it. 0: off" },
};
static const Switch kCompSw[] = {
    { "fx.comp.auto_release", L"Auto release", L"Auto release\nFast after short peaks, slow after long passages: follows the programme" },
    { "fx.comp.auto_makeup", L"Auto makeup", L"Auto makeup\nMakes up for the reduction by itself" },
    { "fx.comp.rms", L"RMS detection", L"RMS detection\nReacts to loudness rather than peaks: smoother on voice and music" },
};
static const Param kLim[] = {
    { "fx.lim.ceiling", L"Ceiling", -20, 0, SC_LIN, L"dBTP", 1, L"Ceiling\nThe highest true peak let through. -1 dBTP for EBU R128 delivery, -2 for some streaming platforms" },
    { "fx.lim.release", L"Release", 1, 2000, SC_LOG, L"ms", 0, L"Release\nHow fast it recovers after a peak" },
};
static const Param kTrim = { "fx.trim", L"Trim", -24, 24, SC_LIN, L"dB", 1, L"Trim\nThe level into the strip, before everything" };

typedef struct Audio {
    GrPanel         panel;
    GrPreviewSource src;
    int             tab, band;
    GrFxMon*        mon;
    GrFxMonRead     rd;
    float           in_disp, out_disp;          /* the peak bars, falling 20 dB a second */
    double          disp_ms;
    GrEq*           resp;                        /* for drawing the EQ's response */
    int             sub, sub_studio;
    bool            watching;
    /* Where things went */
    GrRectF         graph, rows, meters;
    GrRectF         prow[16];                    /* the parameter rows' tracks, by id index */
    const Param*    pdef[16];
    int             npar;
    /* Dragging */
    int             drag_kind, drag_idx;
    float           drag_x, drag_y, drag_n0, drag_n1;
    GrScroll        scroll;
    GrPopup         pop;
} Audio;

static Audio* audio_of(GrPanel* p) { return (Audio*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }

static bool is_sound(int kind) { return kind == GR_PREVIEW_AUDIO || kind == GR_PREVIEW_SOUND; }

/* The source keeping the settings; made the first time something is changed */
static GrSource* source(Audio* v, bool make) {
    if (!is_sound(v->src.kind)) return NULL;
    GrProduction* P = gr_studio();
    const GrObjId id = gr_grade_source(P, v->src.res, v->src.path, make);
    return id ? gr_src_get(P, id) : NULL;
}

static GrStripParams params(Audio* v) {
    const GrSource* s = source(v, false);
    GrStripParams p;
    if (s) p = s->fx; else gr_strip_defaults(&p);
    return p;
}

static float get_num(Audio* v, const char* prop) {
    const GrSource* s = source(v, false);
    const GrProp* pr = gr_prop_find(GR_OBJ_SOURCE, prop);
    if (s && pr) return (float)gr_prop_num(s, pr);
    GrSource tmp;
    memset(&tmp, 0, sizeof tmp);
    gr_strip_defaults(&tmp.fx);
    return pr ? (float)gr_prop_num(&tmp, pr) : 0.0f;
}

static void set_text(Audio* v, const char* prop, const wchar_t* text) {
    GrSource* s = source(v, true);
    const GrProp* pr = gr_prop_find(GR_OBJ_SOURCE, prop);
    if (s && pr) gr_prop_set(gr_studio(), GR_OBJ_SOURCE, s, pr, text);
}

static void set_num(Audio* v, const char* prop, float x) { wchar_t t[32]; swprintf(t, 32, L"%.6g", x); set_text(v, prop, t); }
static void set_bool(Audio* v, const char* prop, bool on) { set_text(v, prop, on ? L"true" : L"false"); }

static float default_of(const char* prop) {
    GrSource tmp;
    memset(&tmp, 0, sizeof tmp);
    gr_strip_defaults(&tmp.fx);
    const GrProp* pr = gr_prop_find(GR_OBJ_SOURCE, prop);
    return pr ? (float)gr_prop_num(&tmp, pr) : 0.0f;
}

static float to_norm(const Param* p, float x) {
    x = GR_CLAMP(x, p->lo, p->hi);
    switch (p->scale) {
        case SC_LOG: return logf(x / p->lo) / logf(p->hi / p->lo);
        case SC_SQ:  return sqrtf((x - p->lo) / (p->hi - p->lo));
        default:     return (x - p->lo) / (p->hi - p->lo);
    }
}

static float from_norm(const Param* p, float n) {
    n = GR_CLAMP(n, 0.0f, 1.0f);
    float x;
    switch (p->scale) {
        case SC_LOG: x = p->lo * powf(p->hi / p->lo, n); break;
        case SC_SQ:  x = p->lo + n * n * (p->hi - p->lo); break;
        default:     x = p->lo + n * (p->hi - p->lo); break;
    }
    if (p->dec == 0) x = roundf(x);
    return x;
}

static void fmt_value(const Param* p, float x, wchar_t* out, int cap) {
    if (!strcmp(p->prop, "fx.nr.level") && x <= -150.0f + 0.01f) { swprintf(out, (size_t)cap, L"auto"); return; }
    if (!strcmp(p->prop, "fx.gate.sc_hpf") || !strcmp(p->prop, "fx.comp.sc_hpf")) { if (x < 1.0f) { swprintf(out, (size_t)cap, L"off"); return; } }
    if (!wcscmp(p->unit, L"Hz") && x >= 1000.0f) { swprintf(out, (size_t)cap, L"%.2f kHz", x / 1000.0f); return; }
    if (!wcscmp(p->unit, L"ms") && x >= 1000.0f) { swprintf(out, (size_t)cap, L"%.2f s", x / 1000.0f); return; }
    swprintf(out, (size_t)cap, L"%.*f%ls%ls", p->dec, x, p->unit[0] && p->unit[0] != L':' ? L" " : L"", p->unit);
}

/* ---- Controls ------------------------------------------------------------------------------------------ */

/* A parameter as a row: its name, a track with the value's fill (from zero for gains), the value. Drag across
   (Shift: finer), the wheel steps, a double-click goes back to where a new source starts */
static float param_row(Audio* v, GrUi* ui, int idx, float x, float y, float w, const Param* p) {
    GrPanel* pn = &v->panel;
    GrCanvas* c = ui->canvas;
    const bool tight = w < gr_px(ui, 200.0f);                      /* the meter column's trim */
    const float h = gr_px(ui, 26.0f), vw = gr_px(ui, tight ? 50.0f : 72.0f);
    const float lw = tight ? gr_px(ui, 34.0f) : GR_CLAMP(w * 0.3f, gr_px(ui, 70.0f), gr_px(ui, 110.0f));
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const float base = roundf(y + (h + gr_font_cap(f)) * 0.5f);
    gr_text(c, f, x, base, p->label, GR_C_TEXT_DIM, lw - gr_px(ui, 6.0f));
    const GrRectF tr = { x + lw, y + h * 0.5f - gr_px(ui, 2.0f), fmaxf(gr_px(ui, 20.0f), w - lw - vw - gr_px(ui, 8.0f)), gr_px(ui, 4.0f) };
    const float val = get_num(v, p->prop), n = to_norm(p, val);
    const float zero = p->lo < 0.0f && p->hi > 0.0f && p->scale == SC_LIN ? to_norm(p, 0.0f) : 0.0f;
    const uint32_t id = gr_id(K_PARAM, (uint32_t)idx);
    const bool hot = pn->hot == id || (v->drag_kind == K_PARAM && v->drag_idx == idx);
    gr_canvas_rect(c, tr, GR_C_TRACK, tr.h * 0.5f);
    const float a = fminf(n, zero), b = fmaxf(n, zero);
    gr_canvas_rect(c, (GrRectF){ tr.x + tr.w * a, tr.y, fmaxf(1.0f, tr.w * (b - a)), tr.h }, hot ? GR_C_ACCENT_HI : GR_C_ACCENT, tr.h * 0.5f);
    const float kw = gr_px(ui, 10.0f);
    gr_canvas_rect(c, (GrRectF){ roundf(tr.x + tr.w * n - kw * 0.5f), roundf(tr.y + tr.h * 0.5f - kw * 0.5f), kw, kw }, GR_C_TEXT, kw * 0.5f);
    wchar_t t[32];
    fmt_value(p, val, t, 32);
    const float tw = gr_font_width(f, t, -1);
    gr_text(c, f, x + w - tw, base, t, GR_C_TEXT, vw);
    const GrRectF hit = { x, y, w, h };
    gr_hit_add(pn, id, hit, GR_CURSOR_SIZEWE);
    gr_hit_tip(pn, p->tip);
    if (idx < 16) { v->prow[idx] = tr; v->pdef[idx] = p; }
    return y + h + gr_px(ui, 2.0f);
}

static float switch_row(Audio* v, GrUi* ui, int idx, float x, float y, float w, const Switch* s) {
    const float h = gr_px(ui, GR_CONTROL_H);
    gr_switch_row(ui, &v->panel, gr_id(K_SWITCH, (uint32_t)idx), (GrRectF){ x, y, w, h }, s->label, get_num(v, s->prop) != 0.0f, true);
    gr_hit_tip(&v->panel, s->tip);
    return y + h + gr_px(ui, 4.0f);
}

/* ---- Graphs --------------------------------------------------------------------------------------------- */

static float fx_of(GrRectF g, float hz) { return g.x + g.w * (log10f(hz / 20.0f) / 3.0f); }      /* 20 Hz .. 20 kHz */
static float hz_of(GrRectF g, float x) { return 20.0f * powf(10.0f, 3.0f * GR_CLAMP((x - g.x) / g.w, 0.0f, 1.0f)); }

static void freq_grid(GrUi* ui, GrRectF g, float lo_db, float hi_db, float step_db) {
    GrCanvas* c = ui->canvas;
    GrFont* f = font(ui, 400, 9.0f);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    static const float kHz[] = { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
    static const wchar_t* const kLab[] = { L"20", L"50", L"100", L"200", L"500", L"1k", L"2k", L"5k", L"10k", L"20k" };
    for (size_t i = 0; i < GR_COUNT(kHz); ++i) {
        const float x = roundf(fx_of(g, kHz[i]));
        gr_canvas_rect(c, (GrRectF){ x, g.y, line, g.h }, GR_RGBA(0xFFFFFF, 0x10), 0.0f);
        if (i > 0 && i + 1 < GR_COUNT(kHz)) gr_text(c, f, x + gr_px(ui, 2.0f), g.y + g.h - gr_px(ui, 3.0f), kLab[i], GR_C_TEXT_FAINT, 0.0f);
    }
    for (float d = ceilf(lo_db / step_db) * step_db; d <= hi_db + 0.01f; d += step_db) {
        const float y = roundf(g.y + g.h * (hi_db - d) / (hi_db - lo_db));
        gr_canvas_rect(c, (GrRectF){ g.x, y, g.w, line }, fabsf(d) < 0.01f ? GR_RGBA(0xFFFFFF, 0x30) : GR_RGBA(0xFFFFFF, 0x10), 0.0f);
        wchar_t t[16];
        swprintf(t, 16, L"%+.0f", d);
        if (d > lo_db + 0.01f && d < hi_db - 0.01f) gr_text(c, f, g.x + gr_px(ui, 3.0f), y - gr_px(ui, 2.0f), t, GR_C_TEXT_FAINT, 0.0f);
    }
}

static void draw_eq_graph(Audio* v, GrUi* ui, GrRectF g, const GrStripParams* sp) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    gr_canvas_rect(c, g, GR_RGB(0x0E0E12), gr_px(ui, 4.0f));
    freq_grid(ui, g, -24.0f, 24.0f, 6.0f);
    if (!v->resp) v->resp = gr_eq_create(48000.0, 1);
    if (!v->resp) return;
    for (int i = 0; i < GR_STRIP_BANDS; ++i) { GrEqBand b; gr_strip_eq_band(sp, i, &b); b.on = b.on || (sp->eq[i].on && !sp->eq_on); gr_eq_set_band(v->resp, i, &b); }
    gr_eq_reset(v->resp);
    enum { N = 240 };
    float fr[N], db[N];
    for (int i = 0; i < N; ++i) fr[i] = 20.0f * powf(1000.0f, (float)i / (N - 1));
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
#define YOF(d) (g.y + g.h * (24.0f - GR_CLAMP((d), -24.0f, 24.0f)) / 48.0f)
    /* The selected band alone, faint, under the whole */
    if (sp->eq[v->band].on) {
        gr_eq_band_response(v->resp, v->band, fr, db, N);
        for (int i = 1; i < N; ++i) gr_canvas_line(c, fx_of(g, fr[i - 1]), YOF(db[i - 1]), fx_of(g, fr[i]), YOF(db[i]), line, GR_RGBA(0x8A69F8, 0x70));
    }
    gr_eq_response(v->resp, fr, db, N);
    for (int i = 1; i < N; ++i) gr_canvas_line(c, fx_of(g, fr[i - 1]), YOF(db[i - 1]), fx_of(g, fr[i]), YOF(db[i]), fmaxf(2.0f, gr_px(ui, 2.0f)), sp->eq_on ? GR_C_ACCENT_HI : GR_C_TEXT_FAINT);
    /* A point per band: across is frequency, up and down gain (cuts and notches sit on the 0 dB line) */
    GrFont* f = font(ui, 600, 9.5f);
    for (int i = 0; i < GR_STRIP_BANDS; ++i) {
        const GrStripBand* b = &sp->eq[i];
        const bool gain = b->type == GR_EQ_BELL || b->type == GR_EQ_LOWSHELF || b->type == GR_EQ_HIGHSHELF;
        const float x = fx_of(g, b->freq), y = gain ? YOF(b->gain_db) : YOF(0.0f);
        const float r = gr_px(ui, i == v->band ? 9.0f : 7.5f);
        const uint32_t id = gr_id(K_NODE, (uint32_t)i);
        const GrColor fill = b->on ? (i == v->band ? GR_C_ACCENT : GR_RGBA(0x8A69F8, 0xA0)) : GR_RGBA(0x3A3A44, 0xE0);
        gr_canvas_frame(c, (GrRectF){ x - r, y - r, r * 2.0f, r * 2.0f }, fill, r, line, p->hot == id || i == v->band ? GR_RGB(0xFFFFFF) : GR_RGBA(0xFFFFFF, 0x60));
        wchar_t n[4];
        swprintf(n, 4, L"%d", i + 1);
        gr_text(c, f, roundf(x - gr_font_width(f, n, -1) * 0.5f), roundf(y + gr_font_cap(f) * 0.5f), n, GR_RGB(0xFFFFFF), 0.0f);
        gr_hit_add(p, id, (GrRectF){ x - r - 2.0f, y - r - 2.0f, r * 2.0f + 4.0f, r * 2.0f + 4.0f }, GR_CURSOR_HAND);
        gr_hit_tip(p, L"A band\nDrag: frequency across, gain up and down (Shift: finer). Wheel: width (Q). Double-click: on or off. Del takes it out; the right button for its type");
    }
#undef YOF
}

static void draw_dyn_graph(Audio* v, GrUi* ui, GrRectF g, const GrStripParams* sp, bool comp) {
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, g, GR_RGB(0x0E0E12), gr_px(ui, 4.0f));
    const float lo = comp ? -60.0f : -90.0f, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    GrFont* f = font(ui, 400, 9.0f);
    for (float d = lo; d <= 0.01f; d += comp ? 12.0f : 15.0f) {
        const float x = roundf(g.x + g.w * (d - lo) / -lo), y = roundf(g.y + g.h * d / lo);
        gr_canvas_rect(c, (GrRectF){ x, g.y, line, g.h }, GR_RGBA(0xFFFFFF, 0x10), 0.0f);
        gr_canvas_rect(c, (GrRectF){ g.x, y, g.w, line }, GR_RGBA(0xFFFFFF, 0x10), 0.0f);
        wchar_t t[8];
        swprintf(t, 8, L"%.0f", d);
        if (d > lo + 0.01f && d < -0.01f) gr_text(c, f, x + gr_px(ui, 2.0f), g.y + g.h - gr_px(ui, 3.0f), t, GR_C_TEXT_FAINT, 0.0f);
    }
    gr_canvas_line(c, g.x, g.y + g.h, g.x + g.w, g.y, line, GR_RGBA(0xFFFFFF, 0x28));     /* unity */
    GrCompParams cp;
    gr_strip_comp(sp, &cp);
    GrGateParams gp;
    gr_strip_gate(sp, &gp);
    float px = 0, py = 0;
    for (int i = 0; i <= 120; ++i) {
        const float in = lo + (-lo) * (float)i / 120.0f;
        float out;
        if (comp) out = gr_comp_curve(&cp, in) + (cp.auto_makeup ? 0.0f : cp.makeup_db);
        else if (gp.mode == GR_GATE_EXPANDER) out = in >= gp.threshold_db ? in : fmaxf(gp.threshold_db + (in - gp.threshold_db) * gp.ratio, in + gp.range_db);
        else if (gp.mode == GR_GATE_DUCKER) out = in;
        else out = in >= gp.threshold_db ? in : in + gp.range_db;
        const float x = g.x + g.w * (in - lo) / -lo, y = g.y + g.h * GR_CLAMP(out, lo, 0.0f) / lo;
        if (i) gr_canvas_line(c, px, py, x, y, fmaxf(2.0f, gr_px(ui, 2.0f)), (comp ? sp->comp_on : sp->gate_on) ? GR_C_ACCENT_HI : GR_C_TEXT_FAINT);
        px = x;
        py = y;
    }
    const float thr = comp ? cp.threshold_db : gp.threshold_db, tx = roundf(g.x + g.w * (thr - lo) / -lo);
    gr_canvas_rect(c, (GrRectF){ tx, g.y, line, g.h }, GR_RGBA(0xE5B454, 0x80), 0.0f);
    /* Where the sound is now */
    if (v->rd.live && v->in_disp > lo) {
        const float in = fminf(v->in_disp, 0.0f);
        float out = comp ? gr_comp_curve(&cp, in) : in - v->rd.strip.gate_db;
        const float x = g.x + g.w * (in - lo) / -lo, y = g.y + g.h * GR_CLAMP(out, lo, 0.0f) / lo, r = gr_px(ui, 5.0f);
        gr_canvas_rect(c, (GrRectF){ x - r, y - r, r * 2.0f, r * 2.0f }, GR_RGB(0xFFFFFF), r);
    }
    gr_text(c, f, g.x + gr_px(ui, 4.0f), g.y + gr_font_cap(f) + gr_px(ui, 4.0f), L"out", GR_C_TEXT_FAINT, 0.0f);
    gr_text(c, f, g.x + g.w - gr_px(ui, 14.0f), g.y + g.h - gr_px(ui, 14.0f), L"in", GR_C_TEXT_FAINT, 0.0f);
}

static void draw_nr_graph(Audio* v, GrUi* ui, GrRectF g, bool on) {
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, g, GR_RGB(0x0E0E12), gr_px(ui, 4.0f));
    freq_grid(ui, g, -120.0f, 0.0f, 20.0f);
    GrStrip* s = gr_fxmon_strip(v->mon);
    GrFont* f = font(ui, 400, 10.5f);
    if (!s || !on) { gr_text(c, f, g.x + gr_px(ui, 40.0f), g.y + g.h * 0.5f, !s ? L"The noise floor shows here while the source plays" : L"Turn the stage on to see the noise it works against", GR_C_TEXT_FAINT, g.w - gr_px(ui, 60.0f)); return; }
    enum { N = 200 };
    float fr[N], db[N];
    for (int i = 0; i < N; ++i) fr[i] = 20.0f * powf(1000.0f, (float)i / (N - 1));
    gr_nr_noise_db(gr_strip_nr_of(s), 0, fr, db, N);
    const float line = fmaxf(1.5f, gr_px(ui, 1.5f));
    for (int i = 1; i < N; ++i)
        gr_canvas_line(c, fx_of(g, fr[i - 1]), g.y + g.h * GR_CLAMP(-db[i - 1], 0.0f, 120.0f) / 120.0f, fx_of(g, fr[i]), g.y + g.h * GR_CLAMP(-db[i], 0.0f, 120.0f) / 120.0f,
                     line, GR_RGBA(0x3FC4E8, 0xD0));
    gr_text(c, f, g.x + g.w - gr_px(ui, 140.0f), g.y + gr_font_cap(f) + gr_px(ui, 6.0f), L"noise floor (dBFS)", GR_RGBA(0x3FC4E8, 0xD0), 0.0f);
}

/* ---- Meters ----------------------------------------------------------------------------------------------- */

static void vbar(GrUi* ui, GrRectF r, float k, GrColor col, bool from_top) {
    gr_canvas_rect(ui->canvas, r, GR_C_TRACK, gr_px(ui, 2.0f));
    k = GR_CLAMP(k, 0.0f, 1.0f);
    const float h = roundf(r.h * k);
    if (h > 0.0f) gr_canvas_rect(ui->canvas, (GrRectF){ r.x, from_top ? r.y : r.y + r.h - h, r.w, h }, col, gr_px(ui, 2.0f));
}

static void draw_meters(Audio* v, GrUi* ui, GrRectF m) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const float pad = gr_px(ui, 10.0f);
    gr_canvas_rect(c, m, GR_C_CHROME, 0.0f);
    GrFont* f = font(ui, 400, 9.5f), *fb = font(ui, 600, 10.5f);
    float y = m.y + pad;
    /* Trim, at the top */
    const float th = gr_px(ui, 26.0f);
    param_row(v, ui, 15, m.x + pad, y, m.w - pad * 2.0f, &kTrim);
    y += th + gr_px(ui, 6.0f);
    /* Peak bars before and after, then what each stage takes away */
    const float bottom = m.y + m.h - pad - gr_px(ui, 84.0f), bh = fmaxf(gr_px(ui, 40.0f), bottom - y - gr_px(ui, 16.0f));
    const float bw = gr_px(ui, 12.0f), gap = gr_px(ui, 7.0f);
    static const wchar_t* const kLab[6] = { L"In", L"Out", L"NR", L"Gate", L"Comp", L"Lim" };
    static const wchar_t* const kTip[6] = { L"In\nThe peak before the strip, dBFS (-60 to 0)", L"Out\nThe peak after the strip, dBFS",
                                            L"Noise reduction\nWhat it takes away now, dB (0 to 24, down from the top)", L"Gate\nHow far it turns down now",
                                            L"Compressor\nIts gain reduction now", L"Limiter\nIts gain reduction now" };
    const float vals[6] = { (v->in_disp + 60.0f) / 60.0f, (v->out_disp + 60.0f) / 60.0f, v->rd.strip.nr_db / 24.0f, v->rd.strip.gate_db / 24.0f,
                            v->rd.strip.comp_db / 24.0f, v->rd.strip.lim_db / 24.0f };
    float lab_w = 0.0f;
    for (int i = 0; i < 6; ++i) lab_w = fmaxf(lab_w, gr_font_width(f, kLab[i], -1));
    const float col = fmaxf(bw + gap, lab_w + gr_px(ui, 4.0f)), x0 = roundf(m.x + (m.w - col * 6.0f) * 0.5f);
    (void)gap;
    for (int i = 0; i < 6; ++i) {
        const GrRectF r = { roundf(x0 + col * (float)i + (col - bw) * 0.5f), y, bw, bh };
        const bool clip = i < 2 && (i == 0 ? v->in_disp : v->out_disp) > -0.1f;
        const GrColor bc = i < 2 ? (clip ? GR_C_CLOSE : GR_C_OK) : GR_RGB(0xE5B454);
        vbar(ui, r, vals[i], bc, i >= 2);
        gr_text(c, f, roundf(r.x + (bw - gr_font_width(f, kLab[i], -1)) * 0.5f), r.y + r.h + gr_px(ui, 12.0f), kLab[i], GR_C_TEXT_FAINT, 0.0f);
        gr_hit_add(p, gr_id(K_POP + 1, (uint32_t)i), (GrRectF){ x0 + col * (float)i, r.y, col, r.h + gr_px(ui, 14.0f) }, GR_CURSOR_ARROW);
        gr_hit_tip(p, kTip[i]);
    }
    /* Loudness after the strip, EBU R128 */
    y = m.y + m.h - pad - gr_px(ui, 76.0f);
    gr_canvas_rect(c, (GrRectF){ m.x + pad, y - gr_px(ui, 6.0f), m.w - pad * 2.0f, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
    const GrMeterRead* o = &v->rd.out;
    wchar_t t[64];
    struct { const wchar_t* k; float val; const wchar_t* unit; const wchar_t* tip; } rows[4] = {
        { L"M", o->momentary, L"LUFS", L"Momentary loudness\nThe last 400 ms, EBU R128" },
        { L"S", o->short_term, L"LUFS", L"Short-term loudness\nThe last 3 s. Broadcast targets: -23 LUFS (EBU R128), -24 (ATSC A/85)" },
        { L"I", o->integrated, L"LUFS", L"Integrated loudness\nSince the meters were reset (click Reset)" },
        { L"TP", o->tp_max_db, L"dBTP", L"True peak, highest\nSince the meters were reset" },
    };
    for (int i = 0; i < 4; ++i) {
        const float ry = y + gr_px(ui, 16.0f) * (float)i + gr_px(ui, 10.0f);
        gr_text(c, f, m.x + pad, ry, rows[i].k, GR_C_TEXT_FAINT, 0.0f);
        if (rows[i].val > -150.0f && (v->rd.live || o->seconds > 0.4)) swprintf(t, 64, L"%.1f %ls", rows[i].val, rows[i].unit);
        else swprintf(t, 64, L"\x2014 %ls", rows[i].unit);
        gr_text(c, fb, m.x + m.w - pad - gr_font_width(fb, t, -1), ry, t, GR_C_TEXT, 0.0f);
        gr_hit_add(p, gr_id(K_POP + 2, (uint32_t)i), (GrRectF){ m.x + pad, ry - gr_px(ui, 12.0f), m.w - pad * 2.0f, gr_px(ui, 16.0f) }, GR_CURSOR_ARROW);
        gr_hit_tip(p, rows[i].tip);
    }
}

/* ---- The tabs' contents -------------------------------------------------------------------------------- */

static float draw_rows(Audio* v, GrUi* ui, float x, float y, float w, const Param* ps, int n, int first) {
    for (int i = 0; i < n; ++i) y = param_row(v, ui, first + i, x, y, w, &ps[i]);
    return y;
}

static void draw_tab(Audio* v, GrUi* ui, GrRectF r) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrStripParams sp = params(v);
    const float pad = gr_px(ui, 12.0f), h = gr_px(ui, GR_CONTROL_H);
    float y = r.y + pad - v->scroll.pos;
    const float x = r.x + pad, w = r.w - pad * 2.0f;
    v->rows = r;
    const GrRectI clip = gr_canvas_clip_push(c, gr_recti_of(r));
    /* The stage on or off, first */
    const bool on = get_num(v, kStageOn[v->tab]) != 0.0f;
    gr_switch_row(ui, p, HIT_STAGE, (GrRectF){ x, y, w, h }, on ? L"On" : L"Off (bypassed)", on, true);
    gr_hit_tip(p, kTabTips[v->tab]);
    y += h + gr_px(ui, 8.0f);
    /* A graph where the stage has one: as wide as the panel, kept to a sensible height */
    const float gh = GR_CLAMP(w * 0.42f, gr_px(ui, 110.0f), gr_px(ui, 240.0f));
    v->graph = (GrRectF){ 0 };
    if (v->tab == TAB_EQ || v->tab == TAB_COMP || v->tab == TAB_GATE || v->tab == TAB_NR) {
        const float gw = v->tab == TAB_COMP || v->tab == TAB_GATE ? fminf(w, gh * 1.25f) : w;
        v->graph = (GrRectF){ x, y, gw, gh };
        if (v->tab == TAB_EQ) draw_eq_graph(v, ui, v->graph, &sp);
        else if (v->tab == TAB_NR) draw_nr_graph(v, ui, v->graph, sp.on && sp.nr_on);
        else draw_dyn_graph(v, ui, v->graph, &sp, v->tab == TAB_COMP);
        y += gh + gr_px(ui, 10.0f);
    }
    v->npar = 0;
    switch (v->tab) {
        case TAB_NR: {
            static const wchar_t* const kModes[3] = { L"Learned", L"Preset", L"Adaptive" };
            static const wchar_t* const kModeTips[3] = { L"Learned\nFrom a few seconds of the noise alone: the most precise. Press Learn while only the noise plays",
                                                         L"Preset\nA typical noise when there is no time to record a sample: hiss, room, HVAC, fan, mains hum",
                                                         L"Adaptive\nFollows the noise floor by itself as it changes: for live work" };
            gr_segmented(ui, p, K_NRMODE, (GrRectF){ x, y, fminf(w, gr_px(ui, 300.0f)), h }, kModes, 3, sp.nr_mode, true);
            for (int i = 0; i < 3; ++i) gr_hit_tip_id(p, gr_id(K_NRMODE, (uint32_t)i), kModeTips[i]);
            y += h + gr_px(ui, 8.0f);
            if (sp.nr_mode == GR_NR_LEARNED) {
                const float lp = v->rd.strip.learn;
                wchar_t lab[48];
                if (lp >= 0.0f) swprintf(lab, 48, L"Listening\x2026 %.0f%%", lp * 100.0f); else wcscpy(lab, L"Learn the noise (3 s)");
                const float bw = gr_button_width(ui, lab, GR_ICON_COUNT);
                gr_button(ui, p, HIT_LEARN, (GrRectF){ x, y, bw, h }, lab, GR_ICON_COUNT, lp >= 0.0f, v->rd.live);
                gr_hit_tip(p, L"Learn\nPlay only the noise (a pause, the room) and press: it listens for 3 seconds and takes that as the noise to remove");
                y += h + gr_px(ui, 8.0f);
            } else if (sp.nr_mode == GR_NR_PRESET) {
                static const wchar_t* const kPre[6] = { L"Hiss", L"Room", L"HVAC", L"Fan", L"Hum 50 Hz", L"Hum 60 Hz" };
                static const wchar_t* const kPreTips[6] = { L"Hiss\nWhite noise: preamps, old tape, cheap converters", L"Room\nPink noise: room tone, distant traffic",
                                                            L"HVAC\nAir conditioning and ventilation: low rumble with broadband air", L"Fan\nComputer and projector fans: tonal whine over air",
                                                            L"Hum 50 Hz\nMains hum and buzz where the grid runs at 50 Hz", L"Hum 60 Hz\nMains hum and buzz where the grid runs at 60 Hz" };
                float cx = x, cy = y;
                const float ch = gr_px(ui, 24.0f);
                for (int i = 0; i < 6; ++i) {
                    const float cw = gr_chip_width(ui, kPre[i], NULL);
                    if (cx > x && cx + cw > x + w) { cx = x; cy += ch + gr_px(ui, 6.0f); }
                    gr_chip(ui, p, gr_id(K_PRESET, (uint32_t)i), (GrRectF){ cx, cy, cw, ch }, kPre[i], NULL, sp.nr_preset == i);
                    gr_hit_tip(p, kPreTips[i]);
                    cx += cw + gr_px(ui, 6.0f);
                }
                y = cy + ch + gr_px(ui, 10.0f);
                y = param_row(v, ui, 5, x, y, w, &kNrLevel);
            }
            y = draw_rows(v, ui, x, y, w, kNr, 3, 0);
            y += gr_px(ui, 6.0f);
            static const Switch kHum = { "fx.nr.hum", L"Hum remover", L"Hum remover\nNotches the mains frequency and its harmonics, besides the noise reduction" };
            y = switch_row(v, ui, 0, x, y, w, &kHum);
            if (sp.nr_hum || sp.nr_preset >= GR_NR_HUM50) y = draw_rows(v, ui, x, y, w, kNr + 3, 2, 3);
            break;
        }
        case TAB_GATE: {
            static const wchar_t* const kModes[3] = { L"Gate", L"Expander", L"Ducker" };
            static const wchar_t* const kModeTips[3] = { L"Gate\nCloses below the threshold: silences a microphone between words",
                                                         L"Expander\nLowers gently below the threshold, by its ratio: more natural than a gate",
                                                         L"Ducker\nTurns this sound down while its key is loud (voice over music)" };
            gr_segmented(ui, p, K_GATEMODE, (GrRectF){ x, y, fminf(w, gr_px(ui, 300.0f)), h }, kModes, 3, sp.gate_mode, true);
            for (int i = 0; i < 3; ++i) gr_hit_tip_id(p, gr_id(K_GATEMODE, (uint32_t)i), kModeTips[i]);
            y += h + gr_px(ui, 8.0f);
            for (int i = 0; i < (int)GR_COUNT(kGate); ++i) {
                if (i == 3 && sp.gate_mode != GR_GATE_EXPANDER) continue;
                if (i == 1 && sp.gate_mode == GR_GATE_EXPANDER) continue;
                y = param_row(v, ui, i, x, y, w, &kGate[i]);
            }
            break;
        }
        case TAB_EQ: {
            /* The bands as chips, then the selected one's type and values */
            float cx = x, cy = y;
            const float ch = gr_px(ui, 24.0f);
            for (int i = 0; i < GR_STRIP_BANDS; ++i) {
                wchar_t n[8];
                swprintf(n, 8, L"%d", i + 1);
                const float cw = gr_px(ui, 30.0f);
                if (cx > x && cx + cw > x + w) { cx = x; cy += ch + gr_px(ui, 6.0f); }
                gr_chip(ui, p, gr_id(K_BAND, (uint32_t)i), (GrRectF){ cx, cy, cw, ch }, n, NULL, v->band == i);
                gr_hit_tip(p, L"A band: select it to edit it below (or click its point on the curve)");
                cx += cw + gr_px(ui, 4.0f);
            }
            y = cy + ch + gr_px(ui, 8.0f);
            const GrStripBand* b = &sp.eq[v->band];
            wchar_t lab[32];
            swprintf(lab, 32, L"Band %d", v->band + 1);
            gr_switch_row(ui, p, gr_id(K_SWITCH, 8), (GrRectF){ x, y, w, h }, lab, b->on, true);
            gr_hit_tip(p, L"This band on or off");
            y += h + gr_px(ui, 6.0f);
            static const wchar_t* const kTypes[7] = { L"Bell", L"Lo shelf", L"Hi shelf", L"Lo cut", L"Hi cut", L"Notch", L"Band" };
            /* Seven types: two rows when narrow */
            if (w >= gr_px(ui, 420.0f)) { gr_segmented(ui, p, K_BANDTYPE, (GrRectF){ x, y, w, h }, kTypes, 7, b->type, true); y += h + gr_px(ui, 8.0f); }
            else {
                gr_segmented(ui, p, K_BANDTYPE, (GrRectF){ x, y, w, h }, kTypes, 4, b->type < 4 ? b->type : -1, true);
                y += h + gr_px(ui, 4.0f);
                gr_segmented(ui, p, K_BANDTYPE + 100, (GrRectF){ x, y, w * 0.75f, h }, kTypes + 4, 3, b->type >= 4 ? b->type - 4 : -1, true);
                y += h + gr_px(ui, 8.0f);
            }
            static char pf[3][24];
            static Param bp[3];
            snprintf(pf[0], 24, "fx.eq%d.freq", v->band + 1);
            snprintf(pf[1], 24, "fx.eq%d.gain", v->band + 1);
            snprintf(pf[2], 24, "fx.eq%d.q", v->band + 1);
            bp[0] = (Param){ pf[0], L"Frequency", 20, 20000, SC_LOG, L"Hz", 0, L"Frequency\nWhere the band acts" };
            bp[1] = (Param){ pf[1], L"Gain", -24, 24, SC_LIN, L"dB", 1, L"Gain\nBoost or cut, for bells and shelves" };
            bp[2] = (Param){ pf[2], L"Q", 0.1f, 40, SC_LOG, L"", 2, L"Q\nThe width: high is narrow (a notch on a resonance), low is broad and musical" };
            const bool gain = b->type == GR_EQ_BELL || b->type == GR_EQ_LOWSHELF || b->type == GR_EQ_HIGHSHELF;
            const bool cut = b->type == GR_EQ_LOWCUT || b->type == GR_EQ_HIGHCUT;
            y = param_row(v, ui, 0, x, y, w, &bp[0]);
            if (gain) y = param_row(v, ui, 1, x, y, w, &bp[1]);
            if (!cut) y = param_row(v, ui, 2, x, y, w, &bp[2]);
            else {
                static const wchar_t* const kSl[3] = { L"12 dB/oct", L"24 dB/oct", L"48 dB/oct" };
                gr_segmented(ui, p, K_SLOPE, (GrRectF){ x, y, fminf(w, gr_px(ui, 300.0f)), h }, kSl, 3, b->slope >= 48 ? 2 : b->slope >= 24 ? 1 : 0, true);
                gr_hit_tip_id(p, gr_id(K_SLOPE, 0), L"Slope\nHow steeply it cuts: 12 gentle, 48 a wall");
                y += h + gr_px(ui, 6.0f);
            }
            break;
        }
        case TAB_COMP:
            y = draw_rows(v, ui, x, y, w, kComp, (int)GR_COUNT(kComp), 0);
            y += gr_px(ui, 6.0f);
            for (int i = 0; i < (int)GR_COUNT(kCompSw); ++i) y = switch_row(v, ui, i + 1, x, y, w, &kCompSw[i]);
            break;
        case TAB_LIM: {
            y = draw_rows(v, ui, x, y, w, kLim, (int)GR_COUNT(kLim), 0);
            GrFont* f = font(ui, 400, 11.0f);
            wchar_t t[96];
            swprintf(t, 96, L"Look-ahead 1.5 ms \x00B7 strip latency %.1f ms", v->rd.rate > 0.0 ? v->rd.latency / v->rd.rate * 1000.0 : 0.0);
            y += gr_px(ui, 14.0f);
            gr_text(c, f, x, y, t, GR_C_TEXT_FAINT, w);
            break;
        }
        default: break;
    }
    gr_canvas_clip(c, clip);
    v->scroll.view = r.h;
    v->scroll.content = y + v->scroll.pos - r.y + pad;
    gr_scroll_clamp(&v->scroll);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, r);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Audio* v = audio_of(p);
    GrCanvas* c = ui->canvas;
    const bool on = p->shown;
    if (on != v->watching) { v->watching = on; gr_preview_watch(on); }
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    if (!is_sound(v->src.kind)) {
        GrFont* fb = font(ui, 600, 13.0f), *f = font(ui, 400, 11.5f);
        const float cy = body.y + body.h * 0.5f;
        const wchar_t* a = L"No sound source", *b = L"Double-click a microphone, input or sound file in I/O or Media";
        const wchar_t* b1 = L"Double-click a microphone, input", *b2 = L"or sound file in I/O or Media";
        const float room = body.w - gr_px(ui, 20.0f);
        gr_text(c, fb, roundf(body.x + (body.w - fminf(gr_font_width(fb, a, -1), body.w)) * 0.5f), cy - gr_px(ui, 4.0f), a, GR_C_TEXT_DIM, room);
        if (gr_font_width(f, b, -1) <= room) gr_text(c, f, roundf(body.x + (body.w - gr_font_width(f, b, -1)) * 0.5f), cy + gr_px(ui, 16.0f), b, GR_C_TEXT_FAINT, room);
        else {
            gr_text(c, f, roundf(body.x + fmaxf(gr_px(ui, 10.0f), (body.w - gr_font_width(f, b1, -1)) * 0.5f)), cy + gr_px(ui, 16.0f), b1, GR_C_TEXT_FAINT, room);
            gr_text(c, f, roundf(body.x + fmaxf(gr_px(ui, 10.0f), (body.w - gr_font_width(f, b2, -1)) * 0.5f)), cy + gr_px(ui, 32.0f), b2, GR_C_TEXT_FAINT, room);
        }
        return;
    }
    /* Measure what arrived since the last frame */
    const GrStripParams sp = params(v);
    const GrScope* sc = gr_preview_scope_lock();
    if (sc) gr_fxmon_run(v->mon, sc, &sp);
    gr_preview_scope_unlock();
    gr_fxmon_read(v->mon, &v->rd);
    const double now = (double)GetTickCount64();
    const float fall = (float)((now - v->disp_ms) * 0.02);            /* 20 dB a second */
    v->disp_ms = now;
    v->in_disp = fmaxf(v->rd.in_peak_db, fmaxf(-90.0f, v->in_disp - fall));
    v->out_disp = fmaxf(v->rd.out_peak_db, fmaxf(-90.0f, v->out_disp - fall));
    /* The bar: the strip on, the stages, meters reset. When the three don't fit on one row, two rows: the strip
       and reset above, the stages across the whole width below (short names if need be) */
    const float row_h = gr_px(ui, 38.0f), ch = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 6.0f), pad = gr_px(ui, 10.0f);
    GrFont* lf = font(ui, 600, GR_LABEL_PX);
    static const wchar_t* const kShort[TABS] = { L"Noise", L"Gate", L"EQ", L"Comp", L"Limiter" };
    float seg = 0.0f, seg_short = 0.0f;
    for (int i = 0; i < TABS; ++i) {
        seg = fmaxf(seg, gr_font_width(lf, kTabs[i], -1) + gr_px(ui, 22.0f));
        seg_short = fmaxf(seg_short, gr_font_width(lf, kShort[i], -1) + gr_px(ui, 14.0f));
    }
    const float sw = gr_button_width(ui, L"Strip", GR_ICON_COUNT), rw = gr_button_width(ui, L"Reset meters", GR_ICON_COUNT);
    const float inner = body.w - pad * 2.0f;
    const bool one_row = sw + gap + seg * TABS + gap + rw <= inner;
    const float bar_h = one_row ? row_h : row_h * 2.0f - gr_px(ui, 6.0f);
    const float by = roundf(body.y + (row_h - ch) * 0.5f);
    GrRectF r_on = { body.x + pad, by, sw, ch }, r_reset = { body.x + body.w - pad - rw, by, rw, ch }, r_tabs;
    const wchar_t* const* labels = kTabs;
    if (one_row) r_tabs = (GrRectF){ r_on.x + sw + gap, by, seg * TABS, ch };
    else {
        r_tabs = (GrRectF){ body.x + pad, by + row_h - gr_px(ui, 6.0f), inner, ch };
        if (inner < seg * TABS) labels = kShort;
        if (sw + gap + rw > inner) r_reset.w = 0.0f;                             /* under ~150 px: reset goes */
    }
    (void)seg_short;
    gr_button(ui, p, HIT_ON, r_on, L"Strip", GR_ICON_COUNT, sp.on, true);
    gr_hit_tip(p, sp.on ? L"Strip on\nClick to bypass every stage at once (the delay stays the same)" : L"Strip bypassed\nClick to turn the stages back on");
    gr_segmented(ui, p, K_TAB, r_tabs, labels, TABS, v->tab, true);
    for (int i = 0; i < TABS; ++i) gr_hit_tip_id(p, gr_id(K_TAB, (uint32_t)i), kTabTips[i]);
    if (r_reset.w > 0.0f) { gr_button(ui, p, HIT_RESET, r_reset, L"Reset meters", GR_ICON_COUNT, false, true); gr_hit_tip(p, L"Reset meters\nIntegrated loudness and the highest true peak measured from now"); }
    gr_canvas_rect(c, (GrRectF){ body.x, body.y + bar_h - 1.0f, body.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
    const float top = body.y + bar_h, rest = body.h - bar_h;    /* Meters at the right, or at the bottom when narrow */
    const float mw = gr_px(ui, 196.0f);
    GrRectF content;
    if (body.w >= mw + gr_px(ui, 300.0f)) {
        v->meters = (GrRectF){ body.x + body.w - mw, top, mw, rest };
        content = (GrRectF){ body.x, top, body.w - mw, rest };
    } else {
        const float mh = fminf(gr_px(ui, 230.0f), rest * 0.45f);
        v->meters = (GrRectF){ body.x, top + rest - mh, body.w, mh };
        content = (GrRectF){ body.x, top, body.w, rest - mh };
    }
    draw_tab(v, ui, content);
    draw_meters(v, ui, v->meters);
    gr_popup_draw(&v->pop, ui, p, body);
    if (v->rd.live) gr_panel_damage(p, v->meters);                  /* bars fall between new sound */
}

/* ---- Input ------------------------------------------------------------------------------------------------- */

static const char* band_prop(int band, const char* what) {
    static char s[32];
    snprintf(s, 32, "fx.eq%d.%s", band + 1, what);
    return s;
}

/* A band out of the curve, as it was at first */
static void band_reset(Audio* v) {
    static const char* const k[] = { "freq", "gain", "q" };
    for (size_t i = 0; i < GR_COUNT(k); ++i) { const char* pr = band_prop(v->band, k[i]); set_num(v, pr, default_of(pr)); }
    set_bool(v, band_prop(v->band, "on"), false);
}

static const wchar_t* const kBandTypes[7] = { L"bell", L"low shelf", L"high shelf", L"low cut", L"high cut", L"notch", L"band pass" };

static void band_cmd(Audio* v, int cmd) {
    const GrStripParams sp = params(v);
    if (cmd < 7) {
        set_text(v, band_prop(v->band, "type"), kBandTypes[cmd]);
        set_bool(v, band_prop(v->band, "on"), true);
        if (!sp.eq_on) set_bool(v, "fx.eq.on", true);
    } else if (cmd == 7) set_bool(v, band_prop(v->band, "on"), !sp.eq[v->band].on);
    else band_reset(v);
}

static void context(GrPanel* p, uint32_t id, float x, float y) {
    Audio* v = audio_of(p);
    const uint32_t kind = gr_id_kind(id), i = gr_id_index(id);
    gr_popup_close(&v->pop);
    gr_panel_damage_all(p);
    if ((kind != K_NODE && kind != K_BAND) || i >= GR_STRIP_BANDS) return;
    static const wchar_t* const kNames[7] = { L"Bell", L"Low shelf", L"High shelf", L"Low cut", L"High cut", L"Notch", L"Band pass" };
    const GrStripParams sp = params(v);
    const GrStripBand* b = &sp.eq[i];
    v->band = (int)i;
    gr_popup_open(&v->pop, K_POP, (GrRectF){ x, y, 1.0f, 1.0f }, 0);
    GrPopItem* it = gr_popup_add(&v->pop, L"On", 7, true);
    if (it) it->checked = b->on;
    it = gr_popup_add(&v->pop, L"Reset the band", 8, true);
    if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->detail, L"Del"); }
    gr_popup_heading(&v->pop, L"Type");
    for (int k = 0; k < 7; ++k) { it = gr_popup_add(&v->pop, kNames[k], k, true); if (it) it->checked = b->type == k; }
    gr_panel_damage_all(p);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl; (void)shift;
    Audio* v = audio_of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) {
        if (cmd >= 0) band_cmd(v, cmd);
        gr_panel_damage_all(p);
        return;
    }
    const uint32_t kind = gr_id_kind(id), i = gr_id_index(id);
    const GrStripParams sp = params(v);
    v->drag_kind = 0;
    switch (kind) {
        case K_TAB: v->tab = (int)i; v->scroll.pos = 0; break;
        case K_NRMODE: set_text(v, "fx.nr.mode", (const wchar_t*)(i == 0 ? L"learned" : i == 1 ? L"preset" : L"adaptive")); break;
        case K_PRESET: { static const wchar_t* const k[6] = { L"hiss", L"room", L"hvac", L"fan", L"hum50", L"hum60" }; if (i < 6) set_text(v, "fx.nr.preset", k[i]); break; }
        case K_GATEMODE: set_text(v, "fx.gate.mode", (const wchar_t*)(i == 0 ? L"gate" : i == 1 ? L"expander" : L"ducker")); break;
        case K_BAND: v->band = (int)i; break;
        case K_BANDTYPE: case K_BANDTYPE + 100: {
            const uint32_t t = kind == K_BANDTYPE ? i : i + 4;
            if (t < 7) { set_text(v, band_prop(v->band, "type"), kBandTypes[t]); if (!sp.eq[v->band].on) set_bool(v, band_prop(v->band, "on"), true); if (!sp.eq_on) set_bool(v, "fx.eq.on", true); }
            break;
        }
        case K_SLOPE: set_num(v, band_prop(v->band, "slope"), i == 0 ? 12.0f : i == 1 ? 24.0f : 48.0f); break;
        case K_SWITCH:
            if (i == 8) { set_bool(v, band_prop(v->band, "on"), !sp.eq[v->band].on); if (!sp.eq_on && !sp.eq[v->band].on) set_bool(v, "fx.eq.on", true); }
            else if (i == 0) set_bool(v, "fx.nr.hum", !sp.nr_hum);
            else if (i >= 1 && i <= 3) set_bool(v, kCompSw[i - 1].prop, get_num(v, kCompSw[i - 1].prop) == 0.0f);
            break;
        case K_PARAM:
            if (i < 16 && v->pdef[i]) {
                const Param* pr = v->pdef[i];
                if (clicks == 2) { set_num(v, pr->prop, default_of(pr->prop)); break; }
                v->drag_kind = K_PARAM;
                v->drag_idx = (int)i;
                v->drag_x = x;
                v->drag_n0 = to_norm(pr, get_num(v, pr->prop));
            }
            break;
        case K_NODE:
            v->band = (int)i;
            if (clicks == 2) { set_bool(v, band_prop((int)i, "on"), !sp.eq[i].on); break; }
            if (!sp.eq[i].on) set_bool(v, band_prop((int)i, "on"), true);
            if (!sp.eq_on) set_bool(v, "fx.eq.on", true);
            v->drag_kind = K_NODE;
            v->drag_idx = (int)i;
            v->drag_x = x;
            v->drag_y = y;
            v->drag_n0 = sp.eq[i].freq;
            v->drag_n1 = sp.eq[i].gain_db;
            break;
        default:
            if (id == HIT_STAGE) set_bool(v, kStageOn[v->tab], !(get_num(v, kStageOn[v->tab]) != 0.0f));
            else if (id == HIT_SCROLL) gr_scroll_press(&v->scroll, &p->ui, v->rows, y);
            break;
    }
    gr_panel_damage_all(p);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    (void)id;
    Audio* v = audio_of(p);
    const bool fine = GetKeyState(VK_SHIFT) < 0;
    if (v->drag_kind == K_PARAM && v->drag_idx >= 0 && v->drag_idx < 16 && v->pdef[v->drag_idx]) {
        const Param* pr = v->pdef[v->drag_idx];
        const float tw = fmaxf(20.0f, v->prow[v->drag_idx].w);
        set_num(v, pr->prop, from_norm(pr, v->drag_n0 + (x - v->drag_x) / tw * (fine ? 0.1f : 1.0f)));
    } else if (v->drag_kind == K_NODE && v->graph.w > 0.0f) {
        const float k = fine ? 0.1f : 1.0f;
        const float fx = fx_of(v->graph, v->drag_n0) + (x - v->drag_x) * k;
        set_num(v, band_prop(v->drag_idx, "freq"), roundf(GR_CLAMP(hz_of(v->graph, fx), 20.0f, 20000.0f)));
        const GrStripParams sp = params(v);
        const int t = sp.eq[v->drag_idx].type;
        if (t == GR_EQ_BELL || t == GR_EQ_LOWSHELF || t == GR_EQ_HIGHSHELF)
            set_num(v, band_prop(v->drag_idx, "gain"), roundf(GR_CLAMP(v->drag_n1 - (y - v->drag_y) * k * 48.0f / v->graph.h, -24.0f, 24.0f) * 10.0f) / 10.0f);
    } else return;
    gr_panel_damage_all(p);
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)x; (void)y;
    Audio* v = audio_of(p);
    v->drag_kind = 0;
    if (!inside) return;
    if (id == HIT_ON) set_bool(v, "fx.on", !params(v).on);
    else if (id == HIT_RESET) gr_fxmon_reset(v->mon);
    else if (id == HIT_LEARN) {
        gr_fxmon_learn(v->mon, 3.0f);
        const GrSource* s = source(v, false);                       /* and the mixer's channel, which is what is heard */
        if (s) gr_sound_learn(s->id, 3.0f);
    }
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    Audio* v = audio_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    const uint32_t hot = p->hot, kind = gr_id_kind(hot), i = gr_id_index(hot);
    const float steps = -dy / 48.0f * (GetKeyState(VK_SHIFT) < 0 ? 0.002f : 0.01f);
    if (kind == K_PARAM && i < 16 && v->pdef[i]) {
        const Param* pr = v->pdef[i];
        float n = to_norm(pr, get_num(v, pr->prop)) + steps;
        float val = from_norm(pr, n);
        if (pr->dec == 0 && val == get_num(v, pr->prop)) val += steps > 0 ? 1.0f : -1.0f;
        set_num(v, pr->prop, GR_CLAMP(val, pr->lo, pr->hi));
        gr_panel_damage_all(p);
        return true;
    }
    if (kind == K_NODE && i < GR_STRIP_BANDS) {
        const float q = params(v).eq[i].q * powf(1.15f, -dy / 48.0f);
        set_num(v, band_prop((int)i, "q"), GR_CLAMP(q, 0.1f, 40.0f));
        gr_panel_damage_all(p);
        return true;
    }
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    (void)ctrl; (void)shift;
    Audio* v = audio_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (vk == VK_DELETE && v->tab == TAB_EQ && is_sound(v->src.kind)) { band_reset(v); gr_panel_damage_all(p); return true; }
    return false;
}

static void on_preview(void* ctx, const GrEvent* e) {
    Audio* v = (Audio*)ctx;
    if (e->a == GR_PREVIEW_SOURCE) { gr_preview_get(&v->src); v->scroll.pos = 0; gr_panel_damage_all(&v->panel); }
    else if (is_sound(v->src.kind)) gr_panel_damage_all(&v->panel);
}

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Audio*)ctx)->panel); }

GrPanel* gr_audioproc_panel_create(void) {
    Audio* v = (Audio*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->mon = gr_fxmon_create();
    if (!v->mon) { free(v); return NULL; }
    v->tab = TAB_EQ;
    v->band = 3;
    v->in_disp = v->out_disp = -90.0f;
    gr_preview_get(&v->src);
    v->sub = gr_event_subscribe(gr_preview_topic(), on_preview, v);
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    GrPanel* p = &v->panel;
    p->id = "audioproc";
    p->title = L"Audio Processing";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->context = context;
    return p;
}

void gr_audioproc_panel_destroy(GrPanel* p) {
    if (!p) return;
    Audio* v = audio_of(p);
    gr_event_unsubscribe(v->sub);
    gr_event_unsubscribe(v->sub_studio);
    if (v->watching) gr_preview_watch(false);
    gr_fxmon_free(v->mon);
    gr_eq_free(v->resp);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
