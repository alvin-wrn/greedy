#include "gfx/gr_svg.h"
#include "base/gr_vec.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979f
#define SUBROWS 16

typedef struct Pt { float x, y; } Pt;

typedef struct Shape {
    GR_VEC(Pt)      pts;
    GR_VEC(int)     start;       /* first point of each contour */
    GR_VEC(uint8_t) closed;
} Shape;

typedef struct Map {              /* viewBox to pixels */
    float k, ox, oy;              /* plain: x * k + ox */
    bool  snap;
    float s, sx, sy, half_stroke; /* snapped strokes */
} Map;

static Pt map_pt(const Map* m, Pt p) {
    Pt o;
    if (m->snap) {
        o.x = m->s * 0.5f + (p.x - m->half_stroke) * m->sx;
        o.y = m->s * 0.5f + (p.y - m->half_stroke) * m->sy;
        o.x = roundf(o.x - m->s * 0.5f) + m->s * 0.5f;
        o.y = roundf(o.y - m->s * 0.5f) + m->s * 0.5f;
    } else {
        o.x = p.x * m->k + m->ox;
        o.y = p.y * m->k + m->oy;
    }
    return o;
}

/* ---- Parsing -------------------------------------------------------------------------------------- */

static void skip(const char** s) { while (**s && (isspace((unsigned char)**s) || **s == ',')) ++*s; }

static bool num(const char** s, float* v) {
    skip(s);
    char* e;
    *v = strtof(*s, &e);
    if (e == *s) return false;
    *s = e;
    return true;
}

static bool flag(const char** s, float* v) {         /* arc flags may be written without separators: "11" */
    skip(s);
    if (**s != '0' && **s != '1') return false;
    *v = (float)(**s - '0');
    ++*s;
    return true;
}

static void begin(Shape* sh, Pt p) {
    int n = (int)sh->pts.count;
    if (sh->start.count && sh->start.items[sh->start.count - 1] == n - 1) {   /* a lone moveto: replace it */
        sh->pts.items[n - 1] = p;
        return;
    }
    gr_vec_push(&sh->start, n);
    gr_vec_push(&sh->closed, (uint8_t)0);
    gr_vec_push(&sh->pts, p);
}

static void line_to(Shape* sh, const Map* m, Pt p) { gr_vec_push(&sh->pts, map_pt(m, p)); }

static int steps_for(const Map* m, float poly_len) {
    float px = poly_len * (m->snap ? m->sx : m->k);
    int n = (int)ceilf(px / 1.5f);
    return GR_CLAMP(n, 2, 96);
}

static float dist(Pt a, Pt b) { return sqrtf((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)); }

static void cubic(Shape* sh, const Map* m, Pt p0, Pt p1, Pt p2, Pt p3) {
    int n = steps_for(m, dist(p0, p1) + dist(p1, p2) + dist(p2, p3));
    for (int i = 1; i <= n; ++i) {
        float t = (float)i / (float)n, u = 1.0f - t;
        float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        Pt q = { a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y };
        line_to(sh, m, q);
    }
}

static void quad(Shape* sh, const Map* m, Pt p0, Pt p1, Pt p2) {
    int n = steps_for(m, dist(p0, p1) + dist(p1, p2));
    for (int i = 1; i <= n; ++i) {
        float t = (float)i / (float)n, u = 1.0f - t;
        Pt q = { u * u * p0.x + 2 * u * t * p1.x + t * t * p2.x, u * u * p0.y + 2 * u * t * p1.y + t * t * p2.y };
        line_to(sh, m, q);
    }
}

static float angle_of(float ux, float uy, float vx, float vy) {
    float a = atan2f(ux * vy - uy * vx, ux * vx + uy * vy);
    return a;
}

