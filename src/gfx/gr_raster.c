#include "gfx/gr_raster.h"
#include "scene/gr_scene.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979f

/* ---- Paths ---- */

void gr_path_clear(GrPath* p) { gr_vec_clear(&p->xy); gr_vec_clear(&p->ends); }
void gr_path_free(GrPath* p)  { gr_vec_free(&p->xy); gr_vec_free(&p->ends); }

static size_t npts(const GrPath* p) { return p->xy.count / 2; }
static void put(GrPath* p, float x, float y) {
    if (gr_vec_reserve(&p->xy, p->xy.count + 2)) { p->xy.items[p->xy.count++] = x; p->xy.items[p->xy.count++] = y; }
}
/* The figure being drawn: its end is the last entry of ends, kept up to date as points arrive */
static void grow_figure(GrPath* p) { if (p->ends.count) p->ends.items[p->ends.count - 1] = (uint32_t)npts(p); }

void gr_path_move(GrPath* p, float x, float y) {
    put(p, x, y);
    gr_vec_push(&p->ends, (uint32_t)npts(p));
}
static bool open_figure(const GrPath* p) { return p->ends.count && !(p->ends.items[p->ends.count - 1] & GR_PATH_CLOSED); }
void gr_path_line(GrPath* p, float x, float y) {
    if (!open_figure(p)) { gr_path_move(p, x, y); return; }
    put(p, x, y);
    grow_figure(p);
}
static void last(const GrPath* p, float* x, float* y) { *x = p->xy.items[p->xy.count - 2]; *y = p->xy.items[p->xy.count - 1]; }
static float tol_of(const GrPath* p) { return p->tol > 0.0f ? p->tol : 0.03f; }

void gr_path_quad(GrPath* p, float cx, float cy, float x, float y) {
    if (!open_figure(p)) { gr_path_move(p, x, y); return; }
    float x0, y0;
    last(p, &x0, &y0);
    /* as many pieces as keep the curve within the tolerance of its chords */
    const float dd = fabsf(x0 - 2.0f * cx + x) + fabsf(y0 - 2.0f * cy + y);
    const int n = GR_CLAMP((int)ceilf(sqrtf(dd / (4.0f * tol_of(p)))), 1, 256);
    for (int i = 1; i <= n; ++i) {
        const float t = (float)i / (float)n, u = 1.0f - t;
        put(p, u * u * x0 + 2.0f * u * t * cx + t * t * x, u * u * y0 + 2.0f * u * t * cy + t * t * y);
    }
    grow_figure(p);
}

void gr_path_cubic(GrPath* p, float c1x, float c1y, float c2x, float c2y, float x, float y) {
    if (!open_figure(p)) { gr_path_move(p, x, y); return; }
    float x0, y0;
    last(p, &x0, &y0);
    const float ddx = fmaxf(fabsf(x0 - 2.0f * c1x + c2x), fabsf(c1x - 2.0f * c2x + x));
    const float ddy = fmaxf(fabsf(y0 - 2.0f * c1y + c2y), fabsf(c1y - 2.0f * c2y + y));
    const int n = GR_CLAMP((int)ceilf(sqrtf(0.75f * (ddx + ddy) / tol_of(p))), 1, 512);
    for (int i = 1; i <= n; ++i) {
        const float t = (float)i / (float)n, u = 1.0f - t;
        const float a = u * u * u, b = 3.0f * u * u * t, c = 3.0f * u * t * t, d = t * t * t;
        put(p, a * x0 + b * c1x + c * c2x + d * x, a * y0 + b * c1y + c * c2y + d * y);
    }
    grow_figure(p);
}

void gr_path_close(GrPath* p) { if (open_figure(p)) p->ends.items[p->ends.count - 1] |= GR_PATH_CLOSED; }

