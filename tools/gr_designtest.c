/* gr_designtest: design elements drawn on the card (gfx/gr_design), read back and checked pixel by pixel
   against what each feature must give; then timed with a thousand elements. */
#include "gfx/gr_design.h"
#include "scene/gr_proc.h"
#include "base/gr_jobs.h"
#include "base/gr_clock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(cond, what) do { checks++; if (cond) printf("  ok: %s\n", what); else { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)

enum { W = 400, H = 300 };
static GrDevice D;
static GrDesign* G;
static uint32_t img[W * H];

static GrProduction P;
static GrObjId SC;

static void fresh(void) {
    gr_prod_free(&P);
    gr_prod_init(&P);
    SC = gr_scene_add(&P, L"Design", W, H, (GrRate){ 50, 1 })->id;
}
static GrScene* sc(void) { return gr_scene_get(&P, SC); }
static GrLayer* add(int kind, GrObjId parent, float x, float y, float w, float h, GrColor fill) {
    GrLayer* l = gr_layer_add_kind(&P, sc(), kind, parent, x, y, w, h);
    l->fill.kind = GR_PAINT_SOLID;
    l->fill.color = fill;
    return l;
}
static GrDrawList L;
static bool draw(GrColor under) {
    gr_scene_flatten(&P, SC, &L);
    const GrDesignView v = { W, H, 1.0f, 0.0f, 0.0f };
    if (!gr_design_draw(G, &D, &L, NULL, 0, L.count, &v, under, 0)) return false;
    return gr_design_read(G, &D, 0, img);
}
/* channels 0..1, premultiplied */
static float ch(int x, int y, int c) {
    const uint32_t p = img[y * W + x];
    const int sh = c == 0 ? 16 : c == 1 ? 8 : c == 2 ? 0 : 24;
    return (float)((p >> sh) & 0xFF) / 255.0f;
}
#define R(x, y) ch(x, y, 0)
#define Gc(x, y) ch(x, y, 1)
#define B(x, y) ch(x, y, 2)
#define A(x, y) ch(x, y, 3)
static bool close_to(float a, float b, float tol) { return fabsf(a - b) <= tol; }
static double alpha_sum(void) { double s = 0; for (int i = 0; i < W * H; ++i) s += (img[i] >> 24) / 255.0; return s; }

static void shapes(void) {
    printf("Shapes:\n");
    fresh();
    GrLayer* r = add(GR_LK_RECT, 0, 50.25f, 40.5f, 100.0f, 60.0f, 0xFFFF0000u);
    (void)r;
    CHECK(draw(0), "drawn and read back");
    CHECK(R(100, 70) == 1.0f && A(100, 70) == 1.0f && B(100, 70) == 0.0f && A(20, 20) == 0.0f, "a red rectangle, nothing around it");
    CHECK(close_to(A(50, 70), 0.75f, 0.02f) && close_to(A(100, 40), 0.5f, 0.02f), "its edges covered by the share of each pixel inside (0.75, 0.5)");
    printf("    area %.3f, truly 6000\n", alpha_sum());
    CHECK(fabs(alpha_sum() - 6000.0) < 1.0, "its area exact");
    /* Corners: radii */
    fresh();
    GrLayer* rr = add(GR_LK_RECT, 0, 50, 50, 200, 100, 0xFFFFFFFFu);
    rr->radius[0] = 40; rr->radius[2] = 10;
    draw(0);
    const double want = 20000.0 - (1.0 - 3.14159265 / 4.0) * (1600.0 + 100.0);
    printf("    rounded: area %.2f, truly %.2f\n", alpha_sum(), want);
    CHECK(A(52, 52) == 0.0f && A(248, 52) == 1.0f && fabs(alpha_sum() - want) < 2.0, "rounded corners where asked, exact in area");
    /* Turned 45 degrees */
    fresh();
    GrLayer* t = add(GR_LK_RECT, 0, 150, 100, 100, 100, 0xFFFFFFFFu);
    t->rot = 45.0f;
    draw(0);
    printf("    turned: %.3f %.3f %.3f area %.2f\n", A(155, 105), A(200, 150), A(200, 82), alpha_sum());
    CHECK(A(155, 105) == 0.0f && A(200, 150) == 1.0f && A(200, 82) == 1.0f && fabs(alpha_sum() - 10000.0) < 2.0, "turned: its corners where they go, its area the same");
    /* An ellipse and a star, rasterised */
    fresh();
    add(GR_LK_ELLIPSE, 0, 40, 30, 300, 200, 0xFFFFFFFFu);
    draw(0);
    printf("    ellipse: area %.2f, truly %.2f\n", alpha_sum(), 3.14159265 * 150 * 100);
    CHECK(fabs(alpha_sum() - 3.14159265 * 150 * 100) < 15.0 && A(190, 130) == 1.0f && A(45, 35) == 0.0f, "an ellipse, exact to 0.03% in area");
    fresh();
    GrLayer* s = add(GR_LK_STAR, 0, 100, 50, 200, 200, 0xFFFFFFFFu);
    s->sides = 5; s->inner = 0.4f;
    draw(0);
    CHECK(A(200, 52) > 0.3f && A(200, 150) == 1.0f && A(110, 60) == 0.0f, "a star, its point at the top");
}