/* Endpoint to centre parameterisation (SVG 1.1, appendix F.6.5) */
static void arc(Shape* sh, const Map* m, Pt p1, float rx, float ry, float rot, bool large, bool sweep, Pt p2) {
    rx = fabsf(rx); ry = fabsf(ry);
    if (rx < 1e-6f || ry < 1e-6f || (p1.x == p2.x && p1.y == p2.y)) { line_to(sh, m, p2); return; }
    const float phi = rot * PI_F / 180.0f, cp = cosf(phi), sp = sinf(phi);
    const float dx = (p1.x - p2.x) * 0.5f, dy = (p1.y - p2.y) * 0.5f;
    const float x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
    float lam = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
    if (lam > 1.0f) { float r = sqrtf(lam); rx *= r; ry *= r; }
    float num_ = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
    float den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
    float co = den > 0.0f ? sqrtf(fmaxf(0.0f, num_ / den)) : 0.0f;
    if (large == sweep) co = -co;
    const float cxp = co * rx * y1 / ry, cyp = -co * ry * x1 / rx;
    const float cx = cp * cxp - sp * cyp + (p1.x + p2.x) * 0.5f;
    const float cy = sp * cxp + cp * cyp + (p1.y + p2.y) * 0.5f;
    const float t1 = angle_of(1.0f, 0.0f, (x1 - cxp) / rx, (y1 - cyp) / ry);
    float dt = angle_of((x1 - cxp) / rx, (y1 - cyp) / ry, (-x1 - cxp) / rx, (-y1 - cyp) / ry);
    if (!sweep && dt > 0.0f) dt -= 2.0f * PI_F;
    if (sweep && dt < 0.0f)  dt += 2.0f * PI_F;
    int n = steps_for(m, fabsf(dt) * fmaxf(rx, ry));
    for (int i = 1; i <= n; ++i) {
        float t = t1 + dt * (float)i / (float)n;
        Pt q = { cp * rx * cosf(t) - sp * ry * sinf(t) + cx, sp * rx * cosf(t) + cp * ry * sinf(t) + cy };
        if (i == n) q = p2;
        line_to(sh, m, q);
    }
}

static void parse(Shape* sh, const Map* m, const char* s) {
    Pt cur = { 0, 0 }, start = { 0, 0 }, ctrl = { 0, 0 };
    char cmd = 0, prev = 0;
    for (;;) {
        skip(&s);
        if (!*s) break;
        if (isalpha((unsigned char)*s)) cmd = *s++;
        else if (!cmd) break;
        const bool rel = islower((unsigned char)cmd) != 0;
        const char C = (char)toupper((unsigned char)cmd);
        const Pt base = rel ? cur : (Pt){ 0, 0 };
        float v[7];
        bool ok = true;
        switch (C) {
            case 'M':
                if (!(ok = num(&s, &v[0]) && num(&s, &v[1]))) break;
                cur = (Pt){ base.x + v[0], base.y + v[1] };
                start = cur;
                begin(sh, map_pt(m, cur));
                cmd = rel ? 'l' : 'L';                          /* further pairs are lines */
                break;
            case 'L':
                if (!(ok = num(&s, &v[0]) && num(&s, &v[1]))) break;
                cur = (Pt){ base.x + v[0], base.y + v[1] };
                line_to(sh, m, cur);
                break;
            case 'H':
                if (!(ok = num(&s, &v[0]))) break;
                cur.x = base.x + v[0];
                line_to(sh, m, cur);
                break;
            case 'V':
                if (!(ok = num(&s, &v[0]))) break;
                cur.y = (rel ? cur.y : 0.0f) + v[0];
                line_to(sh, m, cur);
                break;
            case 'C': {
                for (int i = 0; i < 6 && ok; ++i) ok = num(&s, &v[i]);
                if (!ok) break;
                Pt a = { base.x + v[0], base.y + v[1] }, b = { base.x + v[2], base.y + v[3] }, e = { base.x + v[4], base.y + v[5] };
                cubic(sh, m, cur, a, b, e);
                ctrl = b; cur = e;
                break;
            }
            case 'S': {
                for (int i = 0; i < 4 && ok; ++i) ok = num(&s, &v[i]);
                if (!ok) break;
                char pc = (char)toupper((unsigned char)prev);
                Pt a = (pc == 'C' || pc == 'S') ? (Pt){ 2 * cur.x - ctrl.x, 2 * cur.y - ctrl.y } : cur;
                Pt b = { base.x + v[0], base.y + v[1] }, e = { base.x + v[2], base.y + v[3] };
                cubic(sh, m, cur, a, b, e);
                ctrl = b; cur = e;
                break;
            }
            case 'Q': {
                for (int i = 0; i < 4 && ok; ++i) ok = num(&s, &v[i]);
                if (!ok) break;
                Pt a = { base.x + v[0], base.y + v[1] }, e = { base.x + v[2], base.y + v[3] };
                quad(sh, m, cur, a, e);
                ctrl = a; cur = e;
                break;
            }
            case 'T': {
                if (!(ok = num(&s, &v[0]) && num(&s, &v[1]))) break;
                char pc = (char)toupper((unsigned char)prev);
                Pt a = (pc == 'Q' || pc == 'T') ? (Pt){ 2 * cur.x - ctrl.x, 2 * cur.y - ctrl.y } : cur;
                Pt e = { base.x + v[0], base.y + v[1] };
                quad(sh, m, cur, a, e);
                ctrl = a; cur = e;
                break;
            }
            case 'A': {
                ok = num(&s, &v[0]) && num(&s, &v[1]) && num(&s, &v[2]) && flag(&s, &v[3]) && flag(&s, &v[4]) &&
                     num(&s, &v[5]) && num(&s, &v[6]);
                if (!ok) break;
                Pt e = { base.x + v[5], base.y + v[6] };
                arc(sh, m, cur, v[0], v[1], v[2], v[3] > 0.5f, v[4] > 0.5f, e);
                cur = e;
                break;
            }
            case 'Z':
                if (sh->closed.count) sh->closed.items[sh->closed.count - 1] = 1;
                cur = start;
                cmd = 0;
                break;
            default:
                ok = false;
                break;
        }
        if (!ok) break;
        prev = C == 'M' ? 'M' : C;
    }
}