bool gr_path_bounds(const GrPath* p, float* x0, float* y0, float* x1, float* y1) {
    if (!p->xy.count) return false;
    float a = 1e30f, b = 1e30f, c = -1e30f, d = -1e30f;
    for (size_t i = 0; i + 1 < p->xy.count; i += 2) {
        a = fminf(a, p->xy.items[i]); c = fmaxf(c, p->xy.items[i]);
        b = fminf(b, p->xy.items[i + 1]); d = fmaxf(d, p->xy.items[i + 1]);
    }
    *x0 = a; *y0 = b; *x1 = c; *y1 = d;
    return true;
}

void gr_path_transform(GrPath* p, const float* m) {
    for (size_t i = 0; i + 1 < p->xy.count; i += 2) {
        const float x = p->xy.items[i], y = p->xy.items[i + 1];
        p->xy.items[i] = m[0] * x + m[2] * y + m[4];
        p->xy.items[i + 1] = m[1] * x + m[3] * y + m[5];
    }
}

/* ---- Fills ----
   Two ways, each where it is exact:
   - Signed area: each edge adds, to the cells it crosses, the area it covers to their right, signed by
     its direction; a running sum along the row gives each pixel's average winding. Where one boundary
     (a chain of edges going one way) passes through a pixel, the winding there takes two neighbouring
     values only, and that average is the exact coverage, by either rule.
   - Where two boundaries meet in a pixel (a self-crossing, overlapping pieces of a stroke, a figure's
     turning point), an average of windings is not coverage (half the pixel covered twice is not all of
     it covered). Those pixels are worked out again: 64 lines across each, every line's covered spans
     measured exactly where edges cross it. */

typedef struct Edge { float x0, y0, x1, y1, dxdy; float dir; int32_t chain; } Edge;
typedef struct RowEdge { uint32_t e; float xmin, xmax; } RowEdge;

/* The x range of an edge within the row y .. y + 1 */
static void row_span(const Edge* e, int y, float* xmin, float* xmax) {
    const float ya = fmaxf((float)y, e->y0), yb = fminf((float)(y + 1), e->y1);
    const float xa = e->x0 + (ya - e->y0) * e->dxdy, xb = e->x0 + (yb - e->y0) * e->dxdy;
    *xmin = fminf(xa, xb);
    *xmax = fmaxf(xa, xb);
}

/* Signed area of one edge piece lying between x = 0 and x = w (the caller splits at both) */
static void accumulate(float* acc, int stride, int h, float x0, float y0, float x1, float y1, float dir) {
    const float dxdy = (x1 - x0) / (y1 - y0);
    float x = x0;
    if (y0 < 0.0f) { x -= y0 * dxdy; y0 = 0.0f; }
    if (y1 > (float)h) y1 = (float)h;
    if (y0 >= y1) return;
    const int ys = (int)floorf(y0), ye = (int)ceilf(y1);
    for (int y = ys; y < ye; ++y) {
        float* row = acc + (size_t)y * (size_t)stride;
        const float dy = fminf((float)(y + 1), y1) - fmaxf((float)y, y0);
        const float xnext = x + dxdy * dy;
        const float d = dy * dir;
        float xa = x, xb = xnext;
        if (xa > xb) { const float t = xa; xa = xb; xb = t; }
        if (xa < 0.0f) xa = 0.0f;                       /* rounding only: the pieces are split at 0 and w */
        const float x0f = floorf(xa);
        const int x0i = (int)x0f;
        const int x1i = (int)ceilf(xb);
        if (x1i <= x0i + 1) {
            const float xmf = 0.5f * (xa + xb) - x0f;
            row[x0i] += d - d * xmf;
            row[x0i + 1] += d * xmf;
        } else {
            const float s = 1.0f / (xb - xa);
            const float xf0 = xa - x0f;
            const float a0 = 0.5f * s * (1.0f - xf0) * (1.0f - xf0);
            const float xf1 = xb - (float)x1i + 1.0f;
            const float am = 0.5f * s * xf1 * xf1;
            row[x0i] += d * a0;
            if (x1i == x0i + 2) row[x0i + 1] += d * (1.0f - a0 - am);
            else {
                const float a1 = s * (1.5f - xf0);
                row[x0i + 1] += d * (a1 - a0);
                for (int xi = x0i + 2; xi < x1i - 1; ++xi) row[xi] += d * s;
                const float a2 = a1 + (float)(x1i - x0i - 3) * s;
                row[x1i - 1] += d * (1.0f - a2 - am);
            }
            row[x1i] += d * am;
        }
        x = xnext;
    }
}

