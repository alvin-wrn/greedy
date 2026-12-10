#include "scene/gr_paint.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

void gr_color_hsv(GrColor c, float* h, float* s, float* v) {
    const float r = (float)((c >> 16) & 0xFF) / 255.0f, g = (float)((c >> 8) & 0xFF) / 255.0f, b = (float)(c & 0xFF) / 255.0f;
    const float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
    *v = mx;
    *s = mx > 0.0f ? d / mx : 0.0f;
    if (d <= 0.0f) return;                              /* a grey: no hue of its own */
    float hh;
    if (mx == r) hh = (g - b) / d;
    else if (mx == g) hh = 2.0f + (b - r) / d;
    else hh = 4.0f + (r - g) / d;
    hh *= 60.0f;
    if (hh < 0.0f) hh += 360.0f;
    *h = hh;
}

GrColor gr_color_of_hsv(float h, float s, float v, uint8_t alpha) {
    h = fmodf(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    s = fminf(fmaxf(s, 0.0f), 1.0f);
    v = fminf(fmaxf(v, 0.0f), 1.0f);
    const float c = v * s, x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f)), m = v - c;
    float r, g, b;
    const int k = (int)(h / 60.0f) % 6;
    switch (k) {
        case 0: r = c; g = x; b = 0; break;
        case 1: r = x; g = c; b = 0; break;
        case 2: r = 0; g = c; b = x; break;
        case 3: r = 0; g = x; b = c; break;
        case 4: r = x; g = 0; b = c; break;
        default: r = c; g = 0; b = x; break;
    }
    const uint32_t R = (uint32_t)lroundf((r + m) * 255.0f), G = (uint32_t)lroundf((g + m) * 255.0f), B = (uint32_t)lroundf((b + m) * 255.0f);
    return ((uint32_t)alpha << 24) | (R << 16) | (G << 8) | B;
}

static int hexv(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

bool gr_color_parse(const wchar_t* text, GrColor* out) {
    if (!text) return false;
    while (*text == L' ') text++;
    if (*text == L'#') text++;
    int d[8], n = 0;
    for (; *text && *text != L' ' && n < 9; ++text, ++n) { if (n == 8) return false; d[n] = hexv(*text); if (d[n] < 0) return false; }
    while (*text == L' ') text++;
    if (*text) return false;
    uint32_t v = 0;
    if (n == 3) { for (int i = 0; i < 3; ++i) v = (v << 8) | (uint32_t)(d[i] * 17); v |= 0xFF000000u; }
    else if (n == 6 || n == 8) { for (int i = 0; i < n; ++i) v = (v << 4) | (uint32_t)d[i]; if (n == 6) v |= 0xFF000000u; }
    else return false;
    *out = v;
    return true;
}

void gr_color_text(GrColor c, wchar_t* out, int cap) {
    if ((c >> 24) == 0xFF) swprintf(out, (size_t)cap, L"#%06X", c & 0xFFFFFFu);
    else swprintf(out, (size_t)cap, L"#%08X", c);
}

/* ---- Stops ---- */

GrColor gr_paint_at(const GrPaint* p, float t) {
    const int n = GR_CLAMP(p->stops, 1, GR_STOPS);
    if (n == 1 || t <= p->stop[0].at) return p->stop[0].color;
    if (t >= p->stop[n - 1].at) return p->stop[n - 1].color;
    int k = 0;
    while (k + 1 < n && p->stop[k + 1].at <= t) k++;
    if (k + 1 >= n) return p->stop[n - 1].color;
    const GrColor a = p->stop[k].color, b = p->stop[k + 1].color;
    const float span = p->stop[k + 1].at - p->stop[k].at, u = span > 1e-6f ? (t - p->stop[k].at) / span : 0.0f;
    /* premultiplied, as the renderer's ramp */
    const float aa = (float)(a >> 24) / 255.0f, ba = (float)(b >> 24) / 255.0f, oa = aa + (ba - aa) * u;
    float o[3];
    for (int ch = 0; ch < 3; ++ch) {
        const int sh = 16 - ch * 8;
        const float x = (float)((a >> sh) & 0xFF) / 255.0f * aa, y = (float)((b >> sh) & 0xFF) / 255.0f * ba;
        o[ch] = oa > 1e-6f ? (x + (y - x) * u) / oa : 0.0f;
    }
    const uint32_t A = (uint32_t)lroundf(oa * 255.0f);
    uint32_t c = A << 24;
    for (int ch = 0; ch < 3; ++ch) c |= (uint32_t)lroundf(fminf(fmaxf(o[ch], 0.0f), 1.0f) * 255.0f) << (16 - ch * 8);
    return c;
}

int gr_paint_add_stop(GrPaint* p, float t) {
    const int n = GR_CLAMP(p->stops, 1, GR_STOPS);
    if (n >= GR_STOPS) return -1;
    t = fminf(fmaxf(t, 0.0f), 1.0f);
    const GrColor c = gr_paint_at(p, t);
    int i = n;
    while (i > 0 && p->stop[i - 1].at > t) { p->stop[i] = p->stop[i - 1]; i--; }
    p->stop[i] = (GrStop){ t, c };
    p->stops = n + 1;
    return i;
}

bool gr_paint_remove_stop(GrPaint* p, int i) {
    const int n = GR_CLAMP(p->stops, 1, GR_STOPS);
    if (n <= 2 || i < 0 || i >= n) return false;
    memmove(&p->stop[i], &p->stop[i + 1], sizeof(GrStop) * (size_t)(n - i - 1));
    p->stops = n - 1;
    return true;
}

int gr_paint_move_stop(GrPaint* p, int i, float t) {
    const int n = GR_CLAMP(p->stops, 1, GR_STOPS);
    if (i < 0 || i >= n) return i;
    const GrStop s = { fminf(fmaxf(t, 0.0f), 1.0f), p->stop[i].color };
    while (i > 0 && p->stop[i - 1].at > s.at) { p->stop[i] = p->stop[i - 1]; i--; }
    while (i + 1 < n && p->stop[i + 1].at < s.at) { p->stop[i] = p->stop[i + 1]; i++; }
    p->stop[i] = s;
    return i;
}

void gr_paint_kind(GrPaint* p, GrPaintKind kind) {
    const bool was_grad = p->kind >= GR_PAINT_LINEAR, grad = kind >= GR_PAINT_LINEAR;
    if (grad && !was_grad) {
        /* from the solid colour to a lighter one, unless stops were set before */
        const bool unset = p->stops < 2 || (p->stop[0].color == p->stop[1].color);
        if (unset) {
            float h = 0, s, v;
            gr_color_hsv(p->color, &h, &s, &v);
            p->stops = 2;
            p->stop[0] = (GrStop){ 0.0f, p->color };
            p->stop[1] = (GrStop){ 1.0f, gr_color_of_hsv(h, s * 0.5f, fminf(1.0f, v + 0.35f), (uint8_t)(p->color >> 24)) };
        }
        if (p->scale <= 0.0f) p->scale = 1.0f;
    }
    if (!grad && was_grad && kind == GR_PAINT_SOLID && p->stops > 0) p->color = p->stop[0].color;
    p->kind = kind;
}