/* ---- Rasterising ---------------------------------------------------------------------------------- */

typedef struct Edge { float x0, y0, x1, y1; } Edge;
typedef struct Cross { float x; int dir; } Cross;

static int cmp_cross(const void* a, const void* b) {
    float d = ((const Cross*)a)->x - ((const Cross*)b)->x;
    return (d > 0) - (d < 0);
}

static void add_span(float* acc, int w, float xa, float xb, float wt) {
    if (xb <= 0.0f || xa >= (float)w || xb <= xa) return;
    if (xa < 0.0f) xa = 0.0f;
    if (xb > (float)w) xb = (float)w;
    int ia = (int)xa, ib = (int)xb;
    if (ia == ib) { acc[ia] += (xb - xa) * wt; return; }
    acc[ia] += ((float)(ia + 1) - xa) * wt;
    for (int i = ia + 1; i < ib; ++i) acc[i] += wt;
    if (ib < w) acc[ib] += (xb - (float)ib) * wt;
}

static void fill(const Shape* sh, int w, int h, float* cov) {
    GR_VEC(Edge) edges = { 0 };
    for (size_t c = 0; c < sh->start.count; ++c) {
        int a = sh->start.items[c];
        int b = c + 1 < sh->start.count ? sh->start.items[c + 1] : (int)sh->pts.count;
        for (int i = a; i < b; ++i) {
            Pt p = sh->pts.items[i], q = sh->pts.items[i + 1 < b ? i + 1 : a];    /* fills close every contour */
            if (p.y != q.y) gr_vec_push(&edges, ((Edge){ p.x, p.y, q.x, q.y }));
        }
    }
    GR_VEC(Cross) xs = { 0 };
    GR_VEC(size_t) row = { 0 };
    const float wt = 1.0f / SUBROWS;
    for (int y = 0; y < h; ++y) {
        gr_vec_clear(&row);
        for (size_t e = 0; e < edges.count; ++e) {
            float lo = GR_MIN(edges.items[e].y0, edges.items[e].y1), hi = GR_MAX(edges.items[e].y0, edges.items[e].y1);
            if (hi > (float)y && lo < (float)(y + 1)) gr_vec_push(&row, e);
        }
        if (!row.count) continue;
        float* acc = cov + (size_t)y * (size_t)w;
        for (int s = 0; s < SUBROWS; ++s) {
            const float sy = (float)y + ((float)s + 0.5f) * wt;
            gr_vec_clear(&xs);
            for (size_t k = 0; k < row.count; ++k) {
                const Edge* e = &edges.items[row.items[k]];
                float lo = GR_MIN(e->y0, e->y1), hi = GR_MAX(e->y0, e->y1);
                if (sy < lo || sy >= hi) continue;
                Cross x = { e->x0 + (sy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0), e->y1 > e->y0 ? 1 : -1 };
                gr_vec_push(&xs, x);
            }
            if (xs.count < 2) continue;
            qsort(xs.items, xs.count, sizeof(Cross), cmp_cross);
            int wind = 0;
            for (size_t k = 0; k + 1 < xs.count; ++k) {
                wind += xs.items[k].dir;
                if (wind != 0) add_span(acc, w, xs.items[k].x, xs.items[k + 1].x, wt);
            }
        }
    }
    gr_vec_free(&edges);
    gr_vec_free(&xs);
    gr_vec_free(&row);
}