static void strokes(void) {
    printf("Strokes:\n");
    const int aligns[3] = { GR_STROKE_INSIDE, GR_STROKE_CENTER, GR_STROKE_OUTSIDE };
    const char* names[3] = { "inside", "centre", "outside" };
    for (int a = 0; a < 3; ++a) {
        for (int kind = 0; kind < 2; ++kind) {
            fresh();
            GrLayer* r = add(kind ? GR_LK_POLYGON : GR_LK_RECT, 0, 100, 100, 200, 100, 0);
            if (kind) { r->kind = GR_LK_PATH; const GrPathPt q[4] = { { 0, 0, 0, 0, 0, 0, GR_PT_MOVE }, { 1, 0, 0, 0, 0, 0, 0 }, { 1, 1, 0, 0, 0, 0, 0 }, { 0, 1, 0, 0, 0, 0, GR_PT_CLOSE } }; for (int i = 0; i < 4; ++i) gr_vec_push(&r->pts, q[i]); }
            r->fill.kind = GR_PAINT_NONE;
            r->stroke.paint.kind = GR_PAINT_SOLID;
            r->stroke.paint.color = 0xFFFFFFFFu;
            r->stroke.width = 10.0f;
            r->stroke.align = aligns[a];
            draw(0);
            /* along the middle row: where the left side's stroke begins and ends */
            int x0 = -1, x1 = -1;
            for (int x = 0; x < W / 2; ++x) if (A(x, 150) > 0.5f) { if (x0 < 0) x0 = x; x1 = x; }
            const int want0 = a == 0 ? 100 : a == 1 ? 95 : 90;
            char what[96];
            snprintf(what, sizeof what, "a %s stroke, %s: 10 wide from %d (got %d..%d)", names[a], kind ? "on a path" : "on a rectangle", want0, x0, x1);
            CHECK(x0 == want0 && x1 == want0 + 9, what);
        }
    }
    /* Sharp corners keep their join: miter square, bevel cut, round round */
    const int joins[3] = { GR_JOIN_MITER, GR_JOIN_BEVEL, GR_JOIN_ROUND };
    float corner[3];
    for (int j = 0; j < 3; ++j) {
        fresh();
        GrLayer* r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0);
        r->fill.kind = GR_PAINT_NONE;
        r->stroke.paint.kind = GR_PAINT_SOLID; r->stroke.paint.color = 0xFFFFFFFFu;
        r->stroke.width = 20.0f; r->stroke.align = GR_STROKE_OUTSIDE; r->stroke.join = joins[j];
        draw(0);
        corner[j] = A(84, 84);
    }
    CHECK(corner[0] == 1.0f && corner[1] == 0.0f && corner[2] == 0.0f && A(90, 90) == 1.0f, "outside a sharp corner: mitered square, bevelled and round cut");
    /* Dashed */
    fresh();
    GrLayer* r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0);
    r->fill.kind = GR_PAINT_NONE;
    r->stroke.paint.kind = GR_PAINT_SOLID; r->stroke.paint.color = 0xFFFFFFFFu;
    r->stroke.width = 4.0f; r->stroke.dash = 10.0f; r->stroke.gap = 10.0f;
    draw(0);
    int runs = 0;
    for (int x = 101; x < 299; ++x) runs += A(x, 100) > 0.5f && A(x - 1, 100) <= 0.5f;
    CHECK(runs >= 9 && runs <= 11, "dashes along the top: ten of them");
}

