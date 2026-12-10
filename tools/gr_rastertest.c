/* gr_rastertest: vector fills and strokes checked against references worked out another way
   (many samples per pixel; a stroke's distance from its line) and timed. */
#include "gfx/gr_raster.h"
#include "gfx/gr_textpath.h"
#include "scene/gr_scene.h"
#include "base/gr_clock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(cond, what) do { checks++; if (cond) printf("  ok: %s\n", what); else { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)

/* Winding number of (px, py) about the path's figures, each taken as closed */
static int winding(const GrPath* p, float px, float py) {
    int wn = 0;
    size_t start = 0;
    for (size_t f = 0; f < p->ends.count; ++f) {
        const size_t end = p->ends.items[f] & ~GR_PATH_CLOSED;
        for (size_t i = start; i < end; ++i) {
            const size_t j = i + 1 < end ? i + 1 : start;
            const float x0 = p->xy.items[2 * i], y0 = p->xy.items[2 * i + 1], x1 = p->xy.items[2 * j], y1 = p->xy.items[2 * j + 1];
            const float side = (x1 - x0) * (py - y0) - (px - x0) * (y1 - y0);
            if (y0 <= py) { if (y1 > py && side > 0) wn++; }
            else if (y1 <= py && side < 0) wn--;
        }
        start = end;
    }
    return wn;
}

/* Worst difference from a 32 x 32 sampled reference, in 0..1, and the total difference in pixels */
typedef bool (*Inside)(const void* ctx, float x, float y);
static float compare(const uint8_t* got, int w, int h, Inside in, const void* ctx, double* total) {
    float worst = 0.0f;
    double sum = 0.0;
    const int S = 32;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int n = 0;
            for (int sy = 0; sy < S; ++sy)
                for (int sx = 0; sx < S; ++sx) n += in(ctx, (float)x + ((float)sx + 0.5f) / (float)S, (float)y + ((float)sy + 0.5f) / (float)S);
            const float d = fabsf((float)got[y * w + x] / 255.0f - (float)n / (float)(S * S));
            if (d > worst && d > 0.01f && getenv("RT_DEBUG")) printf("      at %d,%d got %.3f want %.3f\n", x, y, got[y * w + x] / 255.0f, (float)n / (float)(S * S));
            worst = fmaxf(worst, d);
            sum += d;
        }
    if (total) *total = sum;
    return worst;
}
typedef struct { const GrPath* p; bool evenodd; } FillRef;
static bool in_fill(const void* c, float x, float y) {
    const FillRef* r = (const FillRef*)c;
    const int wn = winding(r->p, x, y);
    return r->evenodd ? (wn & 1) != 0 : wn != 0;
}
/* A round stroke: every point within half the width of the line */
typedef struct { const float* pts; int n; float hw; bool closed; } RoundRef;
static bool in_round(const void* c, float x, float y) {
    const RoundRef* r = (const RoundRef*)c;
    const int segs = r->closed ? r->n : r->n - 1;
    for (int i = 0; i < segs; ++i) {
        const float* a = r->pts + 2 * i, *b = r->pts + 2 * ((i + 1) % r->n);
        const float dx = b[0] - a[0], dy = b[1] - a[1];
        float t = ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        const float ex = a[0] + t * dx - x, ey = a[1] + t * dy - y;
        if (ex * ex + ey * ey <= r->hw * r->hw) return true;
    }
    return false;
}

