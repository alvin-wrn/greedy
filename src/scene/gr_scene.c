#include "scene/gr_scene.h"
#include "engine/gr_latency.h"
#include "base/gr_fexist.h"
#include "scene/gr_expr.h"
#include "scene/gr_names.h"
#include "scene/gr_proc.h"
#include <stdint.h>
#include <wctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

const char* const gr_act_names[GR_ACT_KINDS] = { "preview", "program", "cut", "auto", "tbar", "show", "hide", "toggle", "set", "field", "spare", "mark", "replay", "wait", "run" };
const char* const gr_src_kind_names[GR_SRC_KINDS] = { "device", "file", "scene", "color", "title", "replay" };
const char* const gr_title_names[GR_TITLE_KINDS] = { "lower third", "full", "ticker", "score", "clock", "bug" };
const char* const gr_trans_names[GR_TRANS_KINDS] = { "cut", "mix", "dip", "wipe", "push", "stinger" };
const char* const gr_ease_names[GR_EASES] = { "linear", "ease", "in", "out", "hold", "over", "bounce" };
const char* const gr_sig_names[GR_SIG_KINDS] = { "key", "device", "midi", "air" };

float gr_ease(GrEase e, float t) {
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    switch (e) {
        case GR_EASE_INOUT: return t * t * (3.0f - 2.0f * t);          /* smoothstep: still at both ends */
        case GR_EASE_IN:    return t * t;
        case GR_EASE_OUT:   return 1.0f - (1.0f - t) * (1.0f - t);
        case GR_EASE_HOLD:  return t >= 1.0f ? 1.0f : 0.0f;
        case GR_EASE_OVER:  { const float u = t - 1.0f; return 1.0f + u * u * (2.70158f * u + 1.70158f); }     /* past it by a tenth, and back */
        case GR_EASE_BOUNCE: {
            const float n = 7.5625f, d = 2.75f;
            if (t < 1.0f / d) return n * t * t;
            if (t < 2.0f / d) { t -= 1.5f / d; return n * t * t + 0.75f; }
            if (t < 2.5f / d) { t -= 2.25f / d; return n * t * t + 0.9375f; }
            t -= 2.625f / d;
            return n * t * t + 0.984375f;
        }
        default:            return t;
    }
}
const char* const gr_blend_names[GR_BLEND_KINDS] = { "normal", "add", "multiply", "screen", "overlay", "soft light", "hard light", "darken", "lighten",
                                                     "color dodge", "color burn", "difference", "exclusion", "hue", "saturation", "color", "luminosity",
                                                     "luma key", "chroma key" };
#define kBlendNames gr_blend_names
const char* const gr_layer_kind_names[GR_LK_KINDS] = { "source", "rect", "ellipse", "polygon", "star", "path", "text", "group" };
const wchar_t* const gr_layer_kind_labels[GR_LK_KINDS] = { L"Source", L"Rectangle", L"Ellipse", L"Polygon", L"Star", L"Path", L"Text", L"Group" };
const char* const gr_proc_names[GR_PROC_KINDS] = { "none", "color", "levels", "blur", "motion blur", "sharpen", "glow", "chroma key", "luma key",
    "vignette", "duotone", "pixelate", "grain", "rgb split", "mirror", "invert" };
static const char* const kPaintNames[GR_PAINT_KINDS] = { "none", "solid", "linear", "radial", "angular", "diamond" };
static const char* const kStrokeAlignNames[GR_STROKE_ALIGNS] = { "inside", "center", "outside" };
static const char* const kJoinNames[GR_JOINS] = { "miter", "round", "bevel" };
static const char* const kCapNames[GR_CAPS] = { "butt", "round", "square" };
static const char* const kTextAlignNames[GR_TEXT_ALIGNS] = { "left", "center", "right" };
static const char* const kTextVAlignNames[GR_TEXT_VALIGNS] = { "top", "middle", "bottom" };
static const char* const kFitNames[GR_FITS] = { "none", "shrink" };

/* ---- Property tables ----------------------------------------------------------------------------- */

#define P_(T, f, ty, lo, hi) { #f, ty, offsetof(T, f), sizeof(((T*)0)->f), lo, hi, NULL, 0 }
#define PE(T, f, names, n)   { #f, GR_P_ENUM, offsetof(T, f), sizeof(((T*)0)->f), 0, 0, names, n }
/* Named apart from the field, for nested settings (fx.eq3.gain is fx.eq[2].gain_db) */
#define PN(T, nm, f, ty, lo, hi) { nm, ty, offsetof(T, f), sizeof(((T*)0)->f), lo, hi, NULL, 0 }
#define PNE(T, nm, f, names, n)  { nm, GR_P_ENUM, offsetof(T, f), sizeof(((T*)0)->f), 0, 0, names, n }
/* A paint's properties: fill.kind, fill.color ... fill.stop8.color */
#define STOP_PROPS(pre, F, n, i) PN(GrLayer, pre ".stop" #n ".at", F.stop[i].at, GR_P_FLOAT, 0, 1), PN(GrLayer, pre ".stop" #n ".color", F.stop[i].color, GR_P_COLOR, 0, 0)
#define PAINT_PROPS(pre, F) \
    PNE(GrLayer, pre ".kind", F.kind, kPaintNames, GR_PAINT_KINDS), PN(GrLayer, pre ".color", F.color, GR_P_COLOR, 0, 0), \
    PN(GrLayer, pre ".angle", F.angle, GR_P_FLOAT, -360, 360), PN(GrLayer, pre ".cx", F.cx, GR_P_FLOAT, -4, 5), PN(GrLayer, pre ".cy", F.cy, GR_P_FLOAT, -4, 5), \
    PN(GrLayer, pre ".scale", F.scale, GR_P_FLOAT, 0.01f, 100), PN(GrLayer, pre ".stops", F.stops, GR_P_INT, 2, GR_STOPS), \
    STOP_PROPS(pre, F, 1, 0), STOP_PROPS(pre, F, 2, 1), STOP_PROPS(pre, F, 3, 2), STOP_PROPS(pre, F, 4, 3), \
    STOP_PROPS(pre, F, 5, 4), STOP_PROPS(pre, F, 6, 5), STOP_PROPS(pre, F, 7, 6), STOP_PROPS(pre, F, 8, 7)