static void paints(void) {
    printf("Paints:\n");
    fresh();
    GrLayer* r = add(GR_LK_RECT, 0, 0, 0, W, H, 0);
    r->fill.kind = GR_PAINT_LINEAR;                      /* white at the top, black at the bottom */
    draw(0);
    printf("    linear: top %.3f, middle %.3f, bottom %.3f\n", R(200, 0), R(200, 150), R(200, 299));
    CHECK(R(200, 0) > 0.99f && R(200, 299) < 0.01f && close_to(R(200, 150), 0.5f, 0.01f) && close_to(R(10, 150), R(390, 150), 0.004f), "a linear gradient from top to bottom, even across");
    r = &sc()->layers.items[0];
    r->fill.angle = 0.0f;
    draw(0);
    CHECK(R(0, 150) > 0.99f && R(399, 150) < 0.01f, "turned to run left to right");
    r->fill.kind = GR_PAINT_RADIAL;
    draw(0);
    CHECK(R(200, 150) > 0.99f && R(0, 0) < 0.02f && close_to(R(200 + 125, 150), 0.5f, 0.02f), "radial: white at the centre, black at the corners");
    r->fill.kind = GR_PAINT_ANGULAR;
    draw(0);
    CHECK(R(399, 151) > 0.95f && R(399, 149) < 0.05f && close_to(R(0, 150), 0.5f, 0.02f), "angular: all the way round");
    /* Through transparency: premultiplied, no dark fringe midway */
    r->fill.kind = GR_PAINT_LINEAR;
    r->fill.angle = 90.0f;
    r->fill.stop[0].color = 0xFFFFFFFFu;
    r->fill.stop[1].color = 0x00000000u;
    draw(0);
    CHECK(close_to(A(200, 150), 0.5f, 0.01f) && close_to(R(200, 150), A(200, 150), 0.01f), "from white to transparent: white all the way, fading");
}

static void blends(void) {
    printf("Blend modes and opacity:\n");
    /* each over a mid colour: what W3C's formulas give, to a 255th or two */
    const struct { int mode; float want[3]; const char* name; } t[] = {
        { GR_BLEND_MULTIPLY, { 0.5f * 1.0f, 0.5f * 0.5f, 1.0f * 0.0f }, "multiply" },
        { GR_BLEND_SCREEN, { 1.0f, 0.75f, 1.0f }, "screen" },
        { GR_BLEND_DARKEN, { 0.5f, 0.5f, 0.0f }, "darken" },
        { GR_BLEND_DIFFERENCE, { 0.5f, 0.0f, 1.0f }, "difference" },
        { GR_BLEND_ADD, { 1.0f, 1.0f, 1.0f }, "add" },
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; ++i) {
        fresh();
        GrLayer* r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0xFFFF8000u);
        r->blend = t[i].mode;
        draw(0xFF8080FFu);
        char what[80];
        snprintf(what, sizeof what, "%s: %.3f %.3f %.3f", t[i].name, R(200, 150), Gc(200, 150), B(200, 150));
        CHECK(close_to(R(200, 150), t[i].want[0], 0.01f) && close_to(Gc(200, 150), t[i].want[1], 0.01f) && close_to(B(200, 150), t[i].want[2], 0.01f) &&
              close_to(R(50, 50), 0.502f, 0.01f), what);
    }
    /* A group at half opacity is composed as one: where its content overlaps it is no darker */
    fresh();
    GrLayer* a = add(GR_LK_RECT, 0, 100, 100, 120, 100, 0xFFFFFFFFu);
    GrLayer* b = add(GR_LK_RECT, 0, 180, 100, 120, 100, 0xFFFFFFFFu);
    const GrObjId ids[2] = { a->id, b->id };
    GrLayer* g = gr_layer_group(&P, sc(), ids, 2);
    g->opacity = 0.5f;
    draw(0xFF000000u);
    CHECK(close_to(R(200, 150), 0.5f, 0.01f) && close_to(R(120, 150), 0.5f, 0.01f), "a group at half opacity: its overlap as light as the rest");
    g = gr_layer_get(sc(), g->id, NULL);
    g->opacity = 1.0f;
    a = &sc()->layers.items[0]; b = &sc()->layers.items[1];
    a->opacity = 0.5f; b->opacity = 0.5f;
    draw(0xFF000000u);
    CHECK(close_to(R(200, 150), 0.75f, 0.01f) && close_to(R(120, 150), 0.5f, 0.01f), "two layers at half opacity, apart: their overlap lighter");
}

