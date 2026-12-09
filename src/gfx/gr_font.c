#include "gfx/gr_font.h"
#include "base/gr_log.h"
#include "base/gr_map.h"
#include "base/gr_vec.h"
#include <dwrite_2.h>
#include <math.h>
#include <string.h>
#include <wchar.h>

static const GUID kIID_IDWriteFactory2 = { 0x0439fc60, 0xca44, 0x4994, { 0x8d, 0xee, 0x3a, 0x9a, 0xf7, 0xb7, 0x32, 0xec } };

struct GrFont {
    GrFonts*         owner;
    IDWriteFontFace* face;
    wchar_t          families[128];
    int              weight;
    float            px, k;          /* k: pixels per design unit */
    float            ascent, descent, cap;
    GrMap            cmap;           /* codepoint -> glyph index (high 32 bits) and advance (float bits) */
    GrMap            index;          /* glyph * 4 + phase -> position in `glyphs` */
    GR_VEC(GrGlyph)  glyphs;
    uint32_t         generation;     /* of the atlas the glyphs are in */
};

struct GrFonts {
    IDWriteFactory2*       dw;
    IDWriteFontCollection* coll;
    GrAtlas*               atlas;
    GR_VEC(GrFont*)        fonts;
};

GrFonts* gr_fonts_create(GrAtlas* atlas) {
    GrFonts* f = (GrFonts*)calloc(1, sizeof *f);
    if (!f) return NULL;
    f->atlas = atlas;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &kIID_IDWriteFactory2, (IUnknown**)&f->dw)) ||
        FAILED(f->dw->lpVtbl->GetSystemFontCollection(f->dw, &f->coll, FALSE))) {
        gr_log("Text     DirectWrite 2 is not available");
        gr_fonts_destroy(f);
        return NULL;
    }
    return f;
}

void gr_fonts_destroy(GrFonts* f) {
    if (!f) return;
    for (size_t i = 0; i < f->fonts.count; ++i) {
        GrFont* t = f->fonts.items[i];
        GR_RELEASE(t->face);
        gr_map_free(&t->cmap);
        gr_map_free(&t->index);
        gr_vec_free(&t->glyphs);
        free(t);
    }
    gr_vec_free(&f->fonts);
    GR_RELEASE(f->coll);
    GR_RELEASE(f->dw);
    free(f);
}

static IDWriteFontFace* open_face(GrFonts* f, const wchar_t* families, int weight) {
    wchar_t list[128];
    wcsncpy(list, families, GR_COUNT(list) - 1u);
    list[GR_COUNT(list) - 1u] = 0;
    wchar_t* ctx = NULL;
    for (wchar_t* name = wcstok(list, L";", &ctx); name; name = wcstok(NULL, L";", &ctx)) {
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (FAILED(f->coll->lpVtbl->FindFamilyName(f->coll, name, &idx, &exists)) || !exists) continue;
        IDWriteFontFamily* fam = NULL;
        IDWriteFont* font = NULL;
        IDWriteFontFace* face = NULL;
        if (SUCCEEDED(f->coll->lpVtbl->GetFontFamily(f->coll, idx, &fam)) &&
            SUCCEEDED(fam->lpVtbl->GetFirstMatchingFont(fam, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STRETCH_NORMAL,
                                                       DWRITE_FONT_STYLE_NORMAL, &font)))
            font->lpVtbl->CreateFontFace(font, &face);
        GR_RELEASE(font);
        GR_RELEASE(fam);
        if (face) return face;
    }
    return NULL;
}

GrFont* gr_font_get(GrFonts* f, const wchar_t* families, int weight, float px) {
    for (size_t i = 0; i < f->fonts.count; ++i) {
        GrFont* t = f->fonts.items[i];
        if (t->weight == weight && t->px == px && !wcscmp(t->families, families)) return t;
    }
    IDWriteFontFace* face = open_face(f, families, weight);
    if (!face) return NULL;
    GrFont* t = (GrFont*)calloc(1, sizeof *t);
    if (!t) { GR_RELEASE(face); return NULL; }
    t->owner = f;
    t->face = face;
    wcsncpy(t->families, families, GR_COUNT(t->families) - 1u);
    t->weight = weight;
    t->px = px;
    DWRITE_FONT_METRICS m;
    face->lpVtbl->GetMetrics(face, &m);
    t->k = px / (float)m.designUnitsPerEm;
    t->ascent = (float)m.ascent * t->k;
    t->descent = (float)m.descent * t->k;
    t->cap = (float)m.capHeight * t->k;
    t->generation = f->atlas->generation;
    if (!gr_vec_push(&f->fonts, t)) { GR_RELEASE(t->face); free(t); return NULL; }
    return t;
}

