#ifndef GR_BASE_H
#define GR_BASE_H

/* What every file of Greedy uses: fixed-size types, counts, clamps, rectangles and colours. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GR_COUNT(a)          (sizeof(a) / sizeof((a)[0]))
#define GR_MIN(a, b)         ((a) < (b) ? (a) : (b))
#define GR_MAX(a, b)         ((a) > (b) ? (a) : (b))
#define GR_CLAMP(v, lo, hi)  ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

/* Releases a COM object and forgets it */
#define GR_RELEASE(p) do { if (p) { (p)->lpVtbl->Release(p); (p) = NULL; } } while (0)

typedef struct GrRectF { float x, y, w, h; } GrRectF;
typedef struct GrRectI { int x0, y0, x1, y1; } GrRectI;     /* x1 and y1 are left out */

static inline bool gr_recti_empty(GrRectI r) { return r.x1 <= r.x0 || r.y1 <= r.y0; }

static inline GrRectI gr_recti_union(GrRectI a, GrRectI b) {
    if (gr_recti_empty(a)) return b;
    if (gr_recti_empty(b)) return a;
    GrRectI r = { GR_MIN(a.x0, b.x0), GR_MIN(a.y0, b.y0), GR_MAX(a.x1, b.x1), GR_MAX(a.y1, b.y1) };
    return r;
}

/* The pixels a rectangle touches */
static inline GrRectI gr_recti_of(GrRectF r) {
    GrRectI o = { (int)(r.x), (int)(r.y), (int)(r.x + r.w + 0.999f), (int)(r.y + r.h + 0.999f) };
    return o;
}

static inline bool gr_rectf_has(GrRectF r, float x, float y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/* Colours are 0xAARRGGBB, sRGB, not premultiplied */
typedef uint32_t GrColor;
#define GR_RGB(rgb)      ((GrColor)(0xFF000000u | ((uint32_t)(rgb) & 0xFFFFFFu)))
#define GR_RGBA(rgb, a)  ((GrColor)(((uint32_t)(a) << 24) | ((uint32_t)(rgb) & 0xFFFFFFu)))

static inline GrColor gr_color_mix(GrColor a, GrColor b, float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    uint32_t o = 0;
    for (int s = 0; s < 32; s += 8) {
        float ca = (float)((a >> s) & 0xFFu), cb = (float)((b >> s) & 0xFFu);
        o |= (uint32_t)(ca + (cb - ca) * t + 0.5f) << s;
    }
    return o;
}

static inline GrColor gr_color_alpha(GrColor c, float k) {
    float a = (float)(c >> 24) * GR_CLAMP(k, 0.0f, 1.0f);
    return (c & 0xFFFFFFu) | ((uint32_t)(a + 0.5f) << 24);
}

#endif