static void clipping(void) {
    printf("Clipping:\n");
    fresh();
    add(GR_LK_ELLIPSE, 0, 100, 50, 200, 200, 0xFFFFFFFFu);
    GrLayer* r = add(GR_LK_RECT, 0, 80, 30, 240, 240, 0xFF000000u);
    r->fill.kind = GR_PAINT_LINEAR;
    r->fill.stop[0].color = 0xFFFF0000u; r->fill.stop[1].color = 0xFF0000FFu;
    r->clipped = true;
    draw(0xFF00FF00u);
    CHECK(Gc(105, 55) == 1.0f && R(105, 55) == 0.0f, "outside the base's shape: what is below");
    CHECK(R(200, 60) > 0.85f && B(200, 240) > 0.85f && Gc(200, 150) < 0.01f, "inside it: the clipped gradient, top to bottom");
    sc()->layers.items[0].opacity = 0.5f;
    draw(0xFF00FF00u);
    CHECK(close_to(Gc(200, 150), 0.5f, 0.01f) && close_to(R(200, 150) + B(200, 150), 0.5f, 0.02f), "the base's opacity over the whole set");
    /* A group clipping its content to its frame */
    fresh();
    GrLayer* k = add(GR_LK_RECT, 0, 50, 50, 300, 50, 0xFFFFFFFFu);
    const GrObjId id = k->id;
    GrLayer* g = gr_layer_group(&P, sc(), &id, 1);
    g->w = 150.0f;
    g->clip_content = true;
    draw(0);
    CHECK(A(150, 75) == 1.0f && A(250, 75) == 0.0f, "a group's frame clips what it holds");
}

static void styles(void) {
    printf("Layer styles:\n");
    fresh();
    GrLayer* r = add(GR_LK_RECT, 0, 100, 100, 100, 60, 0xFFFFFFFFu);
    r->fx[GR_FX_SHADOW].on = true;                  /* black, multiply, 0.75, from 120 degrees */
    r->fx[GR_FX_SHADOW].distance = 20.0f;
    r->fx[GR_FX_SHADOW].size = 4.0f;
    draw(0xFFFFFFFFu);
    printf("    shadow: below-right %.3f, far %.3f\n", R(205, 150), R(300, 250));
    CHECK(close_to(R(205, 150), 0.25f, 0.01f) && R(300, 250) > 0.99f && R(150, 130) > 0.99f, "a drop shadow down and to the right, the layer on top of it");
    CHECK(R(95, 95) > R(205, 166), "none up and to the left");
    r = &sc()->layers.items[0];
    r->fx[GR_FX_SHADOW].on = false;
    r->fx[GR_FX_GLOW].on = true;
    r->fill.color = 0xFF202020u;
    draw(0xFF000000u);
    printf("    glow: %.3f %.3f\n", R(97, 130), R(203, 130));
    CHECK(R(97, 130) > 0.2f && R(203, 130) > 0.2f && R(150, 130) < 0.15f && R(350, 280) < 0.01f, "an outer glow all round, under the layer");
    r = &sc()->layers.items[0];
    r->fx[GR_FX_GLOW].on = false;
    r->fx[GR_FX_INNER_SHADOW].on = true;
    r->fx[GR_FX_INNER_SHADOW].distance = 10.0f;
    r->fx[GR_FX_INNER_SHADOW].size = 2.0f;
    r->fill.color = 0xFFFFFFFFu;
    draw(0xFF0000FFu);
    printf("    inner shadow: %.3f %.3f %.3f %.3f\n", R(103, 103), R(195, 155), B(90, 90), R(90, 90));
    CHECK(close_to(R(103, 103), 0.25f, 0.02f) && R(195, 155) > 0.95f && B(90, 90) > 0.99f && R(90, 90) < 0.01f, "an inner shadow along the top left inside, nothing outside");
    /* A blurred layer: soft edges, its own colour kept */
    r = &sc()->layers.items[0];
    r->fx[GR_FX_INNER_SHADOW].on = false;
    r->blur = 10.0f;
    draw(0xFF000000u);
    printf("    blurred: %.3f %.3f %.3f\n", R(100, 130), R(150, 130), R(95, 130));
    CHECK(R(100, 130) > 0.3f && R(100, 130) < 0.7f && R(150, 130) > 0.95f && R(95, 130) > 0.05f, "a blurred layer: soft edges, solid within");
    /* Styles of a group: from the group's composed content */
    fresh();
    GrLayer* a = add(GR_LK_RECT, 0, 100, 100, 50, 50, 0xFFFFFFFFu);
    GrLayer* b = add(GR_LK_RECT, 0, 150, 100, 50, 50, 0xFFFFFFFFu);
    const GrObjId ids[2] = { a->id, b->id };
    GrLayer* g = gr_layer_group(&P, sc(), ids, 2);
    g->fx[GR_FX_SHADOW].on = true;
    g->fx[GR_FX_SHADOW].distance = 20.0f;
    g->fx[GR_FX_SHADOW].size = 0.5f;
    draw(0xFFFFFFFFu);
    CHECK(R(160, 160) < 0.4f && R(150, 125) > 0.99f, "a group's shadow cast by all it holds, its content on top");
}