/* An edge split where it crosses x = 0 and x = w: what lies left of the canvas covers everything to its
   right just as an edge along x = 0 would, and what lies right of it covers nothing on it */
static void edge_area(float* acc, int stride, int w, int h, const Edge* e) {
    float xs[4] = { e->x0 }, ys[4] = { e->y0 };
    int n = 1;
    const float cuts[2] = { 0.0f, (float)w };
    float tc[2];
    int nc = 0;
    for (int k = 0; k < 2; ++k)
        if ((e->x0 - cuts[k]) * (e->x1 - cuts[k]) < 0.0f) tc[nc++] = (cuts[k] - e->x0) / (e->x1 - e->x0);
    if (nc == 2 && tc[0] > tc[1]) { const float t = tc[0]; tc[0] = tc[1]; tc[1] = t; }
    for (int k = 0; k < nc; ++k) { xs[n] = e->x0 + tc[k] * (e->x1 - e->x0); ys[n] = e->y0 + tc[k] * (e->y1 - e->y0); n++; }
    xs[n] = e->x1; ys[n] = e->y1; n++;
    for (int k = 0; k + 1 < n; ++k) {
        const float mx = 0.5f * (xs[k] + xs[k + 1]);
        if (ys[k + 1] <= ys[k]) continue;
        if (mx >= (float)w) continue;
        if (mx <= 0.0f) accumulate(acc, stride, h, 0.0f, ys[k], 0.0f, ys[k + 1], e->dir);
        else accumulate(acc, stride, h, GR_CLAMP(xs[k], 0.0f, (float)w), ys[k], GR_CLAMP(xs[k + 1], 0.0f, (float)w), ys[k + 1], e->dir);
    }
}

static int cmp_xmax(const void* a, const void* b) {
    const float x = ((const RowEdge*)a)->xmax, y = ((const RowEdge*)b)->xmax;
    return x < y ? -1 : x > y;
}

enum { SUB = 64 };

/* The lines across row y an edge crosses: s0 .. s1 - 1 (line s at y + (s + 0.5) / SUB). One rule for every use, so an
   edge ending where the next begins is counted once. */
static void sub_range(const Edge* e, int y, int* s0, int* s1) {
    *s0 = GR_CLAMP((int)ceilf((e->y0 - (float)y) * (float)SUB - 0.5f), 0, SUB);
    *s1 = GR_CLAMP((int)ceilf((e->y1 - (float)y) * (float)SUB - 0.5f), 0, SUB);
}

