#include "gfx/gr_textpath.h"
#include "scene/gr_scene.h"
#include <d2d1.h>
#include <dwrite_1.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const GUID kIID_IDWriteFactory    = { 0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 } };
static const GUID kIID_IDWriteTextLayout1 = { 0x9064d822, 0x80a7, 0x465c, { 0xa9, 0x86, 0xdf, 0x65, 0xf7, 0x8b, 0x8f, 0xeb } };
static const GUID kIID_IUnknown          = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID kIID_Renderer          = { 0xef8a8135, 0x5cc6, 0x45fe, { 0x88, 0x25, 0xc5, 0xa0, 0x72, 0x4e, 0xb8, 0x19 } };
static const GUID kIID_PixelSnapping     = { 0xeaf3a2da, 0xecf4, 0x4d24, { 0xb6, 0x44, 0xb3, 0x4f, 0x68, 0x42, 0x02, 0x4b } };
static const GUID kIID_Sink              = { 0x2cd9069e, 0x12e2, 0x11dc, { 0x9f, 0xed, 0x00, 0x11, 0x43, 0xa0, 0x55, 0xf9 } };

/* One factory for the process, made when first needed (DirectWrite's shared factory is safe on any thread) */
static IDWriteFactory* s_dw;
static INIT_ONCE s_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK make_factory(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &kIID_IDWriteFactory, (IUnknown**)&s_dw))) s_dw = NULL;
    return TRUE;
}

/* ---- The outline's receiver: DirectWrite's curves into a GrPath, moved to where each run sits ---- */

typedef struct Sink {
    ID2D1SimplifiedGeometrySink base;
    GrPath* out;
    float ox, oy;
} Sink;