static void fills(void) {
    printf("Fills:\n");
    enum { W = 64, H = 64 };
    uint8_t* out = (uint8_t*)malloc(W * H);
    GrPath p = { 0 };
    /* A triangle at odd places: every edge crossing pixels at a slant */
    gr_path_move(&p, 3.3f, 5.7f); gr_path_line(&p, 60.1f, 12.9f); gr_path_line(&p, 21.6f, 58.2f); gr_path_close(&p);
    gr_raster_fill(&p, false, W, H, out);
    FillRef r = { &p, false };
    double tot;
    float e = compare(out, W, H, in_fill, &r, &tot);
    printf("    triangle: worst %.4f, total %.3f px\n", e, tot);
    CHECK(e < 0.01f, "a slanted triangle: every pixel's coverage exact (within 1%)");
    /* A star drawn as one self-crossing figure: the rules differ inside */
    gr_path_clear(&p);
    for (int i = 0; i < 5; ++i) { const float a = -1.5708f + 2.5133f * (float)i; if (!i) gr_path_move(&p, 32 + 29 * cosf(a), 33 + 29 * sinf(a)); else gr_path_line(&p, 32 + 29 * cosf(a), 33 + 29 * sinf(a)); }
    gr_path_close(&p);
    gr_raster_fill(&p, false, W, H, out);
    e = compare(out, W, H, in_fill, &r, NULL);
    CHECK(e < 0.01f, "a self-crossing star by the nonzero rule");
    CHECK(out[33 * W + 32] == 255, "its middle filled");
    r.evenodd = true;
    gr_raster_fill(&p, true, W, H, out);
    e = compare(out, W, H, in_fill, &r, NULL);
    CHECK(e < 0.01f && out[33 * W + 32] == 0, "and by the even-odd rule, its middle a hole");
    /* Curves: a circle's area */
    gr_path_clear(&p);
    gr_shape_ellipse(&p, 4.25f, 4.25f, 55.5f, 55.5f);
    gr_raster_fill(&p, false, W, H, out);
    double area = 0;
    for (int i = 0; i < W * H; ++i) area += out[i] / 255.0;
    const double want = 3.14159265 * 27.75 * 27.75;
    printf("    circle: area %.2f, truly %.2f\n", area, want);
    CHECK(fabs(area - want) / want < 0.001, "a circle's area within 0.1%");
    /* Shapes partly off the canvas, and wholly off it */
    gr_path_clear(&p);
    gr_path_move(&p, -40, -10); gr_path_line(&p, 30, 20); gr_path_line(&p, -5, 100); gr_path_close(&p);
    gr_raster_fill(&p, false, W, H, out);
    r = (FillRef){ &p, false };
    e = compare(out, W, H, in_fill, &r, NULL);
    printf("    off the edges: worst %.4f\n", e);
    CHECK(e < 0.02f, "a shape over the canvas's edges, clipped right");
    gr_path_clear(&p);
    gr_path_move(&p, 100, 10); gr_path_line(&p, 200, 20); gr_path_line(&p, 150, 50); gr_path_close(&p);
    gr_raster_fill(&p, false, W, H, out);
    int any = 0;
    for (int i = 0; i < W * H; ++i) any |= out[i];
    CHECK(!any, "one right of the canvas leaves nothing (no spill into the next row)");
    /* Two overlapping squares, turned opposite ways: nonzero cancels to a hole where they overlap */
    gr_path_clear(&p);
    gr_path_move(&p, 10, 10); gr_path_line(&p, 40, 10); gr_path_line(&p, 40, 40); gr_path_line(&p, 10, 40); gr_path_close(&p);
    gr_path_move(&p, 25, 25); gr_path_line(&p, 25, 55); gr_path_line(&p, 55, 55); gr_path_line(&p, 55, 25); gr_path_close(&p);
    gr_raster_fill(&p, false, W, H, out);
    CHECK(out[30 * W + 30] == 0 && out[15 * W + 15] == 255 && out[50 * W + 50] == 255, "figures turned opposite ways cut holes, as in a font");
    gr_path_free(&p);
    free(out);
}