static void text(void) {
    printf("Text:\n");
    fresh();
    GrLayer* t = add(GR_LK_TEXT, 0, 20, 20, 360, 100, 0xFFFFFFFFu);
    gr_layer_set_text(&P, t, L"Greedy");
    t->font_size = 72.0f;
    draw(0);
    double s = alpha_sum();
    printf("    covered %.0f pixels\n", s);
    CHECK(s > 4000.0 && s < 16000.0, "a word drawn");
    int left = W, right = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) if (A(x, y) > 0.5f) { left = GR_MIN(left, x); right = GR_MAX(right, x); }
    CHECK(left >= 20 && left < 30 && right > 200 && right < 380, "where its box puts it");
    t = &sc()->layers.items[0];
    t->align = GR_TEXT_CENTER;
    t->fill.kind = GR_PAINT_LINEAR;
    t->stroke.paint.kind = GR_PAINT_SOLID; t->stroke.paint.color = 0xFFFF0000u; t->stroke.width = 3.0f; t->stroke.align = GR_STROKE_OUTSIDE;
    draw(0);
    int l2 = W, r2 = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) if (A(x, y) > 0.5f) { l2 = GR_MIN(l2, x); r2 = GR_MAX(r2, x); }
    CHECK(fabsf((l2 + r2) * 0.5f - 200.0f) < 4.0f, "centred, with a gradient and an outside stroke");
}

static double gpu_ms(void (*fn)(void), int reps) {
    ID3D11Query *dis, *q0, *q1;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    D.dev->lpVtbl->CreateQuery(D.dev, &qd, &dis);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    D.dev->lpVtbl->CreateQuery(D.dev, &qd, &q0);
    D.dev->lpVtbl->CreateQuery(D.dev, &qd, &q1);
    D.ctx->lpVtbl->Begin(D.ctx, (ID3D11Asynchronous*)dis);
    D.ctx->lpVtbl->End(D.ctx, (ID3D11Asynchronous*)q0);
    for (int r = 0; r < reps; ++r) fn();
    D.ctx->lpVtbl->End(D.ctx, (ID3D11Asynchronous*)q1);
    D.ctx->lpVtbl->End(D.ctx, (ID3D11Asynchronous*)dis);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
    UINT64 t0 = 0, t1 = 0;
    while (D.ctx->lpVtbl->GetData(D.ctx, (ID3D11Asynchronous*)dis, &dj, sizeof dj, 0) != S_OK) Sleep(0);
    while (D.ctx->lpVtbl->GetData(D.ctx, (ID3D11Asynchronous*)q0, &t0, sizeof t0, 0) != S_OK) Sleep(0);
    while (D.ctx->lpVtbl->GetData(D.ctx, (ID3D11Asynchronous*)q1, &t1, sizeof t1, 0) != S_OK) Sleep(0);
    GR_RELEASE(dis); GR_RELEASE(q0); GR_RELEASE(q1);
    return dj.Disjoint ? -1.0 : (double)(t1 - t0) / (double)dj.Frequency * 1000.0 / reps;
}

