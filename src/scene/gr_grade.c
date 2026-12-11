#include "scene/gr_grade.h"
#include "base/gr_hdr.h"
#include <math.h>
#include <string.h>

#define TAU 6.28318530718f

/* Rec. 709 YCbCr: the hue angle is that of (Cb, Cr), counted from pure red's */
static const float kRed = 1.79613f;             /* atan2(0.5, -0.114572) */

float gr_hue_of(float r, float g, float b, float* chroma, float* luma) {
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const float cb = (b - y) / 1.8556f, cr = (r - y) / 1.5748f;
    if (luma) *luma = y;
    const float c = sqrtf(cb * cb + cr * cr);
    if (chroma) *chroma = c;
    if (c < 1e-7f) return 0.0f;
    float h = (atan2f(cr, cb) - kRed) / TAU;
    h -= floorf(h);
    return h;
}

void gr_hue_color(float hue, float chroma, float luma, float rgb[3]) {
    const float a = hue * TAU + kRed;
    const float cb = cosf(a) * chroma, cr = sinf(a) * chroma;
    rgb[0] = luma + 1.5748f * cr;
    rgb[1] = luma - 0.187324f * cb - 0.468124f * cr;
    rgb[2] = luma + 1.8556f * cb;
}

void gr_levels_default(GrLevels* l) {
    memset(l, 0, sizeof *l);
    l->on = true;
    l->in_white = l->gamma = l->out_white = l->saturation = 1.0f;
    l->wb_r = l->wb_g = l->wb_b = 1.0f;
}

void gr_grade_default(GrGrade* g) {
    memset(g, 0, sizeof *g);
    gr_levels_default(&g->lv);
}

bool gr_grade_neutral(const GrGrade* g) {
    const GrLevels* l = &g->lv;
    if (!l->on) return true;
    if (l->in_black != 0.0f || l->in_white != 1.0f || l->gamma != 1.0f || l->out_black != 0.0f || l->out_white != 1.0f || l->saturation != 1.0f) return false;
    if (l->wb_r != 1.0f || l->wb_g != 1.0f || l->wb_b != 1.0f) return false;
    for (int c = 0; c < GR_CURVES; ++c) {
        const GrCurve* k = &g->curve[c];
        const float neutral = gr_curve_periodic(c) ? 0.5f : -1.0f;
        for (int i = 0; i < k->n; ++i) if (neutral < 0.0f ? fabsf(k->y[i] - k->x[i]) > 1e-6f : fabsf(k->y[i] - neutral) > 1e-6f) return false;
    }
    return true;
}

bool gr_grade_hue_active(const GrGrade* g) {
    if (g->lv.saturation != 1.0f) return true;
    for (int c = GR_CURVE_HUE_HUE; c < GR_CURVES; ++c)
        for (int i = 0; i < g->curve[c].n; ++i) if (fabsf(g->curve[c].y[i] - 0.5f) > 1e-6f) return true;
    return false;
}

/* ---- Monotone cubic through the points ------------------------------------------------------------- */

/* Tangents for points xs, ys (n >= 2) that never overshoot (Fritsch-Carlson) */
static void tangents(const float* xs, const float* ys, int n, float* m) {
    float d[GR_CURVE_PTS + 8] = { 0 };
    for (int i = 0; i < n - 1; ++i) d[i] = (ys[i + 1] - ys[i]) / fmaxf(xs[i + 1] - xs[i], 1e-6f);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (int i = 1; i < n - 1; ++i) m[i] = d[i - 1] * d[i] <= 0.0f ? 0.0f : (d[i - 1] + d[i]) * 0.5f;
    for (int i = 0; i < n - 1; ++i) {
        if (d[i] == 0.0f) { m[i] = m[i + 1] = 0.0f; continue; }
        const float a = m[i] / d[i], b = m[i + 1] / d[i], s = a * a + b * b;
        if (s > 9.0f) { const float t = 3.0f / sqrtf(s); m[i] = t * a * d[i]; m[i + 1] = t * b * d[i]; }
    }
}

