#include "scene/gr_proc.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static const GrProcInfo kInfo[GR_PROC_KINDS] = {
    [GR_PROC_NONE] = { L"None", L"", { { 0 } }, { 0 }, { 0 } },
    [GR_PROC_COLOR] = { L"Colour", L"Exposure, contrast, saturation, temperature, tint and hue",
        { { L"Exposure", -4, 4, 0, GR_PU_EV, L"Brighter or darker, in stops" }, { L"Contrast", -1, 1, 0, GR_PU_PCT, L"How far apart lights and darks are" },
          { L"Saturation", 0, 2, 1, GR_PU_PCT, L"How strong the colours are (0: black and white)" }, { L"Temperature", -1, 1, 0, GR_PU_PCT, L"Colder (blue) or warmer (orange)" },
          { L"Tint", -1, 1, 0, GR_PU_PCT, L"Greener or more magenta" }, { L"Hue", -180, 180, 0, GR_PU_DEG, L"Turns every colour around the wheel" } }, { 0 }, { 0 } },
    [GR_PROC_LEVELS] = { L"Levels", L"Where black and white are, and the middle between them",
        { { L"Black in", 0, 1, 0, GR_PU_PCT, L"What becomes black" }, { L"White in", 0, 1, 1, GR_PU_PCT, L"What becomes white" }, { L"Gamma", 0.1f, 4, 1, GR_PU_X, L"The middle, brighter or darker" },
          { L"Black out", 0, 1, 0, GR_PU_PCT, L"The darkest it gives" }, { L"White out", 0, 1, 1, GR_PU_PCT, L"The brightest it gives" } }, { 0 }, { 0 } },
    [GR_PROC_BLUR] = { L"Blur", L"A soft (Gaussian) blur", { { L"Radius", 0, 200, 20, GR_PU_PX, L"How blurred" } }, { 0 }, { 0 } },
    [GR_PROC_MOTION] = { L"Motion blur", L"A blur along one direction, as a camera moving",
        { { L"Length", 0, 400, 60, GR_PU_PX, L"How far it smears" }, { L"Angle", -180, 180, 0, GR_PU_DEG, L"In which direction" } }, { 0 }, { 0 } },
    [GR_PROC_SHARPEN] = { L"Sharpen", L"Crisper edges (unsharp mask)",
        { { L"Amount", 0, 3, 1, GR_PU_PCT, L"How much" }, { L"Radius", 0.5f, 20, 2, GR_PU_PX, L"The size of the detail it brings out" } }, { 0 }, { 0 } },
    [GR_PROC_GLOW] = { L"Glow", L"Bright parts shine over what is around them",
        { { L"Threshold", 0, 1, 0.6f, GR_PU_PCT, L"How bright a part must be to shine" }, { L"Radius", 1, 200, 40, GR_PU_PX, L"How far the light spreads" },
          { L"Strength", 0, 3, 1, GR_PU_PCT, L"How much light" } }, { L"Light", NULL }, { 0xFFFFFFFFu, 0 } },
    [GR_PROC_CHROMA] = { L"Chroma key", L"Takes a colour out: a green or a blue screen",
        { { L"Tolerance", 0, 1, 0.30f, GR_PU_PCT, L"How near the colour a part must be to go" }, { L"Softness", 0.005f, 1, 0.12f, GR_PU_PCT, L"How gradual its edges are" },
          { L"Spill", 0, 1, 1, GR_PU_PCT, L"How much of the colour reflected on what stays is taken out" } }, { L"Key", NULL }, { 0xFF00B140u, 0 } },
    [GR_PROC_LUMA] = { L"Luma key", L"Takes out what is dark (or bright)",
        { { L"Level", 0, 1, 0.1f, GR_PU_PCT, L"The brightness where it starts to show" }, { L"Softness", 0.005f, 1, 0.08f, GR_PU_PCT, L"How gradual its edges are" },
          { L"Take out the bright", 0, 1, 0, GR_PU_SWITCH, L"The other way round" } }, { 0 }, { 0 } },
    [GR_PROC_VIGNETTE] = { L"Vignette", L"Darker toward the corners",
        { { L"Amount", 0, 1, 0.6f, GR_PU_PCT, L"How dark" }, { L"Size", 0, 1.5f, 0.45f, GR_PU_PCT, L"How far from the centre it starts" }, { L"Softness", 0.01f, 1.5f, 0.6f, GR_PU_PCT, L"How gradual it is" } },
        { L"Colour", NULL }, { 0xFF000000u, 0 } },
    [GR_PROC_DUOTONE] = { L"Duotone", L"Its darks one colour, its lights another", { { L"Amount", 0, 1, 1, GR_PU_PCT, L"How much" } }, { L"Darks", L"Lights" }, { 0xFF1A1033u, 0xFFEDE6FFu } },
    [GR_PROC_PIXELATE] = { L"Pixelate", L"Large square pixels, as to hide a face", { { L"Size", 1, 200, 24, GR_PU_PX, L"How large the squares are" } }, { 0 }, { 0 } },
    [GR_PROC_GRAIN] = { L"Grain", L"Film grain", { { L"Amount", 0, 1, 0.15f, GR_PU_PCT, L"How much" }, { L"Size", 1, 8, 1, GR_PU_PX, L"How coarse" } }, { 0 }, { 0 } },
    [GR_PROC_SPLIT] = { L"RGB split", L"Red and blue pulled apart, as a lens or an old tape", { { L"Distance", 0, 100, 8, GR_PU_PX, L"How far apart" }, { L"Angle", -180, 180, 0, GR_PU_DEG, L"In which direction" } }, { 0 }, { 0 } },
    [GR_PROC_MIRROR] = { L"Mirror", L"Flipped across or upside down", { { L"Left to right", 0, 1, 1, GR_PU_SWITCH, L"As in a mirror" }, { L"Upside down", 0, 1, 0, GR_PU_SWITCH, L"Top to bottom" } }, { 0 }, { 0 } },
    [GR_PROC_INVERT] = { L"Invert", L"Its colours turned into their opposites", { { L"Amount", 0, 1, 1, GR_PU_PCT, L"How much" } }, { 0 }, { 0 } },
};