static GrDesignView BV = { 1920, 1080, 1.0f, 0.0f, 0.0f };
static void bench_draw(void) { gr_design_draw(G, &D, &L, NULL, 0, L.count, &BV, 0xFF000000u, 1); }

static void bench(void) {
    printf("At scale:\n");
    gr_prod_free(&P);
    gr_prod_init(&P);
    SC = gr_scene_add(&P, L"Big", 1920, 1080, (GrRate){ 50, 1 })->id;
    /* A thousand elements: rectangles with gradients and strokes, ellipses, stars, texts; a few groups with styles */
    srand(3);
    for (int i = 0; i < 1000; ++i) {
        static const int kinds[5] = { GR_LK_RECT, GR_LK_RECT, GR_LK_ELLIPSE, GR_LK_STAR, GR_LK_TEXT };
        const int kind = kinds[i % 5];
        GrLayer* l = gr_layer_add_kind(&P, sc(), kind, 0, (float)(rand() % 1800), (float)(rand() % 1000), 40.0f + (float)(rand() % 160), 30.0f + (float)(rand() % 90));
        if (i % 3 == 0) l->fill.kind = GR_PAINT_LINEAR;
        if (i % 4 == 0) { l->stroke.paint.kind = GR_PAINT_SOLID; l->stroke.width = 3.0f; }
        if (kind == GR_LK_TEXT) { wchar_t t[32]; swprintf(t, 32, L"Item %d", i); gr_layer_set_text(&P, l, t); l->font_size = 28.0f; }
        if (i % 7 == 0) l->rot = (float)(rand() % 90);
    }
    for (int k = 0; k < 10; ++k) {
        GrLayer* l = gr_layer_add_kind(&P, sc(), GR_LK_RECT, 0, 100.0f + k * 170.0f, 900.0f, 150.0f, 120.0f);
        l->fx[GR_FX_SHADOW].on = true;
        l->radius[0] = l->radius[1] = l->radius[2] = l->radius[3] = 12.0f;
    }
    int64_t t0 = gr_clock_ticks();
    gr_scene_flatten(&P, SC, &L);
    bench_draw();
    const size_t first = gr_design_rasterised(G);
    D.ctx->lpVtbl->Flush(D.ctx);
    const double cold = gr_clock_ticks_ms(gr_clock_ticks() - t0);
    /* the processor's share alone: the card idle before each frame, so no wait for it is counted */
    const int reps = 30;
    double warm = 0.0;
    ID3D11Query* idle;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
    D.dev->lpVtbl->CreateQuery(D.dev, &qd, &idle);
    for (int r = 0; r < reps; ++r) {
        D.ctx->lpVtbl->End(D.ctx, (ID3D11Asynchronous*)idle);
        BOOL done = FALSE;
        while (D.ctx->lpVtbl->GetData(D.ctx, (ID3D11Asynchronous*)idle, &done, sizeof done, 0) != S_OK) Sleep(0);
        t0 = gr_clock_ticks();
        bench_draw();
        warm += gr_clock_ticks_ms(gr_clock_ticks() - t0);
    }
    GR_RELEASE(idle);
    warm /= reps;
    const size_t again = gr_design_rasterised(G);
    const double gpu = gpu_ms(bench_draw, 10);
    {
        GrDrawList keep = L;
        GrDrawList none = { 0 };
        L = none;
        const double empty = gpu_ms(bench_draw, 10);
        L = keep;
        GrDrawList plain = { 0 };
        for (size_t i = 0; i < keep.count; ++i) if (!keep.items[i].look || !keep.items[i].look->fx[GR_FX_SHADOW].on) gr_vec_push(&plain, keep.items[i]);
        L = plain;
        const double unstyled = gpu_ms(bench_draw, 10);
        L = keep;
        gr_vec_free(&plain);
        printf("    the card: nothing %.2f ms, without the 10 shadows %.2f ms\n", empty, unstyled);
    }    printf("  1 010 elements at 1920 x 1080: first %.1f ms (%zu shapes rasterised), then %.2f ms on the processor (%zu again), %.2f ms on the card\n",
           cold, first, warm, again, gpu);
    CHECK(again == 0, "drawn again, nothing is rasterised again");
    /* the same first frame with the shapes made on worker threads */
    {
        uint32_t* one = (uint32_t*)malloc((size_t)1920 * 1080 * 4), *many = (uint32_t*)malloc((size_t)1920 * 1080 * 4);
        bench_draw();
        gr_design_read(G, &D, 1, one);
        gr_jobs_start(GR_MAX(1, (int)GetActiveProcessorCount(0xFFFF) - 1));
        gr_design_lost(G);
        const int64_t t1 = gr_clock_ticks();
        bench_draw();
        gr_design_read(G, &D, 1, many);
        const double par = gr_clock_ticks_ms(gr_clock_ticks() - t1);
        size_t diff = 0;
        for (size_t i = 0; i < (size_t)1920 * 1080; ++i) { if (one[i] != many[i] && diff < 12) printf("      (%zu, %zu) %08X %08X\n", i % 1920, i / 1920, one[i], many[i]); diff += one[i] != many[i]; }
        printf("    first frame with %d workers: %.1f ms (%zu shapes); %zu pixels differ\n", gr_jobs_workers(), par, gr_design_rasterised(G), diff);
        CHECK(diff == 0, "made on the workers, the same picture to the bit");
        gr_jobs_stop();
        free(one); free(many);
    }
    CHECK(warm < 8.0 && gpu < 8.0, "a frame's worth, on both sides");
}