static float hermite(const float* xs, const float* ys, const float* m, int n, float x) {
    if (x <= xs[0]) return ys[0];
    if (x >= xs[n - 1]) return ys[n - 1];
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) { const int mid = (lo + hi) >> 1; if (xs[mid] <= x) lo = mid; else hi = mid; }
    const float h = fmaxf(xs[hi] - xs[lo], 1e-6f), t = (x - xs[lo]) / h, t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * ys[lo] + (t3 - 2 * t2 + t) * h * m[lo] + (-2 * t3 + 3 * t2) * ys[hi] + (t3 - t2) * h * m[hi];
}

/* A periodic curve unrolled. Where its points leave a wide gap it goes back to neutral between them, so a point
   changes the colours around it and no others; as points get near (a third of the wheel) they join up. Then
   two are borrowed from each side, so the ends join smoothly. */
#define HUE_REACH (1.0f / 6.0f)
static int unroll(const GrCurve* c, float* xs, float* ys) {
    float px[GR_CURVE_PTS + 4], py[GR_CURVE_PTS + 4];
    const int n = c->n;
    int m = 0;
    for (int i = 0; i < n; ++i) {
        px[m] = c->x[i];
        py[m++] = c->y[i];
        const int j = (i + 1) % n;
        const float gap = i + 1 < n ? c->x[j] - c->x[i] : c->x[j] + 1.0f - c->x[i];
        if (gap <= 2.0f * HUE_REACH || m + 2 > GR_CURVE_PTS + 4) continue;
        const float k = fminf(1.0f, (gap - 2.0f * HUE_REACH) / HUE_REACH);
        const float t = HUE_REACH / gap;
        const float a = c->y[i] + (c->y[j] - c->y[i]) * t, b = c->y[i] + (c->y[j] - c->y[i]) * (1.0f - t);
        px[m] = c->x[i] + HUE_REACH;       py[m++] = a + (0.5f - a) * k;
        px[m] = c->x[i] + gap - HUE_REACH; py[m++] = b + (0.5f - b) * k;
    }
    /* Past the end of the wheel: they belong at its start */
    while (m > 1 && px[m - 1] >= 1.0f) {
        const float x = px[m - 1] - 1.0f, y = py[m - 1];
        int at = m - 1;
        while (at > 0 && (px[at - 1] >= 1.0f || px[at - 1] > x)) { px[at] = px[at - 1]; py[at] = py[at - 1]; at--; }
        px[at] = x;
        py[at] = y;
    }
    const int k = m < 2 ? m : 2;
    int o = 0;
    for (int i = m - k; i < m; ++i) { xs[o] = px[i] - 1.0f; ys[o++] = py[i]; }
    for (int i = 0; i < m; ++i) { xs[o] = px[i]; ys[o++] = py[i]; }
    for (int i = 0; i < k; ++i) { xs[o] = px[i] + 1.0f; ys[o++] = py[i]; }
    return o;
}

float gr_curve_eval(const GrCurve* c, bool periodic, float x) {
    if (c->n == 0) return periodic ? 0.5f : x;
    if (c->n == 1 && !periodic) return c->y[0];
    float xs[GR_CURVE_PTS + 8], ys[GR_CURVE_PTS + 8], m[GR_CURVE_PTS + 8];
    int n = c->n;
    if (periodic) { n = unroll(c, xs, ys); x -= floorf(x); }
    else { memcpy(xs, c->x, sizeof(float) * (size_t)n); memcpy(ys, c->y, sizeof(float) * (size_t)n); }
    tangents(xs, ys, n, m);
    return hermite(xs, ys, m, n, x);
}