/* A pixel where boundaries meet: SUB lines across it, each one's covered length found exactly */
typedef struct Act { float x, dx; int s0, s1; float dir; } Act;
static float pixel_exact(const Edge* E, const RowEdge* re, size_t from, size_t n, const int* base, int px, int py, bool evenodd) {
    /* The edges reaching into this pixel, each line's crossing a step along from the first */
    Act a[48];
    int na = 0, extra[SUB];
    memset(extra, 0, sizeof extra);
    for (size_t i = from; i < n; ++i) {
        if (re[i].xmin >= (float)(px + 1)) continue;
        const Edge* e = &E[re[i].e];
        int s0, s1;
        sub_range(e, py, &s0, &s1);
        if (s0 >= s1) continue;
        const float x0 = e->x0 + ((float)py + ((float)s0 + 0.5f) / (float)SUB - e->y0) * e->dxdy;
        if (na < 48) a[na++] = (Act){ x0, e->dxdy / (float)SUB, s0, s1, e->dir };
        else for (int s = s0; s < s1; ++s) extra[s] += x0 + e->dxdy / (float)SUB * (float)(s - s0) <= (float)px ? (int)e->dir : 0;   /* (crowded: counted, not measured) */
    }
    float total = 0.0f;
    float xs[48], ds[48];
    for (int s = 0; s < SUB; ++s) {
        int wn = base[s] + extra[s];
        int nx = 0;
        for (int k = 0; k < na; ++k) {
            if (s < a[k].s0 || s >= a[k].s1) continue;
            const float x = a[k].x + a[k].dx * (float)(s - a[k].s0);
            if (x <= (float)px) { wn += (int)a[k].dir; continue; }
            if (x >= (float)(px + 1)) continue;
            int j = nx++;
            while (j > 0 && xs[j - 1] > x) { xs[j] = xs[j - 1]; ds[j] = ds[j - 1]; --j; }
            xs[j] = x; ds[j] = a[k].dir;
        }
        float at = (float)px, cov = 0.0f;
        for (int k = 0; k <= nx; ++k) {
            const float to = k < nx ? xs[k] : (float)(px + 1);
            if (evenodd ? (wn & 1) : wn != 0) cov += to - at;
            if (k < nx) { wn += (int)ds[k]; at = to; }
        }
        total += cov;
    }
    return total / (float)SUB;
}
bool gr_raster_fill(const GrPath* p, bool evenodd, int w, int h, uint8_t* out) {
    if (w <= 0 || h <= 0) return true;
    const int stride = w + 2;
    /* The edges, each chain (a run of a figure's edges going the same way up or down) numbered */
    GR_VEC(Edge) E = { 0 };
    int32_t chain = -1;
    size_t start = 0;
    for (size_t f = 0; f < p->ends.count; ++f) {
        const size_t end = p->ends.items[f] & ~GR_PATH_CLOSED;
        float last_dir = 0.0f;
        for (size_t i = start; i < end && end > start + 1; ++i) {
            const size_t j = i + 1 < end ? i + 1 : start;           /* every figure filled as closed */
            float x0 = p->xy.items[2 * i], y0 = p->xy.items[2 * i + 1], x1 = p->xy.items[2 * j], y1 = p->xy.items[2 * j + 1];
            if (y0 == y1) continue;
            float dir = 1.0f;
            if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1.0f; }
            if (dir != last_dir) chain++;
            last_dir = dir;
            if (y1 <= 0.0f || y0 >= (float)h) continue;
            const Edge e = { x0, y0, x1, y1, (x1 - x0) / (y1 - y0), dir, chain };
            gr_vec_push(&E, e);
        }
        start = end;
    }
    float* acc = (float*)calloc((size_t)stride * (size_t)h, sizeof(float));
    int32_t* own = (int32_t*)malloc((size_t)w * (size_t)h * sizeof(int32_t));     /* the chain through a pixel; -2: more than one */
    uint32_t* rstart = (uint32_t*)calloc((size_t)h + 1, sizeof(uint32_t));
    if (!acc || !own || !rstart || (p->xy.count && !E.items && E.count)) { free(acc); free(own); free(rstart); gr_vec_free(&E); return false; }
    memset(own, 0xFF, (size_t)w * (size_t)h * sizeof(int32_t));
    size_t busy = 0;
    for (size_t i = 0; i < E.count; ++i) {
        const Edge* e = &E.items[i];
        edge_area(acc, stride, w, h, e);
        const int ys = GR_MAX((int)floorf(e->y0), 0), ye = GR_CLAMP((int)ceilf(e->y1), 0, h);
        for (int y = ys; y < ye; ++y) {
            float xmin, xmax;
            row_span(e, y, &xmin, &xmax);
            rstart[y + 1]++;
            if (xmax < 0.0f || xmin >= (float)w) continue;
            const int c0 = GR_MAX((int)floorf(xmin), 0), c1 = GR_MIN((int)floorf(xmax), w - 1);
            int32_t* o = own + (size_t)y * (size_t)w;
            for (int c = c0; c <= c1; ++c) {
                if (o[c] == -1) o[c] = e->chain;
                else if (o[c] != e->chain && o[c] != -2) { o[c] = -2; busy++; }
            }
        }
    }
    /* The rows' edges, for the pixels to work out again */
    RowEdge* re = NULL;
    if (busy) {
        for (int y = 0; y < h; ++y) rstart[y + 1] += rstart[y];
        re = (RowEdge*)malloc((size_t)(rstart[h] ? rstart[h] : 1) * sizeof *re);
        uint32_t* fill = (uint32_t*)malloc((size_t)h * sizeof(uint32_t));
        if (!re || !fill) { free(re); free(fill); busy = 0; re = NULL; }
        else {
            memcpy(fill, rstart, (size_t)h * sizeof(uint32_t));
            for (size_t i = 0; i < E.count; ++i) {
                const Edge* e = &E.items[i];
                const int ys = GR_MAX((int)floorf(e->y0), 0), ye = GR_CLAMP((int)ceilf(e->y1), 0, h);
                for (int y = ys; y < ye; ++y) {
                    RowEdge* r = &re[fill[y]++];
                    r->e = (uint32_t)i;
                    row_span(e, y, &r->xmin, &r->xmax);
                }
            }
            free(fill);
        }
    }
    int base[SUB], diff[SUB + 1];
    for (int y = 0; y < h; ++y) {
        const float* row = acc + (size_t)y * (size_t)stride;
        const int32_t* o = own + (size_t)y * (size_t)w;
        uint8_t* q = out + (size_t)y * (size_t)w;
        float sum = 0.0f;
        for (int x = 0; x < w; ++x) {
            sum += row[x];
            float c = fabsf(sum);
            if (evenodd) { c = fmodf(c, 2.0f); if (c > 1.0f) c = 2.0f - c; }
            else if (c > 1.0f) c = 1.0f;
            q[x] = (uint8_t)(c * 255.0f + 0.5f);
        }
        if (!re) continue;
        /* This row's meeting places, left to right: edges wholly to the left fold into each line's winding */
        bool any = false;
        for (int x = 0; x < w && !any; ++x) any = o[x] == -2;
        if (!any) continue;
        RowEdge* r = re + rstart[y];
        const size_t n = rstart[y + 1] - rstart[y];
        qsort(r, n, sizeof *r, cmp_xmax);
        memset(diff, 0, sizeof diff);
        size_t gone = 0;
        for (int x = 0; x < w; ++x) {
            if (o[x] != -2) continue;
            while (gone < n && r[gone].xmax <= (float)x) {
                const Edge* e = &E.items[r[gone].e];
                int s0, s1;
                sub_range(e, y, &s0, &s1);
                diff[s0] += (int)e->dir;
                diff[s1] -= (int)e->dir;
                gone++;
            }
            for (int s = 0, run = 0; s < SUB; ++s) { run += diff[s]; base[s] = run; }
            q[x] = (uint8_t)(pixel_exact(E.items, r, gone, n, base, x, y, evenodd) * 255.0f + 0.5f);
        }
    }
    free(re);
    free(rstart);
    free(own);
    free(acc);
    gr_vec_free(&E);
    return true;
}