static void strokes(void) {
    printf("Strokes:\n");
    enum { W = 96, H = 96 };
    uint8_t* out = (uint8_t*)malloc(W * H);
    GrPath line = { 0 }, o = { 0 };
    /* A zigzag with round joins and caps: the union must be exactly every point near the line */
    const float zz[] = { 8.5f, 80.2f, 30.1f, 15.7f, 48.9f, 70.3f, 60.2f, 12.1f, 88.4f, 50.6f };
    for (int i = 0; i < 5; ++i) { if (!i) gr_path_move(&line, zz[0], zz[1]); else gr_path_line(&line, zz[2 * i], zz[2 * i + 1]); }
    GrStrokeStyle st = { 7.0f, GR_JOIN_ROUND, GR_CAP_ROUND, 4.0f, 0, 0 };
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    RoundRef rr = { zz, 5, 3.5f, false };
    double tot;
    float e = compare(out, W, H, in_round, &rr, &tot);
    printf("    round zigzag: worst %.4f, total %.3f px\n", e, tot);
    CHECK(e < 0.02f, "a round stroke is every point within half its width: overlaps add nothing");
    /* A closed figure with round joins: hole in the middle */
    gr_path_clear(&line); gr_path_clear(&o);
    const float sq[] = { 20, 20, 76, 24, 70, 75, 18, 70 };
    for (int i = 0; i < 4; ++i) { if (!i) gr_path_move(&line, sq[0], sq[1]); else gr_path_line(&line, sq[2 * i], sq[2 * i + 1]); }
    gr_path_close(&line);
    st.width = 10.0f;
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    RoundRef rq = { sq, 4, 5.0f, true };
    e = compare(out, W, H, in_round, &rq, NULL);
    CHECK(e < 0.02f && out[48 * W + 48] == 0, "a closed outline: all the way round, the inside left empty");
    /* Miters: a right-angle corner's tip reaches the corner of the outer square */
    gr_path_clear(&line); gr_path_clear(&o);
    gr_path_move(&line, 20, 70); gr_path_line(&line, 20, 20); gr_path_line(&line, 70, 20);
    st = (GrStrokeStyle){ 10.0f, GR_JOIN_MITER, GR_CAP_BUTT, 4.0f, 0, 0 };
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    CHECK(out[15 * W + 15] == 255 && out[14 * W + 14] == 0, "a mitered right angle comes to a square corner");
    CHECK(out[70 * W + 20] == 0 && out[69 * W + 20] == 255, "a butt end stops at the end");
    st.join = GR_JOIN_BEVEL;
    gr_path_clear(&o);
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    CHECK(out[15 * W + 15] == 0 && out[16 * W + 19] == 255, "a bevelled one is cut across");
    /* A sharp angle past the miter limit falls back to a bevel */
    gr_path_clear(&line); gr_path_clear(&o);
    gr_path_move(&line, 10, 60); gr_path_line(&line, 80, 50); gr_path_line(&line, 10, 40);
    st = (GrStrokeStyle){ 6.0f, GR_JOIN_MITER, GR_CAP_BUTT, 4.0f, 0, 0 };
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    bool spike = false;
    for (int y = 0; y < H; ++y) for (int x = 88; x < W; ++x) spike |= out[y * W + x] != 0;
    CHECK(!spike, "a sharp angle over the miter limit doesn't spike out");
    /* Square caps reach half a width past the ends */
    gr_path_clear(&line); gr_path_clear(&o);
    gr_path_move(&line, 20, 50); gr_path_line(&line, 70, 50);
    st = (GrStrokeStyle){ 10.0f, GR_JOIN_MITER, GR_CAP_SQUARE, 4.0f, 0, 0 };
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    double area = 0;
    for (int i = 0; i < W * H; ++i) area += out[i] / 255.0;
    CHECK(fabs(area - 60.0 * 10.0) < 0.5, "square caps: 50 long and 10 wide makes 60 x 10");
    /* Dashes: 10 on, 5 off along 50: dashes at 0-10, 15-25, 30-40, 45-50 */
    gr_path_clear(&o);
    st = (GrStrokeStyle){ 4.0f, GR_JOIN_MITER, GR_CAP_BUTT, 4.0f, 10.0f, 5.0f };
    gr_stroke_outline(&line, &st, &o);
    gr_raster_fill(&o, false, W, H, out);
    area = 0;
    for (int i = 0; i < W * H; ++i) area += out[i] / 255.0;
    CHECK(fabs(area - 35.0 * 4.0) < 0.5 && out[50 * W + 32] == 0 && out[50 * W + 37] == 255, "dashed: 10 on, 5 off, the last one cut short");
    gr_path_free(&line);
    gr_path_free(&o);
    free(out);
}

