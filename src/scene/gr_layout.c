#include "scene/gr_layout.h"
#include <math.h>
#include <string.h>

const wchar_t* const gr_layout_names[GR_LAYOUT_KINDS] = {
    L"Full frame", L"Side by side", L"Stacked", L"Inset top right", L"Inset top left", L"Inset bottom right", L"Inset bottom left",
    L"Main and column", L"Main and row", L"Grid"
};

const wchar_t* const gr_layout_tips[GR_LAYOUT_KINDS] = {
    L"Every picture fills the frame; the top one is what shows",
    L"Two pictures side by side, each kept to its shape",
    L"Two pictures one above the other",
    L"The first picture fills the frame, the others are inset in the top right corner",
    L"The first picture fills the frame, the others are inset in the top left corner",
    L"The first picture fills the frame, the others are inset in the bottom right corner",
    L"The first picture fills the frame, the others are inset in the bottom left corner",
    L"A large main picture with the others in a column on the right (an interview, a game with cameras)",
    L"A large main picture with the others in a row below it",
    L"All the pictures in the squarest grid that holds them (a multiview)"
};

static GrCell cell(float x, float y, float w, float h) { GrCell c = { x, y, w, h }; return c; }

int gr_layout_cells(GrLayoutKind k, int n, float w, float h, float margin, float gap, GrCell* out, int cap) {
    if (n <= 0 || cap <= 0 || w <= 0.0f || h <= 0.0f) return 0;
    const float m = margin * h, g = gap * h;
    const float ax = m, ay = m, aw = w - m * 2.0f, ah = h - m * 2.0f;      /* the area inside the margins */
    int c = 0;
    switch (k) {
        case GR_LAYOUT_FULL:
            for (int i = 0; i < n && c < cap; ++i) out[c++] = cell(0.0f, 0.0f, w, h);
            break;
        case GR_LAYOUT_SIDE: {
            const float cw = (aw - g) * 0.5f;
            for (int i = 0; i < n && c < cap; ++i) out[c++] = cell(ax + (float)(i % 2) * (cw + g), ay, cw, ah);
            break;
        }
        case GR_LAYOUT_STACK: {
            const float ch = (ah - g) * 0.5f;
            for (int i = 0; i < n && c < cap; ++i) out[c++] = cell(ax, ay + (float)(i % 2) * (ch + g), aw, ch);
            break;
        }
        case GR_LAYOUT_PIP_TR: case GR_LAYOUT_PIP_TL: case GR_LAYOUT_PIP_BR: case GR_LAYOUT_PIP_BL: {
            out[c++] = cell(0.0f, 0.0f, w, h);
            /* Insets a third of the width, stacked away from the corner */
            const float iw = w / 3.0f, ih = h / 3.0f;
            const bool right = k == GR_LAYOUT_PIP_TR || k == GR_LAYOUT_PIP_BR, top = k == GR_LAYOUT_PIP_TR || k == GR_LAYOUT_PIP_TL;
            for (int i = 1; i < n && c < cap; ++i) {
                const float x = right ? w - m - iw : m;
                const float y = top ? m + (float)(i - 1) * (ih + g) : h - m - ih - (float)(i - 1) * (ih + g);
                out[c++] = cell(x, y, iw, ih);
            }
            break;
        }
        case GR_LAYOUT_MAIN_RIGHT: case GR_LAYOUT_MAIN_BOTTOM: {
            const int others = n - 1;
            if (others <= 0) { out[c++] = cell(ax, ay, aw, ah); break; }
            if (k == GR_LAYOUT_MAIN_RIGHT) {
                const float sw = (aw - g) * 0.25f;
                out[c++] = cell(ax, ay, aw - sw - g, ah);
                const float sh = (ah - g * (float)(others - 1)) / (float)others;
                for (int i = 0; i < others && c < cap; ++i) out[c++] = cell(ax + aw - sw, ay + (float)i * (sh + g), sw, sh);
            } else {
                const float sh = (ah - g) * 0.25f;
                out[c++] = cell(ax, ay, aw, ah - sh - g);
                const float sw = (aw - g * (float)(others - 1)) / (float)others;
                for (int i = 0; i < others && c < cap; ++i) out[c++] = cell(ax + (float)i * (sw + g), ay + ah - sh, sw, sh);
            }
            break;
        }
        case GR_LAYOUT_GRID: default: {
            /* The column count whose cells come closest to the canvas' own shape */
            int cols = 1;
            float best = 1e9f;
            for (int cc = 1; cc <= n; ++cc) {
                const int rows = (n + cc - 1) / cc;
                const float cw = (aw - g * (float)(cc - 1)) / (float)cc, ch = (ah - g * (float)(rows - 1)) / (float)rows;
                const float waste = fabsf(logf((cw / ch) / (w / h))) + 0.02f * (float)(rows * cc - n);
                if (cw > 0.0f && ch > 0.0f && waste < best) { best = waste; cols = cc; }
            }
            const int rows = (n + cols - 1) / cols;
            const float cw = (aw - g * (float)(cols - 1)) / (float)cols, ch = (ah - g * (float)(rows - 1)) / (float)rows;
            for (int i = 0; i < n && c < cap; ++i) {
                const int r = i / cols, col = i % cols;
                /* A last row that is not full is centred */
                const int in_row = r == rows - 1 ? n - r * cols : cols;
                const float off = (float)(cols - in_row) * (cw + g) * 0.5f;
                out[c++] = cell(ax + off + (float)col * (cw + g), ay + (float)r * (ch + g), cw, ch);
            }
            break;
        }
    }
    return c;
}