const GrProcInfo* gr_proc_info(int kind) { return &kInfo[kind > 0 && kind < GR_PROC_KINDS ? kind : 0]; }

int gr_proc_count(const GrLayer* l) {
    int n = 0;
    while (n < GR_PROCS && l->proc[n].kind) n++;
    return n;
}

bool gr_proc_active(const GrLayer* l) {
    for (int i = 0; i < GR_PROCS && l->proc[i].kind; ++i) if (l->proc[i].on) return true;
    return false;
}

float gr_proc_reach(const GrProc* p) {
    if (!p->on) return 0.0f;
    switch (p->kind) {
        case GR_PROC_BLUR:     return fmaxf(p->v[0], 0.0f) * 1.5f + 2.0f;
        case GR_PROC_GLOW:     return fmaxf(p->v[1], 0.0f) * 1.5f + 2.0f;
        case GR_PROC_MOTION:   return fabsf(p->v[0]) * 0.5f + 2.0f;
        case GR_PROC_SPLIT:    return fabsf(p->v[0]) + 2.0f;
        case GR_PROC_PIXELATE: return fmaxf(p->v[0], 0.0f) + 2.0f;
        default:               return 0.0f;
    }
}

static void start(GrProc* p, int kind) {
    const GrProcInfo* k = gr_proc_info(kind);
    memset(p, 0, sizeof *p);
    p->kind = kind;
    p->on = true;
    for (int i = 0; i < GR_PROC_VALUES && k->v[i].label; ++i) p->v[i] = k->v[i].def;
    p->c[0] = k->color_def[0];
    p->c[1] = k->color_def[1];
}

int gr_proc_add(GrProduction* P, GrLayer* l, GrProcKind kind) {
    const int n = gr_proc_count(l);
    if (n >= GR_PROCS || kind <= GR_PROC_NONE || kind >= GR_PROC_KINDS) { swprintf(P->error, 160, L"A layer takes %d effects at most", GR_PROCS); return -1; }
    start(&l->proc[n], kind);
    gr_prod_touch(P, GR_OBJ_LAYER, l->id);
    return n;
}