static void shapes(void) {
    printf("Shapes:\n");
    GrPath p = { 0 };
    float x0, y0, x1, y1;
    gr_shape_star(&p, 0, 0, 100, 100, 5, 0.5f);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(p.xy.count == 20 && fabsf(y0) < 1e-4f && fabsf(p.xy.items[0] - 50.0f) < 1e-4f, "a five-pointed star: ten corners, one point at the top");
    gr_path_clear(&p);
    gr_shape_polygon(&p, 0, 0, 100, 100, 6);
    CHECK(p.xy.count == 12, "a hexagon");
    gr_path_clear(&p);
    const float rad[4] = { 10, 0, 30, 500 };
    gr_shape_rect(&p, 0, 0, 100, 60, rad);
    enum { W = 100, H = 60 };
    uint8_t out[W * H];
    gr_raster_fill(&p, false, W, H, out);
    CHECK(out[0] == 0 && out[W - 1] == 255 && out[(H - 1) * W] == 0 && out[(H - 1) * W + W - 1] == 0, "rounded corners where asked, a sharp one where not");
    double area = 0;
    for (int i = 0; i < W * H; ++i) area += out[i] / 255.0;
    const double want = 6000.0 - (1 - 3.14159265 / 4) * (100 + 900 + 900);
    CHECK(fabs(area - want) < 1.0, "radii over half the side are held to it");
    /* Greedy's points: a curve through handles */
    gr_path_clear(&p);
    const GrPathPt pts[3] = { { 0, 1, 0, 0, 0, -0.55f, GR_PT_MOVE }, { 1, 1, 0, -0.55f, 0, 0, GR_PT_CLOSE }, { 0, 0, 0, 0, 0, 0, 0 } };
    gr_shape_points(&p, 0, 0, 100, 100, pts, 2);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(p.ends.count == 1 && (p.ends.items[0] & GR_PATH_CLOSED) && y0 > 55.0f && y0 < 60.0f, "a path from points with handles: an arch");
    gr_path_free(&p);
}