/* ---- Strokes ---- */

static float area2(const float* q, int n) {
    float a = 0.0f;
    for (int i = 0; i < n; ++i) { const int j = (i + 1) % n; a += q[2 * i] * q[2 * j + 1] - q[2 * j] * q[2 * i + 1]; }
    return a;
}
/* A closed piece, turned to the one direction every piece shares */
static void piece(GrPath* out, float* q, int n) {
    if (area2(q, n) < 0.0f)
        for (int i = 0; i < n / 2; ++i) { const int j = n - 1 - i; float t = q[2 * i]; q[2 * i] = q[2 * j]; q[2 * j] = t; t = q[2 * i + 1]; q[2 * i + 1] = q[2 * j + 1]; q[2 * j + 1] = t; }
    gr_path_move(out, q[0], q[1]);
    for (int i = 1; i < n; ++i) gr_path_line(out, q[2 * i], q[2 * i + 1]);
    gr_path_close(out);
}
static void disc(GrPath* out, float cx, float cy, float r, float tol) {
    const int n = GR_CLAMP((int)ceilf(PI_F / acosf(fmaxf(-1.0f, 1.0f - tol / fmaxf(r, 1e-3f)))), 8, 256);
    /* corners a little outside the circle, so the polygon's area is the circle's: the error splits both ways */
    const float ra = r * sqrtf(2.0f * PI_F / ((float)n * sinf(2.0f * PI_F / (float)n)));
    float q[512];
    for (int i = 0; i < n; ++i) { const float a = 2.0f * PI_F * (float)i / (float)n; q[2 * i] = cx + ra * cosf(a); q[2 * i + 1] = cy + ra * sinf(a); }
    piece(out, q, n);
}