float gr_font_ascent(const GrFont* f)  { return f->ascent; }
float gr_font_descent(const GrFont* f) { return f->descent; }
float gr_font_cap(const GrFont* f)     { return f->cap; }

static bool lookup(GrFont* f, uint32_t cp, UINT16* gi, float* adv) {
    uint64_t v;
    if (!gr_map_get(&f->cmap, cp, &v)) {
        UINT16 g = 0;
        DWRITE_GLYPH_METRICS gm;
        memset(&gm, 0, sizeof gm);
        if (FAILED(f->face->lpVtbl->GetGlyphIndices(f->face, &cp, 1, &g))) return false;
        f->face->lpVtbl->GetDesignGlyphMetrics(f->face, &g, 1, &gm, FALSE);
        float a = (float)gm.advanceWidth * f->k;
        uint32_t bits;
        memcpy(&bits, &a, sizeof bits);
        v = ((uint64_t)g << 32) | bits;
        gr_map_put(&f->cmap, cp, v);
    }
    uint32_t bits = (uint32_t)v;
    *gi = (UINT16)(v >> 32);
    memcpy(adv, &bits, sizeof *adv);
    return true;
}

static uint32_t next_cp(const wchar_t* s, int n, int* i) {
    uint32_t c = s[(*i)++];
    if (c >= 0xD800 && c < 0xDC00 && *i < n && s[*i] >= 0xDC00 && s[*i] < 0xE000)
        c = 0x10000u + ((c - 0xD800u) << 10) + ((uint32_t)s[(*i)++] - 0xDC00u);
    return c;
}

float gr_font_width(GrFont* f, const wchar_t* s, int n) {
    if (n < 0) n = (int)wcslen(s);
    float w = 0.0f;
    for (int i = 0; i < n;) {
        UINT16 g;
        float a;
        if (lookup(f, next_cp(s, n, &i), &g, &a)) w += a;
    }
    return w;
}

static bool rasterise(GrFont* f, UINT16 gi, int phase, GrGlyph* out) {
    DWRITE_GLYPH_RUN run;
    memset(&run, 0, sizeof run);
    FLOAT adv = 0.0f;
    DWRITE_GLYPH_OFFSET off = { 0.0f, 0.0f };
    run.fontFace = f->face;
    run.fontEmSize = f->px;
    run.glyphCount = 1;
    run.glyphIndices = &gi;
    run.glyphAdvances = &adv;
    run.glyphOffsets = &off;
    IDWriteGlyphRunAnalysis* an = NULL;
    IDWriteFactory2* dw = f->owner->dw;
    if (FAILED(IDWriteFactory2_CreateGlyphRunAnalysis(dw, &run, NULL, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
            DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DEFAULT, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
            (float)phase * 0.25f, 0.0f, &an))) return false;
    RECT b;
    bool ok = false;
    memset(out, 0, sizeof(*out));
    if (SUCCEEDED(an->lpVtbl->GetAlphaTextureBounds(an, DWRITE_TEXTURE_ALIASED_1x1, &b))) {
        const int w = b.right - b.left, h = b.bottom - b.top;
        if (w <= 0 || h <= 0) {
            out->empty = true;
            ok = true;
        } else {
            uint8_t* px = (uint8_t*)malloc((size_t)w * (size_t)h);
            if (px && SUCCEEDED(an->lpVtbl->CreateAlphaTexture(an, DWRITE_TEXTURE_ALIASED_1x1, &b, px, (UINT32)(w * h))) &&
                gr_atlas_alloc(f->owner->atlas, w, h, &out->slot)) {
                gr_atlas_put(f->owner->atlas, out->slot, px, w);
                out->left = (int16_t)b.left;
                out->top = (int16_t)b.top;
                ok = true;
            }
            free(px);
        }
    }
    GR_RELEASE(an);
    return ok;
}

bool gr_font_glyph(GrFont* f, uint32_t cp, float x, GrGlyph* out) {
    UINT16 gi;
    float adv;
    if (!lookup(f, cp, &gi, &adv)) return false;
    if (f->generation != f->owner->atlas->generation) {           /* the atlas was emptied */
        gr_map_clear(&f->index);
        gr_vec_clear(&f->glyphs);
        f->generation = f->owner->atlas->generation;
    }
    const int phase = (int)((x - floorf(x)) * 4.0f) & 3;
    const uint64_t key = ((uint64_t)gi << 2) | (uint64_t)phase;
    uint64_t at;
    if (gr_map_get(&f->index, key, &at)) {
        *out = f->glyphs.items[at];
    } else {
        if (!rasterise(f, gi, phase, out)) return false;
        if (gr_vec_push(&f->glyphs, *out)) gr_map_put(&f->index, key, f->glyphs.count - 1u);
    }
    out->advance = adv;
    return true;
}