static void text(void) {
    printf("Text:\n");
    GrPath p = { 0 };
    float x0, y0, x1, y1, used;
    GrTextStyle st = { L"Segoe UI", 40.0f, 1.2f, 0.0f, 600, false, false, GR_TEXT_LEFT, GR_TEXT_TOP, GR_FIT_NONE };
    CHECK(gr_text_outline(L"Hello", &st, 400, 100, &p, &used) && gr_path_bounds(&p, &x0, &y0, &x1, &y1), "a word as outlines");
    printf("    \"Hello\" at 40 px: %.1f,%.1f .. %.1f,%.1f, %zu figures\n", x0, y0, x1, y1, p.ends.count);
    CHECK(x0 >= 0.0f && x0 < 6.0f && y0 > 2.0f && y1 < 48.0f && x1 > 80.0f && x1 < 140.0f, "where and as large as it should be");
    const float left = x0, wl = x1 - x0;
    /* Centred, then right: the same width, moved */
    gr_path_clear(&p);
    st.align = GR_TEXT_CENTER;
    gr_text_outline(L"Hello", &st, 400, 100, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(fabsf((x0 + x1) * 0.5f - 200.0f) < 4.0f && fabsf((x1 - x0) - wl) < 0.5f, "centred in its box");
    gr_path_clear(&p);
    st.align = GR_TEXT_RIGHT;
    st.valign = GR_TEXT_BOTTOM;
    gr_text_outline(L"Hello", &st, 400, 100, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(x1 > 390.0f && x1 <= 400.5f && y1 > 80.0f && y1 <= 100.5f, "against the right and bottom");
    /* Letter spacing spreads it */
    gr_path_clear(&p);
    st = (GrTextStyle){ L"Segoe UI", 40.0f, 1.2f, 200.0f, 600, false, false, GR_TEXT_LEFT, GR_TEXT_TOP, GR_FIT_NONE };
    gr_text_outline(L"Hello", &st, 400, 100, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(fabsf((x1 - x0) - (wl + 4 * 8.0f)) < 1.0f && fabsf(x0 - left) < 0.5f, "letter spacing: 0.2 of the size between each letter");
    /* Wrapping and line height */
    gr_path_clear(&p);
    st.tracking = 0.0f;
    gr_text_outline(L"one two three four five six", &st, 150, 400, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    const float h12 = y1 - y0;
    CHECK(x1 <= 150.5f && h12 > 100.0f, "wrapped into lines within its width");
    gr_path_clear(&p);
    st.line = 2.0f;
    gr_text_outline(L"one two three four five six", &st, 150, 400, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(y1 - y0 > h12 * 1.4f, "taller lines further apart");
    /* Shrinking to fit */
    gr_path_clear(&p);
    st = (GrTextStyle){ L"Segoe UI", 80.0f, 1.2f, 0.0f, 600, false, false, GR_TEXT_LEFT, GR_TEXT_TOP, GR_FIT_SHRINK };
    gr_text_outline(L"Supercalifragilistic", &st, 300, 100, &p, &used);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    printf("    shrunk to %.2f px\n", used);
    CHECK(used < 40.0f && used > 20.0f && x1 <= 300.5f, "a long word shrunk until it fits its width");
    /* Capitals by the language's rules, and scripts the font hasn't got */
    gr_path_clear(&p);
    st = (GrTextStyle){ L"Segoe UI", 40.0f, 1.2f, 0.0f, 400, false, true, GR_TEXT_LEFT, GR_TEXT_TOP, GR_FIT_NONE };
    gr_text_outline(L"stra\x00DF" L"e", &st, 400, 100, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    const float wup = x1 - x0;
    gr_path_clear(&p);
    st.upper = false;
    gr_text_outline(L"STRASSE", &st, 400, 100, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(fabsf(wup - (x1 - x0)) < 0.5f, "capitals: stra\x00DF" "e becomes STRASSE");
    gr_path_clear(&p);
    CHECK(gr_text_outline(L"\x65E5\x672C\x8A9E \x0645\x0631\x062D\x0628\x0627", &st, 400, 100, &p, NULL) && p.ends.count > 10, "Japanese and Arabic through fallback fonts");
    /* Drawn: a glyph's counters are holes */
    gr_path_clear(&p);
    st = (GrTextStyle){ L"Segoe UI", 60.0f, 1.0f, 0.0f, 700, false, false, GR_TEXT_LEFT, GR_TEXT_TOP, GR_FIT_NONE };
    gr_text_outline(L"O", &st, 80, 80, &p, NULL);
    gr_path_bounds(&p, &x0, &y0, &x1, &y1);
    uint8_t img[80 * 80];
    gr_raster_fill(&p, false, 80, 80, img);
    const int cx = (int)((x0 + x1) * 0.5f), cy = (int)((y0 + y1) * 0.5f);
    CHECK(img[cy * 80 + cx] == 0 && img[cy * 80 + (int)x0 + 3] == 255, "an O drawn: its middle a hole, its stroke solid");
    int64_t t0 = gr_clock_ticks();
    for (int i = 0; i < 50; ++i) { gr_path_clear(&p); gr_text_outline(L"The quick brown fox jumps over the lazy dog", &st, 1600, 200, &p, NULL); }
    const double lay = gr_clock_ticks_ms(gr_clock_ticks() - t0) / 50;
    uint8_t* big = (uint8_t*)malloc(1600 * 200);
    t0 = gr_clock_ticks();
    for (int i = 0; i < 50; ++i) gr_raster_fill(&p, false, 1600, 200, big);
    const double fill = gr_clock_ticks_ms(gr_clock_ticks() - t0) / 50;
    printf("  a 43-letter line at 60 px: laid out %.3f ms, filled %.3f ms (1600 x 200)\n", lay, fill);
    free(big);
    gr_path_free(&p);
}

static void speed(void) {
    printf("Speed:\n");
    enum { W = 512, H = 512 };
    uint8_t* out = (uint8_t*)malloc(W * H);
    GrPath p = { 0 }, o = { 0 };
    gr_shape_star(&p, 6, 6, 500, 500, 24, 0.4f);
    int64_t t0 = gr_clock_ticks();
    for (int i = 0; i < 100; ++i) gr_raster_fill(&p, false, W, H, out);
    const double fill = gr_clock_ticks_ms(gr_clock_ticks() - t0) / 100;
    GrStrokeStyle st = { 12.0f, GR_JOIN_ROUND, GR_CAP_ROUND, 4.0f, 0, 0 };
    t0 = gr_clock_ticks();
    for (int i = 0; i < 100; ++i) { gr_path_clear(&o); gr_stroke_outline(&p, &st, &o); gr_raster_fill(&o, false, W, H, out); }
    const double stroke = gr_clock_ticks_ms(gr_clock_ticks() - t0) / 100;
    printf("  a 500 px star filled %.3f ms, stroked round %.3f ms (512 x 512)\n", fill, stroke);
    CHECK(fill < 2.0 && stroke < 6.0, "fast enough to redraw a big shape every frame (results are cached anyway)");
    gr_path_free(&p); gr_path_free(&o);
    free(out);
}

int main(void) {
    gr_clock_init();
    fills();
    strokes();
    shapes();
    text();
    speed();
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