int gr_proc_dup(GrProduction* P, GrLayer* l, int at) {
    const int n = gr_proc_count(l);
    if (at < 0 || at >= n) return -1;
    if (n >= GR_PROCS) { swprintf(P->error, 160, L"A layer takes %d effects at most", GR_PROCS); return -1; }
    memmove(&l->proc[at + 1], &l->proc[at], (size_t)(n - at) * sizeof l->proc[0]);
    gr_prod_touch(P, GR_OBJ_LAYER, l->id);
    return at + 1;
}

void gr_proc_remove(GrProduction* P, GrLayer* l, int at) {
    const int n = gr_proc_count(l);
    if (at < 0 || at >= n) return;
    memmove(&l->proc[at], &l->proc[at + 1], (size_t)(n - at - 1) * sizeof l->proc[0]);
    memset(&l->proc[n - 1], 0, sizeof l->proc[0]);
    gr_prod_touch(P, GR_OBJ_LAYER, l->id);
}

void gr_proc_move(GrProduction* P, GrLayer* l, int from, int to) {
    const int n = gr_proc_count(l);
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
    const GrProc p = l->proc[from];
    if (to > from) memmove(&l->proc[from], &l->proc[from + 1], (size_t)(to - from) * sizeof p);
    else memmove(&l->proc[to + 1], &l->proc[to], (size_t)(from - to) * sizeof p);
    l->proc[to] = p;
    gr_prod_touch(P, GR_OBJ_LAYER, l->id);
}

void gr_proc_reset(GrProduction* P, GrLayer* l, int at) {
    if (at < 0 || at >= gr_proc_count(l)) return;
    const bool on = l->proc[at].on;
    start(&l->proc[at], l->proc[at].kind);
    l->proc[at].on = on;
    gr_prod_touch(P, GR_OBJ_LAYER, l->id);
}

void gr_proc_value_text(const GrProcValue* pv, float v, wchar_t* out, int cap) {
    switch (pv->unit) {
        case GR_PU_PX:     swprintf(out, (size_t)cap, v == floorf(v) ? L"%.0f px" : L"%.1f px", v); break;
        case GR_PU_DEG:    swprintf(out, (size_t)cap, L"%.0f\x00B0", v); break;
        case GR_PU_PCT:    swprintf(out, (size_t)cap, pv->lo < 0.0f && v > 0.0f ? L"+%.0f%%" : L"%.0f%%", v * 100.0f); break;
        case GR_PU_EV:     swprintf(out, (size_t)cap, v > 0.0f ? L"+%.2f EV" : L"%.2f EV", v); break;
        case GR_PU_SWITCH: swprintf(out, (size_t)cap, v >= 0.5f ? L"On" : L"Off"); break;
        default:           swprintf(out, (size_t)cap, L"%.2f", v); break;
    }
}

void gr_proc_prop(int at, int i, char out[24]) { snprintf(out, 24, "proc%d.%c", at + 1, 'a' + i); }

bool gr_proc_prop_label(const GrLayer* l, const char* prop, wchar_t* out, int cap) {
    if (strncmp(prop, "proc", 4) || prop[4] < '1' || prop[4] > '0' + GR_PROCS || prop[5] != '.') return false;
    const GrProcInfo* k = gr_proc_info(l->proc[prop[4] - '1'].kind);
    const char* f = prop + 6;
    const wchar_t* what = NULL;
    if (f[0] && !f[1] && f[0] >= 'a' && f[0] < 'a' + GR_PROC_VALUES) what = k->v[f[0] - 'a'].label;
    else if (!strcmp(f, "on")) what = L"On";
    else if (!strcmp(f, "color")) what = k->color[0];
    else if (!strcmp(f, "color2")) what = k->color[1];
    if (k == &kInfo[0] || !what) return false;
    swprintf(out, (size_t)cap, L"%ls: %ls", k->label, what);
    return true;
}