/* One polyline (open or closed) stroked */
static void stroke_line(const float* pts, size_t n, bool closed, const GrStrokeStyle* s, float tol, GrPath* out) {
    const float hw = s->width * 0.5f;
    if (n < 2 || hw <= 0.0f) return;
    const size_t segs = closed ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
        const float* a = pts + 2 * i, *b = pts + 2 * ((i + 1) % n);
        float dx = b[0] - a[0], dy = b[1] - a[1];
        const float len = sqrtf(dx * dx + dy * dy);
        if (len < 1e-6f) continue;
        dx /= len; dy /= len;
        const float nx = -dy * hw, ny = dx * hw;
        float ex0 = 0.0f, ex1 = 0.0f;
        if (!closed && s->cap == GR_CAP_SQUARE) { if (i == 0) ex0 = hw; if (i == segs - 1) ex1 = hw; }
        float q[8] = { a[0] - dx * ex0 + nx, a[1] - dy * ex0 + ny, b[0] + dx * ex1 + nx, b[1] + dy * ex1 + ny,
                       b[0] + dx * ex1 - nx, b[1] + dy * ex1 - ny, a[0] - dx * ex0 - nx, a[1] - dy * ex0 - ny };
        piece(out, q, 4);
    }
    /* Joins at every corner a stroke turns (each end of an open line gets its cap instead) */
    for (size_t i = closed ? 0 : 1; i < (closed ? n : n - 1); ++i) {
        const float* v = pts + 2 * i, *pv = pts + 2 * ((i + n - 1) % n), *nv = pts + 2 * ((i + 1) % n);
        float ax = v[0] - pv[0], ay = v[1] - pv[1], bx = nv[0] - v[0], by = nv[1] - v[1];
        const float la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by);
        if (la < 1e-6f || lb < 1e-6f) continue;
        ax /= la; ay /= la; bx /= lb; by /= lb;
        const float cross = ax * by - ay * bx;
        if (fabsf(cross) < 1e-6f && ax * bx + ay * by > 0.0f) continue;      /* straight on: nothing to fill */
        if (s->join == GR_JOIN_ROUND) { disc(out, v[0], v[1], hw, tol); continue; }
        /* the outer side of the turn */
        const float sgn = cross > 0.0f ? -1.0f : 1.0f;
        const float p1x = v[0] + sgn * -ay * hw, p1y = v[1] + sgn * ax * hw;
        const float p2x = v[0] + sgn * -by * hw, p2y = v[1] + sgn * bx * hw;
        const float cosang = GR_CLAMP(-(ax * bx + ay * by), -1.0f, 1.0f);           /* the angle between the segments */
        const float half = acosf(cosang) * 0.5f;
        const float ratio = half > 1e-4f ? 1.0f / sinf(half) : 1e9f;                /* miter length in widths */
        if (s->join == GR_JOIN_MITER && ratio <= fmaxf(1.0f, s->miter)) {
            /* the tip: where the two outer edges meet */
            const float mx = (-ay - by) * sgn, my = (ax + bx) * sgn, ml = sqrtf(mx * mx + my * my);
            if (ml > 1e-6f) {
                const float d = hw * ratio;
                float q[8] = { v[0], v[1], p1x, p1y, v[0] + mx / ml * d, v[1] + my / ml * d, p2x, p2y };
                piece(out, q, 4);
                continue;
            }
        }
        float q[6] = { v[0], v[1], p1x, p1y, p2x, p2y };
        piece(out, q, 3);
    }
    if (!closed && s->cap == GR_CAP_ROUND) { disc(out, pts[0], pts[1], hw, tol); disc(out, pts[2 * (n - 1)], pts[2 * (n - 1) + 1], hw, tol); }
}

