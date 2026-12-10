#include "base/gr_hdr.h"
#include <math.h>

float gr_srgb_to_linear(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
float gr_linear_to_srgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f; }

/* SMPTE ST 2084 */
#define PQ_M1 0.1593017578125f
#define PQ_M2 78.84375f
#define PQ_C1 0.8359375f
#define PQ_C2 18.8515625f
#define PQ_C3 18.6875f

float gr_pq_encode(float nits) {
    const float y = GR_CLAMP(nits / 10000.0f, 0.0f, 1.0f), ym = powf(y, PQ_M1);
    return powf((PQ_C1 + PQ_C2 * ym) / (1.0f + PQ_C3 * ym), PQ_M2);
}

float gr_pq_decode(float signal) {
    const float em = powf(GR_CLAMP(signal, 0.0f, 1.0f), 1.0f / PQ_M2);
    return 10000.0f * powf(fmaxf(em - PQ_C1, 0.0f) / (PQ_C2 - PQ_C3 * em), 1.0f / PQ_M1);
}

/* ITU-R BT.2100 HLG */
#define HLG_A 0.17883277f
#define HLG_B 0.28466892f
#define HLG_C 0.55991073f

float gr_hlg_oetf(float e) {
    e = GR_CLAMP(e, 0.0f, 1.0f);
    return e <= 1.0f / 12.0f ? sqrtf(3.0f * e) : HLG_A * logf(12.0f * e - HLG_B) + HLG_C;
}

float gr_hlg_inverse(float s) {
    s = GR_CLAMP(s, 0.0f, 1.0f);
    return s <= 0.5f ? s * s / 3.0f : (expf((s - HLG_C) / HLG_A) + HLG_B) / 12.0f;
}

float gr_eetf(float e, float src_peak, float dst_peak) {
    if (dst_peak >= src_peak) return e;
    const float lw = gr_pq_encode(src_peak), lmax = gr_pq_encode(dst_peak);
    if (lw <= 0.0f) return e;
    const float e1 = GR_CLAMP(e / lw, 0.0f, 1.0f), max_lum = lmax / lw, ks = 1.5f * max_lum - 0.5f;
    float e2 = e1;
    if (e1 > ks) {
        /* Hermite spline from the knee to the screen's peak, its slope matched at the knee */
        const float t = (e1 - ks) / (1.0f - ks), t2 = t * t, t3 = t2 * t;
        e2 = (2.0f * t3 - 3.0f * t2 + 1.0f) * ks + (t3 - 2.0f * t2 + t) * (1.0f - ks) + (-2.0f * t3 + 3.0f * t2) * max_lum;
    }
    return fminf(e2, max_lum) * lw;
}

void gr_tonemap_rgb(float rgb[3], float src_peak, float dst_peak) {
    const float m = fmaxf(rgb[0], fmaxf(rgb[1], rgb[2]));
    if (m <= 0.0f || dst_peak >= src_peak) return;
    const float k = gr_pq_decode(gr_eetf(gr_pq_encode(m), src_peak, dst_peak)) / m;
    for (int c = 0; c < 3; ++c) rgb[c] *= k;
}

void gr_hdr_to_sdr(const float nits[3], float src_peak, float out[3]) {
    float c[3] = { fmaxf(nits[0], 0.0f), fmaxf(nits[1], 0.0f), fmaxf(nits[2], 0.0f) };
    gr_tonemap_rgb(c, src_peak, GR_HDR_SDR_FIT_NITS);
    for (int k = 0; k < 3; ++k) out[k] = gr_linear_to_srgb(GR_CLAMP(c[k] / GR_HDR_SDR_FIT_NITS, 0.0f, 1.0f));
}

/* ITU-R BT.2087 */
void gr_bt2020_to_bt709(const float i[3], float o[3]) {
    const float r = 1.6604910f * i[0] - 0.5876411f * i[1] - 0.0728499f * i[2];
    const float g = -0.1245505f * i[0] + 1.1328999f * i[1] - 0.0083494f * i[2];
    const float b = -0.0181508f * i[0] - 0.1005789f * i[1] + 1.1187297f * i[2];
    o[0] = r; o[1] = g; o[2] = b;
}

void gr_bt709_to_bt2020(const float i[3], float o[3]) {
    const float r = 0.6274040f * i[0] + 0.3292820f * i[1] + 0.0433136f * i[2];
    const float g = 0.0690970f * i[0] + 0.9195400f * i[1] + 0.0113612f * i[2];
    const float b = 0.0163916f * i[0] + 0.0880132f * i[1] + 0.8955950f * i[2];
    o[0] = r; o[1] = g; o[2] = b;
}

uint16_t gr_half_from(float f) {
    union { float f; uint32_t u; } v = { f };
    const uint32_t s = (v.u >> 16) & 0x8000u;
    int e = (int)((v.u >> 23) & 0xFF) - 127 + 15;
    uint32_t m = v.u & 0x7FFFFFu;
    if (((v.u >> 23) & 0xFF) == 0xFF) return (uint16_t)(s | 0x7C00u | (m ? 0x200u : 0u));
    if (e <= 0) {
        if (e < -10) return (uint16_t)s;
        m = (m | 0x800000u) >> (1 - e);                     /* below the smallest normal: kept as a subnormal */
        return (uint16_t)(s | ((m + 0x1000u) >> 13));
    }
    if (e >= 31) return (uint16_t)(s | 0x7C00u);
    m += 0x1000u;
    if (m & 0x800000u) { m = 0; e++; if (e >= 31) return (uint16_t)(s | 0x7C00u); }
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}

float gr_half_to(uint16_t h) {
    const uint32_t s = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 0x3FFu;
    union { uint32_t u; float f; } v;
    if (e == 0) { const float f = (float)m * (1.0f / 16777216.0f); return s ? -f : f; }
    if (e == 31) v.u = s | 0x7F800000u | (m << 13);
    else v.u = s | ((e + 112u) << 23) | (m << 13);
    return v.f;
}