/* A processing step's: proc1.kind ... proc1.color2 */
#define PROC_PROPS(n, i) \
    PNE(GrLayer, "proc" #n ".kind", proc[i].kind, gr_proc_names, GR_PROC_KINDS), PN(GrLayer, "proc" #n ".on", proc[i].on, GR_P_BOOL, 0, 0), \
    PN(GrLayer, "proc" #n ".a", proc[i].v[0], GR_P_FLOAT, 0, 0), PN(GrLayer, "proc" #n ".b", proc[i].v[1], GR_P_FLOAT, 0, 0), \
    PN(GrLayer, "proc" #n ".c", proc[i].v[2], GR_P_FLOAT, 0, 0), PN(GrLayer, "proc" #n ".d", proc[i].v[3], GR_P_FLOAT, 0, 0), \
    PN(GrLayer, "proc" #n ".e", proc[i].v[4], GR_P_FLOAT, 0, 0), PN(GrLayer, "proc" #n ".f", proc[i].v[5], GR_P_FLOAT, 0, 0), \
    PN(GrLayer, "proc" #n ".g", proc[i].v[6], GR_P_FLOAT, 0, 0), PN(GrLayer, "proc" #n ".h", proc[i].v[7], GR_P_FLOAT, 0, 0), \
    PN(GrLayer, "proc" #n ".color", proc[i].c[0], GR_P_COLOR, 0, 0), PN(GrLayer, "proc" #n ".color2", proc[i].c[1], GR_P_COLOR, 0, 0)
/* A layer style's: shadow.on ... shadow.spread */
#define FX_PROPS(pre, i) \
    PN(GrLayer, pre ".on", fx[i].on, GR_P_BOOL, 0, 0), PN(GrLayer, pre ".color", fx[i].color, GR_P_COLOR, 0, 0), \
    PN(GrLayer, pre ".opacity", fx[i].opacity, GR_P_FLOAT, 0, 1), PNE(GrLayer, pre ".blend", fx[i].blend, gr_blend_names, GR_BLEND_LUMA_KEY), \
    PN(GrLayer, pre ".angle", fx[i].angle, GR_P_FLOAT, -360, 360), PN(GrLayer, pre ".distance", fx[i].distance, GR_P_FLOAT, 0, 4096), \
    PN(GrLayer, pre ".size", fx[i].size, GR_P_FLOAT, 0, 1024), PN(GrLayer, pre ".spread", fx[i].spread, GR_P_FLOAT, 0, 1)
const char* const gr_nr_mode_names[3] = { "learned", "preset", "adaptive" };
const char* const gr_nr_preset_names[6] = { "hiss", "room", "hvac", "fan", "hum50", "hum60" };
const char* const gr_gate_mode_names[3] = { "gate", "expander", "ducker" };
const char* const gr_eq_type_names[7] = { "bell", "low shelf", "high shelf", "low cut", "high cut", "notch", "band pass" };

static const GrProp kSrcProps[] = {
    P_(GrSource, name, GR_P_TEXT, 0, 0), PE(GrSource, kind, gr_src_kind_names, GR_SRC_KINDS),
    P_(GrSource, res_kind, GR_P_INT, 0, GR_RES_KINDS - 1), P_(GrSource, key, GR_P_TEXT, 0, 0), P_(GrSource, path, GR_P_TEXT, 0, 0),
    P_(GrSource, scene, GR_P_ID, 0, 0), P_(GrSource, color, GR_P_COLOR, 0, 0), PE(GrSource, title, gr_title_names, GR_TITLE_KINDS),
    P_(GrSource, replay_of, GR_P_ID, 0, 0), P_(GrSource, replay_secs, GR_P_FLOAT, 1, 3600), P_(GrSource, replay_speed, GR_P_FLOAT, 0.05f, 4),
    P_(GrSource, play_mark, GR_P_INT, -1, 1 << 30),
    P_(GrSource, w, GR_P_INT, 0, 65536), P_(GrSource, h, GR_P_INT, 0, 65536), P_(GrSource, fps, GR_P_RATE, 0, 0),
    P_(GrSource, fourcc, GR_P_INT, 0, 0), P_(GrSource, channels, GR_P_INT, 0, 1024), P_(GrSource, rate, GR_P_INT, 0, 768000),
    P_(GrSource, latency, GR_P_TIME, 0, 0), P_(GrSource, auto_spare, GR_P_BOOL, 0, 0), P_(GrSource, using_spare, GR_P_ID, 0, 0),
    P_(GrSource, grade.on, GR_P_BOOL, 0, 0), P_(GrSource, grade.in_black, GR_P_FLOAT, 0, 1), P_(GrSource, grade.in_white, GR_P_FLOAT, 0, 1),
    P_(GrSource, grade.gamma, GR_P_FLOAT, 0.1f, 10), P_(GrSource, grade.out_black, GR_P_FLOAT, 0, 1), P_(GrSource, grade.out_white, GR_P_FLOAT, 0, 1),
    P_(GrSource, grade.saturation, GR_P_FLOAT, 0, 4), P_(GrSource, grade.wb_r, GR_P_FLOAT, 0.125f, 8), P_(GrSource, grade.wb_g, GR_P_FLOAT, 0.125f, 8),
    P_(GrSource, grade.wb_b, GR_P_FLOAT, 0.125f, 8),
    /* In the mixer */
    PN(GrSource, "mix.fader", mix_fader, GR_P_FLOAT, -90, 12), PN(GrSource, "mix.pan", mix_pan, GR_P_FLOAT, -1, 1),
    PN(GrSource, "mix.mute", mix_mute, GR_P_BOOL, 0, 0), PN(GrSource, "mix.afv", mix_afv, GR_P_BOOL, 0, 0),
    /* Sound processing: the channel strip, stage by stage */
    PN(GrSource, "fx.on", fx.on, GR_P_BOOL, 0, 0), PN(GrSource, "fx.trim", fx.trim_db, GR_P_FLOAT, -24, 24),
    PN(GrSource, "fx.nr.on", fx.nr_on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.nr.mode", fx.nr_mode, gr_nr_mode_names, 3),
    PNE(GrSource, "fx.nr.preset", fx.nr_preset, gr_nr_preset_names, 6), PN(GrSource, "fx.nr.level", fx.nr_level_db, GR_P_FLOAT, -200, 0),
    PN(GrSource, "fx.nr.reduction", fx.nr_reduction_db, GR_P_FLOAT, 0, 40), PN(GrSource, "fx.nr.sensitivity", fx.nr_sensitivity_db, GR_P_FLOAT, -12, 12),
    PN(GrSource, "fx.nr.smoothing", fx.nr_smoothing, GR_P_FLOAT, 0, 1), PN(GrSource, "fx.nr.hum", fx.nr_hum, GR_P_BOOL, 0, 0),
    PN(GrSource, "fx.nr.hum_hz", fx.nr_hum_hz, GR_P_FLOAT, 40, 70), PN(GrSource, "fx.nr.hum_harmonics", fx.nr_hum_harmonics, GR_P_INT, 1, 40),
    PN(GrSource, "fx.gate.on", fx.gate_on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.gate.mode", fx.gate_mode, gr_gate_mode_names, 3),
    PN(GrSource, "fx.gate.threshold", fx.gate_threshold_db, GR_P_FLOAT, -90, 0), PN(GrSource, "fx.gate.hysteresis", fx.gate_hysteresis_db, GR_P_FLOAT, 0, 30),
    PN(GrSource, "fx.gate.range", fx.gate_range_db, GR_P_FLOAT, -120, 0), PN(GrSource, "fx.gate.ratio", fx.gate_ratio, GR_P_FLOAT, 1, 20),
    PN(GrSource, "fx.gate.attack", fx.gate_attack_ms, GR_P_FLOAT, 0.05f, 500), PN(GrSource, "fx.gate.hold", fx.gate_hold_ms, GR_P_FLOAT, 0, 5000),
    PN(GrSource, "fx.gate.release", fx.gate_release_ms, GR_P_FLOAT, 1, 5000), PN(GrSource, "fx.gate.sc_hpf", fx.gate_sc_hpf_hz, GR_P_FLOAT, 0, 2000),
    PN(GrSource, "fx.eq.on", fx.eq_on, GR_P_BOOL, 0, 0),
    PN(GrSource, "fx.eq1.on", fx.eq[0].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq1.type", fx.eq[0].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq1.freq", fx.eq[0].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq1.gain", fx.eq[0].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq1.q", fx.eq[0].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq1.slope", fx.eq[0].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq2.on", fx.eq[1].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq2.type", fx.eq[1].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq2.freq", fx.eq[1].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq2.gain", fx.eq[1].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq2.q", fx.eq[1].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq2.slope", fx.eq[1].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq3.on", fx.eq[2].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq3.type", fx.eq[2].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq3.freq", fx.eq[2].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq3.gain", fx.eq[2].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq3.q", fx.eq[2].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq3.slope", fx.eq[2].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq4.on", fx.eq[3].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq4.type", fx.eq[3].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq4.freq", fx.eq[3].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq4.gain", fx.eq[3].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq4.q", fx.eq[3].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq4.slope", fx.eq[3].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq5.on", fx.eq[4].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq5.type", fx.eq[4].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq5.freq", fx.eq[4].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq5.gain", fx.eq[4].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq5.q", fx.eq[4].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq5.slope", fx.eq[4].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq6.on", fx.eq[5].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq6.type", fx.eq[5].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq6.freq", fx.eq[5].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq6.gain", fx.eq[5].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq6.q", fx.eq[5].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq6.slope", fx.eq[5].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq7.on", fx.eq[6].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq7.type", fx.eq[6].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq7.freq", fx.eq[6].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq7.gain", fx.eq[6].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq7.q", fx.eq[6].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq7.slope", fx.eq[6].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.eq8.on", fx.eq[7].on, GR_P_BOOL, 0, 0), PNE(GrSource, "fx.eq8.type", fx.eq[7].type, gr_eq_type_names, 7), PN(GrSource, "fx.eq8.freq", fx.eq[7].freq, GR_P_FLOAT, 10, 40000),
    PN(GrSource, "fx.eq8.gain", fx.eq[7].gain_db, GR_P_FLOAT, -30, 30), PN(GrSource, "fx.eq8.q", fx.eq[7].q, GR_P_FLOAT, 0.1f, 40), PN(GrSource, "fx.eq8.slope", fx.eq[7].slope, GR_P_INT, 12, 48),
    PN(GrSource, "fx.comp.on", fx.comp_on, GR_P_BOOL, 0, 0), PN(GrSource, "fx.comp.threshold", fx.comp_threshold_db, GR_P_FLOAT, -60, 0),
    PN(GrSource, "fx.comp.ratio", fx.comp_ratio, GR_P_FLOAT, 1, 100), PN(GrSource, "fx.comp.knee", fx.comp_knee_db, GR_P_FLOAT, 0, 24),
    PN(GrSource, "fx.comp.attack", fx.comp_attack_ms, GR_P_FLOAT, 0.01f, 500), PN(GrSource, "fx.comp.release", fx.comp_release_ms, GR_P_FLOAT, 1, 5000),
    PN(GrSource, "fx.comp.makeup", fx.comp_makeup_db, GR_P_FLOAT, -24, 40), PN(GrSource, "fx.comp.lookahead", fx.comp_lookahead_ms, GR_P_FLOAT, 0, 20),
    PN(GrSource, "fx.comp.sc_hpf", fx.comp_sc_hpf_hz, GR_P_FLOAT, 0, 2000), PN(GrSource, "fx.comp.auto_release", fx.comp_auto_release, GR_P_BOOL, 0, 0),
    PN(GrSource, "fx.comp.auto_makeup", fx.comp_auto_makeup, GR_P_BOOL, 0, 0), PN(GrSource, "fx.comp.rms", fx.comp_rms, GR_P_BOOL, 0, 0),
    PN(GrSource, "fx.lim.on", fx.lim_on, GR_P_BOOL, 0, 0), PN(GrSource, "fx.lim.ceiling", fx.lim_ceiling_dbtp, GR_P_FLOAT, -20, 0),
    PN(GrSource, "fx.lim.release", fx.lim_release_ms, GR_P_FLOAT, 1, 2000),
    PN(GrSource, "id", tag, GR_P_TEXT, 0, 0), PN(GrSource, "class", classes, GR_P_TEXT, 0, 0),
};
static const GrProp kSceneProps[] = {
    P_(GrScene, name, GR_P_TEXT, 0, 0), P_(GrScene, w, GR_P_INT, 16, 16384), P_(GrScene, h, GR_P_INT, 16, 16384),
    P_(GrScene, fps, GR_P_RATE, 0, 0), P_(GrScene, bg, GR_P_COLOR, 0, 0), P_(GrScene, sample_rate, GR_P_INT, 8000, 768000), P_(GrScene, draft_of, GR_P_ID, 0, 0),
    PN(GrScene, "id", tag, GR_P_TEXT, 0, 0), PN(GrScene, "class", classes, GR_P_TEXT, 0, 0),
};
static const GrProp kLayerProps[] = {
    P_(GrLayer, name, GR_P_TEXT, 0, 0), P_(GrLayer, source, GR_P_ID, 0, 0),
    P_(GrLayer, x, GR_P_FLOAT, 0, 0), P_(GrLayer, y, GR_P_FLOAT, 0, 0), P_(GrLayer, w, GR_P_FLOAT, 1, 65536), P_(GrLayer, h, GR_P_FLOAT, 1, 65536),
    P_(GrLayer, rot, GR_P_FLOAT, -360, 360),
    P_(GrLayer, crop_l, GR_P_FLOAT, 0, 1), P_(GrLayer, crop_t, GR_P_FLOAT, 0, 1), P_(GrLayer, crop_r, GR_P_FLOAT, 0, 1), P_(GrLayer, crop_b, GR_P_FLOAT, 0, 1),
    P_(GrLayer, opacity, GR_P_FLOAT, 0, 1), PE(GrLayer, blend, kBlendNames, GR_BLEND_KINDS),
    P_(GrLayer, key_color, GR_P_COLOR, 0, 0), P_(GrLayer, key_tol, GR_P_FLOAT, 0, 1),
    P_(GrLayer, visible, GR_P_BOOL, 0, 0), P_(GrLayer, locked, GR_P_BOOL, 0, 0),
    P_(GrLayer, gain_db, GR_P_FLOAT, -96, 24), P_(GrLayer, pan, GR_P_FLOAT, -1, 1), P_(GrLayer, mute, GR_P_BOOL, 0, 0),
    P_(GrLayer, delay_ms, GR_P_FLOAT, 0, 60000), P_(GrLayer, sync, GR_P_INT, 0, 1 << 20),
    P_(GrLayer, in_ms, GR_P_FLOAT, 0, 60000), P_(GrLayer, out_ms, GR_P_FLOAT, 0, 60000),
    /* Elements */
    PE(GrLayer, kind, gr_layer_kind_names, GR_LK_KINDS), P_(GrLayer, parent, GR_P_ID, 0, 0), P_(GrLayer, origin, GR_P_ID, 0, 0),
    P_(GrLayer, clipped, GR_P_BOOL, 0, 0),
    PAINT_PROPS("fill", fill), PAINT_PROPS("stroke", stroke.paint),
    PN(GrLayer, "stroke.width", stroke.width, GR_P_FLOAT, 0, 4096), PNE(GrLayer, "stroke.align", stroke.align, kStrokeAlignNames, GR_STROKE_ALIGNS),
    PNE(GrLayer, "stroke.join", stroke.join, kJoinNames, GR_JOINS), PNE(GrLayer, "stroke.cap", stroke.cap, kCapNames, GR_CAPS),
    PN(GrLayer, "stroke.miter", stroke.miter, GR_P_FLOAT, 1, 100), PN(GrLayer, "stroke.dash", stroke.dash, GR_P_FLOAT, 0, 4096),
    PN(GrLayer, "stroke.gap", stroke.gap, GR_P_FLOAT, 0, 4096),
    PN(GrLayer, "radius.tl", radius[0], GR_P_FLOAT, 0, 65536), PN(GrLayer, "radius.tr", radius[1], GR_P_FLOAT, 0, 65536),
    PN(GrLayer, "radius.br", radius[2], GR_P_FLOAT, 0, 65536), PN(GrLayer, "radius.bl", radius[3], GR_P_FLOAT, 0, 65536),
    P_(GrLayer, sides, GR_P_INT, 3, 100), P_(GrLayer, inner, GR_P_FLOAT, 0.01f, 1),
    FX_PROPS("shadow", 0), FX_PROPS("inner_shadow", 1), FX_PROPS("glow", 2), FX_PROPS("inner_glow", 3),
    P_(GrLayer, blur, GR_P_FLOAT, 0, 1024),
    P_(GrLayer, text, GR_P_STR, 0, 0), PN(GrLayer, "text.font", font, GR_P_TEXT, 0, 0), PN(GrLayer, "text.size", font_size, GR_P_FLOAT, 1, 4096),
    PN(GrLayer, "text.weight", weight, GR_P_INT, 100, 950), PN(GrLayer, "text.italic", italic, GR_P_BOOL, 0, 0), PN(GrLayer, "text.upper", upper, GR_P_BOOL, 0, 0),
    PNE(GrLayer, "text.align", align, kTextAlignNames, GR_TEXT_ALIGNS), PNE(GrLayer, "text.valign", valign, kTextVAlignNames, GR_TEXT_VALIGNS),
    PNE(GrLayer, "text.fit", fit, kFitNames, GR_FITS), PN(GrLayer, "text.line", line, GR_P_FLOAT, 0.5f, 4), PN(GrLayer, "text.tracking", tracking, GR_P_FLOAT, -500, 2000),
    PN(GrLayer, "clip", clip_content, GR_P_BOOL, 0, 0), P_(GrLayer, repeat, GR_P_INT, 0, 1000),
    PN(GrLayer, "repeat.dx", repeat_dx, GR_P_FLOAT, 0, 0), PN(GrLayer, "repeat.dy", repeat_dy, GR_P_FLOAT, 0, 0),
    PROC_PROPS(1, 0), PROC_PROPS(2, 1), PROC_PROPS(3, 2), PROC_PROPS(4, 3), PROC_PROPS(5, 4), PROC_PROPS(6, 5), PROC_PROPS(7, 6), PROC_PROPS(8, 7),
    PN(GrLayer, "id", tag, GR_P_TEXT, 0, 0), PN(GrLayer, "class", classes, GR_P_TEXT, 0, 0),
};
static const GrProp kBankProps[] = {
    P_(GrBank, name, GR_P_TEXT, 0, 0), P_(GrBank, program, GR_P_ID, 0, 0), P_(GrBank, preview, GR_P_ID, 0, 0),
    PE(GrBank, trans, gr_trans_names, GR_TRANS_KINDS), P_(GrBank, trans_ms, GR_P_FLOAT, 0, 60000),
    P_(GrBank, dip, GR_P_COLOR, 0, 0), P_(GrBank, stinger, GR_P_ID, 0, 0),
};
static const GrProp kTaskProps[] = { P_(GrTask, name, GR_P_TEXT, 0, 0), P_(GrTask, loop, GR_P_BOOL, 0, 0), P_(GrTask, scene, GR_P_ID, 0, 0) };

static const struct { const GrProp* p; int n; } kTables[GR_OBJ_TYPES] = {
    { kSrcProps, (int)GR_COUNT(kSrcProps) }, { kSceneProps, (int)GR_COUNT(kSceneProps) }, { kLayerProps, (int)GR_COUNT(kLayerProps) },
    { kBankProps, (int)GR_COUNT(kBankProps) }, { kTaskProps, (int)GR_COUNT(kTaskProps) },
};

const GrProp* gr_props(GrObjType t, int* count) { *count = kTables[t].n; return kTables[t].p; }

const GrProp* gr_prop_find(GrObjType t, const char* name) {
    for (int i = 0; i < kTables[t].n; ++i) if (!strcmp(kTables[t].p[i].name, name)) return &kTables[t].p[i];
    return NULL;
}

const char* gr_enum_name(const GrProp* p, int v) { return p->names && v >= 0 && v < p->count ? p->names[v] : "?"; }

static int32_t* ip(const void* o, const GrProp* p) { return (int32_t*)((char*)o + p->off); }
static float* fp(const void* o, const GrProp* p) { return (float*)((char*)o + p->off); }

double gr_prop_num(const void* obj, const GrProp* p) {
    switch (p->type) {
        case GR_P_FLOAT: return *fp(obj, p);
        case GR_P_BOOL:  return *(const bool*)((const char*)obj + p->off) ? 1.0 : 0.0;
        case GR_P_TIME:  return (double)*(const GrTime*)((const char*)obj + p->off) / 1e6;     /* ms */
        case GR_P_RATE:  { const GrRate* r = (const GrRate*)((const char*)obj + p->off); return r->den ? (double)r->num / r->den : 0.0; }
        case GR_P_TEXT: case GR_P_STR: return 0.0;
        default:         return (double)*ip(obj, p);
    }
}

static void touch(GrProduction* P, GrObjType t, GrObjId id) {
    P->version++;
    P->dirty = true;
    if (P->changed) P->changed(P->ctx, t, id);
}
void gr_prod_touch(GrProduction* P, GrObjType t, GrObjId id) { touch(P, t, id); }

static bool nests_scenes(GrObjType t, const GrProp* p) {
    return p->type == GR_P_ID && ((t == GR_OBJ_LAYER && !strcmp(p->name, "source")) || (t == GR_OBJ_SOURCE && !strcmp(p->name, "scene")));
}
static bool has_cycle(GrProduction* P);

void gr_prop_set_num(GrProduction* P, GrObjType t, void* obj, const GrProp* p, double v) {
    if (p->lo < p->hi) v = GR_CLAMP(v, (double)p->lo, (double)p->hi);
    if (nests_scenes(t, p)) {
        /* A scene must never come to show itself, at any depth: refused, as gr_layer_add does */
        const int32_t was = *ip(obj, p);
        *ip(obj, p) = (int32_t)llround(v);
        const bool loop = has_cycle(P);
        *ip(obj, p) = was;
        if (loop) { swprintf(P->error, 160, L"%hs: a scene would end up inside itself", p->name); return; }
    }
    switch (p->type) {
        case GR_P_FLOAT: *fp(obj, p) = (float)v; break;
        case GR_P_BOOL:  *(bool*)((char*)obj + p->off) = v != 0.0; break;
        case GR_P_TIME:  *(GrTime*)((char*)obj + p->off) = (GrTime)llround(v * 1e6); break;
        case GR_P_RATE:  { GrRate* r = (GrRate*)((char*)obj + p->off); r->num = (uint32_t)llround(v * 1000.0); r->den = 1000; break; }
        case GR_P_ENUM:  *ip(obj, p) = GR_CLAMP((int32_t)llround(v), 0, p->count - 1); break;
        case GR_P_TEXT: case GR_P_STR: return;
        default:         *ip(obj, p) = (int32_t)llround(v); break;
    }
    touch(P, t, *(const GrObjId*)obj);
}

void gr_prop_get(const void* obj, const GrProp* p, wchar_t* out, int cap) {
    const char* base = (const char*)obj + p->off;
    switch (p->type) {
        case GR_P_TEXT:  swprintf(out, (size_t)cap, L"%ls", (const wchar_t*)base); break;
        case GR_P_STR:   swprintf(out, (size_t)cap, L"%ls", *(wchar_t* const*)base ? *(wchar_t* const*)base : L""); break;
        case GR_P_FLOAT: swprintf(out, (size_t)cap, L"%g", (double)*(const float*)base); break;
        case GR_P_BOOL:  swprintf(out, (size_t)cap, L"%ls", *(const bool*)base ? L"true" : L"false"); break;
        case GR_P_COLOR: swprintf(out, (size_t)cap, L"#%08X", *(const uint32_t*)base); break;
        case GR_P_ENUM:  swprintf(out, (size_t)cap, L"%hs", gr_enum_name(p, *(const int32_t*)base)); break;
        case GR_P_RATE:  { const GrRate* r = (const GrRate*)base; swprintf(out, (size_t)cap, L"%u/%u", r->num, r->den); break; }
        case GR_P_TIME:  swprintf(out, (size_t)cap, L"%g", (double)*(const GrTime*)base / 1e6); break;
        case GR_P_ID:    swprintf(out, (size_t)cap, L"%u", *(const uint32_t*)base); break;
        default:         swprintf(out, (size_t)cap, L"%d", *(const int32_t*)base); break;
    }
}

static GrObjId id_by_name(GrProduction* P, const wchar_t* s);
static void stale(GrProduction* P);
static bool parent_ok(GrProduction* P, const GrLayer* l, GrObjId parent);
static GrScene* draft_of(GrProduction* P, GrObjId scene);
static void copy_name(wchar_t* dst, size_t cap, const wchar_t* src);

bool gr_prop_set(GrProduction* P, GrObjType t, void* obj, const GrProp* p, const wchar_t* text) {
    while (*text == L' ') text++;
    /* a draft is called what its scene is */
    if (t == GR_OBJ_SCENE && p->off == offsetof(GrScene, name) && ((const GrScene*)obj)->draft_of && !P->loading) {
        GrScene* live = gr_scene_get(P, ((const GrScene*)obj)->draft_of);
        if (live) return gr_prop_set(P, t, live, p, text);
    }
    char* base = (char*)obj + p->off;
    /* Relative: "+=n", "-=n" on numbers */
    if ((text[0] == L'+' || text[0] == L'-') && text[1] == L'=' && p->type != GR_P_TEXT && p->type != GR_P_STR) {
        const double d = wcstod(text + 2, NULL);
        gr_prop_set_num(P, t, obj, p, gr_prop_num(obj, p) + (text[0] == L'+' ? d : -d));
        return true;
    }
    switch (p->type) {
        case GR_P_TEXT: {
            if (!strcmp(p->name, "name")) stale(P);      /* found by it */
            wchar_t tidy[96];
            if (t <= GR_OBJ_LAYER && (!strcmp(p->name, "id") || !strcmp(p->name, "class"))) {
                if (!gr_name_tidy(P, t, obj, p->name[0] == 'c', text, tidy)) return false;      /* someone else's */
                text = tidy;
            }
            const size_t cap = p->size / sizeof(wchar_t);
            if (!strcmp(p->name, "name")) {
                /* what is called so in tasks follows; a scene's draft too */
                wchar_t old[64];
                copy_name(old, 64, (const wchar_t*)base);
                copy_name((wchar_t*)base, cap, text);
                if (wcscmp(old, (const wchar_t*)base)) {
                    GrScene* d = t == GR_OBJ_SCENE && !P->loading ? draft_of(P, *(const GrObjId*)obj) : NULL;
                    if (d) copy_name(d->name, GR_COUNT(d->name), (const wchar_t*)base);
                    if (!P->loading) gr_name_follow(P, t, *(const GrObjId*)obj, old);
                }
                break;
            }
            wcsncpy((wchar_t*)base, text, cap - 1);
            ((wchar_t*)base)[cap - 1] = 0;
            break;
        }
        case GR_P_STR: {
            /* Any length: the old text goes once the new one is kept */
            const size_t n = wcslen(text);
            wchar_t* s = n ? (wchar_t*)malloc((n + 1) * sizeof(wchar_t)) : NULL;
            if (n && !s) { swprintf(P->error, 160, L"Out of memory"); return false; }
            if (s) wmemcpy(s, text, n + 1);
            free(*(wchar_t**)base);
            *(wchar_t**)base = s;
            break;
        }
        case GR_P_BOOL: *(bool*)base = !_wcsicmp(text, L"true") || !_wcsicmp(text, L"on") || !wcscmp(text, L"1"); break;
        case GR_P_COLOR: {
            const wchar_t* h = text[0] == L'#' ? text + 1 : text;
            uint32_t v = (uint32_t)wcstoul(h, NULL, 16);
            if (wcslen(h) <= 6) v |= 0xFF000000u;
            *(uint32_t*)base = v;
            break;
        }
        case GR_P_ENUM: {
            int v = -1;
            for (int i = 0; i < p->count; ++i) {
                wchar_t w[32];
                swprintf(w, 32, L"%hs", p->names[i]);
                if (!_wcsicmp(w, text)) v = i;
            }
            if (v < 0) { if (iswdigit(text[0])) v = _wtoi(text); else { swprintf(P->error, 160, L"%hs: no value \"%ls\"", p->name, text); return false; } }
            *ip(obj, p) = GR_CLAMP(v, 0, p->count - 1);
            break;
        }
        case GR_P_RATE: {
            GrRate* r = (GrRate*)base;
            wchar_t* end;
            const double n = wcstod(text, &end);
            if (*end == L'/') { r->num = (uint32_t)n; r->den = (uint32_t)GR_MAX(1, _wtoi(end + 1)); }
            else if (n == floor(n)) { r->num = (uint32_t)n; r->den = 1; }
            else { r->num = (uint32_t)llround(n * 1000.0); r->den = 1000; }
            break;
        }
        case GR_P_ID: {
            GrObjId v = iswdigit(text[0]) ? (GrObjId)wcstoul(text, NULL, 10) : id_by_name(P, text);
            if (!v && text[0] && !iswdigit(text[0])) { swprintf(P->error, 160, L"%hs: nothing called \"%ls\"", p->name, text); return false; }
            const uint32_t was = *(uint32_t*)base;
            if (t == GR_OBJ_LAYER && p->off == offsetof(GrLayer, parent) && !parent_ok(P, (const GrLayer*)obj, v)) {
                swprintf(P->error, 160, L"parent: not a group this layer can go into");
                return false;
            }
            *(uint32_t*)base = v;
            if (nests_scenes(t, p) && has_cycle(P)) {
                *(uint32_t*)base = was;
                swprintf(P->error, 160, L"%hs: a scene would end up inside itself", p->name);
                return false;
            }
            break;
        }
        default:
            gr_prop_set_num(P, t, obj, p, wcstod(text, NULL));
            return true;
    }
    touch(P, t, *(const GrObjId*)obj);
    return true;
}

/* ---- The production ------------------------------------------------------------------------------ */

void gr_prod_init(GrProduction* P) {
    memset(P, 0, sizeof *P);
    P->next_id = 1;
}

static void free_source(GrSource* s) { gr_vec_free(&s->fields); gr_vec_free(&s->marks); gr_vec_free(&s->spares); free(s->curves); s->curves = NULL; }

GrCurve* gr_src_curves(GrSource* s) {
    if (!s->curves) s->curves = (GrCurve*)calloc(GR_CURVES, sizeof(GrCurve));
    return s->curves;
}

void gr_src_grade(const GrSource* s, GrGrade* out) {
    out->lv = s->grade;
    if (s->curves) memcpy(out->curve, s->curves, sizeof out->curve);
    else memset(out->curve, 0, sizeof out->curve);
}
void gr_track_free(GrTrack* t) { gr_vec_free(&t->keys); }
static void free_task(GrTask* t) {
    gr_vec_free(&t->params);
    gr_vec_free(&t->steps);
    for (size_t i = 0; i < t->tracks.count; ++i) gr_track_free(&t->tracks.items[i]);
    gr_vec_free(&t->tracks);
    gr_vec_free(&t->signals);
}

/* ---- A layer's own memory: its text, points, parameters and bindings ---- */
static void layer_free(GrLayer* l) {
    free(l->text);
    l->text = NULL;
    gr_vec_free(&l->pts);
    gr_vec_free(&l->params);
    gr_vec_free(&l->binds);
}
static void free_layers(GrScene* sc) {
    for (size_t i = 0; i < sc->layers.count; ++i) layer_free(&sc->layers.items[i]);
    gr_vec_free(&sc->layers);
}
static void free_scene(GrScene* sc) { free_layers(sc); gr_vec_free(&sc->guides); gr_vec_free(&sc->params); }

#define VEC_COPY(dst, src) do { (dst)->items = NULL; (dst)->count = (dst)->cap = 0; \
        if ((src)->count && gr_vec_reserve((dst), (src)->count)) { memcpy((dst)->items, (src)->items, (src)->count * sizeof *(src)->items); (dst)->count = (src)->count; } \
        else if ((src)->count) ok = false; } while (0)
/* dst = src with memory of its own; false: out of memory (dst then holds what could be copied) */
static bool layer_clone(GrLayer* dst, const GrLayer* src) {
    bool ok = true;
    *dst = *src;
    dst->text = NULL;
    if (src->text) {
        const size_t n = wcslen(src->text) + 1;
        if ((dst->text = (wchar_t*)malloc(n * sizeof(wchar_t))) != NULL) wmemcpy(dst->text, src->text, n); else ok = false;
    }
    VEC_COPY(&dst->pts, &src->pts);
    VEC_COPY(&dst->params, &src->params);
    VEC_COPY(&dst->binds, &src->binds);
    return ok;
}

void gr_layer_defaults(GrLayer* l) {
    memset(l, 0, sizeof *l);
    l->opacity = 1.0f;
    l->visible = true;
    l->key_color = 0xFF00B140u;
    l->key_tol = 0.3f;
    l->in_ms = l->out_ms = 300.0f;
    l->fill = (GrPaint){ GR_PAINT_SOLID, 0xFFFFFFFFu, 90.0f, 0.5f, 0.5f, 1.0f, 2, { { 0.0f, 0xFFFFFFFFu }, { 1.0f, 0xFF000000u } } };
    l->stroke.paint = (GrPaint){ GR_PAINT_NONE, 0xFF000000u, 90.0f, 0.5f, 0.5f, 1.0f, 2, { { 0.0f, 0xFFFFFFFFu }, { 1.0f, 0xFF000000u } } };
    l->stroke.width = 4.0f;
    l->stroke.align = GR_STROKE_CENTER;
    l->stroke.miter = 4.0f;
    l->sides = 5;
    l->inner = 0.5f;
    /* As design tools start them: shadows multiply in black from up-left, glows screen in white */
    for (int i = 0; i < GR_FX_KINDS; ++i) {
        const bool glow = i == GR_FX_GLOW || i == GR_FX_INNER_GLOW;
        l->fx[i] = (GrEffect){ false, glow ? 0xFFFFFFFFu : 0xFF000000u, 0.75f, glow ? GR_BLEND_SCREEN : GR_BLEND_MULTIPLY, 120.0f, glow ? 0.0f : 8.0f, glow ? 16.0f : 12.0f, 0.0f };
    }
    wcscpy(l->font, L"Segoe UI");
    l->font_size = 64.0f;
    l->line = 1.2f;
    l->weight = 600;
    l->repeat = 1;
}

void gr_prod_free(GrProduction* P) {
    for (size_t i = 0; i < P->sources.count; ++i) free_source(&P->sources.items[i]);
    for (size_t i = 0; i < P->scenes.count; ++i) free_scene(&P->scenes.items[i]);
    for (size_t i = 0; i < P->tasks.count; ++i) free_task(&P->tasks.items[i]);
    free(P->idx);
    free(P->names);
    gr_vec_free(&P->sources); gr_vec_free(&P->scenes); gr_vec_free(&P->banks); gr_vec_free(&P->tasks); gr_vec_free(&P->runs); gr_vec_free(&P->anims);
    void (*cb)(void*, GrObjType, GrObjId) = P->changed;
    void* ctx = P->ctx;
    gr_prod_init(P);
    P->changed = cb;
    P->ctx = ctx;
}

static GrObjId new_id(GrProduction* P) { return P->next_id++; }

static void copy_name(wchar_t* dst, size_t cap, const wchar_t* src) {
    wcsncpy(dst, src ? src : L"", cap - 1);
    dst[cap - 1] = 0;
}

/* ---- Lookups ------------------------------------------------------------------------------------- */

#define GLOBAL 0x80000000u                      /* a names entry for a layer by its name alone */

static bool idx_put(GrProduction* P, GrObjId id, GrObjType t, uint32_t a, uint32_t b) {
    if (id >= P->idx_cap) {
        const uint32_t cap = GR_MAX(id + 1u, P->idx_cap * 2u);
        struct GrIdx* q = (struct GrIdx*)realloc(P->idx, (size_t)cap * sizeof *q);
        if (!q) return false;
        memset(q + P->idx_cap, 0, (size_t)(cap - P->idx_cap) * sizeof *q);
        P->idx = q;
        P->idx_cap = cap;
    }
    P->idx[id] = (struct GrIdx){ (uint8_t)(t + 1), a, b };
    return true;
}

static const struct GrIdx* idx_of(const GrProduction* P, GrObjId id, GrObjType t) {
    return id && id < P->idx_cap && P->idx[id].type == t + 1 ? &P->idx[id] : NULL;
}

static uint32_t name_hash(GrObjType t, GrObjId parent, const wchar_t* s) {
    uint32_t h = (2166136261u ^ (uint32_t)t) * 16777619u ^ parent * 2654435761u;
    for (; *s; ++s) { h ^= (uint32_t)*s; h *= 16777619u; }
    return h;
}

/* What a names entry stands for: its type, its parent (a layer's scene; 0 for others and for global entries), its name */
static const wchar_t* entry_of(const GrProduction* P, uint32_t e, GrObjType* t, GrObjId* parent) {
    const GrObjId id = e & ~GLOBAL;
    const struct GrIdx* x = id < P->idx_cap ? &P->idx[id] : NULL;
    if (!x || !x->type) return NULL;
    *t = (GrObjType)(x->type - 1);
    *parent = 0;
    switch (*t) {
        case GR_OBJ_SOURCE: return P->sources.items[x->a].name;
        case GR_OBJ_SCENE:  return P->scenes.items[x->a].name;
        case GR_OBJ_LAYER:  if (!(e & GLOBAL)) *parent = P->scenes.items[x->a].id; return P->scenes.items[x->a].layers.items[x->b].name;
        case GR_OBJ_BANK:   return P->banks.items[x->a].name;
        default:            return P->tasks.items[x->a].name;
    }
}

static uint32_t name_get(const GrProduction* P, GrObjType t, GrObjId parent, const wchar_t* name, bool global) {
    if (!P->names_cap) return 0;
    const uint32_t mask = P->names_cap - 1u;
    for (uint32_t i = name_hash(t, global ? 0u : parent, name) & mask;; i = (i + 1u) & mask) {
        const uint32_t e = P->names[i];
        if (!e) return 0;
        GrObjType et;
        GrObjId ep;
        const wchar_t* en = entry_of(P, e, &et, &ep);
        if (en && et == t && ep == parent && (global == ((e & GLOBAL) != 0)) && !wcscmp(en, name)) return e & ~GLOBAL;
    }
}

static void names_rebuild(GrProduction* P);

static void names_put(GrProduction* P, GrObjId id, GrObjType t, GrObjId parent, const wchar_t* name, bool global) {
    if ((P->names_used + 1u) * 2u > P->names_cap) { names_rebuild(P); return; }     /* rebuilt with it in */
    if (global && name_get(P, t, 0, name, true)) return;                            /* the first of that name keeps it */
    const uint32_t mask = P->names_cap - 1u;
    uint32_t i = name_hash(t, global ? 0u : parent, name) & mask;
    while (P->names[i]) i = (i + 1u) & mask;
    P->names[i] = id | (global ? GLOBAL : 0u);
    P->names_used++;
}

static void names_rebuild(GrProduction* P) {
    size_t n = P->sources.count + P->scenes.count + P->banks.count + P->tasks.count;
    for (size_t i = 0; i < P->scenes.count; ++i) n += 2u * P->scenes.items[i].layers.count;
    uint32_t cap = 64;
    while (cap < n * 2u + 2u) cap *= 2u;
    if (cap != P->names_cap) {
        uint32_t* q = (uint32_t*)realloc(P->names, (size_t)cap * sizeof(uint32_t));
        if (!q) return;
        P->names = q;
        P->names_cap = cap;
    }
    memset(P->names, 0, (size_t)cap * sizeof(uint32_t));
    P->names_used = 0;
    for (size_t i = 0; i < P->sources.count; ++i) names_put(P, P->sources.items[i].id, GR_OBJ_SOURCE, 0, P->sources.items[i].name, false);
    /* a draft is found through its scene, never by name: the name stays the scene's */
    for (size_t i = 0; i < P->scenes.count; ++i) if (!P->scenes.items[i].draft_of) names_put(P, P->scenes.items[i].id, GR_OBJ_SCENE, 0, P->scenes.items[i].name, false);
    for (size_t i = 0; i < P->scenes.count; ++i)
        for (size_t k = 0; k < P->scenes.items[i].layers.count; ++k) {
            const GrLayer* l = &P->scenes.items[i].layers.items[k];
            names_put(P, l->id, GR_OBJ_LAYER, P->scenes.items[i].id, l->name, false);
            if (!P->scenes.items[i].draft_of) names_put(P, l->id, GR_OBJ_LAYER, 0, l->name, true);
        }
    for (size_t i = 0; i < P->banks.count; ++i) names_put(P, P->banks.items[i].id, GR_OBJ_BANK, 0, P->banks.items[i].name, false);
    for (size_t i = 0; i < P->tasks.count; ++i) names_put(P, P->tasks.items[i].id, GR_OBJ_TASK, 0, P->tasks.items[i].name, false);
}

static void reindex(GrProduction* P) {
    if (P->idx) memset(P->idx, 0, (size_t)P->idx_cap * sizeof *P->idx);
    P->indexed = true;
    for (size_t i = 0; i < P->sources.count; ++i) idx_put(P, P->sources.items[i].id, GR_OBJ_SOURCE, (uint32_t)i, 0);
    for (size_t i = 0; i < P->scenes.count; ++i) {
        idx_put(P, P->scenes.items[i].id, GR_OBJ_SCENE, (uint32_t)i, 0);
        for (size_t k = 0; k < P->scenes.items[i].layers.count; ++k) idx_put(P, P->scenes.items[i].layers.items[k].id, GR_OBJ_LAYER, (uint32_t)i, (uint32_t)k);
    }
    for (size_t i = 0; i < P->banks.count; ++i) idx_put(P, P->banks.items[i].id, GR_OBJ_BANK, (uint32_t)i, 0);
    for (size_t i = 0; i < P->tasks.count; ++i) idx_put(P, P->tasks.items[i].id, GR_OBJ_TASK, (uint32_t)i, 0);
    names_rebuild(P);
}

static void ensure(GrProduction* P) { if (!P->indexed) reindex(P); }
static void stale(GrProduction* P) { P->indexed = false; }

/* A new object, kept in the lookups while they are current (otherwise they are rebuilt anyway) */
static void added(GrProduction* P, GrObjId id, GrObjType t, uint32_t a, uint32_t b, GrObjId parent, const wchar_t* name) {
    if (!P->indexed) return;
    if (!idx_put(P, id, t, a, b)) { stale(P); return; }
    names_put(P, id, t, parent, name, false);
    if (t == GR_OBJ_LAYER && !P->scenes.items[a].draft_of) names_put(P, id, t, 0, name, true);
}

/* ---- Sources ------------------------------------------------------------------------------------- */

GrSource* gr_src_add(GrProduction* P, GrSrcKind kind, const wchar_t* name) {
    GrSource s;
    memset(&s, 0, sizeof s);
    s.id = new_id(P);
    s.kind = kind;
    copy_name(s.name, GR_COUNT(s.name), name);
    s.color = 0xFF8A69F8u;
    s.replay_secs = 60.0f;
    s.replay_speed = 0.5f;
    s.play_mark = -1;
    s.fps = (GrRate){ 0, 1 };
    gr_levels_default(&s.grade);
    gr_strip_defaults(&s.fx);
    s.mix_afv = true;
    if (!gr_vec_push(&P->sources, s)) { swprintf(P->error, 160, L"Out of memory"); return NULL; }
    added(P, s.id, GR_OBJ_SOURCE, (uint32_t)(P->sources.count - 1), 0, 0, s.name);
    touch(P, GR_OBJ_SOURCE, s.id);
    return &P->sources.items[P->sources.count - 1];
}

GrSource* gr_src_get(GrProduction* P, GrObjId id) {
    ensure(P);
    const struct GrIdx* x = idx_of(P, id, GR_OBJ_SOURCE);
    return x ? &P->sources.items[x->a] : NULL;
}

GrSource* gr_src_find(GrProduction* P, const wchar_t* name) { ensure(P); return gr_src_get(P, name_get(P, GR_OBJ_SOURCE, 0, name, false)); }

void gr_src_remove(GrProduction* P, GrObjId id) {
    for (size_t k = 0; k < P->scenes.count; ++k) {
        GrScene* sc = &P->scenes.items[k];
        size_t o = 0;
        for (size_t i = 0; i < sc->layers.count; ++i) { if (sc->layers.items[i].kind == GR_LK_SOURCE && sc->layers.items[i].source == id) layer_free(&sc->layers.items[i]); else sc->layers.items[o++] = sc->layers.items[i]; }
        sc->layers.count = o;
    }
    for (size_t i = 0; i < P->sources.count; ++i) {
        GrSource* s = &P->sources.items[i];
        size_t o = 0;
        for (size_t k = 0; k < s->spares.count; ++k) if (s->spares.items[k] != id) s->spares.items[o++] = s->spares.items[k];
        s->spares.count = o;
        if (s->using_spare == id) s->using_spare = 0;
        if (s->replay_of == id) s->replay_of = 0;
    }
    for (size_t i = 0; i < P->sources.count; ++i)
        if (P->sources.items[i].id == id) {
            free_source(&P->sources.items[i]);
            memmove(&P->sources.items[i], &P->sources.items[i + 1], (P->sources.count - i - 1) * sizeof(GrSource));
            P->sources.count--;
            break;
        }
    stale(P);
    touch(P, GR_OBJ_SOURCE, id);
}

GrSource* gr_src_live(GrProduction* P, GrObjId id) {
    GrSource* s = gr_src_get(P, id);
    if (s && s->using_spare) { GrSource* sp = gr_src_get(P, s->using_spare); if (sp) return sp; }
    return s;
}

static bool present(GrProduction* P, const GrSource* s) {
    switch (s->kind) {
        case GR_SRC_DEVICE: return s->res != 0;
        case GR_SRC_FILE:   return s->res != 0;          /* found by gr_prod_resolve: never a disk call while drawing */
        case GR_SRC_SCENE:  return gr_scene_get(P, s->scene) != NULL;
        default:            return true;
    }
}

bool gr_src_field(GrProduction* P, GrSource* s, const char* key, const wchar_t* value) {
    for (size_t i = 0; i < s->fields.count; ++i)
        if (!strcmp(s->fields.items[i].key, key)) { copy_name(s->fields.items[i].value, GR_COUNT(s->fields.items[i].value), value); touch(P, GR_OBJ_SOURCE, s->id); return true; }
    GrField f;
    memset(&f, 0, sizeof f);
    strncpy(f.key, key, sizeof f.key - 1);
    copy_name(f.value, GR_COUNT(f.value), value);
    if (!gr_vec_push(&s->fields, f)) return false;
    touch(P, GR_OBJ_SOURCE, s->id);
    return true;
}

const wchar_t* gr_src_field_get(const GrSource* s, const char* key) {
    for (size_t i = 0; i < s->fields.count; ++i) if (!strcmp(s->fields.items[i].key, key)) return s->fields.items[i].value;
    return L"";
}

/* ---- Scenes and layers --------------------------------------------------------------------------- */

GrScene* gr_scene_add(GrProduction* P, const wchar_t* name, int w, int h, GrRate fps) {
    GrScene sc;
    memset(&sc, 0, sizeof sc);
    sc.id = new_id(P);
    copy_name(sc.name, GR_COUNT(sc.name), name);
    sc.w = w > 0 ? w : 1920;
    sc.h = h > 0 ? h : 1080;
    sc.fps = fps.num && fps.den ? fps : (GrRate){ 60, 1 };
    sc.bg = 0xFF000000u;
    sc.sample_rate = 48000;
    if (!gr_vec_push(&P->scenes, sc)) { swprintf(P->error, 160, L"Out of memory"); return NULL; }
    added(P, sc.id, GR_OBJ_SCENE, (uint32_t)(P->scenes.count - 1), 0, 0, sc.name);
    touch(P, GR_OBJ_SCENE, sc.id);
    return &P->scenes.items[P->scenes.count - 1];
}

GrScene* gr_scene_get(GrProduction* P, GrObjId id) {
    ensure(P);
    const struct GrIdx* x = idx_of(P, id, GR_OBJ_SCENE);
    return x ? &P->scenes.items[x->a] : NULL;
}

GrScene* gr_scene_find(GrProduction* P, const wchar_t* name) { ensure(P); return gr_scene_get(P, name_get(P, GR_OBJ_SCENE, 0, name, false)); }

/* Old id to new, for groups copied with their content: sorted, looked up by halves */
typedef struct IdPair { GrObjId from, to; } IdPair;
static int cmp_pair(const void* a, const void* b) { const GrObjId x = ((const IdPair*)a)->from, y = ((const IdPair*)b)->from; return x < y ? -1 : x > y; }
static GrObjId pair_find(const IdPair* m, size_t n, GrObjId from) {
    size_t lo = 0, hi = n;
    while (lo < hi) { const size_t mid = (lo + hi) / 2; if (m[mid].from < from) lo = mid + 1; else hi = mid; }
    return lo < n && m[lo].from == from ? m[lo].to : 0;
}
/* copies[i] was made from orig[i] with a new id: each copy's parent becomes the copy of its parent (0 if
   that wasn't copied) */
static void remap_parents(GrLayer* copies, const GrLayer* orig, size_t n) {
    IdPair* m = (IdPair*)malloc((n ? n : 1) * sizeof *m);
    if (!m) { for (size_t i = 0; i < n; ++i) copies[i].parent = 0; return; }
    for (size_t i = 0; i < n; ++i) m[i] = (IdPair){ orig[i].id, copies[i].id };
    qsort(m, n, sizeof *m, cmp_pair);
    for (size_t i = 0; i < n; ++i) if (copies[i].parent) copies[i].parent = pair_find(m, n, copies[i].parent);
    free(m);
}

/* src's layers appended to dst's with new ids, groups pointing at their copies. origin: each copy remembers
   the layer it came from (a draft's). */
static void copy_layers(GrProduction* P, GrScene* dst, const GrScene* src, bool origin) {
    const size_t base = dst->layers.count, n = src->layers.count;
    if (!n || !gr_vec_reserve(&dst->layers, base + n)) return;
    for (size_t i = 0; i < n; ++i) {
        GrLayer* l = &dst->layers.items[base + i];
        layer_clone(l, &src->layers.items[i]);
        l->id = new_id(P);
        l->origin = origin ? src->layers.items[i].id : 0;
        if (!origin) l->tag[0] = 0;             /* an id is one thing's */
        dst->layers.count++;
    }
    remap_parents(dst->layers.items + base, src->layers.items, n);
}

static size_t mark_subtree(const GrScene* sc, GrObjId id, uint8_t* mark);
static bool contains(GrProduction* P, GrObjId outer, GrObjId inner, int depth);

/* ---- Copies, order, the clipboard ------------------------------------------------------------------ */

typedef bool (*NameTaken)(void* ctx, const wchar_t* name);
/* "Scene 1" copied: "Scene 1 copy", then "Scene 1 copy 2"...; a copy of a copy counts on from it */
static void copy_label(const wchar_t* from, NameTaken taken, void* ctx, wchar_t out[64]) {
    wchar_t base[64];
    copy_name(base, 64, from);
    size_t n = wcslen(base), d = n;
    while (d && iswdigit(base[d - 1])) d--;
    if (d < n && d > 5 && !wcsncmp(base + d - 6, L" copy ", 6)) base[d - 6] = 0;
    else if (n > 5 && !wcscmp(base + n - 5, L" copy")) base[n - 5] = 0;
    for (int k = 1; k < 100000; ++k) {
        wchar_t tail[16];
        if (k == 1) wcscpy(tail, L" copy"); else swprintf(tail, 16, L" copy %d", k);
        const size_t room = 63 - wcslen(tail);
        wchar_t cut[64];
        copy_name(cut, GR_MIN(room + 1, (size_t)64), base);
        swprintf(out, 64, L"%ls%ls", cut, tail);
        if (!taken(ctx, out)) return;
    }
}
static bool scene_taken(void* P, const wchar_t* n) { return gr_scene_find((GrProduction*)P, n) != NULL; }
static bool task_taken(void* P, const wchar_t* n) { return gr_task_find((GrProduction*)P, n) != NULL; }
static bool layer_taken(void* sc, const wchar_t* n) {
    const GrScene* s = (const GrScene*)sc;
    for (size_t i = 0; i < s->layers.count; ++i) if (!wcscmp(s->layers.items[i].name, n)) return true;
    return false;
}

void gr_scene_place(GrProduction* P, GrObjId id, GrObjId before) {
    size_t i = 0, t = P->scenes.count;
    while (i < P->scenes.count && P->scenes.items[i].id != id) i++;
    if (i == P->scenes.count || id == before) return;
    for (size_t k = 0; before && k < P->scenes.count; ++k) if (P->scenes.items[k].id == before) t = k;
    if (t > i) t--;
    if (t == i) return;
    const GrScene s = P->scenes.items[i];
    if (t > i) memmove(&P->scenes.items[i], &P->scenes.items[i + 1], (t - i) * sizeof s);
    else memmove(&P->scenes.items[t + 1], &P->scenes.items[t], (i - t) * sizeof s);
    P->scenes.items[t] = s;
    stale(P);
    touch(P, GR_OBJ_SCENE, id);
}

void gr_task_place(GrProduction* P, GrObjId id, GrObjId before) {
    size_t i = 0, t = P->tasks.count;
    while (i < P->tasks.count && P->tasks.items[i].id != id) i++;
    if (i == P->tasks.count || id == before) return;
    for (size_t k = 0; before && k < P->tasks.count; ++k) if (P->tasks.items[k].id == before) t = k;
    if (t > i) t--;
    if (t == i) return;
    const GrTask s = P->tasks.items[i];
    if (t > i) memmove(&P->tasks.items[i], &P->tasks.items[i + 1], (t - i) * sizeof s);
    else memmove(&P->tasks.items[t + 1], &P->tasks.items[t], (i - t) * sizeof s);
    P->tasks.items[t] = s;
    stale(P);
    touch(P, GR_OBJ_TASK, id);
}

bool gr_scene_on_air(const GrProduction* P, GrObjId id) {
    for (size_t i = 0; id && i < P->banks.count; ++i) {
        const GrBank* b = &P->banks.items[i];
        if (b->program == id || (b->running && (b->from == id || b->to == id))) return true;
    }
    return false;
}

GrTask* gr_task_dup(GrProduction* P, GrObjId id) {
    const GrTask* src = gr_task_get(P, id);
    if (!src) return NULL;
    wchar_t name[64];
    copy_label(src->name, task_taken, P, name);
    const size_t at = (size_t)(src - P->tasks.items);
    const GrObjId after = at + 1 < P->tasks.count ? P->tasks.items[at + 1].id : 0;
    GrTask* d = gr_task_add(P, name);
    if (!d) return NULL;
    src = &P->tasks.items[at];
    bool ok = true;
    d->scene = src->scene;
    d->loop = src->loop;
    VEC_COPY(&d->params, &src->params);
    VEC_COPY(&d->steps, &src->steps);
    VEC_COPY(&d->tracks, &src->tracks);
    for (size_t i = 0; i < d->tracks.count; ++i) VEC_COPY(&d->tracks.items[i].keys, &src->tracks.items[i].keys);
    /* what sets the original off doesn't set the copy off too: the same key would run both */
    const GrObjId nid = d->id;
    if (!ok) { gr_task_remove(P, nid); swprintf(P->error, 160, L"Out of memory"); return NULL; }
    if (after) gr_task_place(P, nid, after);
    touch(P, GR_OBJ_TASK, nid);
    return gr_task_get(P, nid);
}

void gr_layerclip_free(GrLayerClip* c) {
    for (size_t i = 0; i < c->layers.count; ++i) layer_free(&c->layers.items[i]);
    gr_vec_free(&c->layers);
    c->scene = 0;
}

size_t gr_layers_copy(GrScene* sc, const GrObjId* ids, size_t n, GrLayerClip* out) {
    gr_layerclip_free(out);
    if (!sc || !sc->layers.count) return 0;
    uint8_t* mark = (uint8_t*)calloc(sc->layers.count, 1);
    if (!mark) return 0;
    for (size_t k = 0; k < n; ++k) mark_subtree(sc, ids[k], mark);
    out->scene = sc->draft_of ? sc->draft_of : sc->id;
    for (size_t i = 0; i < sc->layers.count; ++i) {
        if (!mark[i]) continue;
        GrLayer l;
        layer_clone(&l, &sc->layers.items[i]);
        /* one whose group isn't copied too stands on the canvas, where it is seen */
        size_t pi;
        if (l.parent && gr_layer_get(sc, l.parent, &pi) && !mark[pi]) {
            for (const GrLayer* g = &sc->layers.items[pi]; g; g = g->parent ? gr_layer_get(sc, g->parent, NULL) : NULL) { l.x += g->x; l.y += g->y; }
        }
        if (!gr_vec_push(&out->layers, l)) layer_free(&l);
    }
    free(mark);
    return out->layers.count;
}

size_t gr_layers_paste(GrProduction* P, GrScene* sc, const GrLayerClip* c, GrObjId above, GrObjId* roots, size_t cap) {
    if (!sc || !c->layers.count) return 0;
    const bool home = (sc->draft_of ? sc->draft_of : sc->id) == c->scene;
    const size_t n = c->layers.count;
    GrLayer* copies = (GrLayer*)malloc(n * sizeof *copies), *orig = (GrLayer*)malloc(n * sizeof *orig);
    size_t m = 0, made = 0;
    if (!copies || !orig || !gr_vec_reserve(&sc->layers, sc->layers.count + n)) { free(copies); free(orig); swprintf(P->error, 160, L"Out of memory"); return 0; }
    for (size_t i = 0; i < n; ++i) {
        const GrLayer* l = &c->layers.items[i];
        if (l->kind == GR_LK_SOURCE) {
            const GrSource* s = gr_src_get(P, l->source);
            if (!s) { swprintf(P->error, 160, L"\"%ls\" shows a source that is gone", l->name); continue; }
            if (s->kind == GR_SRC_SCENE && (contains(P, s->scene, sc->id, 0) || (sc->draft_of && contains(P, s->scene, sc->draft_of, 0)))) {
                swprintf(P->error, 160, L"\"%ls\" shows this scene: it cannot go inside it", s->name);
                continue;
            }
        }
        orig[m] = *l;
        layer_clone(&copies[m], l);
        copies[m].id = new_id(P);
        copies[m].origin = 0;
        copies[m].tag[0] = 0;
        m++;
    }
    remap_parents(copies, orig, m);
    /* its place among the layers: above `above`, inside the group that one is in */
    size_t ai = 0;
    const GrLayer* al = above ? gr_layer_get(sc, above, &ai) : NULL;
    const GrObjId parent = al ? al->parent : 0;
    float ox = 0.0f, oy = 0.0f;
    for (const GrLayer* g = parent ? gr_layer_get(sc, parent, NULL) : NULL; g; g = g->parent ? gr_layer_get(sc, g->parent, NULL) : NULL) { ox += g->x; oy += g->y; }
    size_t at = al ? ai + 1 : sc->layers.count;
    for (size_t i = 0; i < m; ++i) {
        GrLayer* l = &copies[i];
        if (!l->parent) {
            l->parent = parent;
            l->x -= ox;
            l->y -= oy;
            if (home) { l->x += 20.0f; l->y += 20.0f; }        /* where it can be told from the original */
            if (layer_taken(sc, l->name)) { wchar_t name[64]; copy_label(l->name, layer_taken, sc, name); copy_name(l->name, GR_COUNT(l->name), name); }
            if (made < cap) roots[made] = l->id;
            made++;
        }
        memmove(&sc->layers.items[at + 1], &sc->layers.items[at], (sc->layers.count - at) * sizeof(GrLayer));
        sc->layers.items[at++] = *l;
        sc->layers.count++;
    }
    free(copies);
    free(orig);
    if (m) { stale(P); touch(P, GR_OBJ_SCENE, sc->id); }
    return GR_MIN(made, cap);
}

GrScene* gr_scene_dup(GrProduction* P, GrObjId id) {
    GrScene* src = gr_scene_get(P, id);
    if (!src) return NULL;
    wchar_t name[64];
    copy_label(src->name, scene_taken, P, name);
    const size_t at = (size_t)(src - P->scenes.items);
    const GrObjId self = src->draft_of ? src->draft_of : id;
    GrObjId after = 0;                                  /* it goes right after the original */
    for (size_t i = 0; i + 1 < P->scenes.count; ++i) if (P->scenes.items[i].id == self) after = P->scenes.items[i + 1].id;
    GrScene* d = gr_scene_add(P, name, src->w, src->h, src->fps);
    if (!d) return NULL;
    src = &P->scenes.items[at];                         /* the array may have moved */
    d->bg = src->bg;
    d->sample_rate = src->sample_rate;
    copy_layers(P, d, src, false);
    for (size_t i = 0; i < src->guides.count; ++i) gr_vec_push(&d->guides, src->guides.items[i]);
    for (size_t i = 0; i < src->params.count; ++i) gr_vec_push(&d->params, src->params.items[i]);
    const GrObjId nid = d->id;
    stale(P);
    if (after) gr_scene_place(P, nid, after);
    touch(P, GR_OBJ_SCENE, nid);
    return gr_scene_get(P, nid);
}

void gr_scene_remove(GrProduction* P, GrObjId id) {
    /* its draft goes with it */
    for (size_t i = 0; i < P->scenes.count; ++i) if (P->scenes.items[i].draft_of == id) { gr_scene_remove(P, P->scenes.items[i].id); break; }
    for (size_t i = 0; i < P->sources.count; ++i) if (P->sources.items[i].kind == GR_SRC_SCENE && P->sources.items[i].scene == id) P->sources.items[i].scene = 0;
    for (size_t i = 0; i < P->banks.count; ++i) {
        GrBank* b = &P->banks.items[i];
        if (b->program == id) b->program = 0;
        if (b->preview == id) b->preview = 0;
        if (b->running && (b->from == id || b->to == id)) b->running = false;
    }
    for (size_t i = 0; i < P->scenes.count; ++i)
        if (P->scenes.items[i].id == id) {
            free_scene(&P->scenes.items[i]);
            memmove(&P->scenes.items[i], &P->scenes.items[i + 1], (P->scenes.count - i - 1) * sizeof(GrScene));
            P->scenes.count--;
            break;
        }
    /* tasks made for it are for none in particular now; those it set off by coming on air, not any more */
    for (size_t i = 0; i < P->tasks.count; ++i) {
        GrTask* t = &P->tasks.items[i];
        if (t->scene == id) t->scene = 0;
        for (size_t k = t->signals.count; k-- > 0;) if (t->signals.items[k].kind == GR_SIG_AIR && t->signals.items[k].a == id) gr_vec_remove(&t->signals, k);
    }
    stale(P);
    touch(P, GR_OBJ_SCENE, id);
}

/* The scene a layer of `sc` shows, or NULL */
static const GrScene* nested(GrProduction* P, const GrScene* sc, size_t i) {
    const GrSource* s = gr_src_get(P, sc->layers.items[i].source);
    return s && s->kind == GR_SRC_SCENE ? gr_scene_get(P, s->scene) : NULL;
}

static size_t scene_index(const GrProduction* P, const GrScene* sc) { return (size_t)(sc - P->scenes.items); }

/* Depth first over the scenes shown inside scenes, each scene once: linear in scenes and layers, whatever
   the nesting. With `target`: does `from` show it at any depth. Without (from NULL): is there a loop. */
static bool walk_scenes(GrProduction* P, const GrScene* from, const GrScene* target) {
    const size_t n = P->scenes.count;
    if (!n) return false;
    uint8_t* mark = (uint8_t*)calloc(n, 1);                 /* 0 unseen, 1 on the path, 2 done */
    typedef struct Frame { const GrScene* sc; size_t next; } Frame;
    Frame* stack = (Frame*)malloc(n * sizeof(Frame));
    bool found = false;
    if (!mark || !stack) { free(mark); free(stack); return true; }   /* no memory: refuse, never risk a loop */
    for (size_t root = 0; root < n && !found; ++root) {
        const GrScene* start = from ? from : &P->scenes.items[root];
        if (mark[scene_index(P, start)]) { if (from) break; continue; }
        size_t top = 0;
        stack[top++] = (Frame){ start, 0 };
        mark[scene_index(P, start)] = 1;
        while (top && !found) {
            Frame* f = &stack[top - 1];
            if (f->next >= f->sc->layers.count) { mark[scene_index(P, f->sc)] = 2; top--; continue; }
            const GrScene* in = nested(P, f->sc, f->next++);
            if (!in) continue;
            if (target && in == target) { found = true; break; }
            const uint8_t m = mark[scene_index(P, in)];
            if (m == 1 && !target) { found = true; break; }  /* back on the path: a loop */
            if (m) continue;
            mark[scene_index(P, in)] = 1;
            stack[top++] = (Frame){ in, 0 };
        }
        if (from) break;
    }
    free(mark);
    free(stack);
    return found;
}

static bool has_cycle(GrProduction* P) { return walk_scenes(P, NULL, NULL); }

/* Does scene `outer` show scene `inner`, at any depth? */
static bool contains(GrProduction* P, GrObjId outer, GrObjId inner, int depth) {
    (void)depth;
    if (outer == inner) return true;
    const GrScene* a = gr_scene_get(P, outer), *b = gr_scene_get(P, inner);
    return a && b && walk_scenes(P, a, b);
}

GrLayer* gr_layer_add(GrProduction* P, GrScene* sc, GrObjId source) {
    const GrSource* s = gr_src_get(P, source);
    if (!s) { swprintf(P->error, 160, L"No such source"); return NULL; }
    /* A draft is checked as the scene it will become */
    if (s->kind == GR_SRC_SCENE && (contains(P, s->scene, sc->id, 0) || (sc->draft_of && contains(P, s->scene, sc->draft_of, 0)))) {
        swprintf(P->error, 160, L"\"%ls\" shows this scene: it cannot go inside it", s->name);
        return NULL;
    }
    if (s->kind == GR_SRC_SCENE) { const GrScene* in = gr_scene_get(P, s->scene); if (in && in->draft_of) { swprintf(P->error, 160, L"A draft is never shown inside a scene"); return NULL; } }
    GrLayer l;
    gr_layer_defaults(&l);
    l.id = new_id(P);
    l.source = source;
    copy_name(l.name, GR_COUNT(l.name), s->name);
    /* Its own shape, fitted inside the canvas and centred; titles keep to theirs */
    float sw = (float)s->w, sh = (float)s->h;
    if (s->kind == GR_SRC_SCENE) { const GrScene* in = gr_scene_get(P, s->scene); if (in) { sw = (float)in->w; sh = (float)in->h; } }
    if (s->kind == GR_SRC_TITLE) {
        static const float kH[GR_TITLE_KINDS] = { 0.16f, 1.0f, 0.07f, 0.08f, 0.07f, 0.1f };
        static const float kW[GR_TITLE_KINDS] = { 0.55f, 1.0f, 1.0f, 0.3f, 0.12f, 0.1f };
        l.w = roundf(sc->w * kW[s->title]); l.h = roundf(sc->h * kH[s->title]);
        l.x = s->title == GR_TITLE_FULL || s->title == GR_TITLE_TICKER ? 0.0f : roundf(sc->w * 0.06f);
        l.y = s->title == GR_TITLE_FULL ? 0.0f : s->title == GR_TITLE_TICKER ? sc->h - l.h : s->title == GR_TITLE_LOWER_THIRD ? roundf(sc->h * 0.74f) : roundf(sc->h * 0.06f);
        if (s->title == GR_TITLE_BUG || s->title == GR_TITLE_CLOCK) l.x = sc->w - l.w - roundf(sc->w * 0.04f);
    } else if (sw > 0.0f && sh > 0.0f) {
        const float k = fminf((float)sc->w / sw, (float)sc->h / sh);
        l.w = roundf(sw * k); l.h = roundf(sh * k);
        l.x = roundf((sc->w - l.w) * 0.5f); l.y = roundf((sc->h - l.h) * 0.5f);
    } else {
        l.w = (float)sc->w; l.h = (float)sc->h;
    }
    if (!gr_vec_push(&sc->layers, l)) { swprintf(P->error, 160, L"Out of memory"); return NULL; }
    added(P, l.id, GR_OBJ_LAYER, (uint32_t)(sc - P->scenes.items), (uint32_t)(sc->layers.count - 1), sc->id, l.name);
    touch(P, GR_OBJ_LAYER, l.id);
    return &sc->layers.items[sc->layers.count - 1];
}

GrLayer* gr_layer_get(GrScene* sc, GrObjId id, size_t* index) {
    for (size_t i = 0; sc && i < sc->layers.count; ++i) if (sc->layers.items[i].id == id) { if (index) *index = i; return &sc->layers.items[i]; }
    return NULL;
}

/* Marks the layers inside group `id` (at any depth) and itself, in one pass per level of the tree */
static size_t mark_subtree(const GrScene* sc, GrObjId id, uint8_t* mark) {
    const size_t count = sc->layers.count;
    size_t n = 0;
    bool groups = false;
    for (size_t i = 0; i < count; ++i) { if (sc->layers.items[i].id == id) { mark[i] = 1; n = 1; } groups |= sc->layers.items[i].parent != 0; }
    if (!n || !groups) return n;
    /* id to index, then each pass marks what sits in something marked: as many passes as the tree is deep */
    IdPair* m = (IdPair*)malloc(count * sizeof *m);
    if (!m) return n;
    for (size_t i = 0; i < count; ++i) m[i] = (IdPair){ sc->layers.items[i].id, (GrObjId)i };
    qsort(m, count, sizeof *m, cmp_pair);
    for (bool more = true; more;) {
        more = false;
        for (size_t i = 0; i < count; ++i) {
            const GrObjId par = sc->layers.items[i].parent;
            if (mark[i] || !par) continue;
            size_t lo = 0, hi = count;
            while (lo < hi) { const size_t mid = (lo + hi) / 2; if (m[mid].from < par) lo = mid + 1; else hi = mid; }
            if (lo < count && m[lo].from == par && mark[m[lo].to]) { mark[i] = 1; n++; more = true; }
        }
    }
    free(m);
    return n;
}

bool gr_layer_in(GrScene* sc, GrObjId id, GrObjId group) {
    /* Up from it: the chain of groups it is in (bounded by the layers, so a broken file can't loop) */
    const GrLayer* l = gr_layer_get(sc, id, NULL);
    for (size_t hops = 0; l && l->parent && hops <= sc->layers.count; ++hops) {
        if (l->parent == group) return true;
        l = gr_layer_get(sc, l->parent, NULL);
    }
    return false;
}

void gr_layer_remove(GrProduction* P, GrScene* sc, GrObjId id) {
    if (!sc || !sc->layers.count) return;
    uint8_t* mark = (uint8_t*)calloc(sc->layers.count, 1);
    if (!mark) return;
    /* A group goes with everything in it */
    if (mark_subtree(sc, id, mark)) {
        size_t o = 0;
        for (size_t i = 0; i < sc->layers.count; ++i) { if (mark[i]) layer_free(&sc->layers.items[i]); else sc->layers.items[o++] = sc->layers.items[i]; }
        sc->layers.count = o;
        stale(P);
        touch(P, GR_OBJ_LAYER, id);
    }
    free(mark);
}

void gr_layer_move(GrProduction* P, GrScene* sc, GrObjId id, int to) {
    size_t i;
    if (!gr_layer_get(sc, id, &i)) return;
    const size_t t = (size_t)GR_CLAMP(to, 0, (int)sc->layers.count - 1);
    if (t == i) return;
    const GrLayer l = sc->layers.items[i];
    if (t > i) memmove(&sc->layers.items[i], &sc->layers.items[i + 1], (t - i) * sizeof(GrLayer));
    else memmove(&sc->layers.items[t + 1], &sc->layers.items[t], (i - t) * sizeof(GrLayer));
    sc->layers.items[t] = l;
    stale(P);
    touch(P, GR_OBJ_LAYER, id);
}

/* ---- Elements: groups and their content ------------------------------------------------------------- */

/* The scene a layer is in, found through the index */
static GrScene* scene_of_layer(GrProduction* P, const GrLayer* l) {
    ensure(P);
    const struct GrIdx* x = idx_of(P, l->id, GR_OBJ_LAYER);
    return x ? &P->scenes.items[x->a] : NULL;
}

/* Can l go into `parent`: a group of its own scene, and not l itself nor anything inside l */
static bool parent_ok(GrProduction* P, const GrLayer* l, GrObjId parent) {
    if (!parent) return true;
    GrScene* sc = scene_of_layer(P, l);
    const GrLayer* g = sc ? gr_layer_get(sc, parent, NULL) : NULL;
    return g && g->kind == GR_LK_GROUP && parent != l->id && !gr_layer_in(sc, parent, l->id);
}

static void unique_name(const GrScene* sc, const wchar_t* base, wchar_t* out, size_t cap) {
    for (int n = 1;; ++n) {
        swprintf(out, cap, L"%ls %d", base, n);
        bool used = false;
        for (size_t i = 0; i < sc->layers.count && !used; ++i) used = !wcscmp(sc->layers.items[i].name, out);
        if (!used || n > 100000) return;
    }
}

GrLayer* gr_layer_add_kind(GrProduction* P, GrScene* sc, GrLayerKind kind, GrObjId parent, float x, float y, float w, float h) {
    if (!sc || kind <= GR_LK_SOURCE || kind >= GR_LK_KINDS) { swprintf(P->error, 160, L"Nothing to add"); return NULL; }
    if (parent) { const GrLayer* g = gr_layer_get(sc, parent, NULL); if (!g || g->kind != GR_LK_GROUP) { swprintf(P->error, 160, L"Not a group"); return NULL; } }
    GrLayer l;
    gr_layer_defaults(&l);
    l.id = new_id(P);
    l.kind = kind;
    l.parent = parent;
    l.x = x; l.y = y; l.w = fmaxf(1.0f, w); l.h = fmaxf(1.0f, h);
    unique_name(sc, gr_layer_kind_labels[kind], l.name, GR_COUNT(l.name));
    switch (kind) {
        case GR_LK_TEXT:
            l.fill.color = 0xFFFFFFFFu;
            l.font_size = fmaxf(8.0f, roundf(fminf(l.h * 0.7f, 96.0f)));
            gr_layer_set_text(P, &l, L"Text");
            break;
        case GR_LK_GROUP:
            l.fill.kind = GR_PAINT_NONE;
            break;
        default:
            l.fill.color = 0xFF8A69F8u;
            break;
    }
    if (!gr_vec_push(&sc->layers, l)) { layer_free(&l); swprintf(P->error, 160, L"Out of memory"); return NULL; }
    added(P, l.id, GR_OBJ_LAYER, (uint32_t)(sc - P->scenes.items), (uint32_t)(sc->layers.count - 1), sc->id, l.name);
    touch(P, GR_OBJ_LAYER, l.id);
    return &sc->layers.items[sc->layers.count - 1];
}

bool gr_layer_place(GrProduction* P, GrScene* sc, GrObjId id, GrObjId parent, GrObjId above) {
    size_t i, a = 0;
    GrLayer* l = gr_layer_get(sc, id, &i);
    if (!l) return false;
    if (parent) {
        const GrLayer* g = gr_layer_get(sc, parent, NULL);
        if (!g || g->kind != GR_LK_GROUP || parent == id || gr_layer_in(sc, parent, id)) { swprintf(P->error, 160, L"Not a group this can go into"); return false; }
    }
    if (above && (above == id || !gr_layer_get(sc, above, &a))) above = 0;
    l->parent = parent;
    /* Order among siblings is order in the list: just after `above`, or last of all (the top) */
    int to = (int)sc->layers.count - 1;
    if (above) to = a > i ? (int)a : (int)a + 1;
    gr_layer_move(P, sc, id, to);
    stale(P);
    touch(P, GR_OBJ_LAYER, id);
    return true;
}

GrLayer* gr_layer_group(GrProduction* P, GrScene* sc, const GrObjId* ids, size_t n) {
    if (!sc || !n) return NULL;
    /* The topmost decides where the group goes and what it is inside */
    size_t top = 0;
    bool any = false;
    for (size_t k = 0; k < n; ++k) { size_t i; if (gr_layer_get(sc, ids[k], &i) && (!any || i > top)) { top = i; any = true; } }
    if (!any) return NULL;
    const GrObjId parent = sc->layers.items[top].parent;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    size_t taken = 0;
    for (size_t i = 0; i < sc->layers.count; ++i) {
        const GrLayer* l = &sc->layers.items[i];
        bool chosen = false;
        for (size_t k = 0; k < n && !chosen; ++k) chosen = ids[k] == l->id;
        if (!chosen || l->parent != parent) continue;
        x0 = fminf(x0, l->x); y0 = fminf(y0, l->y); x1 = fmaxf(x1, l->x + l->w); y1 = fmaxf(y1, l->y + l->h);
        taken++;
    }
    if (!taken) return NULL;
    GrLayer* g = gr_layer_add_kind(P, sc, GR_LK_GROUP, parent, x0, y0, x1 - x0, y1 - y0);
    if (!g) return NULL;
    const GrObjId gid = g->id;
    for (size_t i = 0; i < sc->layers.count; ++i) {
        GrLayer* l = &sc->layers.items[i];
        bool chosen = false;
        for (size_t k = 0; k < n && !chosen; ++k) chosen = ids[k] == l->id;
        if (!chosen || l->parent != parent || l->id == gid) continue;
        l->parent = gid;
        l->x -= x0;
        l->y -= y0;
    }
    gr_layer_move(P, sc, gid, (int)top + 1);
    touch(P, GR_OBJ_LAYER, gid);
    return gr_layer_get(sc, gid, NULL);
}

void gr_layer_ungroup(GrProduction* P, GrScene* sc, GrObjId group) {
    size_t gi;
    GrLayer* gp = gr_layer_get(sc, group, &gi);
    if (!gp || gp->kind != GR_LK_GROUP) return;
    const GrLayer g = *gp;
    const float a = g.rot * 3.14159265f / 180.0f, ca = cosf(a), sa = sinf(a);
    const size_t count = sc->layers.count;
    uint8_t* was = (uint8_t*)calloc(count, 1);          /* its direct content */
    GrLayer* out = (GrLayer*)malloc(count * sizeof *out);
    if (!was || !out) { free(was); free(out); return; }
    /* Into the group's parent's space: turned about the group's centre, then moved by its corner */
    for (size_t i = 0; i < count; ++i) {
        GrLayer* l = &sc->layers.items[i];
        if (l->parent != group) continue;
        was[i] = 1;
        const float dx = l->x + l->w * 0.5f - g.w * 0.5f, dy = l->y + l->h * 0.5f - g.h * 0.5f;
        const float cx = g.x + g.w * 0.5f + dx * ca - dy * sa, cy = g.y + g.h * 0.5f + dx * sa + dy * ca;
        l->x = cx - l->w * 0.5f;
        l->y = cy - l->h * 0.5f;
        l->rot += g.rot;
        l->opacity *= g.opacity;
        l->parent = g.parent;
        l->visible = l->visible && g.visible;
    }
    /* Its content takes the group's place among its siblings, in the order it had */
    size_t o = 0;
    for (size_t i = 0; i < count; ++i) {
        if (i == gi) { for (size_t k = 0; k < count; ++k) if (was[k]) out[o++] = sc->layers.items[k]; continue; }
        if (!was[i]) out[o++] = sc->layers.items[i];
    }
    layer_free(&sc->layers.items[gi]);
    memcpy(sc->layers.items, out, o * sizeof *out);
    sc->layers.count = o;
    free(out);
    free(was);
    stale(P);
    touch(P, GR_OBJ_LAYER, group);
}

GrLayer* gr_layer_duplicate(GrProduction* P, GrScene* sc, GrObjId id) {
    size_t ri;
    if (!gr_layer_get(sc, id, &ri)) return NULL;
    const size_t count = sc->layers.count;
    uint8_t* mark = (uint8_t*)calloc(count, 1);
    if (!mark) return NULL;
    const size_t n = mark_subtree(sc, id, mark);
    GrLayer* copies = (GrLayer*)malloc(n * sizeof *copies);
    GrLayer* orig = (GrLayer*)malloc(n * sizeof *orig);
    if (!copies || !orig || !gr_vec_reserve(&sc->layers, count + n)) { free(mark); free(copies); free(orig); return NULL; }
    /* The root first, the rest in their order: the root goes just above the original, the rest on top
       (order matters only among siblings, and they are all inside the copy) */
    size_t k = 0;
    orig[k] = sc->layers.items[ri];
    for (size_t i = 0; i < count; ++i) if (mark[i] && i != ri) orig[++k] = sc->layers.items[i];
    for (size_t i = 0; i < n; ++i) { layer_clone(&copies[i], &orig[i]); copies[i].id = new_id(P); copies[i].origin = 0; copies[i].tag[0] = 0; }
    const GrObjId keep = copies[0].parent;
    remap_parents(copies, orig, n);
    copies[0].parent = keep;
    wchar_t name[64];
    copy_label(orig[0].name, layer_taken, sc, name);
    copy_name(copies[0].name, GR_COUNT(copies[0].name), name);
    memmove(&sc->layers.items[ri + 2], &sc->layers.items[ri + 1], (count - ri - 1) * sizeof(GrLayer));
    sc->layers.items[ri + 1] = copies[0];
    for (size_t i = 1; i < n; ++i) sc->layers.items[count + i] = copies[i];
    sc->layers.count = count + n;
    const GrObjId cid = copies[0].id;
    free(mark); free(copies); free(orig);
    stale(P);
    touch(P, GR_OBJ_LAYER, cid);
    return gr_layer_get(sc, cid, NULL);
}

void gr_layer_set_text(GrProduction* P, GrLayer* l, const wchar_t* text) {
    const GrProp* p = gr_prop_find(GR_OBJ_LAYER, "text");
    if (l->id) { gr_prop_set(P, GR_OBJ_LAYER, l, p, text ? text : L""); return; }
    /* not in the production yet: no change to tell */
    const size_t n = text ? wcslen(text) : 0;
    free(l->text);
    l->text = n ? (wchar_t*)malloc((n + 1) * sizeof(wchar_t)) : NULL;
    if (l->text) wmemcpy(l->text, text, n + 1);
}

/* What it is and where it is can't come from an expression: only how it looks and what it says */
static bool bindable(const char* prop) {
    static const char* const kNo[] = { "name", "source", "kind", "parent", "origin" };
    for (size_t i = 0; i < GR_COUNT(kNo); ++i) if (!strcmp(prop, kNo[i])) return false;
    return gr_prop_find(GR_OBJ_LAYER, prop) != NULL;
}

bool gr_layer_bind(GrProduction* P, GrLayer* l, const char* prop, const wchar_t* expr) {
    if (!bindable(prop)) { swprintf(P->error, 160, L"%hs can't be bound", prop); return false; }
    size_t k = 0;
    while (k < l->binds.count && strcmp(l->binds.items[k].prop, prop)) k++;
    if (!expr || !expr[0]) {
        if (k < l->binds.count) { gr_vec_remove(&l->binds, k); touch(P, GR_OBJ_LAYER, l->id); }
        return true;
    }
    GrBind b;
    memset(&b, 0, sizeof b);
    strncpy(b.prop, prop, sizeof b.prop - 1);
    wcsncpy(b.expr, expr, GR_COUNT(b.expr) - 1);
    if (k < l->binds.count) l->binds.items[k] = b;
    else if (!gr_vec_push(&l->binds, b)) { swprintf(P->error, 160, L"Out of memory"); return false; }
    touch(P, GR_OBJ_LAYER, l->id);
    return true;
}

const wchar_t* gr_layer_bound(const GrLayer* l, const char* prop) {
    for (size_t k = 0; k < l->binds.count; ++k) if (!strcmp(l->binds.items[k].prop, prop)) return l->binds.items[k].expr;
    return NULL;
}

/* ---- Parameters ---- */

const wchar_t* gr_param_get(const GrParamList* l, const wchar_t* name) {
    for (size_t k = 0; k < l->count; ++k) if (!wcscmp(l->items[k].name, name)) return l->items[k].def;
    return NULL;
}

bool gr_param_set(GrProduction* P, GrObjType t, GrObjId id, GrParamList* l, const wchar_t* name, const wchar_t* value) {
    if (!name || !name[0]) return false;
    size_t k = 0;
    while (k < l->count && wcscmp(l->items[k].name, name)) k++;
    if (k == l->count) {
        GrParam np;
        memset(&np, 0, sizeof np);
        wcsncpy(np.name, name, GR_COUNT(np.name) - 1);
        if (!gr_vec_push(l, np)) { swprintf(P->error, 160, L"Out of memory"); return false; }
    } else if (!wcsncmp(l->items[k].def, value ? value : L"", GR_COUNT(l->items[k].def) - 1)) return true;   /* nothing changes */
    wcsncpy(l->items[k].def, value ? value : L"", GR_COUNT(l->items[k].def) - 1);
    l->items[k].def[GR_COUNT(l->items[k].def) - 1] = 0;
    touch(P, t, id);
    return true;
}

void gr_param_remove(GrProduction* P, GrObjType t, GrObjId id, GrParamList* l, const wchar_t* name) {
    for (size_t k = 0; k < l->count; ++k) if (!wcscmp(l->items[k].name, name)) { gr_vec_remove(l, k); touch(P, t, id); return; }
}

/* ---- Live and preparation ---------------------------------------------------------------------------- */

static GrScene* draft_of(GrProduction* P, GrObjId scene) {
    for (size_t i = 0; i < P->scenes.count; ++i) if (P->scenes.items[i].draft_of == scene) return &P->scenes.items[i];
    return NULL;
}

/* dst (a draft) made the same as src (its scene): what the scene is, and copies of its layers */
static void fill_draft(GrProduction* P, GrScene* d, const GrScene* src) {
    free_layers(d);
    d->guides.count = 0;
    d->params.count = 0;
    d->w = src->w; d->h = src->h; d->fps = src->fps; d->bg = src->bg; d->sample_rate = src->sample_rate;
    copy_name(d->name, GR_COUNT(d->name), src->name);
    copy_layers(P, d, src, true);
    for (size_t i = 0; i < src->guides.count; ++i) gr_vec_push(&d->guides, src->guides.items[i]);
    for (size_t i = 0; i < src->params.count; ++i) gr_vec_push(&d->params, src->params.items[i]);
}

GrScene* gr_scene_draft(GrProduction* P, GrObjId scene, bool make) {
    GrScene* d = draft_of(P, scene);
    if (d || !make) return d;
    GrScene* live = gr_scene_get(P, scene);
    if (!live || live->draft_of) return NULL;
    const size_t at = (size_t)(live - P->scenes.items);
    d = gr_scene_add(P, live->name, live->w, live->h, live->fps);
    if (!d) return NULL;
    d->draft_of = scene;
    fill_draft(P, d, &P->scenes.items[at]);
    stale(P);
    touch(P, GR_OBJ_SCENE, d->id);
    return d;
}

bool gr_scene_send(GrProduction* P, GrObjId scene) {
    GrScene* d = draft_of(P, scene);
    GrScene* live = gr_scene_get(P, scene);
    if (!d || !live) return false;
    /* The live layers rebuilt from the draft: each keeps its id where the draft's layer came from it, so
       tasks, the selection and moves going on keep finding it; a new one gets an id the draft remembers */
    GrLayer* nl = (GrLayer*)malloc((d->layers.count ? d->layers.count : 1) * sizeof *nl);
    if (!nl) { swprintf(P->error, 160, L"Out of memory"); return false; }
    for (size_t i = 0; i < d->layers.count; ++i) {
        GrLayer* dl = &d->layers.items[i];
        bool kept = dl->origin && gr_layer_get(live, dl->origin, NULL);
        for (size_t k = 0; kept && k < i; ++k) kept = nl[k].id != dl->origin;      /* a draft layer copied twice: one keeps it */
        if (!kept) dl->origin = new_id(P);
        layer_clone(&nl[i], dl);
        nl[i].id = dl->origin;
        nl[i].origin = 0;
    }
    /* groups: from the draft's ids to the live ones */
    remap_parents(nl, d->layers.items, d->layers.count);
    /* those renamed in it: the tasks that name them follow, once they are live */
    typedef struct Was { GrObjId id; wchar_t name[64]; } Was;
    GR_VEC(Was) was = { 0 };
    for (size_t i = 0; i < d->layers.count; ++i) {
        const GrLayer* b = gr_layer_get(live, nl[i].id, NULL);
        if (!b || !wcscmp(b->name, nl[i].name)) continue;
        Was w = { b->id, L"" };
        copy_name(w.name, 64, b->name);
        gr_vec_push(&was, w);
    }
    free_layers(live);
    live->layers.items = nl;
    live->layers.count = live->layers.cap = d->layers.count;
    live->w = d->w; live->h = d->h; live->fps = d->fps; live->bg = d->bg; live->sample_rate = d->sample_rate;
    live->guides.count = 0;
    for (size_t i = 0; i < d->guides.count; ++i) gr_vec_push(&live->guides, d->guides.items[i]);
    live->params.count = 0;
    for (size_t i = 0; i < d->params.count; ++i) gr_vec_push(&live->params, d->params.items[i]);
    stale(P);
    for (size_t i = 0; i < was.count; ++i) gr_name_follow(P, GR_OBJ_LAYER, was.items[i].id, was.items[i].name);
    gr_vec_free(&was);
    touch(P, GR_OBJ_SCENE, scene);
    return true;
}

void gr_scene_discard(GrProduction* P, GrObjId scene) {
    GrScene* d = draft_of(P, scene);
    if (!d) return;
    const size_t di = (size_t)(d - P->scenes.items);
    GrScene* live = gr_scene_get(P, scene);
    if (!live) return;
    fill_draft(P, &P->scenes.items[di], live);
    stale(P);
    touch(P, GR_OBJ_SCENE, P->scenes.items[di].id);
}

/* The same layer, ids and their own memory aside (parents compared by the caller) */
static bool layer_same(const GrLayer* a, const GrLayer* b) {
    GrLayer x = *a, y = *b;
    x.id = y.id = 0; x.origin = y.origin = 0; x.parent = y.parent = 0;
    x.text = y.text = NULL;
    memset(&x.pts, 0, sizeof x.pts); memset(&y.pts, 0, sizeof y.pts);
    memset(&x.params, 0, sizeof x.params); memset(&y.params, 0, sizeof y.params);
    memset(&x.binds, 0, sizeof x.binds); memset(&y.binds, 0, sizeof y.binds);
    if (memcmp(&x, &y, sizeof x)) return false;
    if (wcscmp(a->text ? a->text : L"", b->text ? b->text : L"")) return false;
    if (a->pts.count != b->pts.count || (a->pts.count && memcmp(a->pts.items, b->pts.items, a->pts.count * sizeof *a->pts.items))) return false;
    if (a->params.count != b->params.count || (a->params.count && memcmp(a->params.items, b->params.items, a->params.count * sizeof *a->params.items))) return false;
    return a->binds.count == b->binds.count && (!a->binds.count || !memcmp(a->binds.items, b->binds.items, a->binds.count * sizeof *a->binds.items));
}

bool gr_scene_pending(GrProduction* P, GrObjId scene) {
    GrScene* d = draft_of(P, scene);
    GrScene* live = gr_scene_get(P, scene);
    if (!d || !live) return false;
    if (d->layers.count != live->layers.count || d->w != live->w || d->h != live->h || d->bg != live->bg ||
        d->fps.num != live->fps.num || d->fps.den != live->fps.den || d->sample_rate != live->sample_rate ||
        d->guides.count != live->guides.count || d->params.count != live->params.count) return true;
    if (d->params.count && memcmp(d->params.items, live->params.items, d->params.count * sizeof(GrParam))) return true;
    if (d->guides.count && memcmp(d->guides.items, live->guides.items, d->guides.count * sizeof(GrGuide))) return true;
    for (size_t i = 0; i < d->layers.count; ++i) {
        const GrLayer* a = &d->layers.items[i], *b = &live->layers.items[i];
        if (a->origin != b->id || !layer_same(a, b)) return true;
        /* the same group: the draft's parent came from the live one's */
        const GrLayer* dp = a->parent ? gr_layer_get(d, a->parent, NULL) : NULL;
        if ((dp ? dp->origin : 0) != b->parent) return true;
    }
    return false;
}

static GrLayer* layer_at(GrProduction* P, GrObjId id) {
    const struct GrIdx* x = idx_of(P, id, GR_OBJ_LAYER);
    return x ? &P->scenes.items[x->a].layers.items[x->b] : NULL;
}

static GrLayer* layer_named_in(GrProduction* P, GrScene* sc, const wchar_t* name) {
    return sc ? layer_at(P, name_get(P, GR_OBJ_LAYER, sc->id, name, false)) : NULL;
}

GrLayer* gr_layer_find(GrProduction* P, const wchar_t* path, GrScene** scene) {
    ensure(P);
    const wchar_t* slash = wcschr(path, L'/');
    GrLayer* l = NULL;
    if (slash) {
        wchar_t sname[64];
        const size_t n = GR_MIN((size_t)(slash - path), GR_COUNT(sname) - 1);
        wcsncpy(sname, path, n);
        sname[n] = 0;
        l = layer_named_in(P, gr_scene_find(P, sname), slash + 1);
    } else {
        /* On air and in preview first: that is what a live task means; then the first of that name anywhere */
        for (size_t b = 0; b < P->banks.count && !l; ++b) {
            l = layer_named_in(P, gr_scene_get(P, P->banks.items[b].program), path);
            if (!l) l = layer_named_in(P, gr_scene_get(P, P->banks.items[b].preview), path);
        }
        if (!l) l = layer_at(P, name_get(P, GR_OBJ_LAYER, 0, path, true));
    }
    if (l && scene) *scene = &P->scenes.items[idx_of(P, l->id, GR_OBJ_LAYER)->a];
    return l;
}
/* ---- Banks --------------------------------------------------------------------------------------- */

GrBank* gr_bank_add(GrProduction* P, const wchar_t* name) {
    GrBank b;
    memset(&b, 0, sizeof b);
    b.id = new_id(P);
    copy_name(b.name, GR_COUNT(b.name), name);
    b.trans = GR_TRANS_MIX;
    b.trans_ms = 1000.0f;
    b.dip = 0xFF000000u;
    if (!gr_vec_push(&P->banks, b)) return NULL;
    added(P, b.id, GR_OBJ_BANK, (uint32_t)(P->banks.count - 1), 0, 0, b.name);
    touch(P, GR_OBJ_BANK, b.id);
    return &P->banks.items[P->banks.count - 1];
}

GrBank* gr_bank_get(GrProduction* P, GrObjId id) {
    ensure(P);
    const struct GrIdx* x = idx_of(P, id, GR_OBJ_BANK);
    return x ? &P->banks.items[x->a] : NULL;
}

GrBank* gr_bank_find(GrProduction* P, const wchar_t* name) {
    if (!name || !name[0]) return P->banks.count ? &P->banks.items[0] : NULL;
    ensure(P);
    return gr_bank_get(P, name_get(P, GR_OBJ_BANK, 0, name, false));
}

static void finish(GrProduction* P, GrBank* b) {
    b->program = b->to;
    b->preview = b->from;                       /* as a vision mixer: what was on air comes back to preview */
    b->running = b->manual = false;
    b->pos = 0.0f;
    touch(P, GR_OBJ_BANK, b->id);
}

void gr_bank_preview(GrProduction* P, GrBank* b, GrObjId scene) { if (b->preview != scene) { b->preview = scene; touch(P, GR_OBJ_BANK, b->id); } }
void gr_bank_program(GrProduction* P, GrBank* b, GrObjId scene) { b->running = false; b->program = scene; touch(P, GR_OBJ_BANK, b->id); }

void gr_bank_cut(GrProduction* P, GrBank* b) {
    if (b->running) { finish(P, b); return; }
    b->from = b->program;
    b->to = b->preview;
    finish(P, b);
}

void gr_bank_auto(GrProduction* P, GrBank* b, GrTime now) {
    if (b->running) { finish(P, b); return; }   /* pressed again: there at once */
    if (b->trans == GR_TRANS_CUT || b->trans_ms <= 0.0f) { gr_bank_cut(P, b); return; }
    b->from = b->program;
    b->to = b->preview;
    b->t0 = now;
    b->pos = 0.0f;
    b->running = true;
    b->manual = false;
    touch(P, GR_OBJ_BANK, b->id);
}

void gr_bank_tbar(GrProduction* P, GrBank* b, float pos) {
    pos = GR_CLAMP(pos, 0.0f, 1.0f);
    if (!b->running) {
        if (pos <= 0.0f) return;
        b->from = b->program;
        b->to = b->preview;
        b->running = b->manual = true;
    }
    b->manual = true;
    b->pos = pos;
    if (pos >= 1.0f) { finish(P, b); return; }
    if (pos <= 0.0f) b->running = b->manual = false;   /* back where it started */
    touch(P, GR_OBJ_BANK, b->id);
}

bool gr_bank_go(GrProduction* P, GrBank* b, GrObjId scene, GrTime now) {
    if (!gr_scene_get(P, scene)) return false;
    if (b->running) {
        const bool same = b->to == scene;
        finish(P, b);
        if (same) return true;
    }
    if (b->program == scene) return false;
    gr_bank_preview(P, b, scene);
    /* nothing on air yet: there is nothing to come from */
    if (!gr_scene_get(P, b->program)) gr_bank_cut(P, b); else gr_bank_auto(P, b, now);
    return true;
}

float gr_bank_shown(const GrBank* b) {
    const float t = GR_CLAMP(b->pos, 0.0f, 1.0f);
    return b->manual || !b->shape.n ? t : GR_CLAMP(gr_curve_eval(&b->shape, false, t), 0.0f, 1.0f);
}

int gr_bank_point_add(GrProduction* P, GrBank* b, float x, float y) {
    const int i = gr_curve_add(&b->shape, false, x, y);
    touch(P, GR_OBJ_BANK, b->id);
    return i;
}

int gr_bank_point_move(GrProduction* P, GrBank* b, int i, float x, float y) {
    /* Both ends stay at its start and its end: what is held there is drawn with points */
    if (i == 0) x = 0.0f;
    if (i == b->shape.n - 1) x = 1.0f;
    const int at = gr_curve_move(&b->shape, false, i, x, y);
    touch(P, GR_OBJ_BANK, b->id);
    return at;
}

void gr_bank_point_remove(GrProduction* P, GrBank* b, int i) {
    if (b->shape.n > 2 && (i == 0 || i == b->shape.n - 1)) return;
    gr_curve_remove(&b->shape, false, i);
    /* only its two ends left, where they began: evenly again */
    if (b->shape.n == 2 && b->shape.y[0] == 0.0f && b->shape.y[1] == 1.0f) b->shape.n = 0;
    touch(P, GR_OBJ_BANK, b->id);
}

static const struct { int n; float x[6], y[6]; } kShapes[GR_SHAPES] = {
    { 0, { 0 }, { 0 } },
    { 4, { 0, 0.25f, 0.75f, 1 }, { 0, 0.1f, 0.9f, 1 } },
    { 3, { 0, 0.55f, 1 }, { 0, 0.18f, 1 } },
    { 3, { 0, 0.45f, 1 }, { 0, 0.82f, 1 } },
    { 4, { 0, 0.35f, 0.65f, 1 }, { 0, 0.5f, 0.5f, 1 } },
};

void gr_bank_shape_set(GrProduction* P, GrBank* b, GrShape s) {
    if (s < 0 || s >= GR_SHAPES) return;
    memset(&b->shape, 0, sizeof b->shape);
    b->shape.n = kShapes[s].n;
    for (int i = 0; i < kShapes[s].n; ++i) { b->shape.x[i] = kShapes[s].x[i]; b->shape.y[i] = kShapes[s].y[i]; }
    touch(P, GR_OBJ_BANK, b->id);
}

int gr_bank_shape_is(const GrBank* b) {
    for (int s = 0; s < GR_SHAPES; ++s) {
        bool same = b->shape.n == kShapes[s].n;
        for (int i = 0; same && i < kShapes[s].n; ++i) same = fabsf(b->shape.x[i] - kShapes[s].x[i]) < 1e-4f && fabsf(b->shape.y[i] - kShapes[s].y[i]) < 1e-4f;
        if (same) return s;
    }
    return -1;
}

/* ---- Tasks --------------------------------------------------------------------------------------- */

GrTask* gr_task_add(GrProduction* P, const wchar_t* name) {
    GrTask t;
    memset(&t, 0, sizeof t);
    t.id = new_id(P);
    copy_name(t.name, GR_COUNT(t.name), name);
    if (!gr_vec_push(&P->tasks, t)) return NULL;
    added(P, t.id, GR_OBJ_TASK, (uint32_t)(P->tasks.count - 1), 0, 0, t.name);
    touch(P, GR_OBJ_TASK, t.id);
    return &P->tasks.items[P->tasks.count - 1];
}

GrTask* gr_task_get(GrProduction* P, GrObjId id) {
    ensure(P);
    const struct GrIdx* x = idx_of(P, id, GR_OBJ_TASK);
    return x ? &P->tasks.items[x->a] : NULL;
}

GrTask* gr_task_find(GrProduction* P, const wchar_t* name) { ensure(P); return gr_task_get(P, name_get(P, GR_OBJ_TASK, 0, name, false)); }

void gr_task_remove(GrProduction* P, GrObjId id) {
    for (size_t i = 0; i < P->tasks.count; ++i)
        if (P->tasks.items[i].id == id) {
            free_task(&P->tasks.items[i]);
            memmove(&P->tasks.items[i], &P->tasks.items[i + 1], (P->tasks.count - i - 1) * sizeof(GrTask));
            P->tasks.count--;
            break;
        }
    stale(P);
    size_t o = 0;
    for (size_t i = 0; i < P->runs.count; ++i) if (P->runs.items[i].task != id) P->runs.items[o++] = P->runs.items[i];
    P->runs.count = o;
    o = 0;
    for (size_t i = 0; i < P->anims.count; ++i) if (P->anims.items[i].task != id) P->anims.items[o++] = P->anims.items[i];
    P->anims.count = o;
    touch(P, GR_OBJ_TASK, id);
}

bool gr_task_step(GrTask* t, GrActKind act, const wchar_t* target, const char* prop, const wchar_t* value) {
    GrStep s;
    memset(&s, 0, sizeof s);
    s.act = act;
    copy_name(s.target, GR_COUNT(s.target), target);
    if (prop) strncpy(s.prop, prop, sizeof s.prop - 1);
    copy_name(s.value, GR_COUNT(s.value), value);
    return gr_vec_push(&t->steps, s);
}

bool gr_task_param(GrTask* t, const wchar_t* name, const wchar_t* def) {
    GrParam p;
    memset(&p, 0, sizeof p);
    copy_name(p.name, GR_COUNT(p.name), name);
    copy_name(p.def, GR_COUNT(p.def), def);
    return gr_vec_push(&t->params, p);
}

void gr_task_sort(GrTask* t) {
    /* Older tasks: steps one after another, waits between them. Their moments are the waits added up. */
    bool waits = false, timed = false;
    for (size_t i = 0; i < t->steps.count; ++i) { waits |= t->steps.items[i].act == GR_ACT_WAIT; timed |= t->steps.items[i].at_ms > 0.0f; }
    if (waits && !timed) {
        float at = 0.0f;
        size_t o = 0;
        for (size_t i = 0; i < t->steps.count; ++i) {
            GrStep s = t->steps.items[i];
            if (s.act == GR_ACT_WAIT) { at += fmaxf(0.0f, (float)wcstod(s.value, NULL)); continue; }
            s.at_ms = at;
            t->steps.items[o++] = s;
        }
        t->steps.count = o;
    }
    /* Insertion sort: stable (steps at the same moment keep their order) and the list is almost always in order */
    for (size_t i = 1; i < t->steps.count; ++i) {
        const GrStep s = t->steps.items[i];
        size_t j = i;
        while (j > 0 && t->steps.items[j - 1].at_ms > s.at_ms) { t->steps.items[j] = t->steps.items[j - 1]; j--; }
        if (j != i) t->steps.items[j] = s;
    }
}

float gr_task_length(const GrTask* t) {
    float end = 0.0f;
    for (size_t i = 0; i < t->steps.count; ++i) end = fmaxf(end, t->steps.items[i].at_ms + t->steps.items[i].dur_ms);
    for (size_t i = 0; i < t->tracks.count; ++i) if (t->tracks.items[i].keys.count) end = fmaxf(end, t->tracks.items[i].keys.items[t->tracks.items[i].keys.count - 1].at_ms);
    return end;
}

static double mix_color(double a, double b, float t) {
    const uint32_t x = (uint32_t)a, y = (uint32_t)b;
    uint32_t o = 0;
    for (int s = 0; s < 32; s += 8) {
        const float p = (float)(x >> s & 255u), q = (float)(y >> s & 255u);
        o |= (uint32_t)GR_CLAMP(p + (q - p) * t + 0.5f, 0.0f, 255.0f) << s;
    }
    return (double)o;
}

double gr_track_at(const GrTrack* t, int prop_type, float ms) {
    const size_t n = t->keys.count;
    if (!n) return 0.0;
    const GrKey* k = t->keys.items;
    if (ms <= k[0].at_ms) return k[0].v;
    if (ms >= k[n - 1].at_ms) return k[n - 1].v;
    size_t lo = 0, hi = n - 1;                  /* k[lo].at <= ms < k[hi].at */
    while (hi - lo > 1) { const size_t mid = (lo + hi) / 2; if (k[mid].at_ms <= ms) lo = mid; else hi = mid; }
    const float span = k[hi].at_ms - k[lo].at_ms;
    const float e = span > 0.0f ? gr_ease((GrEase)k[lo].ease, (ms - k[lo].at_ms) / span) : 1.0f;
    switch (prop_type) {
        case GR_P_COLOR: return mix_color(k[lo].v, k[hi].v, e);
        case GR_P_FLOAT: case GR_P_TIME: case GR_P_RATE: return k[lo].v + (k[hi].v - k[lo].v) * e;
        case GR_P_INT: return round(k[lo].v + (k[hi].v - k[lo].v) * e);
        default: return k[lo].v;
    }
}

bool gr_signal_same(const GrSignal* a, const GrSignal* b) { return a->kind == b->kind && a->a == b->a && a->b == b->b && (a->kind != GR_SIG_HID || a->c == b->c); }

int gr_prod_signal(GrProduction* P, const GrSignal* s, GrTime now) {
    int n = 0;
    for (size_t i = 0; i < P->tasks.count; ++i) {
        const GrTask* t = &P->tasks.items[i];
        bool hit = false;
        for (size_t k = 0; k < t->signals.count && !hit; ++k) hit = gr_signal_same(&t->signals.items[k], s);
        if (hit && gr_task_run(P, t->id, NULL, 0, now)) n++;
    }
    return n;
}

void gr_task_stop(GrProduction* P, GrObjId task) {
    size_t o = 0;
    for (size_t i = 0; i < P->runs.count; ++i) if (P->runs.items[i].task != task) P->runs.items[o++] = P->runs.items[i];
    P->runs.count = o;
    o = 0;
    for (size_t i = 0; i < P->anims.count; ++i) if (P->anims.items[i].task != task) P->anims.items[o++] = P->anims.items[i];
    P->anims.count = o;
    P->version++;
}

bool gr_task_running(const GrProduction* P, GrObjId task, GrTime now, float* at_ms) {
    bool on = false;
    GrTime t0 = 0;
    for (size_t i = 0; i < P->runs.count; ++i) if (P->runs.items[i].task == task) { if (!on || P->runs.items[i].t0 > t0) t0 = P->runs.items[i].t0; on = true; }
    for (size_t i = 0; i < P->anims.count; ++i)
        if (P->anims.items[i].task == task && now < P->anims.items[i].t0 + P->anims.items[i].dur) { if (!on) t0 = P->anims.items[i].t0; on = true; }
    if (on && at_ms) *at_ms = (float)((double)(now - t0) / 1e6);
    return on;
}

bool gr_prod_moving(const GrProduction* P) {
    for (size_t i = 0; i < P->banks.count; ++i) if (P->banks.items[i].running && !P->banks.items[i].manual) return true;
    return P->runs.count > 0 || P->anims.count > 0;
}

/* $name (a parameter, longest name first) or $1..$9 (by place) replaced with what the run was called with */
static void subst(const GrTask* t, const GrRun* r, const wchar_t* in, wchar_t* out, size_t cap) {
    size_t o = 0;
    while (*in && o + 1 < cap) {
        if (*in != L'$') { out[o++] = *in++; continue; }
        const wchar_t* val = NULL;
        size_t used = 0;
        if (iswdigit(in[1]) && in[1] != L'0') {
            const int k = in[1] - L'1';
            val = k < r->nargs ? r->args[k] : (size_t)k < t->params.count ? t->params.items[k].def : L"";
            used = 2;
        } else {
            for (size_t k = 0; k < t->params.count; ++k) {
                const size_t n = wcslen(t->params.items[k].name);
                if (n > used - (used ? 1 : 0) && n && !wcsncmp(in + 1, t->params.items[k].name, n)) { val = (int)k < r->nargs ? r->args[k] : t->params.items[k].def; used = n + 1; }
            }
        }
        if (!val) { out[o++] = *in++; continue; }
        while (*val && o + 1 < cap) out[o++] = *val++;
        in += used;
    }
    out[o] = 0;
}

static GrObjId id_by_name(GrProduction* P, const wchar_t* s) {
    const GrScene* sc = gr_scene_find(P, s);
    if (sc) return sc->id;
    const GrSource* src = gr_src_find(P, s);
    if (src) return src->id;
    const GrBank* b = gr_bank_find(P, s);
    if (b && s[0]) return b->id;
    const GrTask* t = gr_task_find(P, s);
    return t ? t->id : 0;
}

/* Any object by name, with its type: a layer path first */
void* gr_object_named(GrProduction* P, const wchar_t* name, GrObjType* type) {
    void* o;
    if ((o = gr_layer_find(P, name, NULL))) { *type = GR_OBJ_LAYER; return o; }
    if ((o = gr_src_find(P, name)))         { *type = GR_OBJ_SOURCE; return o; }
    if ((o = gr_scene_find(P, name)))       { *type = GR_OBJ_SCENE; return o; }
    if (name[0] && (o = gr_bank_find(P, name))) { *type = GR_OBJ_BANK; return o; }
    if ((o = gr_task_find(P, name)))        { *type = GR_OBJ_TASK; return o; }
    return NULL;
}

static bool start_run(GrProduction* P, GrObjId task, const wchar_t* const* args, int nargs, GrTime now, const GrRun* caller);

/* A parameter set by a task: "+=n" / "-=n" move a number already there (a score goes up by one) */
static bool set_param(GrProduction* P, GrObjType type, void* o, const wchar_t* name, const wchar_t* value) {
    GrParamList* l = type == GR_OBJ_LAYER ? &((GrLayer*)o)->params : &((GrScene*)o)->params;
    const GrObjId id = *(const GrObjId*)o;
    if ((value[0] == L'+' || value[0] == L'-') && value[1] == L'=') {
        const wchar_t* was = gr_param_get(l, name);
        wchar_t* end = NULL;
        const double n = was && was[0] ? wcstod(was, &end) : 0.0;
        if (!was || !was[0] || (end && !*end)) {
            wchar_t num[48];
            const double d = wcstod(value + 2, NULL);
            swprintf(num, 48, L"%g", value[0] == L'+' ? n + d : n - d);
            return gr_param_set(P, type, id, l, name, num);
        }
    }
    return gr_param_set(P, type, id, l, name, value);
}

/* One thing's property set by a step: at once, or over its duration */
static bool set_one(GrProduction* P, const GrTask* t, const GrStep* st, const GrTarget* tg, const wchar_t* value, GrTime now) {
    const GrObjType type = tg->type;
    void* o = tg->obj;
    /* A parameter of a group, a layer showing a scene, or a scene: param.<name> */
    if (!strncmp(st->prop, "param.", 6) && (type == GR_OBJ_LAYER || type == GR_OBJ_SCENE)) {
        wchar_t pn[32];
        swprintf(pn, 32, L"%hs", st->prop + 6);
        return set_param(P, type, o, pn, value);
    }
    const GrProp* p = gr_prop_find(type, st->prop);
    if (!p) return false;
    const bool number = p->type == GR_P_FLOAT || p->type == GR_P_INT;
    if (st->dur_ms <= 0.0f || !number) return gr_prop_set(P, type, o, p, value);
    /* Over a duration: from where it is now to the value (relative values counted from here) */
    const double from = gr_prop_num(o, p);
    double to = wcstod(value + ((value[0] == L'+' || value[0] == L'-') && value[1] == L'=' ? 2 : 0), NULL);
    if (value[1] == L'=' && value[0] == L'+') to = from + to;
    else if (value[1] == L'=' && value[0] == L'-') to = from - to;
    GrAnim a = { type, tg->id, tg->scene, p, from, to, now, (GrTime)llround(st->dur_ms * 1e6), st->ease, t->id };
    size_t k = 0;
    while (k < P->anims.count && !(P->anims.items[k].obj == a.obj && P->anims.items[k].prop == p)) k++;
    if (k < P->anims.count) P->anims.items[k] = a;
    else if (!gr_vec_push(&P->anims, a)) return gr_prop_set(P, type, o, p, value);
    return true;
}

/* A run's tracks at its moment: every property where its points say. Past a track's last point it is left alone. */
static void play_tracks(GrProduction* P, size_t ri, GrTime now) {
    GrRun* r = &P->runs.items[ri];
    const GrTask* t = gr_task_get(P, r->task);
    if (!t || !t->tracks.count) return;
    const float ms = (float)((double)(now - r->t0) / 1e6);
    GrTargets ts;
    const GrTrack* of = NULL;                   /* whose targets ts are: a thing's tracks follow one another */
    for (size_t i = 0; i < t->tracks.count; ++i) {
        const GrTrack* k = &t->tracks.items[i];
        if (k->off || !k->keys.count || r->seen_ms >= k->keys.items[k->keys.count - 1].at_ms) continue;
        if (!of || wcscmp(of->target, k->target)) {
            wchar_t target[96];
            subst(t, r, k->target, target, GR_COUNT(target));
            if (of) gr_targets_free(&ts);
            gr_targets(P, target, 0, &ts);
            of = k;
        }
        for (size_t q = 0; q < ts.n; ++q) {
            const GrProp* p = gr_prop_find(ts.at[q].type, k->prop);
            if (!p) continue;
            const double v = gr_track_at(k, p->type, ms);
            if (gr_prop_num(ts.at[q].obj, p) != v) gr_prop_set_num(P, ts.at[q].type, ts.at[q].obj, p, v);
        }
    }
    if (of) gr_targets_free(&ts);
    r->seen_ms = ms;
}

/* One step; returns how long to wait before the next (0: go on), or -1 on an error (the run stops) */
static GrTime do_step(GrProduction* P, const GrTask* t, const GrRun* r, const GrStep* st, GrTime now) {
    wchar_t target[96], value[160];
    subst(t, r, st->target, target, GR_COUNT(target));
    subst(t, r, st->value, value, GR_COUNT(value));
    switch (st->act) {
        case GR_ACT_PREVIEW: case GR_ACT_PROGRAM: {
            GrScene* sc = gr_scene_find(P, target);
            GrBank* b = gr_bank_find(P, NULL);
            if (st->prop[0]) { wchar_t bn[48]; swprintf(bn, 48, L"%hs", st->prop); b = gr_bank_find(P, bn); }
            if (!sc || !b) { swprintf(P->error, 160, L"%ls: no scene \"%ls\" or no bank", t->name, target); return -1; }
            if (st->act == GR_ACT_PREVIEW) gr_bank_preview(P, b, sc->id); else gr_bank_program(P, b, sc->id);
            return 0;
        }
        case GR_ACT_CUT: case GR_ACT_AUTO: case GR_ACT_TBAR: {
            GrBank* b = gr_bank_find(P, target);
            if (!b) { swprintf(P->error, 160, L"%ls: no bank \"%ls\"", t->name, target); return -1; }
            if (st->act == GR_ACT_CUT) gr_bank_cut(P, b);
            else if (st->act == GR_ACT_AUTO) gr_bank_auto(P, b, now);
            else gr_bank_tbar(P, b, (float)wcstod(value, NULL));
            return 0;
        }
        case GR_ACT_SHOW: case GR_ACT_HIDE: case GR_ACT_TOGGLE: {
            GrTargets ts;
            gr_targets(P, target, 0, &ts);
            size_t done = 0;
            for (size_t i = 0; i < ts.n; ++i) {
                if (ts.at[i].type != GR_OBJ_LAYER) continue;
                GrLayer* l = (GrLayer*)ts.at[i].obj;
                l->visible = st->act == GR_ACT_SHOW ? true : st->act == GR_ACT_HIDE ? false : !l->visible;
                touch(P, GR_OBJ_LAYER, l->id);
                done++;
            }
            gr_targets_free(&ts);
            if (!done) { swprintf(P->error, 160, L"%ls: no layer \"%ls\"", t->name, target); return -1; }
            return 0;
        }
        case GR_ACT_SET: {
            GrTargets ts;
            gr_targets(P, target, 0, &ts);
            size_t done = 0;
            for (size_t i = 0; i < ts.n; ++i) done += set_one(P, t, st, &ts.at[i], value, now) ? 1u : 0u;
            gr_targets_free(&ts);
            if (!done) { swprintf(P->error, 160, L"%ls: nothing called \"%ls\" with \"%hs\"", t->name, target, st->prop); return -1; }
            return 0;
        }
        case GR_ACT_FIELD: {
            GrSource* s = gr_src_find(P, target);
            if (!s) {
                /* Not a title: a parameter of a group or a scene by that name */
                GrObjType type;
                void* o = gr_object_named(P, target, &type);
                if (o && (type == GR_OBJ_LAYER || type == GR_OBJ_SCENE)) { wchar_t pn[32]; swprintf(pn, 32, L"%hs", st->prop); return set_param(P, type, o, pn, value) ? 0 : -1; }
                swprintf(P->error, 160, L"%ls: no title \"%ls\"", t->name, target);
                return -1;
            }
            /* "+=n" / "-=n" on a number already there: a score goes up by one */
            if ((value[0] == L'+' || value[0] == L'-') && value[1] == L'=') {
                const wchar_t* now = gr_src_field_get(s, st->prop);
                wchar_t* end = NULL;
                const double was = now[0] ? wcstod(now, &end) : 0.0;
                if (!now[0] || (end && !*end)) {
                    wchar_t num[48];
                    const double d = wcstod(value + 2, NULL);
                    swprintf(num, 48, L"%g", value[0] == L'+' ? was + d : was - d);
                    return gr_src_field(P, s, st->prop, num) ? 0 : -1;
                }
            }
            return gr_src_field(P, s, st->prop, value) ? 0 : -1;
        }
        case GR_ACT_SPARE: {
            GrSource* s = gr_src_find(P, target);
            if (!s) { swprintf(P->error, 160, L"%ls: no source \"%ls\"", t->name, target); return -1; }
            if (!value[0]) {
                /* The next present spare after the one in use; past the last, the source itself */
                size_t from = 0;
                for (size_t k = 0; k < s->spares.count; ++k) if (s->spares.items[k] == s->using_spare) from = k + 1;
                GrObjId next = 0;
                for (size_t k = from; k < s->spares.count && !next; ++k) { const GrSource* sp = gr_src_get(P, s->spares.items[k]); if (sp && present(P, sp)) next = sp->id; }
                s->using_spare = next;
            } else if (!wcscmp(value, s->name)) {
                s->using_spare = 0;
            } else {
                const GrSource* sp = gr_src_find(P, value);
                bool listed = false;
                for (size_t k = 0; sp && k < s->spares.count; ++k) listed |= s->spares.items[k] == sp->id;
                if (!listed) { swprintf(P->error, 160, L"%ls: \"%ls\" is not a spare of \"%ls\"", t->name, value, s->name); return -1; }
                s->using_spare = sp->id;
            }
            touch(P, GR_OBJ_SOURCE, s->id);
            return 0;
        }
        case GR_ACT_MARK: case GR_ACT_REPLAY: {
            GrSource* s = gr_src_find(P, target);
            if (!s || s->kind != GR_SRC_REPLAY) { swprintf(P->error, 160, L"%ls: no replay \"%ls\"", t->name, target); return -1; }
            if (st->act == GR_ACT_MARK) { if (!gr_vec_push(&s->marks, now)) return -1; }
            else s->play_mark = value[0] ? GR_CLAMP(_wtoi(value), -1, (int)s->marks.count - 1) : (int)s->marks.count - 1;
            touch(P, GR_OBJ_SOURCE, s->id);
            return 0;
        }
        case GR_ACT_WAIT: return (GrTime)llround(wcstod(value, NULL) * 1e6);
        case GR_ACT_RUN: {
            const GrTask* sub = gr_task_find(P, target);
            if (!sub) { swprintf(P->error, 160, L"%ls: no task \"%ls\"", t->name, target); return -1; }
            wchar_t buf[160];
            const wchar_t* args[8];
            int n = 0;
            wcscpy(buf, value);
            for (wchar_t* ctx = NULL, *tok = buf[0] ? wcstok(buf, L"|", &ctx) : NULL; tok && n < 8; tok = wcstok(NULL, L"|", &ctx)) args[n++] = tok;
            return start_run(P, sub->id, args, n, now, r) ? 0 : -1;
        }
        default: return -1;
    }
}

/* Runs steps until a wait (or the end): false when the run is over */
static bool advance(GrProduction* P, size_t ri, GrTime now) {
    for (int guard = 0; guard < 100000; ++guard) {
        GrRun* r = &P->runs.items[ri];
        const GrTask* t = gr_task_get(P, r->task);
        if (!t) return false;
        if (r->step >= t->steps.count) {
            /* No more steps: until the last point of its tracks, and from the start again if it goes round */
            const float len = gr_task_length(t), ms = (float)((double)(now - r->t0) / 1e6);
            if (t->loop && len >= 10.0f) {
                if (ms < len) { r->wake = t->tracks.count ? now : r->t0 + (GrTime)llround(len * 1e6); return true; }
                r->t0 += (GrTime)llround(floor(ms / len) * len * 1e6);
                r->step = 0;
                r->seen_ms = -1.0f;
                if (t->steps.count) continue;
                r->wake = now;
                return true;
            }
            if (ms < len && t->tracks.count) { r->wake = now; return true; }
            return false;
        }
        const GrStep st = t->steps.items[r->step];
        const GrTime due = r->t0 + (GrTime)llround(st.at_ms * 1e6);
        if (now < due) { r->wake = t->tracks.count ? now : due; return true; }
        const GrRun copy = *r;
        r->step++;
        /* A move that started late (the tick came after its moment) starts where it should be by now */
        const GrTime w = do_step(P, t, &copy, &st, due);    /* may add runs: r may move */
        if (w < 0) return false;
        if (w > 0) P->runs.items[ri].t0 += w;               /* an older wait: everything after it later */
    }
    return false;
}

/* Runs at once, all tasks together: a production that starts more is refused (the operator sees why),
   so no mistake can bury the interface under work */
#define RUNS_MAX 4096

static bool start_run(GrProduction* P, GrObjId task, const wchar_t* const* args, int nargs, GrTime now, const GrRun* caller) {
    const int depth = caller ? caller->depth + 1 : 0;
    GrTask* tk = gr_task_get(P, task);
    if (depth > 8) { swprintf(P->error, 160, L"Tasks run each other too deep"); return false; }
    /* A task running itself, directly or through others, would multiply without end */
    if (caller) {
        bool loop = caller->task == task;
        for (int k = 0; k < caller->depth && k < 9 && !loop; ++k) loop = caller->callers[k] == task;
        if (loop) { swprintf(P->error, 160, L"\"%ls\" would run itself", tk ? tk->name : L"?"); return false; }
    }
    if (P->runs.count >= RUNS_MAX) { swprintf(P->error, 160, L"Too many tasks running at once (%d)", RUNS_MAX); return false; }
    GrRun r;
    memset(&r, 0, sizeof r);
    r.task = task;
    r.wake = now;
    r.t0 = now;
    r.seen_ms = -1.0f;
    if (tk) gr_task_sort(tk);
    r.depth = depth;
    if (caller) {
        for (int k = 0; k < caller->depth && k < 9; ++k) r.callers[k] = caller->callers[k];
        if (caller->depth < 9) r.callers[caller->depth] = caller->task;
    }
    r.nargs = GR_MIN(nargs, 8);
    for (int i = 0; i < r.nargs; ++i) copy_name(r.args[i], GR_COUNT(r.args[i]), args[i]);
    if (!gr_vec_push(&P->runs, r)) return false;
    const size_t ri = P->runs.count - 1;
    play_tracks(P, ri, now);
    if (!advance(P, ri, now)) {
        memmove(&P->runs.items[ri], &P->runs.items[ri + 1], (P->runs.count - ri - 1) * sizeof(GrRun));
        P->runs.count--;
    }
    return true;
}

bool gr_task_run(GrProduction* P, GrObjId task, const wchar_t* const* args, int nargs, GrTime now) {
    if (!gr_task_get(P, task)) { swprintf(P->error, 160, L"No such task"); return false; }
    P->error[0] = 0;
    return start_run(P, task, args, nargs, now, NULL) && !P->error[0];
}

bool gr_prod_tick(GrProduction* P, GrTime now) {
    const uint32_t v0 = P->version;
    for (size_t i = 0; i < P->banks.count; ++i) {
        GrBank* b = &P->banks.items[i];
        /* A scene coming on air is a signal; what was there when the production was opened is not */
        const GrObjId air = b->running ? b->to : b->program;
        if (air != b->seen) {
            const GrSignal sig = { GR_SIG_AIR, air, 0, 0, L"" };
            const bool known = b->seen != 0;
            b->seen = air;
            if (known && air) gr_prod_signal(P, &sig, now);
        }
        if (!b->running || b->manual) continue;
        const float pos = b->trans_ms > 0.0f ? (float)((double)(now - b->t0) / (b->trans_ms * 1e6)) : 1.0f;
        if (pos >= 1.0f) finish(P, b);
        else if (pos != b->pos) { b->pos = GR_MAX(pos, 0.0f); P->version++; }
    }
    /* Moves: each property to where its curve is now; finished ones land exactly on their value and go */
    size_t keep = 0;
    for (size_t i = 0; i < P->anims.count; ++i) {
        GrAnim a = P->anims.items[i];
        void* o = NULL;
        switch (a.type) {
            case GR_OBJ_SOURCE: o = gr_src_get(P, a.obj); break;
            case GR_OBJ_SCENE:  o = gr_scene_get(P, a.obj); break;
            case GR_OBJ_LAYER:  o = gr_layer_get(gr_scene_get(P, a.scene), a.obj, NULL); break;
            case GR_OBJ_BANK:   o = gr_bank_get(P, a.obj); break;
            case GR_OBJ_TASK:   o = gr_task_get(P, a.obj); break;
            default: break;
        }
        if (!o) continue;                                   /* gone meanwhile */
        const float t = a.dur > 0 ? (float)((double)(now - a.t0) / (double)a.dur) : 1.0f;
        const double v = a.from + (a.to - a.from) * gr_ease((GrEase)a.ease, t);
        if (gr_prop_num(o, a.prop) != v) gr_prop_set_num(P, a.type, o, a.prop, a.prop->type == GR_P_INT ? round(v) : v);
        if (t < 1.0f) P->anims.items[keep++] = a;
    }
    P->anims.count = keep;
    /* Runs started meanwhile (by RUN steps) are appended and advanced already: only those there now are due */
    const size_t n = P->runs.count;
    bool* over = n ? (bool*)calloc(n, sizeof(bool)) : NULL;
    for (size_t i = 0; over && i < n; ++i) if (P->runs.items[i].wake <= now) { play_tracks(P, i, now); over[i] = !advance(P, i, now); }
    if (over) {
        /* Finished runs leave in one pass: never a move of the whole list per run */
        size_t o = 0;
        for (size_t i = 0; i < P->runs.count; ++i) if (i >= n || !over[i]) { if (o != i) P->runs.items[o] = P->runs.items[i]; o++; }
        P->runs.count = o;
        free(over);
    }
    return P->version != v0;
}

/* ---- Devices found again --------------------------------------------------------------------------- */

void gr_prod_resolve(GrProduction* P) {
    GrResInfo* list = NULL;
    int cap = 0;
    for (size_t i = 0; i < P->sources.count; ++i) {
        GrSource* s = &P->sources.items[i];
        if (s->kind == GR_SRC_FILE) {
            /* Never the disk itself here: what the presence thread last found (still unknown: as it was) */
            const int known = gr_fexist(s->path, 2000);
            if (known == GR_FEXIST_UNKNOWN) continue;
            const GrResId there = known == GR_FEXIST_YES ? 1u : 0u;
            if (there != s->res) { s->res = there; touch(P, GR_OBJ_SOURCE, s->id); }
            continue;
        }
        if (s->kind != GR_SRC_DEVICE || s->res_kind < 0 || s->res_kind >= GR_RES_KINDS) continue;
        int n = gr_res_list((GrResKind)s->res_kind, list, cap, false);
        if (n > cap) {
            GrResInfo* q = (GrResInfo*)realloc(list, (size_t)n * sizeof(GrResInfo));
            if (!q) break;
            list = q;
            cap = n;
            n = gr_res_list((GrResKind)s->res_kind, list, cap, false);
        }
        GrResId found = 0;
        for (int k = 0; k < n && !found; ++k) if (!wcscmp(list[k].key, s->key)) found = list[k].id;
        if (found != s->res) { s->res = found; touch(P, GR_OBJ_SOURCE, s->id); }
    }
    free(list);
    /* Lost with automatic spares: the first present one takes over (and stays, so a flaky cable cannot make the
       picture jump back and forth: going back is the operator's call) */
    for (size_t i = 0; i < P->sources.count; ++i) {
        GrSource* s = &P->sources.items[i];
        if (!s->auto_spare || P->starting || present(P, s)) continue;
        const GrSource* cur = s->using_spare ? gr_src_get(P, s->using_spare) : NULL;
        if (cur && present(P, cur)) continue;
        GrObjId next = 0;
        for (size_t k = 0; k < s->spares.count && !next; ++k) { const GrSource* sp = gr_src_get(P, s->spares.items[k]); if (sp && present(P, sp)) next = sp->id; }
        if (next != s->using_spare) { s->using_spare = next; touch(P, GR_OBJ_SOURCE, s->id); }
    }
}

/* ---- Flattening ---------------------------------------------------------------------------------- */

/* At most this many items from one scene however its scenes nest (a scene shown many times inside
   scenes shown many times multiplies): past it the rest is left out, never the frame */
#define FLATTEN_MAX 262144

/* What can't be seen is left out, so scenes nested inside scenes shown many times stay cheap however
   they multiply: inside nested scenes, anything smaller than a quarter of a pixel of the top canvas
   (the output is never sharper than it), a nested scene whose clip misses the top canvas, and anything
   that ends up less than 1/1024 opaque (not in a plan, which shows hidden things too). */
#define FLATTEN_MIN_PX   0.25f
#define FLATTEN_MIN_OPAC (1.0f / 1024.0f)

/* Parameters in scope while flattening: from the innermost group out (docs/design.md, Lookup) */
typedef struct Scope {
    const GrParamList*  params;                 /* may be NULL */
    const struct Scope* up;
    int                 i, n;                   /* a repeat's copy and count */
    bool                loop;
} Scope;

static bool scope_look(void* ctx, const wchar_t* name, int len, wchar_t* out, int cap) {
    for (const Scope* s = (const Scope*)ctx; s; s = s->up) {
        if (s->loop && len == 1 && (name[0] == L'i' || name[0] == L'n')) { swprintf(out, (size_t)cap, L"%d", name[0] == L'i' ? s->i : s->n); return true; }
        for (size_t k = 0; s->params && k < s->params->count; ++k) {
            const GrParam* p = &s->params->items[k];
            if ((int)wcslen(p->name) == len && !wcsncmp(p->name, name, (size_t)len)) { swprintf(out, (size_t)cap, L"%ls", p->def); return true; }
        }
    }
    return false;
}

typedef struct Flat {
    GrProduction* P;
    GrDrawList*   out;
    bool          plan;
    float         rw, rh, minpx;          /* the top canvas; the least size kept inside nested scenes */
    size_t        max, items;             /* items at most (the topmost are kept), and so far */
    bool          cut;                    /* some were left out for it */
    const uint32_t* ident;                /* 0, 1, 2...: the order of a scene with no groups, as long as the longest */
} Flat;

/* A scene's tree, worked out once each time the scene is flattened (tree_make): the top level is
   list[0 .. start[0]), the children of the layer at index g list[start[g] .. start[g + 1]), each bottom to top */
typedef struct Tree { uint32_t* start; uint32_t* list; } Tree;

static bool tree_make(const GrScene* sc, Tree* t) {
    const size_t n = sc->layers.count;
    t->start = (uint32_t*)calloc(n + 3, sizeof(uint32_t));
    t->list = (uint32_t*)malloc((n ? n : 1) * sizeof(uint32_t));
    int32_t* pi = (int32_t*)malloc((n ? n : 1) * sizeof(int32_t));
    if (!t->start || !t->list || !pi) { free(t->start); free(t->list); free(pi); return false; }
    bool groups = false;
    for (size_t i = 0; i < n; ++i) { pi[i] = -1; groups |= sc->layers.items[i].parent != 0; }
    if (groups) {
        /* a parent found by halves among the ids; one that isn't a group (a file edited by hand): the top level */
        IdPair* m = (IdPair*)malloc(n * sizeof *m);
        if (m) {
            for (size_t i = 0; i < n; ++i) m[i] = (IdPair){ sc->layers.items[i].id, (GrObjId)i };
            qsort(m, n, sizeof *m, cmp_pair);
            for (size_t i = 0; i < n; ++i) {
                const GrObjId par = sc->layers.items[i].parent;
                if (!par) continue;
                size_t lo = 0, hi = n;
                while (lo < hi) { const size_t mid = (lo + hi) / 2; if (m[mid].from < par) lo = mid + 1; else hi = mid; }
                if (lo < n && m[lo].from == par && sc->layers.items[m[lo].to].kind == GR_LK_GROUP && m[lo].to != i) pi[i] = (int32_t)m[lo].to;
            }
            free(m);
        }
    }
    for (size_t i = 0; i < n; ++i) t->start[pi[i] + 2]++;
    for (size_t g = 1; g < n + 2; ++g) t->start[g] += t->start[g - 1];
    /* filled in list order, so each run stays bottom to top; start[] moves up by one run as it fills */
    for (size_t i = 0; i < n; ++i) t->list[t->start[pi[i] + 1]++] = (uint32_t)i;
    free(pi);
    return true;
}

/* Colours as written: #RGB, #ARGB, #RRGGBB, #AARRGGBB */
static uint32_t parse_color(const wchar_t* t) {
    const wchar_t* h = t[0] == L'#' ? t + 1 : t;
    size_t n = 0;
    while (iswxdigit(h[n])) n++;
    uint32_t v = (uint32_t)wcstoul(h, NULL, 16);
    if (n == 3 || n == 4) {
        uint32_t o = 0;
        for (int k = (int)n - 1, sh = 0; k >= 0; --k, sh += 8) { const uint32_t d = (v >> ((n - 1 - (size_t)k) * 4)) & 15u; o |= (d * 17u) << sh; }
        v = o;
        if (n == 3) v |= 0xFF000000u;
    } else if (n <= 6) v |= 0xFF000000u;
    return v;
}

/* A bound value written into the copy being drawn: no change is told, nothing is saved */
static void write_bound(Flat* f, GrLayer* l, const GrProp* p, const wchar_t* text) {
    char* base = (char*)l + p->off;
    switch (p->type) {
        case GR_P_FLOAT: { double v = wcstod(text, NULL); if (p->lo < p->hi) v = GR_CLAMP(v, (double)p->lo, (double)p->hi); *(float*)base = (float)v; break; }
        case GR_P_INT:   { double v = wcstod(text, NULL); if (p->lo < p->hi) v = GR_CLAMP(v, (double)p->lo, (double)p->hi); *(int32_t*)base = (int32_t)llround(v); break; }
        case GR_P_BOOL:  { wchar_t* e; const double d = wcstod(text, &e); *(bool*)base = e != text ? d != 0.0 : (!_wcsicmp(text, L"true") || !_wcsicmp(text, L"on") || !_wcsicmp(text, L"yes")); break; }
        case GR_P_COLOR: *(uint32_t*)base = parse_color(text); break;
        case GR_P_ENUM:
            for (int i = 0; i < p->count; ++i) { wchar_t w[32]; swprintf(w, 32, L"%hs", p->names[i]); if (!_wcsicmp(w, text)) { *(int32_t*)base = i; return; } }
            if (iswdigit(text[0])) *(int32_t*)base = GR_CLAMP(_wtoi(text), 0, p->count - 1);
            break;
        case GR_P_TEXT: { const size_t cap = p->size / sizeof(wchar_t); wcsncpy((wchar_t*)base, text, cap - 1); ((wchar_t*)base)[cap - 1] = 0; break; }
        case GR_P_STR: {
            /* kept in the list; the pointer is set once the list stops growing (finish) */
            const size_t at = f->out->texts.count, n = wcslen(text) + 1;
            if (!gr_vec_reserve(&f->out->texts, at + n)) break;
            wmemcpy(f->out->texts.items + at, text, n);
            f->out->texts.count += n;
            *(wchar_t**)base = (wchar_t*)(uintptr_t)(at + 1);      /* an offset, + 1 */
            break;
        }
        default: break;
    }
}

/* The layer as it is drawn: itself, or a copy in the list with its bound properties worked out in `scope`.
   Returns its place among the copies, or -1 for itself. */
static int32_t resolve(Flat* f, const GrLayer* l, const Scope* scope, const GrLayer** out) {
    *out = l;
    if (!l->binds.count) return -1;
    if (!gr_vec_reserve(&f->out->looks, f->out->looks.count + 1)) return -1;
    const int32_t at = (int32_t)f->out->looks.count++;
    GrLayer* c = &f->out->looks.items[at];
    *c = *l;                                            /* shallow: its memory stays the layer's */
    if (c->text) c->text = NULL;                        /* never this layer's own pointer in a copy: see finish */
    bool text_bound = false;
    for (size_t k = 0; k < l->binds.count; ++k) {
        const GrProp* p = gr_prop_find(GR_OBJ_LAYER, l->binds.items[k].prop);
        if (!p) continue;
        wchar_t v[512];
        gr_expr_eval(l->binds.items[k].expr, scope_look, (void*)scope, v, 512, NULL);
        write_bound(f, c, p, v);
        text_bound |= p->type == GR_P_STR;
    }
    if (!text_bound && l->text) write_bound(f, c, gr_prop_find(GR_OBJ_LAYER, "text"), l->text);
    *out = c;
    return at;
}

/* M = a * b, each a 2x3 affine (m0 m1 | m2 m3 | m4 m5: columns) */
static void mat_mul(const float* a, const float* b, float* o) {
    float r[6];
    r[0] = a[0] * b[0] + a[2] * b[1];       r[1] = a[1] * b[0] + a[3] * b[1];
    r[2] = a[0] * b[2] + a[2] * b[3];       r[3] = a[1] * b[2] + a[3] * b[3];
    r[4] = a[0] * b[4] + a[2] * b[5] + a[4]; r[5] = a[1] * b[4] + a[3] * b[5] + a[5];
    memcpy(o, r, sizeof r);
}
/* A layer's own space into its parent's: moved to x, y and turned about its centre */
static void layer_mat(const GrLayer* l, float* m) {
    if (l->rot == 0.0f) { m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 1; m[4] = l->x; m[5] = l->y; return; }
    const float a = l->rot * 3.14159265f / 180.0f, c = cosf(a), s = sinf(a), hw = l->w * 0.5f, hh = l->h * 0.5f;
    m[0] = c; m[1] = s; m[2] = -s; m[3] = c;
    m[4] = l->x + hw - (c * hw - s * hh);
    m[5] = l->y + hh - (s * hw + c * hh);
}
/* The box a matrix puts a w x h layer in, as the older fields have it: centre, size, turn */
static inline void item_box(GrDrawItem* it) {
    const float* m = it->m;
    if (m[1] == 0.0f && m[2] == 0.0f && m[0] > 0.0f && m[3] > 0.0f) {          /* not turned: most layers */
        it->w = it->lw * m[0]; it->h = it->lh * m[3]; it->x = m[4]; it->y = m[5]; it->rot = 0.0f;
        return;
    }
    const float sx = sqrtf(m[0] * m[0] + m[1] * m[1]), sy = sqrtf(m[2] * m[2] + m[3] * m[3]);
    const float cx = m[0] * it->lw * 0.5f + m[2] * it->lh * 0.5f + m[4], cy = m[1] * it->lw * 0.5f + m[3] * it->lh * 0.5f + m[5];
    it->w = it->lw * sx; it->h = it->lh * sy;
    it->x = cx - it->w * 0.5f; it->y = cy - it->h * 0.5f;
    it->rot = atan2f(m[1], m[0]) * 180.0f / 3.14159265f;
}

/* Compared by hand: without fast-math, fmaxf is a call into the C library, a thousand times a frame */
static bool unseen(const GrDrawItem* it, float rw, float rh, bool plan, float minpx, float pad) {
    if (!plan && it->opacity < FLATTEN_MIN_OPAC) return true;
    const float aw = fabsf(it->w), ah = fabsf(it->h);
    if ((aw > ah ? aw : ah) + pad * 2.0f < minpx) return true;
    if (plan) return false;
    if (it->rot == 0.0f) {                              /* not turned, most layers: its box, as it is */
        if (it->x + it->w + pad < 0.0f || it->y + it->h + pad < 0.0f || it->x - pad > rw || it->y - pad > rh) return true;
    } else {                                            /* turned: the circle round its box, which any turn stays inside */
        const float r = 0.5f * sqrtf(it->w * it->w + it->h * it->h) + pad, cx = it->x + it->w * 0.5f, cy = it->y + it->h * 0.5f;
        if (cx + r < 0.0f || cy + r < 0.0f || cx - r > rw || cy - r > rh) return true;
    }
    return it->clip_w > 0.0f && (it->clip_x + it->clip_w < 0.0f || it->clip_y + it->clip_h < 0.0f || it->clip_x > rw || it->clip_y > rh);
}
/* How far past its box an element can draw: its stroke, its shadows and glows */
static float reach(const GrLayer* l) {
    float p = 0.0f;
    if (l->kind != GR_LK_SOURCE && l->stroke.paint.kind != GR_PAINT_NONE && l->stroke.align != GR_STROKE_INSIDE)
        p = l->stroke.width * (l->stroke.align == GR_STROKE_OUTSIDE ? 1.0f : 0.5f) * (l->stroke.join == GR_JOIN_MITER ? l->stroke.miter : 1.0f);
    float e = 0.0f;
    for (int k = 0; k < GR_FX_KINDS; ++k) if (l->fx[k].on && (k == GR_FX_SHADOW || k == GR_FX_GLOW)) e = fmaxf(e, l->fx[k].distance + l->fx[k].size * 1.5f);
    for (int k = 0; k < GR_PROCS && l->proc[k].kind; ++k) p += gr_proc_reach(&l->proc[k]);
    return p + e + l->blur * 1.5f;
}

/* Does a group have to be drawn apart and composed (rather than its content drawn straight)? */
static bool isolates(const GrLayer* g) {
    if (g->opacity < 1.0f || g->blend != GR_BLEND_NORMAL || g->clip_content || g->blur > 0.0f) return true;
    for (int k = 0; k < GR_FX_KINDS; ++k) if (g->fx[k].on) return true;
    return gr_proc_active(g);
}

static void push_item(Flat* f, const GrDrawItem* it, int32_t look) {
    if (f->out->count == f->out->cap && !gr_vec_reserve(f->out, f->out->count + 1)) return;
    GrDrawItem* x = &f->out->items[f->out->count++];
    *x = *it;
    if (look >= 0) x->look = (const GrLayer*)(intptr_t)(-(intptr_t)look - 2);    /* a copy's place: finish_list makes it a pointer */
}

static void emit_mark(Flat* f, uint8_t op, uint8_t flags, const GrDrawItem* base, int32_t look) {
    GrDrawItem m = *base;
    m.op = op;
    m.flags = flags;
    push_item(f, &m, look);
}

typedef struct Ctx {                    /* where a scene's layers land */
    const GrDrawItem* parent;           /* the nesting layer's box (a nested scene), or NULL at the top */
    float m[6];                         /* the scene's canvas onto the top canvas */
    float opacity;
    float clip_x, clip_y, clip_w, clip_h;
    uint8_t state;
} Ctx;

static void flatten_scene(Flat* f, const GrScene* sc, const Ctx* cx, const Scope* scope, int depth, const GrObjId* chain);


static void flatten_layer(Flat* f, const GrScene* sc, const Tree* tr, const GrLayer* l, const Ctx* cx, const Scope* scope, int depth, const GrObjId* chain, uint8_t flags);

/* A level of the tree, top to bottom (the list is turned round at the end), clipping sets found on the way.
   ids: the level's layers (indices), bottom to top. */
static void flatten_level(Flat* f, const GrScene* sc, const Tree* tr, const uint32_t* ids, size_t n, const Ctx* cx, const Scope* scope, int depth, const GrObjId* chain) {
    for (size_t j = n; j-- > 0;) {
        if (f->items >= f->max) { f->cut = true; break; }
        const GrLayer* l = &sc->layers.items[ids[j]];
        if (l->clipped) {
            /* A clipping set: the clipped run down to its base, the base's opacity and blend over the whole */
            size_t b = j;
            while (b > 0 && sc->layers.items[ids[b - 1]].clipped) b--;
            if (b == 0) { flatten_layer(f, sc, tr, l, cx, scope, depth, chain, 0); continue; }   /* no base under it: drawn as it is */
            const GrLayer* base = &sc->layers.items[ids[b - 1]];
            const bool shown = (base->visible && base->opacity > 0.0f) || f->plan;
            if (shown) {
                GrDrawItem mk;
                memset(&mk, 0, sizeof mk);
                const GrLayer* blook;
                const int32_t bi = resolve(f, base, scope, &blook);
                float lm[6];
                layer_mat(blook, lm);
                mat_mul(cx->m, lm, mk.m);
                mk.layer = base->id; mk.scene = sc->id; mk.kind = (uint8_t)base->kind; mk.lw = blook->w; mk.lh = blook->h;
                mk.opacity = blook->opacity * cx->opacity; mk.blend = blook->blend; mk.depth = depth; mk.look = blook;
                item_box(&mk);
                emit_mark(f, GR_OP_END, GR_ITEM_SET, &mk, bi);
                for (size_t k = j + 1; k-- > b;) flatten_layer(f, sc, tr, &sc->layers.items[ids[k]], cx, scope, depth, chain, GR_ITEM_CLIPPED);
                flatten_layer(f, sc, tr, base, cx, scope, depth, chain, GR_ITEM_BASE);
                emit_mark(f, GR_OP_BEGIN, GR_ITEM_SET, &mk, bi);
            }
            j = b - 1;                              /* the base is done; the loop's step goes below it */
            continue;
        }
        flatten_layer(f, sc, tr, l, cx, scope, depth, chain, 0);
    }
}

static void flatten_layer(Flat* f, const GrScene* sc, const Tree* tr, const GrLayer* l, const Ctx* cx, const Scope* scope, int depth, const GrObjId* chain, uint8_t flags) {
    GrProduction* P = f->P;
    const bool plan = f->plan;
    uint8_t state = cx->state;
    /* Its own parameters come first for its own bindings (a group's repeat bound to its count) */
    const Scope own = { &l->params, scope, 0, 0, false };
    const GrLayer* look;
    const int32_t li = l->binds.count ? resolve(f, l, l->params.count ? &own : scope, &look) : (look = l, -1);
    if (!look->visible || (look->opacity <= 0.0f && !(flags & GR_ITEM_BASE))) { if (!plan) return; state |= GR_ITEM_HIDDEN; }
    GrDrawItem it;
    memset(&it, 0, sizeof it);
    it.layer = l->id;
    it.scene = sc->id;
    it.depth = depth;
    it.state = state;
    it.kind = (uint8_t)l->kind;
    it.flags = flags;
    it.crop_l = look->crop_l; it.crop_t = look->crop_t; it.crop_r = look->crop_r; it.crop_b = look->crop_b;
    it.blend = flags & GR_ITEM_BASE ? GR_BLEND_NORMAL : look->blend;
    it.opacity = (flags & GR_ITEM_BASE ? 1.0f : look->opacity) * cx->opacity;
    it.clip_x = cx->clip_x; it.clip_y = cx->clip_y; it.clip_w = cx->clip_w; it.clip_h = cx->clip_h;
    it.lw = look->w; it.lh = look->h;
    it.look = look;
    if (look->rot == 0.0f) {                            /* not turned, most layers: only moved */
        memcpy(it.m, cx->m, 4 * sizeof(float));
        it.m[4] = cx->m[0] * look->x + cx->m[2] * look->y + cx->m[4];
        it.m[5] = cx->m[1] * look->x + cx->m[3] * look->y + cx->m[5];
    } else {
        float lm[6];
        layer_mat(look, lm);
        mat_mul(cx->m, lm, it.m);
    }
    item_box(&it);
    /* (a group's content can reach past its frame, unless the frame clips it) */
    if (depth > 0 && (l->kind != GR_LK_GROUP || look->clip_content) &&
        unseen(&it, f->rw, f->rh, plan, f->minpx, 0.0f) && unseen(&it, f->rw, f->rh, plan, f->minpx, reach(look))) return;

    if (l->kind == GR_LK_GROUP) {
        /* Its content in its own space; drawn apart when it has to be composed as one */
        /* (copies may move as more are made: what is needed is read now) */
        const bool apart = isolates(look);
        const bool frame = look->fill.kind != GR_PAINT_NONE || look->stroke.paint.kind != GR_PAINT_NONE || plan;
        const float rdx = look->repeat_dx, rdy = look->repeat_dy;
        const int reps = GR_CLAMP(look->repeat, 0, 1000);
        if (apart) emit_mark(f, GR_OP_END, (uint8_t)(flags & (GR_ITEM_CLIPPED | GR_ITEM_BASE)), &it, li);
        Ctx in = *cx;
        memcpy(in.m, it.m, sizeof in.m);
        in.opacity = apart ? 1.0f : it.opacity;
        in.state = state;
        const size_t gi = (size_t)(l - sc->layers.items);
        /* (a scene with no layer in a group is flattened without a tree: a group there holds nothing) */
        const uint32_t* kids = tr->start ? tr->list + tr->start[gi] : NULL;
        const size_t n = tr->start ? tr->start[gi + 1] - tr->start[gi] : 0;
        /* Copies top to bottom: the last drawn on top */
        for (int r = reps; r-- > 0 && n;) {
            if (f->items >= f->max) { f->cut = true; break; }
            const Scope loop = { NULL, l->params.count ? &own : scope, r, reps, true };
            Ctx cr = in;
            const float tm[6] = { 1, 0, 0, 1, rdx * (float)r, rdy * (float)r };
            mat_mul(in.m, tm, cr.m);
            flatten_level(f, sc, tr, kids, n, &cr, reps > 1 ? &loop : (l->params.count ? &own : scope), depth, chain);
        }
        if (frame && f->items < f->max) {
            GrDrawItem fr = it;
            fr.flags = (uint8_t)(flags | GR_ITEM_FRAME);
            fr.opacity = apart ? 1.0f : it.opacity;
            fr.blend = apart ? GR_BLEND_NORMAL : it.blend;
            push_item(f, &fr, li);
            f->items++;
        }
        if (apart) emit_mark(f, GR_OP_BEGIN, (uint8_t)(flags & (GR_ITEM_CLIPPED | GR_ITEM_BASE)), &it, li);
        return;
    }
    if (l->kind != GR_LK_SOURCE) { push_item(f, &it, li); f->items++; return; }

    /* A source */
    const GrSource* s = gr_src_live(P, l->source);
    if (!s) return;
    if (!present(P, s)) { if (!plan || s->kind == GR_SRC_SCENE) return; it.state |= GR_ITEM_MISSING; }
    if ((s->kind == GR_SRC_DEVICE || s->kind == GR_SRC_FILE) && !s->w && !s->h && s->channels) return;    /* sound only: nothing to draw */
    it.source = s->id;
    if (s->kind == GR_SRC_SCENE) {
        const GrScene* in = gr_scene_get(P, s->scene);
        if (!in || depth >= 16) return;
        for (int k = 0; k <= depth; ++k) if (chain[k] == in->id) return;   /* a loop past every check: never entered */
        /* The nested canvas fills the layer, less its crop, which becomes a clip */
        const float cw = fmaxf(1e-6f, 1.0f - it.crop_l - it.crop_r), ch = fmaxf(1e-6f, 1.0f - it.crop_t - it.crop_b);
        const float ksx = look->w / (in->w * cw), ksy = look->h / (in->h * ch);
        Ctx c2;
        memset(&c2, 0, sizeof c2);
        const float sm[6] = { ksx, 0, 0, ksy, -it.crop_l * in->w * ksx, -it.crop_t * in->h * ksy };
        mat_mul(it.m, sm, c2.m);
        c2.opacity = it.opacity;
        c2.state = it.state;
        c2.parent = &it;
        /* With processing, the nested scene is drawn apart and goes through it as one picture */
        const bool apart = gr_proc_active(look);
        if (apart) { c2.opacity = 1.0f; emit_mark(f, GR_OP_END, (uint8_t)(flags & (GR_ITEM_CLIPPED | GR_ITEM_BASE)), &it, li); }
        float clx = it.x, cly = it.y, clw = it.w, clh = it.h;
        if (it.clip_w > 0.0f) {
            const float x0 = fmaxf(clx, it.clip_x), y0 = fmaxf(cly, it.clip_y);
            const float x1 = fminf(clx + clw, it.clip_x + it.clip_w), y1 = fminf(cly + clh, it.clip_y + it.clip_h);
            clx = x0; cly = y0; clw = fmaxf(0.0f, x1 - x0); clh = fmaxf(0.0f, y1 - y0);
            if (clw <= 0.0f || clh <= 0.0f) return;
        }
        c2.clip_x = clx; c2.clip_y = cly; c2.clip_w = clw; c2.clip_h = clh;
        /* Its parameters: the values this layer gives first, then the scene's own, then ours */
        const Scope defaults = { &in->params, scope, 0, 0, false };
        const Scope given = { &l->params, &defaults, 0, 0, false };
        flatten_scene(f, in, &c2, &given, depth + 1, chain);
        if (apart) emit_mark(f, GR_OP_BEGIN, (uint8_t)(flags & (GR_ITEM_CLIPPED | GR_ITEM_BASE)), &it, li);
        return;
    }
    push_item(f, &it, li);
    f->items++;
}

/* `chain`: the scenes being flattened above this one. A scene on it is never entered again: a loop
   made by a file edited by hand, or any way past the checks, can't recurse. */
static void flatten_scene(Flat* f, const GrScene* sc, const Ctx* cx, const Scope* scope, int depth, const GrObjId* chain) {
    if (depth > 16) return;
    GrObjId path[18];
    for (int k = 0; k < depth; ++k) path[k] = chain[k];
    path[depth] = sc->id;
    bool groups = false;
    for (size_t i = 0; i < sc->layers.count && !groups; ++i) groups = sc->layers.items[i].parent != 0;
    if (!groups && f->ident) { const Tree flat = { NULL, NULL }; flatten_level(f, sc, &flat, f->ident, sc->layers.count, cx, scope, depth, path); return; }
    Tree tr;
    if (!tree_make(sc, &tr)) return;
    flatten_level(f, sc, &tr, tr.list, tr.start[0], cx, scope, depth, path);
    free(tr.start);
    free(tr.list);
}

void gr_drawlist_free(GrDrawList* l) { gr_vec_free(l); gr_vec_free(&l->looks); gr_vec_free(&l->texts); }

/* Once the list stops growing: items point at their copies, copies at their texts */
static inline void finish_look(GrDrawList* out, GrDrawItem* it) {
    const intptr_t v = (intptr_t)it->look;
    if (v <= -2) it->look = &out->looks.items[-v - 2];
}

/* Bottom to top (marks were made with the order they will have: a group's END first), and every copy's
   place made a pointer, in one pass */
static void finish_list(GrDrawList* out) {
    for (size_t i = 0; i < out->looks.count; ++i) {
        GrLayer* c = &out->looks.items[i];
        const uintptr_t t = (uintptr_t)c->text;
        c->text = t ? out->texts.items + (t - 1) : NULL;
    }
    const size_t k = out->count;
    for (size_t i = 0; i < k / 2; ++i) {
        GrDrawItem* a = &out->items[i];
        GrDrawItem* b = &out->items[k - 1 - i];
        const GrDrawItem x = *a; *a = *b; *b = x;
        finish_look(out, a);
        finish_look(out, b);
    }
    if (k & 1) finish_look(out, &out->items[k / 2]);
}

size_t gr_scene_flatten_at(GrProduction* P, GrObjId scene, GrDrawList* out, bool plan, float min_px, size_t max_items, bool* cut) {
    gr_vec_clear(out);
    gr_vec_clear(&out->looks);
    gr_vec_clear(&out->texts);
    const GrScene* sc = gr_scene_get(P, scene);
    Flat f;
    memset(&f, 0, sizeof f);
    f.P = P; f.out = out; f.plan = plan;
    f.rw = sc ? (float)sc->w : 0.0f; f.rh = sc ? (float)sc->h : 0.0f;
    f.minpx = fmaxf(min_px, FLATTEN_MIN_PX);
    f.max = max_items ? GR_MIN(max_items, (size_t)FLATTEN_MAX) : FLATTEN_MAX;
    if (sc) {
        Ctx cx;
        memset(&cx, 0, sizeof cx);
        cx.m[0] = cx.m[3] = 1.0f;
        cx.opacity = 1.0f;
        const Scope root = { &sc->params, NULL, 0, 0, false };
        /* kept between calls (the production lives on one thread): grown to the longest scene */
        static uint32_t* ident;
        static size_t ident_n;
        size_t most = 0;
        for (size_t i = 0; i < P->scenes.count; ++i) most = GR_MAX(most, P->scenes.items[i].layers.count);
        if (most > ident_n) {
            uint32_t* q = (uint32_t*)realloc(ident, most * sizeof(uint32_t));
            if (q) { for (size_t i = ident_n; i < most; ++i) q[i] = (uint32_t)i; ident = q; ident_n = most; }
        }
        f.ident = most <= ident_n ? ident : NULL;
        flatten_scene(&f, sc, &cx, &root, 0, NULL);
    }
    finish_list(out);
    if (cut) *cut = f.cut;
    return out->count;
}

size_t gr_scene_flatten(GrProduction* P, GrObjId scene, GrDrawList* out) { return gr_scene_flatten_at(P, scene, out, false, FLATTEN_MIN_PX, 0, NULL); }
size_t gr_scene_plan(GrProduction* P, GrObjId scene, GrDrawList* out)    { return gr_scene_flatten_at(P, scene, out, true, FLATTEN_MIN_PX, 0, NULL); }


/* ---- Latency ------------------------------------------------------------------------------------- */

/* Each nested scene's latency once per question, however many times it is shown (memo, by scene
   index: 0 not yet, 1 being worked out (a loop: counts as nothing), 2 known) */
typedef struct LatMemo { uint8_t* state; GrTime* worst; } LatMemo;
static GrSceneLatency latency_of(GrProduction* P, const GrScene* sc, GrTime compose, GrTimeList* waits, LatMemo* m, int depth);

static GrTime source_latency(GrProduction* P, const GrSource* s, GrTime compose, LatMemo* m, int depth) {
    if (s->kind != GR_SRC_SCENE) return s->latency;
    const GrScene* in = gr_scene_get(P, s->scene);
    if (!in || depth >= 16 || !m->state) return 0;
    const size_t k = scene_index(P, in);
    if (m->state[k] == 2) return m->worst[k];
    if (m->state[k] == 1) return 0;
    m->state[k] = 1;
    GrTimeList w = { 0 };
    const GrSceneLatency r = latency_of(P, in, compose, &w, m, depth + 1);
    gr_vec_free(&w);
    m->worst[k] = r.ok ? r.worst : 0;
    m->state[k] = 2;
    return m->worst[k];
}

GrSceneLatency gr_scene_latency(GrProduction* P, GrObjId scene, GrTime compose, GrTimeList* waits) {
    GrSceneLatency res = { false, 0, 0 };
    const GrScene* sc = gr_scene_get(P, scene);
    gr_vec_clear(waits);
    if (!sc) return res;
    LatMemo m = { (uint8_t*)calloc(P->scenes.count + 1, 1), (GrTime*)calloc(P->scenes.count + 1, sizeof(GrTime)) };
    if (m.state) m.state[scene_index(P, sc)] = 1;
    res = latency_of(P, sc, compose, waits, &m, 0);
    free(m.state);
    free(m.worst);
    return res;
}

static GrSceneLatency latency_of(GrProduction* P, const GrScene* sc, GrTime compose, GrTimeList* waits, LatMemo* lm, int depth) {
    GrSceneLatency res = { false, 0, 0 };
    gr_vec_clear(waits);
    const size_t n = sc->layers.count;
    /* Nodes: each layer's picture and sound; the compositor; the mix; the picture and the sound out (lip sync) */
    GrLatNode* nodes = (GrLatNode*)calloc(2 * n + 4, sizeof(GrLatNode));
    GrLatLink* links = (GrLatLink*)calloc(2 * n + 2, sizeof(GrLatLink));
    if (!nodes || !links || !gr_vec_reserve(waits, n)) { free(nodes); free(links); return res; }
    const uint32_t C = (uint32_t)(2 * n), M = C + 1, VO = C + 2, AO = C + 3;
    uint32_t L = 0;
    nodes[C].self = compose;
    nodes[VO].group = nodes[AO].group = 1;
    for (size_t i = 0; i < n; ++i) {
        const GrLayer* l = &sc->layers.items[i];
        const GrSource* s = gr_src_live(P, l->source);
        const GrTime lat = s ? source_latency(P, s, compose, lm, depth) : 0;
        GrLatNode* pic = &nodes[2 * i];
        GrLatNode* snd = &nodes[2 * i + 1];
        pic->self = snd->self = lat;
        if (l->delay_ms > 0.0f) { pic->policy = snd->policy = GR_LAT_DELAYED; pic->hold = snd->hold = (GrTime)(l->delay_ms * 1e6); }
        if (!l->visible) pic->policy = snd->policy = GR_LAT_FAST;      /* not shown: nobody waits for it */
        links[L++] = (GrLatLink){ (uint32_t)(2 * i), C, 0, 0 };
        if (s && s->channels && !l->mute) links[L++] = (GrLatLink){ (uint32_t)(2 * i + 1), M, 0, 0 };
    }
    links[L++] = (GrLatLink){ C, VO, 0, 0 };
    links[L++] = (GrLatLink){ M, AO, 0, 0 };
    GrLatGraph g;
    memset(&g, 0, sizeof g);
    g.nodes = nodes; g.links = links; g.node_count = (uint32_t)(2 * n + 4); g.link_count = L;
    const GrLatResult r = gr_lat_solve(&g);
    if (r.ok) {
        for (size_t i = 0; i < n; ++i) waits->items[i] = 0;
        for (uint32_t k = 0; k < L; ++k) if (links[k].to == C && links[k].from < C && !(links[k].from & 1u)) waits->items[links[k].from / 2] = links[k].wait;
        waits->count = n;
        res.ok = true;
        res.worst = r.worst;
        res.induced = r.induced;
    }
    gr_lat_free(&g);
    free(nodes);
    free(links);
    return res;
}

/* ---- Saving and loading -------------------------------------------------------------------------- */

/* Written into memory, then to the disk in one write: tens of megabytes in a few tens of milliseconds */
typedef struct Out { char* p; size_t n, cap; bool bad; } Out;

static bool out_room(Out* o, size_t more) {
    if (o->n + more <= o->cap) return true;
    size_t cap = o->cap ? o->cap : 1u << 16;
    while (cap < o->n + more) cap *= 2;
    char* p = (char*)realloc(o->p, cap);
    if (!p) { o->bad = true; return false; }
    o->p = p;
    o->cap = cap;
    return true;
}
static void out_mem(Out* o, const char* s, size_t n) { if (out_room(o, n)) { memcpy(o->p + o->n, s, n); o->n += n; } }
static void out_str(Out* o, const char* s) { out_mem(o, s, strlen(s)); }
static void out_chr(Out* o, char c) { if (out_room(o, 1)) o->p[o->n++] = c; }
static void out_u64(Out* o, uint64_t v) {
    char b[24];
    int i = 24;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    out_mem(o, b + i, (size_t)(24 - i));
}
static void out_i64(Out* o, int64_t v) { if (v < 0) { out_chr(o, '-'); out_u64(o, (uint64_t)(-(v + 1)) + 1u); } else out_u64(o, (uint64_t)v); }
/* A number as short as reads back exactly: whole numbers as such, the rest with as few digits as it takes */
static void out_num(Out* o, double v, bool single) {
    if (v == floor(v) && fabs(v) < 1e15) { out_i64(o, (int64_t)v); return; }
    char b[40];
    int n = snprintf(b, sizeof b, "%.6g", v);
    if (single ? strtof(b, NULL) != (float)v : strtod(b, NULL) != v) n = snprintf(b, sizeof b, single ? "%.9g" : "%.17g", v);
    if (n > 0) out_mem(o, b, (size_t)n);
}
static void out_hex8(Out* o, uint32_t v) {
    static const char kHex[] = "0123456789ABCDEF";
    char b[8];
    for (int i = 7; i >= 0; --i) { b[i] = kHex[v & 15u]; v >>= 4; }
    out_mem(o, b, 8);
}
/* Wide text as UTF-8, with \\ \n \t escaped */
static void out_text(Out* o, const wchar_t* w) {
    if (!out_room(o, wcslen(w) * 3 + 8)) return;
    for (; *w; ++w) {
        uint32_t c = *w;
        if (c >= 0xD800 && c < 0xDC00 && w[1] >= 0xDC00 && w[1] < 0xE000) { c = 0x10000u + ((c - 0xD800u) << 10) + (uint32_t)(w[1] - 0xDC00); ++w; if (!out_room(o, 4)) return; }
        char* d = o->p + o->n;
        if (c == '\\') { d[0] = '\\'; d[1] = '\\'; o->n += 2; }
        else if (c == '\n') { d[0] = '\\'; d[1] = 'n'; o->n += 2; }
        else if (c == '\t') { d[0] = '\\'; d[1] = 't'; o->n += 2; }
        else if (c < 0x80) { d[0] = (char)c; o->n += 1; }
        else if (c < 0x800) { d[0] = (char)(0xC0 | c >> 6); d[1] = (char)(0x80 | (c & 63)); o->n += 2; }
        else if (c < 0x10000) { d[0] = (char)(0xE0 | c >> 12); d[1] = (char)(0x80 | ((c >> 6) & 63)); d[2] = (char)(0x80 | (c & 63)); o->n += 3; }
        else { d[0] = (char)(0xF0 | c >> 18); d[1] = (char)(0x80 | ((c >> 12) & 63)); d[2] = (char)(0x80 | ((c >> 6) & 63)); d[3] = (char)(0x80 | (c & 63)); o->n += 4; }
    }
}

static void out_props(Out* o, const char* indent, GrObjType t, const void* obj) {
    int n;
    const GrProp* p = gr_props(t, &n);
    static GrStripParams fx0;
    static GrLayer l0;
    static bool have0;
    if (!have0) { gr_strip_defaults(&fx0); gr_layer_defaults(&l0); have0 = true; }
    for (int i = 0; i < n; ++i) {
        const char* base = (const char*)obj + p[i].off;
        /* A layer's properties only where they differ from a new layer's (an element has dozens) */
        if (t == GR_OBJ_LAYER) {
            if (p[i].type == GR_P_STR) { const wchar_t* s = *(wchar_t* const*)base; if (!s || !s[0]) continue; }
            else if (!memcmp(base, (const char*)&l0 + p[i].off, p[i].size)) continue;
        }
        /* A source's sound settings only where they differ from a new source's: the file stays readable */
        if (t == GR_OBJ_SOURCE && p[i].name[0] == 'f' && !strncmp(p[i].name, "fx.", 3) &&
            !memcmp(base, (const char*)&fx0 + (p[i].off - offsetof(GrSource, fx)), p[i].size)) continue;
        if (t == GR_OBJ_SOURCE && p[i].name[0] == 'm' && !strncmp(p[i].name, "mix.", 4)) {
            const GrSource* s = (const GrSource*)obj;
            if ((p[i].off == offsetof(GrSource, mix_fader) && s->mix_fader == 0.0f) || (p[i].off == offsetof(GrSource, mix_pan) && s->mix_pan == 0.0f) ||
                (p[i].off == offsetof(GrSource, mix_mute) && !s->mix_mute) || (p[i].off == offsetof(GrSource, mix_afv) && s->mix_afv)) continue;
        }
        /* an id or a class, only where there is one */
        if (p[i].type == GR_P_TEXT && !*(const wchar_t*)base && (!strcmp(p[i].name, "id") || !strcmp(p[i].name, "class"))) continue;
        out_str(o, indent);
        out_str(o, p[i].name);
        out_mem(o, " = ", 3);
        switch (p[i].type) {
            case GR_P_TEXT:  out_text(o, (const wchar_t*)base); break;
            case GR_P_STR:   out_text(o, *(wchar_t* const*)base ? *(wchar_t* const*)base : L""); break;
            case GR_P_FLOAT: out_num(o, *(const float*)base, true); break;
            case GR_P_BOOL:  out_str(o, *(const bool*)base ? "true" : "false"); break;
            case GR_P_COLOR: out_chr(o, '#'); out_hex8(o, *(const uint32_t*)base); break;
            case GR_P_ENUM:  out_str(o, gr_enum_name(&p[i], *(const int32_t*)base)); break;
            case GR_P_RATE:  { const GrRate* r = (const GrRate*)base; out_u64(o, r->num); out_chr(o, '/'); out_u64(o, r->den); break; }
            case GR_P_TIME:  out_num(o, (double)*(const GrTime*)base / 1e6, false); break;
            case GR_P_ID:    out_u64(o, *(const uint32_t*)base); break;
            default:         out_i64(o, *(const int32_t*)base); break;
        }
        out_chr(o, '\n');
    }
}

static void out_params(Out* o, const char* indent, const GrParamList* l) {
    for (size_t k = 0; k < l->count; ++k) {
        out_str(o, indent); out_str(o, "param = "); out_text(o, l->items[k].name); out_chr(o, '\t'); out_text(o, l->items[k].def); out_chr(o, '\n');
    }
}

static void out_head(Out* o, const char* indent, const char* what, GrObjId id) {
    out_str(o, indent); out_str(o, what); out_chr(o, ' '); out_u64(o, id); out_chr(o, '\n');
}

/* plain: without the drafts that hold nothing of their own */
static char* prod_text(GrProduction* P, size_t* len, bool plain) {
    Out o = { 0 };
    out_str(&o, "greedy production 1\n");
    for (size_t i = 0; i < P->sources.count; ++i) {
        const GrSource* s = &P->sources.items[i];
        out_head(&o, "", "source", s->id);
        out_props(&o, "  ", GR_OBJ_SOURCE, s);
        for (size_t k = 0; k < s->fields.count; ++k) { out_str(&o, "  field."); out_str(&o, s->fields.items[k].key); out_mem(&o, " = ", 3); out_text(&o, s->fields.items[k].value); out_chr(&o, '\n'); }
        for (size_t k = 0; k < s->spares.count; ++k) { out_str(&o, "  spare = "); out_u64(&o, s->spares.items[k]); out_chr(&o, '\n'); }
        for (size_t k = 0; k < s->marks.count; ++k) { out_str(&o, "  mark = "); out_i64(&o, s->marks.items[k]); out_chr(&o, '\n'); }
        for (int k = 0; k < GR_CURVES; ++k) {
            /* a curve: its number and its points, x y after x y */
            const GrCurve* cv = s->curves ? &s->curves[k] : NULL;
            if (!cv || !cv->n) continue;
            out_str(&o, "  curve = "); out_u64(&o, (uint64_t)k);
            for (int q = 0; q < cv->n; ++q) { out_chr(&o, ' '); out_num(&o, cv->x[q], true); out_chr(&o, ' '); out_num(&o, cv->y[q], true); }
            out_chr(&o, '\n');
        }
        out_str(&o, "end\n");
    }
    for (size_t i = 0; i < P->scenes.count; ++i) {
        const GrScene* sc = &P->scenes.items[i];
        if (plain && sc->draft_of && !gr_scene_pending(P, sc->draft_of)) continue;
        out_head(&o, "", "scene", sc->id);
        out_props(&o, "  ", GR_OBJ_SCENE, sc);
        for (size_t k = 0; k < sc->guides.count; ++k) { char g[48]; snprintf(g, sizeof g, "  guide = %c %g\n", sc->guides.items[k].vertical ? 'v' : 'h', sc->guides.items[k].at); out_str(&o, g); }
        out_params(&o, "  ", &sc->params);
        for (size_t k = 0; k < sc->layers.count; ++k) {
            const GrLayer* l = &sc->layers.items[k];
            out_head(&o, "  ", "layer", l->id);
            out_props(&o, "    ", GR_OBJ_LAYER, l);
            out_params(&o, "    ", &l->params);
            for (size_t q = 0; q < l->binds.count; ++q) {
                wchar_t pr[32];
                for (int c = 0; c < 32; ++c) pr[c] = (wchar_t)(unsigned char)l->binds.items[q].prop[c];
                pr[31] = 0;
                out_str(&o, "    bind = "); out_text(&o, pr); out_chr(&o, '\t'); out_text(&o, l->binds.items[q].expr); out_chr(&o, '\n');
            }
            /* a path: its points, x y, the handles in and out, and what each does */
            for (size_t q = 0; q < l->pts.count; ++q) {
                const GrPathPt* pt = &l->pts.items[q];
                out_str(&o, "    point = ");
                out_num(&o, pt->x, true); out_chr(&o, ' '); out_num(&o, pt->y, true); out_chr(&o, ' ');
                out_num(&o, pt->ix, true); out_chr(&o, ' '); out_num(&o, pt->iy, true); out_chr(&o, ' ');
                out_num(&o, pt->ox, true); out_chr(&o, ' '); out_num(&o, pt->oy, true); out_chr(&o, ' ');
                out_u64(&o, pt->flags); out_chr(&o, '\n');
            }
            out_str(&o, "  end\n");
        }
        out_str(&o, "end\n");
    }
    for (size_t i = 0; i < P->banks.count; ++i) {
        out_head(&o, "", "bank", P->banks.items[i].id);
        out_props(&o, "  ", GR_OBJ_BANK, &P->banks.items[i]);
        const GrCurve* sh = &P->banks.items[i].shape;
        if (sh->n) {
            out_str(&o, "  shape =");
            for (int q = 0; q < sh->n; ++q) { out_chr(&o, ' '); out_num(&o, sh->x[q], true); out_chr(&o, ' '); out_num(&o, sh->y[q], true); }
            out_chr(&o, '\n');
        }
        out_str(&o, "end\n");
    }
    for (size_t i = 0; i < P->tasks.count; ++i) {
        const GrTask* t = &P->tasks.items[i];
        out_head(&o, "", "task", t->id);
        out_props(&o, "  ", GR_OBJ_TASK, t);
        for (size_t k = 0; k < t->params.count; ++k) {
            out_str(&o, "  param = "); out_text(&o, t->params.items[k].name); out_chr(&o, '\t'); out_text(&o, t->params.items[k].def); out_chr(&o, '\n');
        }
        for (size_t k = 0; k < t->steps.count; ++k) {
            const GrStep* s = &t->steps.items[k];
            wchar_t prop[24];
            for (int c = 0; c < 24; ++c) prop[c] = (wchar_t)(unsigned char)s->prop[c];
            prop[23] = 0;
            out_str(&o, "  step = "); out_str(&o, gr_act_names[s->act]); out_chr(&o, '\t'); out_text(&o, s->target); out_chr(&o, '\t');
            out_text(&o, prop); out_chr(&o, '\t'); out_text(&o, s->value);
            char tm[64];
            snprintf(tm, sizeof tm, "\t%g\t%g\t%s\n", s->at_ms, s->dur_ms, gr_ease_names[s->ease < GR_EASES ? s->ease : 0]);
            out_str(&o, tm);
        }
        for (size_t k = 0; k < t->tracks.count; ++k) {
            const GrTrack* tr = &t->tracks.items[k];
            out_str(&o, "  track = "); out_text(&o, tr->target); out_chr(&o, '\t'); out_str(&o, tr->prop); if (tr->off) out_str(&o, "\toff"); out_chr(&o, '\n');
            for (size_t q = 0; q < tr->keys.count; ++q) {
                const GrKey* ky = &tr->keys.items[q];
                out_str(&o, "  point = "); out_num(&o, ky->at_ms, true); out_chr(&o, ' '); out_num(&o, ky->v, false); out_chr(&o, ' ');
                out_str(&o, gr_ease_names[ky->ease < GR_EASES ? ky->ease : 0]); out_chr(&o, '\n');
            }
        }
        for (size_t k = 0; k < t->signals.count; ++k) {
            const GrSignal* sg = &t->signals.items[k];
            out_str(&o, "  signal = "); out_str(&o, gr_sig_names[sg->kind < GR_SIG_KINDS ? sg->kind : 0]);
            out_chr(&o, ' '); out_u64(&o, sg->a); out_chr(&o, ' '); out_u64(&o, sg->b); out_chr(&o, ' '); out_u64(&o, sg->c); out_chr(&o, '\t'); out_text(&o, sg->label); out_chr(&o, '\n');
        }
        out_str(&o, "end\n");
    }
    if (o.bad) { free(o.p); swprintf(P->error, 160, L"Out of memory saving"); return NULL; }
    *len = o.n;
    return o.p;
}

char* gr_prod_text(GrProduction* P, size_t* len) { return prod_text(P, len, false); }

bool gr_prod_save(GrProduction* P, const wchar_t* path) {
    Out o = { 0 };
    o.p = gr_prod_text(P, &o.n);
    if (!o.p) return false;
    wchar_t tmp[MAX_PATH + 8];
    swprintf(tmp, GR_COUNT(tmp), L"%ls.tmp", path);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(o.p); swprintf(P->error, 160, L"Cannot write %ls", tmp); return false; }
    bool ok = true;
    for (size_t at = 0; ok && at < o.n;) {
        DWORD put = 0;
        const DWORD want = (DWORD)GR_MIN(o.n - at, (size_t)1 << 30);
        ok = WriteFile(h, o.p + at, want, &put, NULL) && put == want;
        at += put;
    }
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
    free(o.p);
    if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp);
        swprintf(P->error, 160, L"Cannot save %ls", path);
        return false;
    }
    P->dirty = false;
    return true;
}

/* A value as written: UTF-8 with \\ \n \t, into wide text, up to the end of the line (or a tab, with split_tabs) */
static void get_text(const char* in, wchar_t* out, int cap) {
    int o = 0;
    while (*in && *in != '\r' && *in != '\n' && o + 1 < cap) {
        uint32_t c = (unsigned char)*in++;
        if (c == '\\' && *in) { const char e = *in++; c = e == 'n' ? '\n' : e == 't' ? '\t' : (unsigned char)e; }
        else if (c >= 0xF0 && in[0] && in[1] && in[2]) { c = ((c & 7u) << 18) | ((in[0] & 63u) << 12) | ((in[1] & 63u) << 6) | (in[2] & 63u); in += 3; }
        else if (c >= 0xE0 && in[0] && in[1]) { c = ((c & 15u) << 12) | ((in[0] & 63u) << 6) | (in[1] & 63u); in += 2; }
        else if (c >= 0xC0 && in[0]) { c = ((c & 31u) << 6) | (in[0] & 63u); in += 1; }
        if (c >= 0x10000) {
            if (o + 2 >= cap) break;
            out[o++] = (wchar_t)(0xD800 + ((c - 0x10000) >> 10));
            out[o++] = (wchar_t)(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else out[o++] = (wchar_t)c;
    }
    out[o] = 0;
}

/* A curve's points, x y after x y, in order and within bounds (a damaged file never makes a curve that can't be drawn) */
static void get_points(char* at, GrCurve* cv) {
    cv->n = 0;
    while (cv->n < GR_CURVE_PTS) {
        char* e2;
        const float x = strtof(at, &e2);
        if (e2 == at) break;
        const float y = strtof(e2, &at);
        if (at == e2) break;
        if (!(x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f) || (cv->n && x <= cv->x[cv->n - 1])) continue;
        cv->x[cv->n] = x; cv->y[cv->n] = y; cv->n++;
    }
}

/* The fields of a tab-separated value (escaped tabs are not separators) */
static int split_tabs(char* s, char** parts, int max) {
    int n = 0;
    parts[n++] = s;
    for (char* c = s; *c && n < max; ++c) {
        if (*c == '\\' && c[1]) { ++c; continue; }
        if (*c == '\t') { *c = 0; parts[n++] = c + 1; }
    }
    return n;
}

/* A property read straight from the file's text: numbers never go through wide text */
static void load_prop(GrProduction* P, GrObjType t, void* obj, const GrProp* p, const char* val) {
    char* base = (char*)obj + p->off;
    switch (p->type) {
        case GR_P_FLOAT: *(float*)base = strtof(val, NULL); break;
        case GR_P_INT:   *(int32_t*)base = (int32_t)strtol(val, NULL, 10); break;
        case GR_P_ID:    *(uint32_t*)base = (uint32_t)strtoul(val, NULL, 10); break;      /* ids as written, never names */
        case GR_P_BOOL:  *(bool*)base = val[0] == 't' || val[0] == '1' || (val[0] == 'o' && val[1] == 'n'); break;
        case GR_P_COLOR: {
            const char* h = val[0] == '#' ? val + 1 : val;
            char* end;
            uint32_t v = (uint32_t)strtoul(h, &end, 16);
            if (end - h <= 6) v |= 0xFF000000u;
            *(uint32_t*)base = v;
            break;
        }
        case GR_P_TIME:  *(GrTime*)base = (GrTime)llround(strtod(val, NULL) * 1e6); break;
        case GR_P_RATE: {
            GrRate* r = (GrRate*)base;
            char* end;
            r->num = (uint32_t)strtoul(val, &end, 10);
            r->den = *end == '/' ? (uint32_t)strtoul(end + 1, NULL, 10) : 1u;
            break;
        }
        case GR_P_STR: {
            /* any length: as long as the line */
            const size_t n = strlen(val) + 1;
            wchar_t* w = (wchar_t*)malloc(n * sizeof(wchar_t));
            if (!w) break;
            get_text(val, w, (int)n);
            free(*(wchar_t**)base);
            *(wchar_t**)base = w[0] ? w : NULL;
            if (!w[0]) free(w);
            break;
        }
        case GR_P_ENUM: {
            size_t n = 0;
            while (val[n] && val[n] != '\r' && val[n] != '\n') n++;
            for (int i = 0; i < p->count; ++i) if (strlen(p->names[i]) == n && !_strnicmp(p->names[i], val, n)) { *(int32_t*)base = i; return; }
            *(int32_t*)base = GR_CLAMP((int32_t)strtol(val, NULL, 10), 0, p->count - 1);
            break;
        }
        default: {
            wchar_t w[512];
            get_text(val, w, 512);
            gr_prop_set(P, t, obj, p, w);
            break;
        }
    }
}

/* A header line, "<word> <id>", at s */
static bool head(const char* s, const char* word, size_t n, unsigned* id) {
    if (strncmp(s, word, n) || s[n] != ' ' || s[n + 1] < '0' || s[n + 1] > '9') return false;
    *id = (unsigned)strtoul(s + n + 1, NULL, 10);
    return true;
}

typedef enum Loaded { LOAD_OK, LOAD_CUT, LOAD_BAD, LOAD_UNREAD, LOAD_NOMEM } Loaded;

static Loaded parse(GrProduction* P, char* text, size_t got, const wchar_t* path);

static Loaded load_file(GrProduction* P, const wchar_t* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) { swprintf(P->error, 160, L"Cannot open %ls", path); return LOAD_UNREAD; }
    LARGE_INTEGER size;
    char* text = NULL;
    bool read = GetFileSizeEx(h, &size) && size.QuadPart < ((LONGLONG)1 << 31) && (text = (char*)malloc((size_t)size.QuadPart + 1)) != NULL;
    DWORD got = 0;
    read = read && ReadFile(h, text, (DWORD)size.QuadPart, &got, NULL) && got == (DWORD)size.QuadPart;
    CloseHandle(h);
    if (!read) { free(text); swprintf(P->error, 160, L"Cannot read %ls", path); return LOAD_UNREAD; }
    text[got] = 0;
    if (strncmp(text, "greedy production", 17)) { free(text); swprintf(P->error, 160, L"Not a Greedy production"); return LOAD_BAD; }
    const Loaded r = parse(P, text, got, path);
    free(text);
    return r;
}

/* What P holds replaced with what the text says (the text is written on) */
static Loaded parse(GrProduction* P, char* text, size_t got, const wchar_t* path) {
    gr_prod_free(P);
    P->loading = true;
    GrObjType cur = GR_OBJ_TYPES;
    size_t ci = 0;                  /* index of the object being read */
    bool in_layer = false, ok = true;
    GrObjId maxid = 0;
    int next[GR_OBJ_TYPES] = { 0 };  /* the property expected next: written in table order, so found at once */
    char* line = strchr(text, '\n');
    line = line ? line + 1 : text + got;
    while (*line) {
        char* eol = strchr(line, '\n');
        char* after = eol ? eol + 1 : line + strlen(line);
        if (eol) { *eol = 0; if (eol > line && eol[-1] == '\r') eol[-1] = 0; }
        char* s = line;
        line = after;
        while (*s == ' ') s++;
        if (!*s || *s == '#') continue;
        unsigned id = 0;
        if (!strcmp(s, "end")) {
            if (in_layer) in_layer = false;
            else cur = GR_OBJ_TYPES;
            continue;
        }
        if (cur == GR_OBJ_TYPES && head(s, "source", 6, &id)) {
            GrSource* src = gr_src_add(P, GR_SRC_COLOR, L"");
            if (!src) { ok = false; break; }
            src->id = id; cur = GR_OBJ_SOURCE; ci = P->sources.count - 1; next[cur] = 0;
        } else if (cur == GR_OBJ_TYPES && head(s, "scene", 5, &id)) {
            GrScene* sc = gr_scene_add(P, L"", 0, 0, (GrRate){ 0, 0 });
            if (!sc) { ok = false; break; }
            sc->id = id; cur = GR_OBJ_SCENE; ci = P->scenes.count - 1; next[cur] = 0;
        } else if (cur == GR_OBJ_SCENE && head(s, "layer", 5, &id)) {
            GrLayer l;
            gr_layer_defaults(&l);              /* what isn't written is as a new layer has it */
            l.id = id;
            if (!gr_vec_push(&P->scenes.items[ci].layers, l)) { ok = false; break; }
            in_layer = true;
            next[GR_OBJ_LAYER] = 0;
        } else if (cur == GR_OBJ_TYPES && head(s, "bank", 4, &id)) {
            GrBank* b = gr_bank_add(P, L"");
            if (!b) { ok = false; break; }
            b->id = id; cur = GR_OBJ_BANK; ci = P->banks.count - 1; next[cur] = 0;
        } else if (cur == GR_OBJ_TYPES && head(s, "task", 4, &id)) {
            GrTask* t = gr_task_add(P, L"");
            if (!t) { ok = false; break; }
            t->id = id; cur = GR_OBJ_TASK; ci = P->tasks.count - 1; next[cur] = 0;
        } else {
            /* key = value */
            char* eq = strstr(s, " = ");
            if (!eq || cur == GR_OBJ_TYPES) continue;
            *eq = 0;
            char* val = eq + 3;
            const GrObjType t = in_layer ? GR_OBJ_LAYER : cur;
            void* obj = t == GR_OBJ_SOURCE ? (void*)&P->sources.items[ci] : t == GR_OBJ_SCENE ? (void*)&P->scenes.items[ci] :
                        t == GR_OBJ_LAYER ? (void*)&P->scenes.items[ci].layers.items[P->scenes.items[ci].layers.count - 1] :
                        t == GR_OBJ_BANK ? (void*)&P->banks.items[ci] : (void*)&P->tasks.items[ci];
            if (t == GR_OBJ_SOURCE && !strncmp(s, "field.", 6)) {
                wchar_t w[160]; get_text(val, w, 160);
                gr_src_field(P, (GrSource*)obj, s + 6, w);
            } else if (t == GR_OBJ_SOURCE && !strcmp(s, "spare")) {
                const GrObjId sid = (GrObjId)strtoul(val, NULL, 10);
                gr_vec_push(&((GrSource*)obj)->spares, sid);
            } else if (t == GR_OBJ_SOURCE && !strcmp(s, "curve")) {
                char* end;
                const long k = strtol(val, &end, 10);
                if (k < 0 || k >= GR_CURVES) continue;
                GrCurve* cv = gr_src_curves((GrSource*)obj);
                if (!cv) continue;
                get_points(end, cv + k);
            } else if (t == GR_OBJ_BANK && !strcmp(s, "shape")) {
                get_points(val, &((GrBank*)obj)->shape);
            } else if (t == GR_OBJ_SCENE && !strcmp(s, "guide")) {
                GrGuide g = { val[0] == 'v', strtof(val + 1, NULL) };
                gr_vec_push(&((GrScene*)obj)->guides, g);
            } else if (t == GR_OBJ_SOURCE && !strcmp(s, "mark")) {
                const GrTime m = (GrTime)_strtoi64(val, NULL, 10);
                gr_vec_push(&((GrSource*)obj)->marks, m);
            } else if ((t == GR_OBJ_LAYER || t == GR_OBJ_SCENE) && !strcmp(s, "param")) {
                char* parts[2] = { val, NULL };
                const int np = split_tabs(val, parts, 2);
                GrParam pm;
                memset(&pm, 0, sizeof pm);
                get_text(parts[0], pm.name, 32);
                if (np > 1) get_text(parts[1], pm.def, 96);
                gr_vec_push(t == GR_OBJ_LAYER ? &((GrLayer*)obj)->params : &((GrScene*)obj)->params, pm);
            } else if (t == GR_OBJ_LAYER && !strcmp(s, "bind")) {
                char* parts[2] = { val, NULL };
                if (split_tabs(val, parts, 2) < 2) continue;
                GrBind b;
                memset(&b, 0, sizeof b);
                strncpy(b.prop, parts[0], sizeof b.prop - 1);
                get_text(parts[1], b.expr, (int)GR_COUNT(b.expr));
                gr_vec_push(&((GrLayer*)obj)->binds, b);
            } else if (t == GR_OBJ_LAYER && !strcmp(s, "point")) {
                GrPathPt pt;
                char* e = val;
                pt.x = strtof(e, &e); pt.y = strtof(e, &e); pt.ix = strtof(e, &e); pt.iy = strtof(e, &e);
                pt.ox = strtof(e, &e); pt.oy = strtof(e, &e); pt.flags = (uint32_t)strtoul(e, &e, 10);
                gr_vec_push(&((GrLayer*)obj)->pts, pt);
            } else if (t == GR_OBJ_TASK && !strcmp(s, "param")) {
                char* parts[2] = { val, NULL };
                const int np = split_tabs(val, parts, 2);
                wchar_t a[32], b[96];
                get_text(parts[0], a, 32);
                if (np > 1) get_text(parts[1], b, 96); else b[0] = 0;
                gr_task_param((GrTask*)obj, a, b);
            } else if (t == GR_OBJ_TASK && !strcmp(s, "track")) {
                char* parts[3] = { val, NULL, NULL };
                const int np = split_tabs(val, parts, 3);
                if (np < 2) continue;
                GrTrack tr;
                memset(&tr, 0, sizeof tr);
                get_text(parts[0], tr.target, (int)GR_COUNT(tr.target));
                strncpy(tr.prop, parts[1], sizeof tr.prop - 1);
                tr.off = np > 2 && !strncmp(parts[2], "off", 3);
                gr_vec_push(&((GrTask*)obj)->tracks, tr);
            } else if (t == GR_OBJ_TASK && !strcmp(s, "point")) {
                GrTask* tk = (GrTask*)obj;
                if (!tk->tracks.count) continue;
                char* e = val;
                GrKey ky;
                memset(&ky, 0, sizeof ky);
                ky.at_ms = fmaxf(0.0f, strtof(e, &e));
                ky.v = strtod(e, &e);
                while (*e == ' ') e++;
                for (int k = 0; k < GR_EASES; ++k) if (!strcmp(e, gr_ease_names[k])) ky.ease = (uint8_t)k;
                GrTrack* tr = &tk->tracks.items[tk->tracks.count - 1];
                if (!tr->keys.count || tr->keys.items[tr->keys.count - 1].at_ms < ky.at_ms) gr_vec_push(&tr->keys, ky);      /* in order, as written */
            } else if (t == GR_OBJ_TASK && !strcmp(s, "signal")) {
                char* parts[2] = { val, NULL };
                const int np = split_tabs(val, parts, 2);
                GrSignal sg;
                memset(&sg, 0, sizeof sg);
                char* e = strchr(parts[0], ' ');
                if (!e) continue;
                *e++ = 0;
                int kind = -1;
                for (int k = 0; k < GR_SIG_KINDS; ++k) if (!strcmp(parts[0], gr_sig_names[k])) kind = k;
                if (kind < 0) continue;
                sg.kind = (uint32_t)kind;
                sg.a = (uint32_t)strtoul(e, &e, 10); sg.b = (uint32_t)strtoul(e, &e, 10); sg.c = (uint32_t)strtoul(e, &e, 10);
                if (np > 1) get_text(parts[1], sg.label, (int)GR_COUNT(sg.label));
                gr_vec_push(&((GrTask*)obj)->signals, sg);
            } else if (t == GR_OBJ_TASK && !strcmp(s, "step")) {
                char* parts[7] = { val, NULL, NULL, NULL, NULL, NULL, NULL };
                const int np = split_tabs(val, parts, 7);
                int act = -1;
                for (int k = 0; k < GR_ACT_KINDS; ++k) if (!strcmp(parts[0], gr_act_names[k])) act = k;
                if (act < 0 || np < 4) continue;
                wchar_t tg[96], pr[24], vl[160];
                get_text(parts[1], tg, 96); get_text(parts[2], pr, 24); get_text(parts[3], vl, 160);
                char prop[24];
                WideCharToMultiByte(CP_UTF8, 0, pr, -1, prop, (int)sizeof prop, NULL, NULL);
                GrTask* tk = (GrTask*)obj;
                if (gr_task_step(tk, (GrActKind)act, tg, prop, vl) && np >= 7) {
                    GrStep* st = &tk->steps.items[tk->steps.count - 1];
                    st->at_ms = fmaxf(0.0f, strtof(parts[4], NULL));
                    st->dur_ms = fmaxf(0.0f, strtof(parts[5], NULL));
                    for (char* e = parts[6] + strlen(parts[6]); e > parts[6] && (e[-1] == '\r' || e[-1] == ' '); ) *--e = 0;
                    for (int k = 0; k < GR_EASES; ++k) if (!strcmp(parts[6], gr_ease_names[k])) st->ease = (uint8_t)k;
                }
            } else {
                int n;
                const GrProp* props = gr_props(t, &n);
                const GrProp* p = NULL;
                if (next[t] < n && !strcmp(props[next[t]].name, s)) p = &props[next[t]];
                else p = gr_prop_find(t, s);
                if (!p) continue;                           /* from a newer Greedy: kept going */
                next[t] = (int)(p - props) + 1;
                load_prop(P, t, obj, p, val);
            }
        }
        if (id > maxid) maxid = id;
    }
    /* ended inside something, or with more after a nought: not as it was written */
    const bool cut = cur != GR_OBJ_TYPES || in_layer || (size_t)(line - text) < got;
    P->loading = false;
    for (size_t i = 0; i < P->tasks.count; ++i) gr_task_sort(&P->tasks.items[i]);
    stale(P);                                   /* ids and names were set as read */
    P->next_id = maxid + 1;
    if (!ok) swprintf(P->error, 160, L"Out of memory reading %ls", path);
    touch(P, GR_OBJ_TYPES, 0);
    P->dirty = false;
    return !ok ? LOAD_NOMEM : cut ? LOAD_CUT : LOAD_OK;
}

/* ---- As it was: snapshots (scene/gr_undo) ----------------------------------------------------------- */

/* What is happening rather than what was made: not part of a snapshot, and kept when one is restored */
typedef struct LiveSrc { GrObjId id, spare; GrResId res; int res_kind, w, h, mark; wchar_t key[200]; wchar_t path[MAX_PATH]; GrRate fps; uint32_t fourcc, channels, rate; GrTime latency; } LiveSrc;

char* gr_prod_snapshot(GrProduction* P, size_t* len) {
    const size_t ns = P->sources.count, nb = P->banks.count;
    GrSource* s0 = (GrSource*)malloc((ns ? ns : 1) * sizeof *s0);
    GrBank* b0 = (GrBank*)malloc((nb ? nb : 1) * sizeof *b0);
    char* text = NULL;
    if (s0 && b0) {
        if (ns) memcpy(s0, P->sources.items, ns * sizeof *s0);
        if (nb) memcpy(b0, P->banks.items, nb * sizeof *b0);
        for (size_t i = 0; i < ns; ++i) {
            GrSource* s = &P->sources.items[i];
            s->play_mark = -1;
            if (s->kind != GR_SRC_DEVICE && s->kind != GR_SRC_FILE) continue;
            s->w = s->h = 0; s->fps = (GrRate){ 0, 1 }; s->fourcc = s->channels = s->rate = 0; s->latency = 0; s->using_spare = 0;
        }
        for (size_t i = 0; i < nb; ++i) P->banks.items[i].program = P->banks.items[i].preview = 0;
        text = prod_text(P, len, true);
        if (ns) memcpy(P->sources.items, s0, ns * sizeof *s0);
        if (nb) memcpy(P->banks.items, b0, nb * sizeof *b0);
    }
    free(s0);
    free(b0);
    return text;
}

bool gr_prod_restore(GrProduction* P, const char* text, size_t len) {
    if (len < 17 || strncmp(text, "greedy production", 17)) return false;
    const size_t ns = P->sources.count, nb = P->banks.count;
    size_t nd = 0;
    typedef struct Draft { GrObjId id, of; } Draft;
    LiveSrc* ls = (LiveSrc*)malloc((ns ? ns : 1) * sizeof *ls);
    GrBank* lb = (GrBank*)malloc((nb ? nb : 1) * sizeof *lb);
    Draft* dr = (Draft*)malloc((P->scenes.count ? P->scenes.count : 1) * sizeof *dr);
    char* copy = (char*)malloc(len + 1);
    if (!ls || !lb || !dr || !copy) { free(ls); free(lb); free(dr); free(copy); swprintf(P->error, 160, L"Out of memory"); return false; }
    memcpy(copy, text, len);
    copy[len] = 0;
    for (size_t i = 0; i < ns; ++i) {
        const GrSource* s = &P->sources.items[i];
        LiveSrc* q = &ls[i];
        *q = (LiveSrc){ .id = s->id, .spare = s->using_spare, .res = s->res, .res_kind = s->res_kind, .w = s->w, .h = s->h, .mark = s->play_mark, .fps = s->fps,
                        .fourcc = s->fourcc, .channels = s->channels, .rate = s->rate, .latency = s->latency };
        wcscpy(q->key, s->key);
        wcscpy(q->path, s->path);
    }
    if (nb) memcpy(lb, P->banks.items, nb * sizeof *lb);
    for (size_t i = 0; i < P->scenes.count; ++i) if (P->scenes.items[i].draft_of) dr[nd++] = (Draft){ P->scenes.items[i].id, P->scenes.items[i].draft_of };
    /* what runs goes on running: the runs and the moves are kept aside, with what isn't saved */
    void (*cb)(void*, GrObjType, GrObjId) = P->changed;
    const GrObjId next = P->next_id;
    const uint32_t version = P->version;
    const bool starting = P->starting;
    GrProduction keep;
    gr_prod_init(&keep);
    memcpy(&keep.runs, &P->runs, sizeof keep.runs);
    memcpy(&keep.anims, &P->anims, sizeof keep.anims);
    memset(&P->runs, 0, sizeof P->runs);
    memset(&P->anims, 0, sizeof P->anims);
    P->changed = NULL;
    const Loaded r = parse(P, copy, len, L"a snapshot");
    free(copy);
    memcpy(&P->runs, &keep.runs, sizeof P->runs);
    memcpy(&P->anims, &keep.anims, sizeof P->anims);
    for (size_t i = P->runs.count; i-- > 0;) if (!gr_task_get(P, P->runs.items[i].task)) gr_vec_remove(&P->runs, i);
    for (size_t i = 0; i < ns; ++i) {
        GrSource* s = gr_src_get(P, ls[i].id);
        if (!s) continue;
        s->play_mark = ls[i].mark;
        if (s->kind != GR_SRC_DEVICE && s->kind != GR_SRC_FILE) continue;
        if (ls[i].spare && gr_src_get(P, ls[i].spare)) s->using_spare = ls[i].spare;
        if (s->res_kind != ls[i].res_kind || wcscmp(s->key, ls[i].key) || wcscmp(s->path, ls[i].path)) continue;
        s->res = ls[i].res; s->w = ls[i].w; s->h = ls[i].h; s->fps = ls[i].fps; s->fourcc = ls[i].fourcc;
        s->channels = ls[i].channels; s->rate = ls[i].rate; s->latency = ls[i].latency;
    }
    for (size_t i = 0; i < nb; ++i) {
        GrBank* b = gr_bank_get(P, lb[i].id);
        if (!b) continue;
        b->program = gr_scene_get(P, lb[i].program) ? lb[i].program : 0;
        b->preview = gr_scene_get(P, lb[i].preview) ? lb[i].preview : 0;
        b->seen = lb[i].seen;
        if (lb[i].running && gr_scene_get(P, lb[i].to)) { b->running = true; b->manual = lb[i].manual; b->t0 = lb[i].t0; b->pos = lb[i].pos; b->from = lb[i].from; b->to = lb[i].to; }
    }
    P->next_id = GR_MAX(P->next_id, next);
    /* a preparation that held nothing yet isn't in a snapshot: it goes on, by the same id */
    for (size_t i = 0; i < nd; ++i) {
        if (gr_scene_get(P, dr[i].id) || draft_of(P, dr[i].of)) continue;
        GrScene* d = gr_scene_draft(P, dr[i].of, true);
        if (d) { d->id = dr[i].id; stale(P); }
    }
    P->starting = starting;
    P->changed = cb;
    P->version = version;                       /* whatever was kept for the version before is of another one */
    touch(P, GR_OBJ_TYPES, 0);
    free(ls); free(lb); free(dr);
    return r == LOAD_OK;
}

bool gr_prod_load(GrProduction* P, const wchar_t* path) {
    const Loaded r = load_file(P, path);
    return r == LOAD_OK || r == LOAD_CUT;
}

/* path with something before its extension */
static bool beside(const wchar_t* path, const wchar_t* what, const wchar_t* ext, wchar_t out[MAX_PATH]) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    const wchar_t* dot = wcsrchr(path, L'.');
    const int stem = dot && !wcschr(dot, L'\\') ? (int)(dot - path) : (int)wcslen(path);
    const int n = swprintf(out, MAX_PATH, L"%.*ls.%ls-%04u%02u%02u-%02u%02u%02u%ls", stem, path, what, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, ext);
    if (n < 0 || n >= MAX_PATH) out[0] = 0;
    return out[0] != 0;
}

GrOpened gr_prod_open(GrProduction* P, const wchar_t* path, wchar_t save[MAX_PATH], wchar_t kept[MAX_PATH]) {
    wcsncpy(save, path, MAX_PATH - 1);
    save[MAX_PATH - 1] = 0;
    kept[0] = 0;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return GR_OPENED_NONE;
    }
    Loaded r = load_file(P, path);
    for (int i = 0; r == LOAD_UNREAD && i < 5; ++i) { Sleep(100); r = load_file(P, path); }   /* an antivirus or a synced folder has it for a moment */
    if (r == LOAD_OK) return GR_OPENED_OK;
    if (r == LOAD_CUT || r == LOAD_BAD) {
        if (beside(path, L"damaged", L".greedy", kept) && CopyFileW(path, kept, TRUE)) {
            if (r == LOAD_BAD) gr_prod_free(P);
            return r == LOAD_CUT ? GR_OPENED_CUT : GR_OPENED_BAD;
        }
        kept[0] = 0;
    }
    if (r != LOAD_CUT) gr_prod_free(P);
    beside(path, L"new", L".greedy", save);
    return GR_OPENED_AWAY;
}

/* ---- Steps as text ---------------------------------------------------------------------------------- */

void gr_step_text(const GrStep* s, wchar_t* out, int cap) {
    swprintf(out, (size_t)cap, L"%hs | %ls | %hs | %ls", gr_act_names[s->act], s->target, s->prop, s->value);
}

/* One part between bars, trimmed */
static const wchar_t* step_part(const wchar_t* at, wchar_t* out, int cap) {
    while (*at == L' ') at++;
    const wchar_t* end = wcschr(at, L'|');
    const wchar_t* stop = end ? end : at + wcslen(at);
    const wchar_t* last = stop;
    while (last > at && last[-1] == L' ') last--;
    const int n = GR_MIN((int)(last - at), cap - 1);
    wmemcpy(out, at, (size_t)n);
    out[n] = 0;
    return end ? end + 1 : stop;
}

bool gr_step_parse(const wchar_t* text, GrStep* out) {
    wchar_t act[32], prop[24];
    GrStep s;
    memset(&s, 0, sizeof s);
    text = step_part(text, act, 32);
    text = step_part(text, s.target, (int)GR_COUNT(s.target));
    text = step_part(text, prop, 24);
    step_part(text, s.value, (int)GR_COUNT(s.value));
    int kind = -1;
    for (int i = 0; i < GR_ACT_KINDS; ++i) {
        wchar_t w[32];
        swprintf(w, 32, L"%hs", gr_act_names[i]);
        if (!_wcsicmp(w, act)) kind = i;
    }
    if (kind < 0) return false;
    s.act = (GrActKind)kind;
    for (int i = 0; i < 23 && prop[i]; ++i) s.prop[i] = (char)(prop[i] < 128 ? prop[i] : '?');
    *out = s;
    return true;
}