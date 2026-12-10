#include "scene/gr_scene.h"
#include "engine/gr_latency.h"
#include "base/gr_fexist.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

const char* const gr_act_names[GR_ACT_KINDS] = { "preview", "program", "cut", "auto", "tbar", "show", "hide", "toggle", "set", "field", "spare", "mark", "replay", "wait", "run" };
const char* const gr_src_kind_names[GR_SRC_KINDS] = { "device", "file", "scene", "color", "title", "replay" };
const char* const gr_title_names[GR_TITLE_KINDS] = { "lower third", "full", "ticker", "score", "clock", "bug" };
const char* const gr_trans_names[GR_TRANS_KINDS] = { "cut", "mix", "dip", "wipe", "push", "stinger" };
const char* const gr_ease_names[GR_EASES] = { "linear", "ease", "in", "out", "hold" };

float gr_ease(GrEase e, float t) {
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    switch (e) {
        case GR_EASE_INOUT: return t * t * (3.0f - 2.0f * t);          /* smoothstep: still at both ends */
        case GR_EASE_IN:    return t * t;
        case GR_EASE_OUT:   return 1.0f - (1.0f - t) * (1.0f - t);
        case GR_EASE_HOLD:  return t >= 1.0f ? 1.0f : 0.0f;
        default:            return t;
    }
}
static const char* const kBlendNames[GR_BLEND_KINDS] = { "normal", "add", "multiply", "screen", "luma key", "chroma key" };

/* ---- Property tables ----------------------------------------------------------------------------- */

#define P_(T, f, ty, lo, hi) { #f, ty, offsetof(T, f), sizeof(((T*)0)->f), lo, hi, NULL, 0 }
#define PE(T, f, names, n)   { #f, GR_P_ENUM, offsetof(T, f), sizeof(((T*)0)->f), 0, 0, names, n }
/* Named apart from the field, for nested settings (fx.eq3.gain is fx.eq[2].gain_db) */
#define PN(T, nm, f, ty, lo, hi) { nm, ty, offsetof(T, f), sizeof(((T*)0)->f), lo, hi, NULL, 0 }
#define PNE(T, nm, f, names, n)  { nm, GR_P_ENUM, offsetof(T, f), sizeof(((T*)0)->f), 0, 0, names, n }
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
};
static const GrProp kSceneProps[] = {
    P_(GrScene, name, GR_P_TEXT, 0, 0), P_(GrScene, w, GR_P_INT, 16, 16384), P_(GrScene, h, GR_P_INT, 16, 16384),
    P_(GrScene, fps, GR_P_RATE, 0, 0), P_(GrScene, bg, GR_P_COLOR, 0, 0), P_(GrScene, sample_rate, GR_P_INT, 8000, 768000),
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
};
static const GrProp kBankProps[] = {
    P_(GrBank, name, GR_P_TEXT, 0, 0), P_(GrBank, program, GR_P_ID, 0, 0), P_(GrBank, preview, GR_P_ID, 0, 0),
    PE(GrBank, trans, gr_trans_names, GR_TRANS_KINDS), P_(GrBank, trans_ms, GR_P_FLOAT, 0, 60000),
    P_(GrBank, dip, GR_P_COLOR, 0, 0), P_(GrBank, stinger, GR_P_ID, 0, 0),
};
static const GrProp kTaskProps[] = { P_(GrTask, name, GR_P_TEXT, 0, 0) };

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
        case GR_P_TEXT:  return 0.0;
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
        case GR_P_TEXT:  return;
        default:         *ip(obj, p) = (int32_t)llround(v); break;
    }
    touch(P, t, *(const GrObjId*)obj);
}