GrCell gr_layout_fit(GrCell c, float aspect, bool fill, float* crop_x, float* crop_y) {
    if (crop_x) *crop_x = 0.0f;
    if (crop_y) *crop_y = 0.0f;
    if (aspect <= 0.0f || c.w <= 0.0f || c.h <= 0.0f) return c;
    const float ca = c.w / c.h;
    if (fill) {
        /* The cell keeps its size; the picture is cut evenly on the sides that overflow */
        if (aspect > ca && crop_x) *crop_x = (1.0f - ca / aspect) * 0.5f;
        if (aspect < ca && crop_y) *crop_y = (1.0f - aspect / ca) * 0.5f;
        return c;
    }
    GrCell r = c;
    if (aspect > ca) { r.h = c.w / aspect; r.y = c.y + (c.h - r.h) * 0.5f; }
    else { r.w = c.h * aspect; r.x = c.x + (c.w - r.w) * 0.5f; }
    return r;
}

static bool picture(GrProduction* P, const GrLayer* l) {
    const GrSource* s = gr_src_get(P, l->source);
    return s && l->visible && !l->locked && (s->kind == GR_SRC_DEVICE || s->kind == GR_SRC_FILE || s->kind == GR_SRC_SCENE || s->kind == GR_SRC_REPLAY);
}

static void set_num(GrProduction* P, GrLayer* l, const char* name, float v) {
    const GrProp* p = gr_prop_find(GR_OBJ_LAYER, name);
    if (p && gr_prop_num(l, p) != v) gr_prop_set_num(P, GR_OBJ_LAYER, l, p, v);
}

int gr_layout_apply(GrProduction* P, GrScene* sc, GrLayoutKind k, float margin, float gap, bool fill) {
    if (!sc) return 0;
    const GrObjId scene = sc->id;
    GrObjId ids[256];
    int n = 0;
    for (size_t i = 0; i < sc->layers.count && n < 256; ++i) if (picture(P, &sc->layers.items[i])) ids[n++] = sc->layers.items[i].id;
    GrCell cells[256];
    const int nc = gr_layout_cells(k, n, (float)sc->w, (float)sc->h, margin, gap, cells, 256);
    for (int i = 0; i < nc; ++i) {
        GrScene* s2 = gr_scene_get(P, scene);                   /* a change may move things: found again each time */
        GrLayer* l = gr_layer_get(s2, ids[i], NULL);
        if (!l) continue;
        const GrSource* src = gr_src_live(P, l->source);
        const GrScene* inner = src && src->kind == GR_SRC_SCENE ? gr_scene_get(P, src->scene) : NULL;
        const float a = inner ? (float)inner->w / (float)inner->h : src && src->w > 0 && src->h > 0 ? (float)src->w / (float)src->h : 16.0f / 9.0f;
        float cx = 0.0f, cy = 0.0f;
        const GrCell r = gr_layout_fit(cells[i], a, fill, &cx, &cy);
        set_num(P, l, "x", roundf(r.x)); set_num(P, l, "y", roundf(r.y));
        set_num(P, l, "w", roundf(r.w)); set_num(P, l, "h", roundf(r.h));
        set_num(P, l, "crop_l", cx); set_num(P, l, "crop_r", cx);
        set_num(P, l, "crop_t", cy); set_num(P, l, "crop_b", cy);
    }
    return nc;
}