static float seg_cov(Pt p, Pt a, Pt b, float hw, bool round) {
    float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy);
    float ux = 1.0f, uy = 0.0f;
    if (len > 1e-6f) { ux = dx / len; uy = dy / len; }
    float px = p.x - a.x, py = p.y - a.y;
    float u = px * ux + py * uy - len * 0.5f, v = -px * uy + py * ux;
    if (round) {                                        /* round ends and joins: the distance to the segment */
        const float along = fmaxf(fabsf(u) - len * 0.5f, 0.0f);
        return GR_CLAMP(0.5f - (sqrtf(along * along + v * v) - hw), 0.0f, 1.0f);
    }
    float qx = fabsf(u) - (len * 0.5f + hw), qy = fabsf(v) - hw;     /* square caps: a box around the segment */
    float ox = fmaxf(qx, 0.0f), oy = fmaxf(qy, 0.0f);
    float sd = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f);
    return GR_CLAMP(0.5f - sd, 0.0f, 1.0f);
}

static void stroke(const Shape* sh, int w, int h, float width, bool round, float* cov) {
    const float hw = width * 0.5f;
    for (size_t c = 0; c < sh->start.count; ++c) {
        int a = sh->start.items[c];
        int b = c + 1 < sh->start.count ? sh->start.items[c + 1] : (int)sh->pts.count;
        int segs = (b - a) - 1 + (sh->closed.items[c] ? 1 : 0);
        for (int i = 0; i < segs; ++i) {
            Pt p = sh->pts.items[a + i], q = sh->pts.items[a + (i + 1) % (b - a)];
            int x0 = (int)floorf(GR_MIN(p.x, q.x) - hw - 1), x1 = (int)ceilf(GR_MAX(p.x, q.x) + hw + 1);
            int y0 = (int)floorf(GR_MIN(p.y, q.y) - hw - 1), y1 = (int)ceilf(GR_MAX(p.y, q.y) + hw + 1);
            x0 = GR_MAX(x0, 0); y0 = GR_MAX(y0, 0); x1 = GR_MIN(x1, w); y1 = GR_MIN(y1, h);
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    float k = seg_cov((Pt){ (float)x + 0.5f, (float)y + 0.5f }, p, q, hw, round);
                    float* o = &cov[(size_t)y * (size_t)w + (size_t)x];
                    if (k > *o) *o = k;
                }
        }
    }
}

bool gr_svg_raster(const GrSvg* svg, int w, int h, float stroke_px, uint8_t* out) {
    if (w <= 0 || h <= 0 || svg->view_w <= 0.0f || svg->view_h <= 0.0f) return false;
    Map m;
    memset(&m, 0, sizeof m);
    m.k = fminf((float)w / svg->view_w, (float)h / svg->view_h);
    m.ox = ((float)w - svg->view_w * m.k) * 0.5f;
    m.oy = ((float)h - svg->view_h * m.k) * 0.5f;
    float width = stroke_px > 0.0f ? stroke_px : svg->stroke * m.k;
    if (svg->stroke > 0.0f && svg->snap && svg->view_w > svg->stroke && svg->view_h > svg->stroke) {
        m.snap = true;
        width = fmaxf(1.0f, roundf(width));
        m.s = width;
        m.half_stroke = svg->stroke * 0.5f;
        m.sx = ((float)w - width) / (svg->view_w - svg->stroke);
        m.sy = ((float)h - width) / (svg->view_h - svg->stroke);
    }
    const size_t n = (size_t)w * (size_t)h;
    float* total = (float*)calloc(n, sizeof(float));
    float* layer = (float*)malloc(n * sizeof(float));
    if (!total || !layer) { free(total); free(layer); return false; }
    for (int p = 0; p < svg->count; ++p) {
        Shape sh;
        memset(&sh, 0, sizeof sh);
        parse(&sh, &m, svg->paths[p]);
        memset(layer, 0, n * sizeof(float));
        if (svg->stroke > 0.0f) stroke(&sh, w, h, width, !svg->snap, layer);
        else                    fill(&sh, w, h, layer);
        for (size_t i = 0; i < n; ++i) {                     /* layers: a over b */
            float a = GR_CLAMP(layer[i], 0.0f, 1.0f);
            total[i] = total[i] + a - total[i] * a;
        }
        gr_vec_free(&sh.pts);
        gr_vec_free(&sh.start);
        gr_vec_free(&sh.closed);
    }
    for (size_t i = 0; i < n; ++i) out[i] = (uint8_t)(GR_CLAMP(total[i], 0.0f, 1.0f) * 255.0f + 0.5f);
    free(total);
    free(layer);
    return true;
}
