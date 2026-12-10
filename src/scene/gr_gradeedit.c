#include "scene/gr_gradeedit.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

GrObjId gr_grade_source(GrProduction* P, GrResId res, const wchar_t* path, bool make) {
    if (!P) return 0;
    if (res) {
        GrResInfo r;
        if (!gr_res_get(res, &r)) return 0;
        for (size_t i = 0; i < P->sources.count; ++i) {
            const GrSource* x = &P->sources.items[i];
            if (x->kind == GR_SRC_DEVICE && x->res_kind == (int)r.kind && !wcscmp(x->key, r.key)) return x->id;
        }
        if (!make) return 0;
        GrSource* x = gr_src_add(P, GR_SRC_DEVICE, r.name);
        if (!x) return 0;
        x->res_kind = (int)r.kind;
        wcsncpy(x->key, r.key, GR_COUNT(x->key) - 1);
        int w = 0, h = 0;
        if (swscanf(r.detail, L"%d \x00D7 %d", &w, &h) == 2) { x->w = w; x->h = h; }
        return x->id;
    }
    if (!path || !path[0]) return 0;
    for (size_t i = 0; i < P->sources.count; ++i) {
        const GrSource* x = &P->sources.items[i];
        if (x->kind == GR_SRC_FILE && !_wcsicmp(x->path, path)) return x->id;
    }
    if (!make) return 0;
    const wchar_t* name = wcsrchr(path, L'\\');
    GrSource* x = gr_src_add(P, GR_SRC_FILE, name ? name + 1 : path);
    if (!x) return 0;
    wcsncpy(x->path, path, MAX_PATH - 1);
    return x->id;
}

void gr_grade_of(GrProduction* P, GrObjId src, GrGrade* out) {
    const GrSource* s = src && P ? gr_src_get(P, src) : NULL;
    if (s) gr_src_grade(s, out); else gr_grade_default(out);
}

static GrSource* edit(GrProduction* P, GrObjId src) { return src && P ? gr_src_get(P, src) : NULL; }
static void done(GrProduction* P, GrSource* s) { gr_prod_touch(P, GR_OBJ_SOURCE, s->id); }

float gr_level_get(const GrLevels* l, GrLevel which) {
    switch (which) {
        case GR_LEVEL_IN_BLACK: return l->in_black;
        case GR_LEVEL_GAMMA: return l->gamma;
        case GR_LEVEL_IN_WHITE: return l->in_white;
        case GR_LEVEL_OUT_BLACK: return l->out_black;
        case GR_LEVEL_OUT_WHITE: return l->out_white;
        case GR_LEVEL_SATURATION: return l->saturation;
        default: return 0.0f;
    }
}

float gr_level_gamma_at(float t) { return GR_CLAMP(logf(GR_CLAMP(t, 0.01f, 0.99f)) / logf(0.5f), 0.1f, 10.0f); }
float gr_level_gamma_pos(float gamma) { return powf(0.5f, gamma); }

void gr_grade_set_level(GrProduction* P, GrObjId src, GrLevel which, float v) {
    GrSource* s = edit(P, src);
    if (!s || !isfinite(v)) return;
    GrLevels* l = &s->grade;
    const float gap = 0.01f;
    switch (which) {
        case GR_LEVEL_IN_BLACK: l->in_black = GR_CLAMP(v, 0.0f, l->in_white - gap); break;
        case GR_LEVEL_IN_WHITE: l->in_white = GR_CLAMP(v, l->in_black + gap, 1.0f); break;
        case GR_LEVEL_GAMMA: l->gamma = GR_CLAMP(v, 0.1f, 10.0f); break;
        case GR_LEVEL_OUT_BLACK: l->out_black = GR_CLAMP(v, 0.0f, l->out_white - gap); break;
        case GR_LEVEL_OUT_WHITE: l->out_white = GR_CLAMP(v, l->out_black + gap, 1.0f); break;
        case GR_LEVEL_SATURATION: l->saturation = GR_CLAMP(v, 0.0f, 4.0f); break;
        default: return;
    }
    done(P, s);
}

void gr_grade_set_balance(GrProduction* P, GrObjId src, const float gains[3]) {
    GrSource* s = edit(P, src);
    if (!s) return;
    float* d[3] = { &s->grade.wb_r, &s->grade.wb_g, &s->grade.wb_b };
    for (int c = 0; c < 3; ++c) *d[c] = isfinite(gains[c]) ? GR_CLAMP(gains[c], 0.125f, 8.0f) : 1.0f;
    done(P, s);
}

bool gr_grade_balance_pick(GrProduction* P, GrObjId src, const float rgb[3]) {
    float g[3];
    if (!gr_balance_from(rgb, g)) return false;
    gr_grade_set_balance(P, src, g);
    return true;
}

bool gr_grade_balance_pick_light(GrProduction* P, GrObjId src, const float lin[3]) {
    float g[3];
    if (!gr_balance_from_light(lin, g)) return false;
    gr_grade_set_balance(P, src, g);
    return true;
}

void gr_grade_set_bypass(GrProduction* P, GrObjId src, bool bypass) {
    GrSource* s = edit(P, src);
    if (!s) return;
    s->grade.on = !bypass;
    done(P, s);
}

void gr_grade_reset_levels(GrProduction* P, GrObjId src) {
    GrSource* s = edit(P, src);
    if (!s) return;
    const bool on = s->grade.on;
    gr_levels_default(&s->grade);
    s->grade.on = on;
    done(P, s);
}

static GrCurve* curve_of(GrProduction* P, GrObjId src, int curve, GrSource** s) {
    if (curve < 0 || curve >= GR_CURVES) return NULL;
    *s = edit(P, src);
    if (!*s) return NULL;
    GrCurve* c = gr_src_curves(*s);
    return c ? &c[curve] : NULL;
}

void gr_grade_reset_curve(GrProduction* P, GrObjId src, int curve) {
    GrSource* s;
    GrCurve* c = curve_of(P, src, curve, &s);
    if (!c) return;
    c->n = 0;
    done(P, s);
}

int gr_grade_point_add(GrProduction* P, GrObjId src, int curve, float x, float y) {
    GrSource* s;
    GrCurve* c = curve_of(P, src, curve, &s);
    if (!c) return -1;
    const int i = gr_curve_add(c, gr_curve_periodic(curve), x, y);
    done(P, s);
    return i;
}

int gr_grade_point_move(GrProduction* P, GrObjId src, int curve, int i, float x, float y) {
    GrSource* s;
    GrCurve* c = curve_of(P, src, curve, &s);
    if (!c) return -1;
    const int j = gr_curve_move(c, gr_curve_periodic(curve), i, x, y);
    done(P, s);
    return j;
}

void gr_grade_point_remove(GrProduction* P, GrObjId src, int curve, int i) {
    GrSource* s;
    GrCurve* c = curve_of(P, src, curve, &s);
    if (!c) return;
    gr_curve_remove(c, gr_curve_periodic(curve), i);
    done(P, s);
}