static void processing(void) {
    printf("Processing:\n");
    /* Raw from step to step: three stops up and three down give the grey that went in, though what is between
       them is far over white */
    fresh();
    GrLayer* r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0xFFB0A080u);
    gr_proc_add(&P, r, GR_PROC_COLOR); gr_proc_add(&P, r, GR_PROC_COLOR);
    r->proc[0].v[0] = 3.0f; r->proc[1].v[0] = -3.0f;
    draw(0);
    printf("    up and down 3 stops: %.3f %.3f %.3f, was %.3f %.3f %.3f\n", R(200, 150), Gc(200, 150), B(200, 150), 0xB0 / 255.0f, 0xA0 / 255.0f, 0x80 / 255.0f);
    CHECK(close_to(R(200, 150), 0xB0 / 255.0f, 0.01f) && close_to(Gc(200, 150), 0xA0 / 255.0f, 0.01f) && close_to(B(200, 150), 0x80 / 255.0f, 0.01f), "each step on the raw output of the one before");
    r->proc[1].on = false;
    draw(0);
    CHECK(R(200, 150) == 1.0f, "a step hidden does nothing");
    r->proc[1].on = true;
    /* Order counts */
    fresh();
    r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0xFFFFFFFFu);
    gr_proc_add(&P, r, GR_PROC_INVERT); gr_proc_add(&P, r, GR_PROC_DUOTONE);
    r->proc[1].c[0] = 0xFFFF0000u; r->proc[1].c[1] = 0xFF0000FFu;
    draw(0);
    CHECK(R(200, 150) == 1.0f && B(200, 150) == 0.0f, "inverted, then its darks red");
    gr_proc_move(&P, r, 1, 0);
    draw(0);
    CHECK(close_to(R(200, 150), 1.0f, 0.01f) && close_to(Gc(200, 150), 1.0f, 0.01f) && B(200, 150) == 0.0f, "the other way round: blue, then inverted");
    /* Blur: as much light as before, past its edges */
    fresh();
    r = add(GR_LK_RECT, 0, 150, 100, 100, 100, 0xFFFFFFFFu);
    gr_proc_add(&P, r, GR_PROC_BLUR);
    draw(0);
    printf("    blurred: %.1f of 10000, edge %.3f\n", alpha_sum(), A(150, 150));
    CHECK(fabs(alpha_sum() - 10000.0) < 60.0 && close_to(A(150, 150), 0.5f, 0.04f) && A(140, 150) > 0.02f, "a blur keeps all its light and reaches past its edges");
    gr_proc_remove(&P, r, 0);
    gr_proc_add(&P, r, GR_PROC_MOTION);
    draw(0);
    CHECK(fabs(alpha_sum() - 10000.0) < 100.0 && close_to(A(150, 150), 0.5f, 0.04f) && A(200, 95) == 0.0f, "motion blur, along its direction only");
    /* Keys: what is keyed out takes its shadow with it */
    fresh();
    r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0xFF00B140u);
    gr_proc_add(&P, r, GR_PROC_CHROMA);
    r->fx[GR_FX_SHADOW].on = true;
    draw(0);
    CHECK(alpha_sum() < 1.0, "a green rectangle keyed out, and its shadow");
    r->fill.color = 0xFFC83030u;
    draw(0);
    CHECK(A(200, 150) == 1.0f && close_to(R(200, 150), 0xC8 / 255.0f, 0.02f) && A(200, 205) > 0.1f, "a red one stays, with its shadow");
    /* Mirror */
    fresh();
    r = add(GR_LK_RECT, 0, 100, 100, 200, 100, 0xFFFFFFFFu);
    r->fill.kind = GR_PAINT_LINEAR; r->fill.angle = 0.0f; r->fill.stop[0].color = 0xFF000000u; r->fill.stop[1].color = 0xFFFFFFFFu;
    gr_proc_add(&P, r, GR_PROC_MIRROR);
    draw(0);
    printf("    mirrored: %.3f .. %.3f\n", R(105, 150), R(295, 150));
    CHECK(R(105, 150) > 0.95f && R(295, 150) < 0.05f && A(99, 150) < 0.01f, "mirrored in its own box");
    /* A whole group, and a nested one's pieces as one picture */
    fresh();
    GrLayer* g = gr_layer_add_kind(&P, sc(), GR_LK_GROUP, 0, 0, 0, W, H);
    const GrObjId gid = g->id;
    add(GR_LK_RECT, gid, 100, 100, 50, 50, 0xFFFFFFFFu);
    add(GR_LK_RECT, gid, 200, 100, 50, 50, 0xFF000000u);
    g = gr_layer_get(sc(), gid, NULL);
    g->fill.kind = GR_PAINT_NONE;
    gr_proc_add(&P, g, GR_PROC_INVERT);
    draw(0);
    CHECK(R(125, 125) == 0.0f && A(125, 125) == 1.0f && R(225, 125) == 1.0f && A(20, 20) == 0.0f, "a group's processing, over all it holds");
    /* The others: they draw something, and nothing breaks */
    for (int k = GR_PROC_NONE + 1; k < GR_PROC_KINDS; ++k) {
        fresh();
        r = add(GR_LK_ELLIPSE, 0, 100, 60, 200, 180, 0xFFE08040u);
        r->rot = 20.0f;
        gr_proc_add(&P, r, (GrProcKind)k);
        draw(0xFF202020u);
        char what[64];
        snprintf(what, sizeof what, "%s", gr_proc_names[k]);
        CHECK(A(200, 150) == 1.0f && close_to(R(8, 8), 0x20 / 255.0f, 0.01f), what);
    }
    /* The cost of a cascade at HD */
    fresh();
    P.scenes.items[0].w = 1920; P.scenes.items[0].h = 1080;
    r = add(GR_LK_RECT, 0, 0, 0, 1920, 1080, 0xFF8060C0u);
    static const GrProcKind cascade[] = { GR_PROC_COLOR, GR_PROC_BLUR, GR_PROC_SHARPEN, GR_PROC_VIGNETTE, GR_PROC_GRAIN };
    for (size_t k = 0; k <= GR_COUNT(cascade); ++k) {
        gr_scene_flatten(&P, SC, &L);
        bench_draw();
        printf("    1920 x 1080, %zu steps: %.2f ms on the card\n", k, gpu_ms(bench_draw, 10));
        if (k < GR_COUNT(cascade)) gr_proc_add(&P, gr_layer_get(sc(), sc()->layers.items[0].id, NULL), cascade[k]);
    }
}

int main(void) {
    gr_clock_init();
    if (!gr_device_create(&D, NULL)) { printf("no Direct3D device\n"); return 1; }
    wprintf(L"Design renderer on %ls:\n", D.name);
    G = gr_design_create();
    CHECK(G != NULL, "the shaders compile");
    if (!G) return 1;
    gr_prod_init(&P);
    shapes();
    strokes();
    paints();
    blends();
    clipping();
    styles();
    text();
    processing();
    if (getenv("QUICK")) { printf("%d checks, %d failed\n", checks, failures); return failures != 0; }
    bench();
    gr_drawlist_free(&L);
    gr_prod_free(&P);
    gr_design_destroy(G);
    gr_device_destroy(&D);
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
