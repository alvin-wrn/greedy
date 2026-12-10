#include "media/gr_colorscope.h"
#include "scene/gr_grade.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BINS GR_CSCOPE_BINS
#define SW   256
#define SH   256

static const uint32_t kChan[3] = { 0xF0645A, 0x5AD27A, 0x5A9AF0 };

void gr_color_px(uint32_t px, float rgb[3]) {
    const float a = (float)(px >> 24);
    const float k = a >= 255.0f || a <= 0.0f ? 1.0f / 255.0f : 1.0f / a;
    rgb[0] = (float)((px >> 16) & 255) * k;
    rgb[1] = (float)((px >> 8) & 255) * k;
    rgb[2] = (float)(px & 255) * k;
}

static int bin(float v) { return GR_CLAMP((int)(v * 255.0f + 0.5f), 0, 255); }

void gr_color_stats(const uint32_t* px, int n, GrColorStats* o) {
    memset(o, 0, sizeof *o);
    for (int i = 0; i < n; ++i) {
        float c[3];
        gr_color_px(px[i], c);
        o->luma[bin(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2])] += 1.0f;
        o->r[bin(c[0])] += 1.0f;
        o->g[bin(c[1])] += 1.0f;
        o->b[bin(c[2])] += 1.0f;
        float ch;
        const float h = gr_hue_of(c[0], c[1], c[2], &ch, NULL);
        o->hue[GR_CLAMP((int)(h * BINS), 0, BINS - 1)] += ch;
    }
}

void gr_cscope_size(GrCScope kind, int* w, int* h) {
    *w = kind == GR_CSCOPE_PARADE ? SW * 3 / 2 : SW;
    *h = SH;
}

/* A trace for how many pixels fell on it: log, so a few show and many don't burn out; clear where none did */
static uint32_t trace(uint32_t rgb, float count, float full) {
    if (count <= 0.0f) return 0;
    const float k = fminf(1.0f, 0.25f + 0.75f * logf(1.0f + count) / logf(1.0f + full));
    const uint32_t a = (uint32_t)(k * 235.0f);
    return (a << 24) | ((((rgb >> 16) & 255) * a / 255) << 16) | ((((rgb >> 8) & 255) * a / 255) << 8) | ((rgb & 255) * a / 255);
}

void gr_cscope_render(GrCScope kind, const uint32_t* px, int pw, int ph, uint32_t* out) {
    int sw, sh;
    gr_cscope_size(kind, &sw, &sh);
    const size_t need = (size_t)sw * sh;
    const int n = pw * ph;
    if (n <= 0) { memset(out, 0, need * 4); return; }
    if (kind == GR_CSCOPE_HISTOGRAM) {
        GrColorStats st;
        gr_color_stats(px, n, &st);
        float top = 1.0f;
        for (int i = 1; i < BINS - 1; ++i) top = fmaxf(top, fmaxf(st.r[i], fmaxf(st.g[i], st.b[i])));   /* the ends clip often */
        for (int x = 0; x < sw; ++x) {
            const int b = x * BINS / sw;
            const int hr = (int)(fminf(1.0f, st.r[b] / top) * (sh - 1)), hg = (int)(fminf(1.0f, st.g[b] / top) * (sh - 1)), hb = (int)(fminf(1.0f, st.b[b] / top) * (sh - 1));
            for (int y = 0; y < sh; ++y) {
                const int up = sh - 1 - y;
                const uint32_t r = up < hr ? 0x90 : 0, g = up < hg ? 0x88 : 0, bb = up < hb ? 0x98 : 0;
                out[(size_t)y * sw + x] = (r | g | bb) ? (0xA0u << 24) | (r << 16) | (g << 8) | bb : 0;
            }
        }
        return;
    }
    float* acc = (float*)calloc(need, sizeof(float));
    if (!acc) { memset(out, 0, need * 4); return; }
    const int third = sw / 3;
    for (int i = 0; i < n; ++i) {
        float c[3];
        gr_color_px(px[i], c);
        /* A picture column covers the scope columns from x0 to x1: all of them, so a narrow picture leaves no gaps */
        const int px_x = i % pw;
        if (kind == GR_CSCOPE_WAVEFORM) {
            const float y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            float* row = acc + (size_t)(sh - 1 - GR_CLAMP((int)(y * (sh - 1) + 0.5f), 0, sh - 1)) * sw;
            const int x0 = px_x * sw / pw, x1 = GR_MAX(x0 + 1, (px_x + 1) * sw / pw);
            for (int x = x0; x < x1; ++x) row[x] += 1.0f;
        } else if (kind == GR_CSCOPE_PARADE) {
            const int x0 = px_x * third / pw, x1 = GR_MAX(x0 + 1, (px_x + 1) * third / pw);
            for (int k = 0; k < 3; ++k) {
                float* row = acc + (size_t)(sh - 1 - GR_CLAMP((int)(c[k] * (sh - 1) + 0.5f), 0, sh - 1)) * sw + k * third;
                for (int x = x0; x < x1; ++x) row[x] += 1.0f;
            }
        } else {
            const float y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            const float cb = (c[2] - y) / 1.8556f, cr = (c[0] - y) / 1.5748f;
            const int x = GR_CLAMP((int)(sw * 0.5f + cb * sw * gr_cscope_vector_k), 0, sw - 1), yy = GR_CLAMP((int)(sh * 0.5f - cr * sh * gr_cscope_vector_k), 0, sh - 1);
            acc[(size_t)yy * sw + x] += 1.0f;
        }
    }
    /* Full brightness: a column of the picture all at one level (spread over the scope's columns), or for the
       vectorscope a share of all of it in one place */
    const float col = (float)ph * 0.6f * fmaxf(1.0f, (float)pw / (float)(kind == GR_CSCOPE_PARADE ? third : sw));
    for (size_t i = 0; i < need; ++i) {
        if (kind == GR_CSCOPE_WAVEFORM) out[i] = trace(0xB8F5C8, acc[i], col);
        else if (kind == GR_CSCOPE_PARADE) out[i] = trace(kChan[GR_CLAMP((int)((i % (size_t)sw) / (size_t)third), 0, 2)], acc[i], col);
        else out[i] = trace(0xC8F0D0, acc[i], (float)n / 400.0f);
    }
    free(acc);
}