/* A whole table at once: tangents once, then a walk along the points instead of a search per entry */
static void sample(const GrCurve* c, bool periodic, float* out, int count) {
    if (c->n < (periodic ? 1 : 2)) { for (int i = 0; i < count; ++i) out[i] = c->n ? c->y[0] : periodic ? 0.5f : (float)i / (float)(count - 1); return; }
    float xs[GR_CURVE_PTS + 8], ys[GR_CURVE_PTS + 8], m[GR_CURVE_PTS + 8];
    int n = c->n;
    if (periodic) n = unroll(c, xs, ys);
    else { memcpy(xs, c->x, sizeof(float) * (size_t)n); memcpy(ys, c->y, sizeof(float) * (size_t)n); }
    tangents(xs, ys, n, m);
    int lo = 0;
    for (int i = 0; i < count; ++i) {
        const float x = periodic ? (float)i / (float)count : (float)i / (float)(count - 1);
        if (x <= xs[0]) { out[i] = ys[0]; continue; }
        if (x >= xs[n - 1]) { out[i] = ys[n - 1]; continue; }
        while (lo < n - 2 && xs[lo + 1] <= x) lo++;
        const float h = fmaxf(xs[lo + 1] - xs[lo], 1e-6f), t = (x - xs[lo]) / h, t2 = t * t, t3 = t2 * t;
        out[i] = (2 * t3 - 3 * t2 + 1) * ys[lo] + (t3 - 2 * t2 + t) * h * m[lo] + (-2 * t3 + 3 * t2) * ys[lo + 1] + (t3 - t2) * h * m[lo + 1];
    }
}

/* ---- Editing ------------------------------------------------------------------------------------------ */

/* A tone curve starts from its two ends; a hue curve from nothing: the only points are the ones put there */
static void seed(GrCurve* c, bool periodic) {
    if (c->n || periodic) return;
    c->n = 2;
    c->x[0] = c->y[0] = 0.0f;
    c->x[1] = c->y[1] = 1.0f;
}

int gr_curve_add(GrCurve* c, bool periodic, float x, float y) {
    seed(c, periodic);
    if (c->n >= GR_CURVE_PTS) return -1;
    x = periodic ? x - floorf(x) : GR_CLAMP(x, 0.0f, 1.0f);
    y = GR_CLAMP(y, 0.0f, 1.0f);
    int at = 0;
    while (at < c->n && c->x[at] < x) at++;
    /* Too close to a point already there: that one is moved instead */
    if (at < c->n && fabsf(c->x[at] - x) < 0.004f) { c->y[at] = y; return at; }
    if (at > 0 && fabsf(c->x[at - 1] - x) < 0.004f) { c->y[at - 1] = y; return at - 1; }
    memmove(&c->x[at + 1], &c->x[at], sizeof(float) * (size_t)(c->n - at));
    memmove(&c->y[at + 1], &c->y[at], sizeof(float) * (size_t)(c->n - at));
    c->x[at] = x;
    c->y[at] = y;
    c->n++;
    return at;
}

int gr_curve_move(GrCurve* c, bool periodic, int i, float x, float y) {
    if (i < 0 || i >= c->n) return -1;
    const float gap = 0.004f;
    float lo = i > 0 ? c->x[i - 1] + gap : periodic ? 0.0f : 0.0f;
    float hi = i < c->n - 1 ? c->x[i + 1] - gap : periodic ? 1.0f - 1e-6f : 1.0f;
    c->x[i] = lo <= hi ? GR_CLAMP(x, lo, hi) : c->x[i];
    c->y[i] = GR_CLAMP(y, 0.0f, 1.0f);
    return i;
}

void gr_curve_remove(GrCurve* c, bool periodic, int i) {
    if (i < 0 || i >= c->n) return;
    if (!periodic && c->n <= 2) { c->n = 0; return; }        /* the two ends: back to straight */
    memmove(&c->x[i], &c->x[i + 1], sizeof(float) * (size_t)(c->n - i - 1));
    memmove(&c->y[i], &c->y[i + 1], sizeof(float) * (size_t)(c->n - i - 1));
    c->n--;
}

/* ---- The tables ---------------------------------------------------------------------------------------- */

static float pq_dec01(float v) { return gr_pq_decode(v) / 10000.0f; }
static float pq_enc01(float v) { return gr_pq_encode(v * 10000.0f); }

static void luts(const GrGrade* g, float* out, bool pq);
void gr_grade_luts(const GrGrade* g, float* out) { luts(g, out, false); }
void gr_grade_luts_pq(const GrGrade* g, float* out) { luts(g, out, true); }