void gr_stroke_outline(const GrPath* in, const GrStrokeStyle* s, GrPath* out) {
    const float tol = tol_of(in);
    size_t start = 0;
    GR_VEC(float) dash = { 0 };
    for (size_t f = 0; f < in->ends.count; ++f) {
        const size_t end = in->ends.items[f] & ~GR_PATH_CLOSED;
        const bool closed = (in->ends.items[f] & GR_PATH_CLOSED) != 0;
        const float* pts = in->xy.items + 2 * start;
        const size_t n = end - start;
        start = end;
        if (n < 2) continue;
        if (s->dash <= 0.0f) { stroke_line(pts, n, closed, s, tol, out); continue; }
        /* Dashes: walked along the figure, each dash an open line of its own */
        const float on = fmaxf(s->dash, 0.01f), off = fmaxf(s->gap, 0.0f);
        float phase = 0.0f;                             /* how far into the current dash or gap */
        bool drawing = true;
        dash.count = 0;
        gr_vec_push(&dash, pts[0]); gr_vec_push(&dash, pts[1]);
        const size_t segs = closed ? n : n - 1;
        for (size_t i = 0; i < segs; ++i) {
            const float* a = pts + 2 * i, *b = pts + 2 * ((i + 1) % n);
            const float dx = b[0] - a[0], dy = b[1] - a[1], len = sqrtf(dx * dx + dy * dy);
            float t = 0.0f;
            while (t < len) {
                const float left = (drawing ? on : off) - phase, step = fminf(left, len - t);
                t += step;
                phase += step;
                const float x = a[0] + dx * (t / fmaxf(len, 1e-6f)), y = a[1] + dy * (t / fmaxf(len, 1e-6f));
                if (drawing) { gr_vec_push(&dash, x); gr_vec_push(&dash, y); }
                if (phase >= (drawing ? on : off) - 1e-6f) {
                    if (drawing && dash.count >= 4) stroke_line(dash.items, dash.count / 2, false, s, tol, out);
                    drawing = !drawing;
                    phase = 0.0f;
                    dash.count = 0;
                    if (drawing) { gr_vec_push(&dash, x); gr_vec_push(&dash, y); }
                    if (!off && !drawing) { drawing = true; gr_vec_push(&dash, x); gr_vec_push(&dash, y); }
                }
            }
        }
        if (drawing && dash.count >= 4) stroke_line(dash.items, dash.count / 2, false, s, tol, out);
    }
    gr_vec_free(&dash);
}

/* ---- Shapes ---- */

void gr_shape_polygon(GrPath* p, float x, float y, float w, float h, int sides) {
    sides = GR_CLAMP(sides, 3, 1000);
    for (int i = 0; i < sides; ++i) {
        const float a = -PI_F * 0.5f + 2.0f * PI_F * (float)i / (float)sides;
        const float px = x + w * 0.5f * (1.0f + cosf(a)), py = y + h * 0.5f * (1.0f + sinf(a));
        if (!i) gr_path_move(p, px, py); else gr_path_line(p, px, py);
    }
    gr_path_close(p);
}

void gr_shape_star(GrPath* p, float x, float y, float w, float h, int points, float inner) {
    points = GR_CLAMP(points, 3, 1000);
    inner = GR_CLAMP(inner, 0.01f, 1.0f);
    for (int i = 0; i < points * 2; ++i) {
        const float a = -PI_F * 0.5f + PI_F * (float)i / (float)points, r = (i & 1) ? inner : 1.0f;
        const float px = x + w * 0.5f * (1.0f + r * cosf(a)), py = y + h * 0.5f * (1.0f + r * sinf(a));
        if (!i) gr_path_move(p, px, py); else gr_path_line(p, px, py);
    }
    gr_path_close(p);
}