static HRESULT STDMETHODCALLTYPE sink_qi(IUnknown* t, REFIID r, void** o) {
    if (IsEqualGUID(r, &kIID_IUnknown) || IsEqualGUID(r, &kIID_Sink)) { *o = t; return S_OK; }
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE one_ref(IUnknown* t) { (void)t; return 1; }       /* on the stack: never freed by a count */
static void STDMETHODCALLTYPE sink_fill(ID2D1SimplifiedGeometrySink* t, D2D1_FILL_MODE m) { (void)t; (void)m; }
static void STDMETHODCALLTYPE sink_flags(ID2D1SimplifiedGeometrySink* t, D2D1_PATH_SEGMENT f) { (void)t; (void)f; }
static void STDMETHODCALLTYPE sink_begin(ID2D1SimplifiedGeometrySink* t, D2D1_POINT_2F p, D2D1_FIGURE_BEGIN b) {
    (void)b;
    Sink* s = (Sink*)t;
    gr_path_move(s->out, s->ox + p.x, s->oy + p.y);
}
static void STDMETHODCALLTYPE sink_lines(ID2D1SimplifiedGeometrySink* t, const D2D1_POINT_2F* p, UINT n) {
    Sink* s = (Sink*)t;
    for (UINT i = 0; i < n; ++i) gr_path_line(s->out, s->ox + p[i].x, s->oy + p[i].y);
}
static void STDMETHODCALLTYPE sink_beziers(ID2D1SimplifiedGeometrySink* t, const D2D1_BEZIER_SEGMENT* b, UINT n) {
    Sink* s = (Sink*)t;
    for (UINT i = 0; i < n; ++i)
        gr_path_cubic(s->out, s->ox + b[i].point1.x, s->oy + b[i].point1.y, s->ox + b[i].point2.x, s->oy + b[i].point2.y, s->ox + b[i].point3.x, s->oy + b[i].point3.y);
}
static void STDMETHODCALLTYPE sink_end(ID2D1SimplifiedGeometrySink* t, D2D1_FIGURE_END e) { (void)e; gr_path_close(((Sink*)t)->out); }
static HRESULT STDMETHODCALLTYPE sink_close(ID2D1SimplifiedGeometrySink* t) { (void)t; return S_OK; }

static const ID2D1SimplifiedGeometrySinkVtbl kSinkVtbl = {
    { sink_qi, one_ref, one_ref }, sink_fill, sink_flags, sink_begin, sink_lines, sink_beziers, sink_end, sink_close
};

/* ---- The layout's renderer: each glyph run's outline, at its baseline ---- */

typedef struct Renderer {
    IDWriteTextRenderer base;
    Sink sink;
} Renderer;

static HRESULT STDMETHODCALLTYPE r_qi(IDWriteTextRenderer* t, REFIID r, void** o) {
    if (IsEqualGUID(r, &kIID_IUnknown) || IsEqualGUID(r, &kIID_Renderer) || IsEqualGUID(r, &kIID_PixelSnapping)) { *o = t; return S_OK; }
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE r_ref(IDWriteTextRenderer* t) { (void)t; return 1; }
static HRESULT STDMETHODCALLTYPE r_snap(IDWriteTextRenderer* t, void* c, WINBOOL* off) { (void)t; (void)c; *off = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE r_xform(IDWriteTextRenderer* t, void* c, DWRITE_MATRIX* m) {
    (void)t; (void)c;
    const DWRITE_MATRIX id = { 1, 0, 0, 1, 0, 0 };
    *m = id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE r_ppd(IDWriteTextRenderer* t, void* c, FLOAT* k) { (void)t; (void)c; *k = 1.0f; return S_OK; }
static HRESULT STDMETHODCALLTYPE r_run(IDWriteTextRenderer* t, void* c, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE m, const DWRITE_GLYPH_RUN* run,
                                       const DWRITE_GLYPH_RUN_DESCRIPTION* d, IUnknown* e) {
    (void)c; (void)m; (void)d; (void)e;
    Renderer* r = (Renderer*)t;
    if (!run->glyphCount || !run->fontFace) return S_OK;
    r->sink.ox = x;
    r->sink.oy = y;
    return run->fontFace->lpVtbl->GetGlyphRunOutline(run->fontFace, run->fontEmSize, run->glyphIndices, run->glyphAdvances, run->glyphOffsets,
                                                     run->glyphCount, run->isSideways, (run->bidiLevel & 1) != 0,
                                                     (IDWriteGeometrySink*)&r->sink.base);
}
static HRESULT STDMETHODCALLTYPE r_line(IDWriteTextRenderer* t, void* c, FLOAT x, FLOAT y, const DWRITE_UNDERLINE* u, IUnknown* e) {
    (void)t; (void)c; (void)x; (void)y; (void)u; (void)e;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE r_strike(IDWriteTextRenderer* t, void* c, FLOAT x, FLOAT y, const DWRITE_STRIKETHROUGH* s, IUnknown* e) {
    (void)t; (void)c; (void)x; (void)y; (void)s; (void)e;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE r_inline(IDWriteTextRenderer* t, void* c, FLOAT x, FLOAT y, IDWriteInlineObject* o, WINBOOL sw, WINBOOL rtl, IUnknown* e) {
    (void)t; (void)c; (void)x; (void)y; (void)o; (void)sw; (void)rtl; (void)e;
    return S_OK;
}
static const IDWriteTextRendererVtbl kRendererVtbl = { r_qi, r_ref, r_ref, r_snap, r_xform, r_ppd, r_run, r_line, r_strike, r_inline };

/* ---- Capitals ----
   Windows maps one letter to one; these become several (Unicode's SpecialCasing, those without conditions) */
static const struct { wchar_t c; const wchar_t* up; } kSpecial[] = {
    { 0x00DF, L"SS" }, { 0x0149, L"\x02BCN" }, { 0x01F0, L"J\x030C" }, { 0x0390, L"\x0399\x0308\x0301" }, { 0x03B0, L"\x03A5\x0308\x0301" },
    { 0x0587, L"\x0535\x0552" }, { 0x1E96, L"H\x0331" }, { 0x1E97, L"T\x0308" }, { 0x1E98, L"W\x030A" }, { 0x1E99, L"Y\x030A" },
    { 0x1E9A, L"A\x02BE" }, { 0xFB00, L"FF" }, { 0xFB01, L"FI" }, { 0xFB02, L"FL" }, { 0xFB03, L"FFI" }, { 0xFB04, L"FFL" },
    { 0xFB05, L"ST" }, { 0xFB06, L"ST" }, { 0xFB13, L"\x0544\x0546" }, { 0xFB14, L"\x0544\x0535" }, { 0xFB15, L"\x0544\x053B" },
    { 0xFB16, L"\x054E\x0546" }, { 0xFB17, L"\x0544\x053D" },
};

static wchar_t* upper_of(const wchar_t* text, size_t n, UINT32* len) {
    const int need = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, text, (int)n, NULL, 0, NULL, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t* a = (wchar_t*)malloc((size_t)need * sizeof(wchar_t));
    wchar_t* b = (wchar_t*)malloc(((size_t)need * 3 + 1) * sizeof(wchar_t));
    if (!a || !b) { free(a); free(b); return NULL; }
    LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, text, (int)n, a, need, NULL, NULL, 0);
    size_t o = 0;
    for (int i = 0; i < need; ++i) {
        const wchar_t* rep = NULL;
        for (size_t k = 0; k < sizeof kSpecial / sizeof *kSpecial && !rep; ++k) if (kSpecial[k].c == a[i]) rep = kSpecial[k].up;
        if (rep) while (*rep) b[o++] = *rep++;
        else b[o++] = a[i];
    }
    b[o] = 0;
    free(a);
    *len = (UINT32)o;
    return b;
}

/* ---- Layout ---- */

/* The family's ascent and descent, in sizes, for placing the baseline in a line of any height */
static void family_metrics(const wchar_t* family, DWRITE_FONT_WEIGHT wt, DWRITE_FONT_STYLE sty, float* asc, float* desc) {
    *asc = 0.9f; *desc = 0.22f;
    IDWriteFontCollection* coll = NULL;
    if (FAILED(s_dw->lpVtbl->GetSystemFontCollection(s_dw, &coll, FALSE))) return;
    UINT32 idx = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(coll->lpVtbl->FindFamilyName(coll, family, &idx, &exists)) && exists) {
        IDWriteFontFamily* fam = NULL;
        if (SUCCEEDED(coll->lpVtbl->GetFontFamily(coll, idx, &fam))) {
            IDWriteFont* f = NULL;
            if (SUCCEEDED(fam->lpVtbl->GetFirstMatchingFont(fam, wt, DWRITE_FONT_STRETCH_NORMAL, sty, &f))) {
                DWRITE_FONT_METRICS m;
                f->lpVtbl->GetMetrics(f, &m);
                if (m.designUnitsPerEm) { *asc = (float)m.ascent / m.designUnitsPerEm; *desc = (float)m.descent / m.designUnitsPerEm; }
                f->lpVtbl->Release(f);
            }
            fam->lpVtbl->Release(fam);
        }
    }
    coll->lpVtbl->Release(coll);
}

static IDWriteTextLayout* make_layout(const wchar_t* text, UINT32 len, const GrTextStyle* st, const wchar_t* family, float size, float w, float h,
                                      float asc, float desc) {
    const DWRITE_FONT_WEIGHT wt = (DWRITE_FONT_WEIGHT)GR_CLAMP(st->weight ? st->weight : 400, 1, 999);
    const DWRITE_FONT_STYLE sty = st->italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
    IDWriteTextFormat* fmt = NULL;
    if (FAILED(s_dw->lpVtbl->CreateTextFormat(s_dw, family, NULL, wt, sty, DWRITE_FONT_STRETCH_NORMAL, size, L"", &fmt))) return NULL;
    static const DWRITE_TEXT_ALIGNMENT ta[3] = { DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_TEXT_ALIGNMENT_TRAILING };
    static const DWRITE_PARAGRAPH_ALIGNMENT pa[3] = { DWRITE_PARAGRAPH_ALIGNMENT_NEAR, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_FAR };
    fmt->lpVtbl->SetTextAlignment(fmt, ta[GR_CLAMP(st->align, 0, 2)]);
    fmt->lpVtbl->SetParagraphAlignment(fmt, pa[GR_CLAMP(st->valign, 0, 2)]);
    /* Lines break between words only, as in design tools: a word too long for a line runs past it (and shrinks
       to fit, if asked), never split in two */
    if (FAILED(fmt->lpVtbl->SetWordWrapping(fmt, (DWRITE_WORD_WRAPPING)3 /* WHOLE_WORD, Windows 8.1 */)))
        fmt->lpVtbl->SetWordWrapping(fmt, DWRITE_WORD_WRAPPING_WRAP);
    /* Lines line * size apart, the glyphs centred in each (half the spare above, half below) */
    const float spacing = fmaxf(0.1f, st->line > 0.0f ? st->line : 1.2f) * size;
    const float baseline = (spacing - (asc + desc) * size) * 0.5f + asc * size;
    fmt->lpVtbl->SetLineSpacing(fmt, DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing, baseline);
    IDWriteTextLayout* lay = NULL;
    HRESULT hr = s_dw->lpVtbl->CreateTextLayout(s_dw, text, len, fmt, fmaxf(w, 1.0f), fmaxf(h, 1.0f), &lay);
    fmt->lpVtbl->Release(fmt);
    if (FAILED(hr)) return NULL;
    if (st->tracking != 0.0f) {
        IDWriteTextLayout1* l1 = NULL;
        if (SUCCEEDED(lay->lpVtbl->QueryInterface(lay, &kIID_IDWriteTextLayout1, (void**)&l1))) {
            const DWRITE_TEXT_RANGE all = { 0, len };
            l1->lpVtbl->SetCharacterSpacing(l1, 0.0f, st->tracking / 1000.0f * size, 0.0f, all);
            l1->lpVtbl->Release(l1);
        }
    }
    return lay;
}

/* Does the laid out text fit its box: no line taller than the box holds, no word wider than a line */
static bool fits(IDWriteTextLayout* lay, float w, float h) {
    DWRITE_TEXT_METRICS m;
    if (FAILED(lay->lpVtbl->GetMetrics(lay, &m))) return true;
    return m.height <= h + 0.5f && m.widthIncludingTrailingWhitespace <= w + 0.5f;
}

bool gr_text_outline(const wchar_t* text, const GrTextStyle* st, float w, float h, GrPath* out, float* size_used) {
    if (size_used) *size_used = st->size;
    if (!text || !text[0] || st->size <= 0.0f) return false;
    InitOnceExecuteOnce(&s_once, make_factory, NULL, NULL);
    if (!s_dw) return false;
    const wchar_t* family = st->font && st->font[0] ? st->font : L"Segoe UI";
    /* Capitals by the rules of the user's language (ß, final sigma...), not one letter at a time */
    const size_t n = wcslen(text);
    if (n > (1u << 24)) return false;
    wchar_t* buf = NULL;
    const wchar_t* t = text;
    UINT32 len = (UINT32)n;
    if (st->upper && (buf = upper_of(text, n, &len)) != NULL) t = buf;
    const DWRITE_FONT_WEIGHT wt = (DWRITE_FONT_WEIGHT)GR_CLAMP(st->weight ? st->weight : 400, 1, 999);
    float asc, desc;
    family_metrics(family, wt, st->italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, &asc, &desc);
    float size = st->size;
    IDWriteTextLayout* lay = make_layout(t, len, st, family, size, w, h, asc, desc);
    if (lay && st->fit == GR_FIT_SHRINK && !fits(lay, w, h)) {
        /* The largest size that fits, found by halves to a hundredth of a pixel's worth */
        float lo = 0.0f, hi = size;
        for (int k = 0; k < 14 && hi - lo > 0.02f; ++k) {
            const float mid = 0.5f * (lo + hi);
            IDWriteTextLayout* l2 = make_layout(t, len, st, family, mid, w, h, asc, desc);
            if (!l2) break;
            if (fits(l2, w, h)) lo = mid; else hi = mid;
            l2->lpVtbl->Release(l2);
        }
        size = fmaxf(lo, 0.5f);
        lay->lpVtbl->Release(lay);
        lay = make_layout(t, len, st, family, size, w, h, asc, desc);
    }
    bool ok = false;
    if (lay) {
        Renderer r;
        r.base.lpVtbl = (IDWriteTextRendererVtbl*)&kRendererVtbl;
        r.sink.base.lpVtbl = &kSinkVtbl;
        r.sink.out = out;
        r.sink.ox = r.sink.oy = 0.0f;
        ok = SUCCEEDED(lay->lpVtbl->Draw(lay, NULL, &r.base, 0.0f, 0.0f));
        lay->lpVtbl->Release(lay);
    }
    free(buf);
    if (size_used) *size_used = size;
    return ok;
}