static void luts(const GrGrade* g, float* out, bool pq) {
    float (*dec)(float) = pq ? pq_dec01 : gr_srgb_to_linear;
    float (*enc)(float) = pq ? pq_enc01 : gr_linear_to_srgb;
    float master[GR_LUT_N], ch[GR_LUT_N];
    sample(&g->curve[GR_CURVE_MASTER], false, master, GR_LUT_N);
    const GrLevels* l = &g->lv;
    const float span = fmaxf(l->in_white - l->in_black, 1e-4f), inv_gamma = 1.0f / fmaxf(l->gamma, 0.01f);
    const float wb[3] = { l->wb_r, l->wb_g, l->wb_b };
    for (int c = 0; c < 3; ++c) {
        float* row = out + c * GR_LUT_N;
        const GrCurve* k = &g->curve[GR_CURVE_R + c];
        if (k->n >= 2) sample(k, false, ch, GR_LUT_N);
        for (int i = 0; i < GR_LUT_N; ++i) {
            /* white balance in linear light, then levels, then the master curve, then the channel's: each a
               lookup into the one before */
            float v = (float)i / (GR_LUT_N - 1);
            if (wb[c] != 1.0f) v = enc(GR_CLAMP(dec(v) * wb[c], 0.0f, 1.0f));
            v = (v - l->in_black) / span;
            v = powf(GR_CLAMP(v, 0.0f, 1.0f), inv_gamma);
            v = l->out_black + v * (l->out_white - l->out_black);
            const float fi = GR_CLAMP(v, 0.0f, 1.0f) * (GR_LUT_N - 1);
            const int i0 = (int)fi, i1 = i0 < GR_LUT_N - 1 ? i0 + 1 : i0;
            v = master[i0] + (master[i1] - master[i0]) * (fi - (float)i0);
            if (k->n >= 2) {
                const float fj = GR_CLAMP(v, 0.0f, 1.0f) * (GR_LUT_N - 1);
                const int j0 = (int)fj, j1 = j0 < GR_LUT_N - 1 ? j0 + 1 : j0;
                v = ch[j0] + (ch[j1] - ch[j0]) * (fj - (float)j0);
            }
            row[i] = GR_CLAMP(v, 0.0f, 1.0f);
        }
    }
    for (int c = 0; c < 3; ++c) sample(&g->curve[GR_CURVE_HUE_HUE + c], true, out + (3 + c) * GR_LUT_N, GR_LUT_N);
}

/* ---- White balance ------------------------------------------------------------------------------------- */

float gr_srgb_decode(float v) { return gr_srgb_to_linear(v); }
float gr_srgb_encode(float v) { return gr_linear_to_srgb(v); }

bool gr_balance_from(const float rgb[3], float gains[3]) {
    float lin[3];
    for (int c = 0; c < 3; ++c) lin[c] = gr_srgb_decode(GR_CLAMP(rgb[c], 0.0f, 1.0f));
    if (0.2126f * lin[0] + 0.7152f * lin[1] + 0.0722f * lin[2] < 0.002f) return false;     /* near black says nothing */
    return gr_balance_from_light(lin, gains);
}

bool gr_balance_from_light(const float in[3], float gains[3]) {
    const float m = fmaxf(in[0], fmaxf(in[1], in[2]));
    if (!(m > 0.0f)) return false;
    const float lin[3] = { in[0] / m, in[1] / m, in[2] / m };      /* the scale says nothing about the cast */
    const float y = 0.2126f * lin[0] + 0.7152f * lin[1] + 0.0722f * lin[2];
    const float lo = fminf(lin[0], fminf(lin[1], lin[2]));
    /* A reference must hold some of every channel: near black, or one channel all but gone, says nothing */
    if (m < 1e-5f || lo < y * 0.12f) return false;
    for (int c = 0; c < 3; ++c) gains[c] = GR_CLAMP(y / lin[c], 0.125f, 8.0f);
    return true;
}

void gr_balance_describe(const float gains[3], float* temp, float* tint) {
    /* Blue against red for temperature, green against both for tint, in stops */
    const float r = log2f(fmaxf(gains[0], 1e-6f)), g = log2f(fmaxf(gains[1], 1e-6f)), b = log2f(fmaxf(gains[2], 1e-6f));
    if (temp) *temp = (b - r) * 0.5f;
    if (tint) *tint = (r + b) * 0.5f - g;
}