void gr_shape_points(GrPath* p, float x, float y, float w, float h, const GrPathPt* pts, size_t n) {
    size_t first = 0;
    for (size_t i = 0; i < n; ++i) {
        const GrPathPt* c = &pts[i];
        if (i == 0 || (c->flags & GR_PT_MOVE)) { gr_path_move(p, x + c->x * w, y + c->y * h); first = i; }
        else {
            const GrPathPt* b = &pts[i - 1];
            if (b->ox == 0.0f && b->oy == 0.0f && c->ix == 0.0f && c->iy == 0.0f) gr_path_line(p, x + c->x * w, y + c->y * h);
            else gr_path_cubic(p, x + (b->x + b->ox) * w, y + (b->y + b->oy) * h, x + (c->x + c->ix) * w, y + (c->y + c->iy) * h, x + c->x * w, y + c->y * h);
        }
        if (c->flags & GR_PT_CLOSE) {
            /* back to the figure's first point, along the handles there are */
            const GrPathPt* f = &pts[first];
            if (c->ox != 0.0f || c->oy != 0.0f || f->ix != 0.0f || f->iy != 0.0f)
                gr_path_cubic(p, x + (c->x + c->ox) * w, y + (c->y + c->oy) * h, x + (f->x + f->ix) * w, y + (f->y + f->iy) * h, x + f->x * w, y + f->y * h);
            gr_path_close(p);
        }
    }
}

void gr_shape_rect(GrPath* p, float x, float y, float w, float h, const float* radius) {
    const float lim = fminf(w, h) * 0.5f;
    const float r[4] = { radius ? GR_CLAMP(radius[0], 0.0f, lim) : 0.0f, radius ? GR_CLAMP(radius[1], 0.0f, lim) : 0.0f,
                         radius ? GR_CLAMP(radius[2], 0.0f, lim) : 0.0f, radius ? GR_CLAMP(radius[3], 0.0f, lim) : 0.0f };
    const float k = 0.5522847f;                         /* a quarter circle as one cubic */
    gr_path_move(p, x + r[0], y);
    gr_path_line(p, x + w - r[1], y);
    if (r[1] > 0.0f) gr_path_cubic(p, x + w - r[1] * (1 - k), y, x + w, y + r[1] * (1 - k), x + w, y + r[1]);
    gr_path_line(p, x + w, y + h - r[2]);
    if (r[2] > 0.0f) gr_path_cubic(p, x + w, y + h - r[2] * (1 - k), x + w - r[2] * (1 - k), y + h, x + w - r[2], y + h);
    gr_path_line(p, x + r[3], y + h);
    if (r[3] > 0.0f) gr_path_cubic(p, x + r[3] * (1 - k), y + h, x, y + h - r[3] * (1 - k), x, y + h - r[3]);
    gr_path_line(p, x, y + r[0]);
    if (r[0] > 0.0f) gr_path_cubic(p, x, y + r[0] * (1 - k), x + r[0] * (1 - k), y, x + r[0], y);
    gr_path_close(p);
}

void gr_shape_ellipse(GrPath* p, float x, float y, float w, float h) {
    const float rx = w * 0.5f, ry = h * 0.5f, cx = x + rx, cy = y + ry, k = 0.5522847f;
    gr_path_move(p, cx + rx, cy);
    gr_path_cubic(p, cx + rx, cy + ry * k, cx + rx * k, cy + ry, cx, cy + ry);
    gr_path_cubic(p, cx - rx * k, cy + ry, cx - rx, cy + ry * k, cx - rx, cy);
    gr_path_cubic(p, cx - rx, cy - ry * k, cx - rx * k, cy - ry, cx, cy - ry);
    gr_path_cubic(p, cx + rx * k, cy - ry, cx + rx, cy - ry * k, cx + rx, cy);
    gr_path_close(p);
}