void gr_prop_get(const void* obj, const GrProp* p, wchar_t* out, int cap) {
    const char* base = (const char*)obj + p->off;
    switch (p->type) {
        case GR_P_TEXT:  swprintf(out, (size_t)cap, L"%ls", (const wchar_t*)base); break;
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

bool gr_prop_set(GrProduction* P, GrObjType t, void* obj, const GrProp* p, const wchar_t* text) {
    while (*text == L' ') text++;
    char* base = (char*)obj + p->off;
    /* Relative: "+=n", "-=n" on numbers */
    if ((text[0] == L'+' || text[0] == L'-') && text[1] == L'=' && p->type != GR_P_TEXT) {
        const double d = wcstod(text + 2, NULL);
        gr_prop_set_num(P, t, obj, p, gr_prop_num(obj, p) + (text[0] == L'+' ? d : -d));
        return true;
    }
    switch (p->type) {
        case GR_P_TEXT: {
            if (!strcmp(p->name, "name")) stale(P);      /* found by it */
            const size_t cap = p->size / sizeof(wchar_t);
            wcsncpy((wchar_t*)base, text, cap - 1);
            ((wchar_t*)base)[cap - 1] = 0;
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
static void free_task(GrTask* t) { gr_vec_free(&t->params); gr_vec_free(&t->steps); }

void gr_prod_free(GrProduction* P) {
    for (size_t i = 0; i < P->sources.count; ++i) free_source(&P->sources.items[i]);
    for (size_t i = 0; i < P->scenes.count; ++i) { gr_vec_free(&P->scenes.items[i].layers); gr_vec_free(&P->scenes.items[i].guides); }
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
    for (size_t i = 0; i < P->scenes.count; ++i) names_put(P, P->scenes.items[i].id, GR_OBJ_SCENE, 0, P->scenes.items[i].name, false);
    for (size_t i = 0; i < P->scenes.count; ++i)
        for (size_t k = 0; k < P->scenes.items[i].layers.count; ++k) {
            const GrLayer* l = &P->scenes.items[i].layers.items[k];
            names_put(P, l->id, GR_OBJ_LAYER, P->scenes.items[i].id, l->name, false);
            names_put(P, l->id, GR_OBJ_LAYER, 0, l->name, true);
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
    if (t == GR_OBJ_LAYER) names_put(P, id, t, 0, name, true);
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
        for (size_t i = 0; i < sc->layers.count; ++i) if (sc->layers.items[i].source != id) sc->layers.items[o++] = sc->layers.items[i];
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

GrScene* gr_scene_dup(GrProduction* P, GrObjId id) {
    GrScene* src = gr_scene_get(P, id);
    if (!src) return NULL;
    wchar_t name[64];
    swprintf(name, 64, L"%ls copy", src->name);
    const size_t at = (size_t)(src - P->scenes.items);
    GrScene* d = gr_scene_add(P, name, src->w, src->h, src->fps);
    if (!d) return NULL;
    src = &P->scenes.items[at];                         /* the array may have moved */
    d->bg = src->bg;
    d->sample_rate = src->sample_rate;
    if (!gr_vec_reserve(&d->layers, src->layers.count)) return d;
    for (size_t i = 0; i < src->layers.count; ++i) { GrLayer l = src->layers.items[i]; l.id = new_id(P); d->layers.items[d->layers.count++] = l; }
    for (size_t i = 0; i < src->guides.count; ++i) gr_vec_push(&d->guides, src->guides.items[i]);
    stale(P);
    touch(P, GR_OBJ_SCENE, d->id);
    return d;
}

void gr_scene_remove(GrProduction* P, GrObjId id) {
    for (size_t i = 0; i < P->sources.count; ++i) if (P->sources.items[i].kind == GR_SRC_SCENE && P->sources.items[i].scene == id) P->sources.items[i].scene = 0;
    for (size_t i = 0; i < P->banks.count; ++i) {
        GrBank* b = &P->banks.items[i];
        if (b->program == id) b->program = 0;
        if (b->preview == id) b->preview = 0;
        if (b->running && (b->from == id || b->to == id)) b->running = false;
    }
    for (size_t i = 0; i < P->scenes.count; ++i)
        if (P->scenes.items[i].id == id) {
            gr_vec_free(&P->scenes.items[i].layers);
            gr_vec_free(&P->scenes.items[i].guides);
            memmove(&P->scenes.items[i], &P->scenes.items[i + 1], (P->scenes.count - i - 1) * sizeof(GrScene));
            P->scenes.count--;
            break;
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
    if (s->kind == GR_SRC_SCENE && contains(P, s->scene, sc->id, 0)) { swprintf(P->error, 160, L"\"%ls\" shows this scene: it cannot go inside it", s->name); return NULL; }
    GrLayer l;
    memset(&l, 0, sizeof l);
    l.id = new_id(P);
    l.source = source;
    copy_name(l.name, GR_COUNT(l.name), s->name);
    l.opacity = 1.0f;
    l.visible = true;
    l.key_color = 0xFF00B140u;
    l.key_tol = 0.3f;
    l.in_ms = l.out_ms = 300.0f;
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

void gr_layer_remove(GrProduction* P, GrScene* sc, GrObjId id) {
    size_t i;
    if (!gr_layer_get(sc, id, &i)) return;
    memmove(&sc->layers.items[i], &sc->layers.items[i + 1], (sc->layers.count - i - 1) * sizeof(GrLayer));
    sc->layers.count--;
    stale(P);
    touch(P, GR_OBJ_LAYER, id);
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
    return end;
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
static void* object_named(GrProduction* P, const wchar_t* name, GrObjType* type) {
    void* o;
    if ((o = gr_layer_find(P, name, NULL))) { *type = GR_OBJ_LAYER; return o; }
    if ((o = gr_src_find(P, name)))         { *type = GR_OBJ_SOURCE; return o; }
    if ((o = gr_scene_find(P, name)))       { *type = GR_OBJ_SCENE; return o; }
    if (name[0] && (o = gr_bank_find(P, name))) { *type = GR_OBJ_BANK; return o; }
    if ((o = gr_task_find(P, name)))        { *type = GR_OBJ_TASK; return o; }
    return NULL;
}

static bool start_run(GrProduction* P, GrObjId task, const wchar_t* const* args, int nargs, GrTime now, const GrRun* caller);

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
            GrLayer* l = gr_layer_find(P, target, NULL);
            if (!l) { swprintf(P->error, 160, L"%ls: no layer \"%ls\"", t->name, target); return -1; }
            l->visible = st->act == GR_ACT_SHOW ? true : st->act == GR_ACT_HIDE ? false : !l->visible;
            touch(P, GR_OBJ_LAYER, l->id);
            return 0;
        }
        case GR_ACT_SET: {
            GrObjType type;
            void* o = object_named(P, target, &type);
            const GrProp* p = o ? gr_prop_find(type, st->prop) : NULL;
            if (!p) { swprintf(P->error, 160, L"%ls: nothing called \"%ls\" with \"%hs\"", t->name, target, st->prop); return -1; }
            const bool number = p->type == GR_P_FLOAT || p->type == GR_P_INT;
            if (st->dur_ms <= 0.0f || !number) return gr_prop_set(P, type, o, p, value) ? 0 : -1;
            /* Over a duration: from where it is now to the value (relative values counted from here) */
            const double from = gr_prop_num(o, p);
            double to = wcstod(value + ((value[0] == L'+' || value[0] == L'-') && value[1] == L'=' ? 2 : 0), NULL);
            if (value[1] == L'=' && value[0] == L'+') to = from + to;
            else if (value[1] == L'=' && value[0] == L'-') to = from - to;
            GrObjId scene = 0;
            if (type == GR_OBJ_LAYER) { GrScene* sc = NULL; gr_layer_find(P, target, &sc); scene = sc ? sc->id : 0; }
            GrAnim a = { type, *(const GrObjId*)o, scene, p, from, to, now, (GrTime)llround(st->dur_ms * 1e6), st->ease, t->id };
            size_t k = 0;
            while (k < P->anims.count && !(P->anims.items[k].obj == a.obj && P->anims.items[k].prop == p)) k++;
            if (k < P->anims.count) P->anims.items[k] = a;
            else if (!gr_vec_push(&P->anims, a)) return gr_prop_set(P, type, o, p, value) ? 0 : -1;
            return 0;
        }
        case GR_ACT_FIELD: {
            GrSource* s = gr_src_find(P, target);
            if (!s) { swprintf(P->error, 160, L"%ls: no title \"%ls\"", t->name, target); return -1; }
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
        if (!t || r->step >= t->steps.count) return false;
        const GrStep st = t->steps.items[r->step];
        const GrTime due = r->t0 + (GrTime)llround(st.at_ms * 1e6);
        if (now < due) { r->wake = due; return true; }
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
    for (size_t i = 0; over && i < n; ++i) if (P->runs.items[i].wake <= now) over[i] = !advance(P, i, now);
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
        if (!s->auto_spare || present(P, s)) continue;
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

typedef struct Flat {
    GrProduction* P;
    GrDrawList*   out;
    bool          plan;
    float         rw, rh, minpx;          /* the top canvas; the least size kept inside nested scenes */
    size_t        max;                    /* items at most: the topmost are kept */
    bool          cut;                    /* some were left out for it */
} Flat;

static bool unseen(const GrDrawItem* it, float rw, float rh, bool plan, float minpx) {
    if (!plan && it->opacity < FLATTEN_MIN_OPAC) return true;
    if (fmaxf(fabsf(it->w), fabsf(it->h)) < minpx) return true;
    /* Off the top canvas: by a circle round its box, which any rotation stays inside */
    const float r = 0.5f * sqrtf(it->w * it->w + it->h * it->h), cx = it->x + it->w * 0.5f, cy = it->y + it->h * 0.5f;
    if (cx + r < 0.0f || cy + r < 0.0f || cx - r > rw || cy - r > rh) return !plan;
    if (it->clip_w > 0.0f && (it->clip_x + it->clip_w < 0.0f || it->clip_y + it->clip_h < 0.0f || it->clip_x > rw || it->clip_y > rh)) return !plan;
    return false;
}

/* `chain`: the scenes being flattened above this one. A scene on it is never entered again: a loop
   made by a file edited by hand, or any way past the checks, can't recurse. rw x rh: the top canvas. */
static void flatten(Flat* f, const GrScene* sc, const GrDrawItem* parent, float sx, float sy, int depth, const GrObjId* chain) {
    GrProduction* P = f->P;
    const bool plan = f->plan;
    if (depth > 16) return;
    GrObjId path[18];
    for (int k = 0; k < depth; ++k) path[k] = chain[k];
    path[depth] = sc->id;
    /* Top to bottom (the list is turned round at the end): past the limit, what is left out is underneath */
    for (size_t j = sc->layers.count; j-- > 0;) {
        if (f->out->count >= f->max) { f->cut = true; return; }
        const GrLayer* l = &sc->layers.items[j];
        uint8_t state = parent ? parent->state : 0;
        if (!l->visible || l->opacity <= 0.0f) { if (!plan) continue; state |= GR_ITEM_HIDDEN; }
        const GrSource* s = gr_src_live(P, l->source);
        if (!s) continue;
        if (!present(P, s)) { if (!plan || s->kind == GR_SRC_SCENE) continue; state |= GR_ITEM_MISSING; }
        if ((s->kind == GR_SRC_DEVICE || s->kind == GR_SRC_FILE) && !s->w && !s->h && s->channels) continue;    /* sound only: nothing to draw */
        GrDrawItem it;
        memset(&it, 0, sizeof it);
        it.source = s->id;
        it.layer = l->id;
        it.scene = sc->id;
        it.depth = depth;
        it.state = state;
        it.crop_l = l->crop_l; it.crop_t = l->crop_t; it.crop_r = l->crop_r; it.crop_b = l->crop_b;
        it.blend = l->blend;
        it.rot = l->rot;
        it.opacity = l->opacity;
        if (!parent) {
            it.x = l->x; it.y = l->y; it.w = l->w; it.h = l->h;
        } else {
            /* Into the parent layer's box: scaled, then turned about its centre */
            float cx = parent->x + (l->x + l->w * 0.5f) * sx, cy = parent->y + (l->y + l->h * 0.5f) * sy;
            if (parent->rot != 0.0f) {
                const float a = parent->rot * 3.14159265f / 180.0f, pcx = parent->x + parent->w * 0.5f, pcy = parent->y + parent->h * 0.5f;
                const float dx = cx - pcx, dy = cy - pcy;
                cx = pcx + dx * cosf(a) - dy * sinf(a);
                cy = pcy + dx * sinf(a) + dy * cosf(a);
            }
            it.w = l->w * sx; it.h = l->h * sy;
            it.x = cx - it.w * 0.5f; it.y = cy - it.h * 0.5f;
            it.rot += parent->rot;
            it.opacity *= parent->opacity;
            it.clip_x = parent->clip_x; it.clip_y = parent->clip_y; it.clip_w = parent->clip_w; it.clip_h = parent->clip_h;
            if (unseen(&it, f->rw, f->rh, plan, f->minpx)) continue;
        }
        if (s->kind == GR_SRC_SCENE) {
            const GrScene* in = gr_scene_get(P, s->scene);
            if (!in) continue;
            bool loop = false;
            for (int k = 0; k <= depth && !loop; ++k) loop = path[k] == in->id;
            if (loop) continue;
            /* The nested scene's canvas fills the layer, less its crop, which becomes a clip */
            GrDrawItem box = it;
            const float cw = fmaxf(1e-6f, 1.0f - it.crop_l - it.crop_r), ch = fmaxf(1e-6f, 1.0f - it.crop_t - it.crop_b);
            const float ksx = it.w / (in->w * cw), ksy = it.h / (in->h * ch);
            box.x = it.x - it.crop_l * in->w * ksx;
            box.y = it.y - it.crop_t * in->h * ksy;
            box.w = in->w * ksx;
            box.h = in->h * ksy;
            float clx = it.x, cly = it.y, clw = it.w, clh = it.h;
            if (it.clip_w > 0.0f) {
                const float x0 = fmaxf(clx, it.clip_x), y0 = fmaxf(cly, it.clip_y);
                const float x1 = fminf(clx + clw, it.clip_x + it.clip_w), y1 = fminf(cly + clh, it.clip_y + it.clip_h);
                clx = x0; cly = y0; clw = fmaxf(0.0f, x1 - x0); clh = fmaxf(0.0f, y1 - y0);
                if (clw <= 0.0f || clh <= 0.0f) continue;
            }
            box.clip_x = clx; box.clip_y = cly; box.clip_w = clw; box.clip_h = clh;
            flatten(f, in, &box, ksx, ksy, depth + 1, path);
            continue;
        }
        gr_vec_push(f->out, it);
    }
}

size_t gr_scene_flatten_at(GrProduction* P, GrObjId scene, GrDrawList* out, bool plan, float min_px, size_t max_items, bool* cut) {
    gr_vec_clear(out);
    const GrScene* sc = gr_scene_get(P, scene);
    Flat f = { P, out, plan, sc ? (float)sc->w : 0.0f, sc ? (float)sc->h : 0.0f, fmaxf(min_px, FLATTEN_MIN_PX), max_items ? GR_MIN(max_items, (size_t)FLATTEN_MAX) : FLATTEN_MAX, false };
    if (sc) flatten(&f, sc, NULL, 1.0f, 1.0f, 0, NULL);
    for (size_t i = 0, k = out->count; i < k / 2; ++i) { const GrDrawItem x = out->items[i]; out->items[i] = out->items[k - 1 - i]; out->items[k - 1 - i] = x; }   /* bottom to top */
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
    static bool have0;
    if (!have0) { gr_strip_defaults(&fx0); have0 = true; }
    for (int i = 0; i < n; ++i) {
        const char* base = (const char*)obj + p[i].off;
        /* A source's sound settings only where they differ from a new source's: the file stays readable */
        if (t == GR_OBJ_SOURCE && p[i].name[0] == 'f' && !strncmp(p[i].name, "fx.", 3) &&
            !memcmp(base, (const char*)&fx0 + (p[i].off - offsetof(GrSource, fx)), p[i].size)) continue;
        if (t == GR_OBJ_SOURCE && p[i].name[0] == 'm' && !strncmp(p[i].name, "mix.", 4)) {
            const GrSource* s = (const GrSource*)obj;
            if ((p[i].off == offsetof(GrSource, mix_fader) && s->mix_fader == 0.0f) || (p[i].off == offsetof(GrSource, mix_pan) && s->mix_pan == 0.0f) ||
                (p[i].off == offsetof(GrSource, mix_mute) && !s->mix_mute) || (p[i].off == offsetof(GrSource, mix_afv) && s->mix_afv)) continue;
        }
        out_str(o, indent);
        out_str(o, p[i].name);
        out_mem(o, " = ", 3);
        switch (p[i].type) {
            case GR_P_TEXT:  out_text(o, (const wchar_t*)base); break;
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

static void out_head(Out* o, const char* indent, const char* what, GrObjId id) {
    out_str(o, indent); out_str(o, what); out_chr(o, ' '); out_u64(o, id); out_chr(o, '\n');
}

char* gr_prod_text(GrProduction* P, size_t* len) {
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
        out_head(&o, "", "scene", sc->id);
        out_props(&o, "  ", GR_OBJ_SCENE, sc);
        for (size_t k = 0; k < sc->guides.count; ++k) { char g[48]; snprintf(g, sizeof g, "  guide = %c %g\n", sc->guides.items[k].vertical ? 'v' : 'h', sc->guides.items[k].at); out_str(&o, g); }
        for (size_t k = 0; k < sc->layers.count; ++k) {
            out_head(&o, "  ", "layer", sc->layers.items[k].id);
            out_props(&o, "    ", GR_OBJ_LAYER, &sc->layers.items[k]);
            out_str(&o, "  end\n");
        }
        out_str(&o, "end\n");
    }
    for (size_t i = 0; i < P->banks.count; ++i) {
        out_head(&o, "", "bank", P->banks.items[i].id);
        out_props(&o, "  ", GR_OBJ_BANK, &P->banks.items[i]);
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
        out_str(&o, "end\n");
    }
    if (o.bad) { free(o.p); swprintf(P->error, 160, L"Out of memory saving"); return NULL; }
    *len = o.n;
    return o.p;
}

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

bool gr_prod_load(GrProduction* P, const wchar_t* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) { swprintf(P->error, 160, L"Cannot open %ls", path); return false; }
    LARGE_INTEGER size;
    char* text = NULL;
    bool read = GetFileSizeEx(h, &size) && size.QuadPart < ((LONGLONG)1 << 31) && (text = (char*)malloc((size_t)size.QuadPart + 1)) != NULL;
    DWORD got = 0;
    read = read && ReadFile(h, text, (DWORD)size.QuadPart, &got, NULL) && got == (DWORD)size.QuadPart;
    CloseHandle(h);
    if (!read) { free(text); swprintf(P->error, 160, L"Cannot read %ls", path); return false; }
    text[got] = 0;
    if (strncmp(text, "greedy production", 17)) { free(text); swprintf(P->error, 160, L"Not a Greedy production"); return false; }
    gr_prod_free(P);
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
            memset(&l, 0, sizeof l);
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
                cv += k;
                cv->n = 0;
                while (cv->n < GR_CURVE_PTS) {
                    char* e2;
                    const float x = strtof(end, &e2);
                    if (e2 == end) break;
                    const float y = strtof(e2, &end);
                    if (end == e2) break;
                    cv->x[cv->n] = x; cv->y[cv->n] = y; cv->n++;
                }
            } else if (t == GR_OBJ_SCENE && !strcmp(s, "guide")) {
                GrGuide g = { val[0] == 'v', strtof(val + 1, NULL) };
                gr_vec_push(&((GrScene*)obj)->guides, g);
            } else if (t == GR_OBJ_SOURCE && !strcmp(s, "mark")) {
                const GrTime m = (GrTime)_strtoi64(val, NULL, 10);
                gr_vec_push(&((GrSource*)obj)->marks, m);
            } else if (t == GR_OBJ_TASK && !strcmp(s, "param")) {
                char* parts[2] = { val, NULL };
                const int np = split_tabs(val, parts, 2);
                wchar_t a[32], b[96];
                get_text(parts[0], a, 32);
                if (np > 1) get_text(parts[1], b, 96); else b[0] = 0;
                gr_task_param((GrTask*)obj, a, b);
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
    free(text);
    for (size_t i = 0; i < P->tasks.count; ++i) gr_task_sort(&P->tasks.items[i]);
    stale(P);                                   /* ids and names were set as read */
    P->next_id = maxid + 1;
    if (!ok) swprintf(P->error, 160, L"Out of memory reading %ls", path);
    touch(P, GR_OBJ_TYPES, 0);
    P->dirty = false;
    return ok;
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
