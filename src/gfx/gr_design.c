#include "gfx/gr_design.h"
#include "gfx/gr_raster.h"
#include "gfx/gr_shader.h"
#include "gfx/gr_textpath.h"
#include "base/gr_jobs.h"
#include "base/gr_map.h"
#include "scene/gr_proc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAXD      12            /* groups and sets drawn apart, one inside another */
#define SLOTS     GR_DESIGN_SLOTS
#define ATLAS     4096          /* coverage masks, R8 */
#define RAMP_W    256
#define RAMP_ROWS 1024          /* gradients a picture can hold */

/* ---- Shaders ----
   One constant buffer for all: the quad drawn (pixels of the target) and the target's size, then fourteen
   values each pass reads its own way (named where they are filled). */
static const char kHlsl[] =
"Texture2D<float> masks : register(t0);\n"
"Texture2D<float4> ramps : register(t1);\n"
"Texture2D<float4> t0 : register(t2);\n"
"Texture2D<float4> t1 : register(t3);\n"
"Texture2D<float4> t2 : register(t4);\n"
"SamplerState lin : register(s0);\n"
"cbuffer K : register(b0) { float4 quad; float4 view; float4 a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13; };\n"
"struct VO { float4 pos : SV_Position; };\n"
/* Elements, many to a draw: each one's quad and values (as a0..a12 below) from a buffer */
"struct It { float4 q, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12; };\n"
"StructuredBuffer<It> items : register(t5);\n"
"struct VI { float4 pos : SV_Position; nointerpolation float4 a0 : A0; nointerpolation float4 a1 : A1; nointerpolation float4 a2 : A2;\n"
"    nointerpolation float4 a3 : A3; nointerpolation float4 a4 : A4; nointerpolation float4 a5 : A5; nointerpolation float4 a6 : A6;\n"
"    nointerpolation float4 a7 : A7; nointerpolation float4 a8 : A8; nointerpolation float4 a9 : A9; nointerpolation float4 a10 : A10;\n"
"    nointerpolation float4 a11 : A11; nointerpolation float4 a12 : A12; };\n"
/* (read once a corner, handed to every pixel as it is) */
"VI vs_item(uint v : SV_VertexID, uint n : SV_InstanceID) {\n"
"    It t = items[n]; float2 p = lerp(t.q.xy, t.q.zw, float2(v & 1, v >> 1));\n"
"    VI o; o.pos = float4(p.x / view.x * 2.0 - 1.0, 1.0 - p.y / view.y * 2.0, 0.0, 1.0);\n"
"    o.a0 = t.a0; o.a1 = t.a1; o.a2 = t.a2; o.a3 = t.a3; o.a4 = t.a4; o.a5 = t.a5; o.a6 = t.a6; o.a7 = t.a7; o.a8 = t.a8; o.a9 = t.a9; o.a10 = t.a10; o.a11 = t.a11; o.a12 = t.a12;\n"
"    return o;\n"
"}\n"
"VO vs(uint id : SV_VertexID) {\n"
"    float2 t = float2(id & 1, id >> 1); float2 p = lerp(quad.xy, quad.zw, t);\n"
"    VO o; o.pos = float4(p.x / view.x * 2.0 - 1.0, 1.0 - p.y / view.y * 2.0, 0.0, 1.0); return o;\n"
"}\n"
/* A rounded box's distance (radii tl tr br bl); sharp corners keep their joins: miter square, bevel cut */
"float sd_rect(float2 p, float2 b, float4 r, float join) {\n"
"    float rr = p.x > 0.0 ? (p.y > 0.0 ? r.z : r.y) : (p.y > 0.0 ? r.w : r.x);\n"
"    rr = min(rr, min(b.x, b.y));\n"
"    float2 q = abs(p) - b + rr;\n"
"    if (rr <= 0.0 && join < 0.5) return max(q.x, q.y);\n"
"    if (rr <= 0.0 && join > 1.5) return max(max(q.x, q.y), (q.x + q.y) * 0.70710678 + 0.29289322 * min(max(q.x, q.y), 0.0));\n"
"    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - rr;\n"
"}\n"
/* A pixel's coverage by the inside of an edge at distance d: the share of the pixel square past a straight
   line, exact at any angle (the square seen along the edge's normal spreads as a trapezoid) */
"float cover(float d) {\n"
"    float2 gd = float2(ddx(d), ddy(d)); float len = length(gd);\n"
"    if (len < 1e-7) return d < 0.0 ? 1.0 : 0.0;\n"
"    float2 n = abs(gd / len); float t = -d / len;\n"
"    float a = max(n.x, n.y), b = min(n.x, n.y), w1 = 0.5 * (a + b), w0 = 0.5 * (a - b);\n"
"    if (t <= -w1) return 0.0; if (t >= w1) return 1.0;\n"
"    if (b < 1e-4) return saturate(t / a + 0.5);\n"
"    if (t < -w0) return (t + w1) * (t + w1) / (2.0 * a * b);\n"
"    if (t > w0) return 1.0 - (w1 - t) * (w1 - t) / (2.0 * a * b);\n"
"    return b / (2.0 * a) + (t + w0) / a;\n"
"}\n"
/* A sharp box's coverage: each axis's own, multiplied (exact where it isn't turned, corners included) */
"float box_cover(float2 p, float2 b) { float2 q = abs(p) - b; return cover(q.x) * cover(q.y); }\n"
/* A paint at local point l of a box sz: k = kind, angle (radians), centre; s = scale, ramp row */
"float4 paint(float4 k, float scale, float row, float4 solid, float2 l, float2 sz) {\n"
"    if (k.x < 1.5) return solid;\n"
"    float2 p = l - k.zw * sz;\n"
"    float2 d = float2(cos(k.y), sin(k.y));\n"
"    float sc = max(scale, 1e-4), t;\n"
"    if (k.x < 2.5) { float ext = abs(sz.x * d.x) + abs(sz.y * d.y); t = dot(p, d) / max(ext * sc, 1e-4) + 0.5; }\n"
"    else if (k.x < 3.5) t = length(p) / max(0.5 * length(sz) * sc, 1e-4);\n"
"    else if (k.x < 4.5) { float2 q = float2(dot(p, d), dot(p, float2(-d.y, d.x))); t = frac(atan2(q.y, q.x) / 6.2831853 + 1.0); }\n"
"    else { float2 q = float2(dot(p, d), dot(p, float2(-d.y, d.x))); t = (abs(q.x) / max(0.5 * sz.x, 1e-4) + abs(q.y) / max(0.5 * sz.y, 1e-4)) / sc; }\n"
"    return ramps.SampleLevel(lin, float2(saturate(t) * (255.0 / 256.0) + 0.5 / 256.0, row), 0);\n"
"}\n"
/* Item: a0 a1 the screen-to-local matrix (i0 i1 i2 i3 / i4 i5) and the box; a2 radii; a3 mode (0 distance
   field, 1 masks), stroke width, align, join; a4 a5 a6 fill (kind angle cx cy / scale row opacity stroke-on /
   solid); a7 a8 a9 stroke (the same / scale row fill-mask stroke-mask / solid); a10 the masks' offsets; a11 a12 where the fill's and the stroke's masks lie on the screen (outside, the atlas holds other masks) */
"float4 item(VI t, bool pic) {\n"
"    float2 px = t.pos.xy;\n"
"    float2 l = float2(t.a0.x * px.x + t.a0.z * px.y + t.a1.x, t.a0.y * px.x + t.a0.w * px.y + t.a1.y);\n"
"    float2 sz = t.a1.zw;\n"
"    float covF = 0.0, covS = 0.0;\n"
"    bool strokeOn = t.a5.w > 0.5;\n"
"    if (t.a3.x < 0.5) {\n"
"        float2 c = l - sz * 0.5, b = sz * 0.5;\n"
"        float d = sd_rect(c, b, t.a2, t.a3.w);\n"
"        bool sharp = max(max(t.a2.x, t.a2.y), max(t.a2.z, t.a2.w)) <= 0.0;\n"
"        covF = sharp ? box_cover(c, b) : cover(d);\n"
"        if (strokeOn && t.a8.w < 0.5) {\n"
"            float w = t.a3.y, lo = t.a3.z < 0.5 ? -w : (t.a3.z < 1.5 ? -0.5 * w : 0.0), hi = lo + w;\n"
"            float outer = sharp && (hi <= 0.0 || t.a3.w < 0.5) ? box_cover(c, b + hi) : cover(d - hi);\n"
"            float inner = sharp ? box_cover(c, b + lo) : cover(d - lo);\n"
"            covS = max(outer - inner, 0.0);\n"
"        }\n"
"    }\n"
"    if (t.a8.z > 0.5) covF = all(px >= t.a11.xy) && all(px < t.a11.zw) ? masks.Load(int3(px + t.a10.xy, 0)) : 0.0;\n"
"    if (t.a8.w > 0.5) { float m = all(px >= t.a12.xy) && all(px < t.a12.zw) ? masks.Load(int3(px + t.a10.zw, 0)) : 0.0; covS = t.a3.z < 0.5 ? min(m, covF) : (t.a3.z > 1.5 ? m * (1.0 - covF) : m); }\n"
/* a picture (a source's): its part in a6 (corner, size), opaque in a5.x; keyed out by a7.x: 1 dark parts, 2 a colour (a9 rgb, a7.y how near) */
"    if (pic) {\n"
"        float4 c = t0.SampleBias(lin, t.a6.xy + l / sz * t.a6.zw, -0.6);\n"
"        if (t.a5.x > 0.5) c.a = 1.0;\n"
"        if (t.a7.x > 0.5) { float3 s = c.a > 0.0 ? c.rgb / c.a : 0.0; float k;\n"
"            if (t.a7.x < 1.5) k = smoothstep(t.a7.y, t.a7.y + 0.08, dot(s, float3(0.2126, 0.7152, 0.0722)));\n"
"            else { float2 cs = float2(s.b - dot(s, float3(0.299, 0.587, 0.114)), s.r - dot(s, float3(0.299, 0.587, 0.114)));\n"
"                float2 ck = float2(t.a9.b - dot(t.a9.rgb, float3(0.299, 0.587, 0.114)), t.a9.r - dot(t.a9.rgb, float3(0.299, 0.587, 0.114)));\n"
"                float n = max(length(ck), 1e-4), along = max(dot(cs, ck) / n, 0.0);\n"
"                k = smoothstep(t.a7.y, t.a7.y + 0.12, length(cs - ck));\n"
/* what spills of the key's colour onto what stays is taken out */
"                float2 off = ck / n * along * (1.0 - smoothstep(0.0, t.a7.y * 2.0 + 0.24, length(cs - ck)));\n"
"                float y = dot(s, float3(0.299, 0.587, 0.114)); cs -= off;\n"
"                s = saturate(float3(y + cs.y, y - cs.x * 0.194 - cs.y * 0.509, y + cs.x)); }\n"
"            c = float4(s * c.a * k, c.a * k); }\n"
"        return c * (covF * t.a5.z);\n"
"    }\n"
"    float4 F = t.a4.x > 0.5 ? paint(t.a4, t.a5.x, t.a5.y, t.a6, l, sz) * covF : 0.0;\n"
"    float4 S = strokeOn ? paint(t.a7, t.a8.x, t.a8.y, t.a9, l, sz) * covS : 0.0;\n"
"    return (S + F * (1.0 - S.a)) * t.a5.z;\n"
"}\n"
"float4 ps_item(VI t) : SV_Target { return item(t, false); }\n"
"float4 ps_picture(VI t) : SV_Target { return item(t, true); }\n"
/* W3C's blend modes, on colours as they are encoded; GrBlend's order */
"float3 hardlight(float3 b, float3 s) { return s <= 0.5 ? b * 2.0 * s : 1.0 - (1.0 - b) * (1.0 - (2.0 * s - 1.0)); }\n"
"float3 softd(float3 b) { return b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(b); }\n"
"float lum(float3 c) { return dot(c, float3(0.3, 0.59, 0.11)); }\n"
"float3 clipc(float3 c) { float l = lum(c), n = min(c.r, min(c.g, c.b)), x = max(c.r, max(c.g, c.b));\n"
"    if (n < 0.0) c = l + (c - l) * l / max(l - n, 1e-6); if (x > 1.0) c = l + (c - l) * (1.0 - l) / max(x - l, 1e-6); return c; }\n"
"float3 setlum(float3 c, float l) { return clipc(c + (l - lum(c))); }\n"
"float sat(float3 c) { return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)); }\n"
"float3 setsat(float3 c, float s) { float n = min(c.r, min(c.g, c.b)), x = max(c.r, max(c.g, c.b)); return x > n ? (c - n) * s / (x - n) : 0.0; }\n"
"float3 B(float3 b, float3 s, int m) {\n"
"    switch (m) {\n"
"        case 1: return min(1.0, b + s);\n"
"        case 2: return b * s;\n"
"        case 3: return b + s - b * s;\n"
"        case 4: return hardlight(s, b);\n"
"        case 5: return s <= 0.5 ? b - (1.0 - 2.0 * s) * b * (1.0 - b) : b + (2.0 * s - 1.0) * (softd(b) - b);\n"
"        case 6: return hardlight(b, s);\n"
"        case 7: return min(b, s);\n"
"        case 8: return max(b, s);\n"
"        case 9: return b <= 0.0 ? 0.0 : (s >= 1.0 ? 1.0 : min(1.0, b / (1.0 - s)));\n"
"        case 10: return b >= 1.0 ? 1.0 : (s <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - b) / s));\n"
"        case 11: return abs(b - s);\n"
"        case 12: return b + s - 2.0 * b * s;\n"
"        case 13: return setlum(setsat(s, sat(b)), lum(b));\n"
"        case 14: return setlum(setsat(b, sat(s)), lum(b));\n"
"        case 15: return setlum(s, lum(b));\n"
"        case 16: return setlum(b, lum(s));\n"
"        default: return s;\n"
"    }\n"
"}\n"
/* s over (or atop) d, premultiplied in and out */
"float4 blend(float4 d, float4 s, int m, bool atop) {\n"
"    float da = d.a, sa = s.a;\n"
"    float3 cb = da > 0.0 ? saturate(d.rgb / da) : 0.0, cs = sa > 0.0 ? s.rgb / sa : 0.0;\n"
"    float3 mixc = m == 0 ? cs : (1.0 - da) * cs + da * B(cb, saturate(cs), m);\n"
"    float fa = atop ? da : 1.0, fb = 1.0 - sa;\n"
"    return float4(sa * fa * mixc + da * fb * cb, sa * fa + da * fb);\n"
"}\n"
/* Compose: t0 the layer (a1.x its reduction, a1.yz its texel), t1 what is below. a0 mode, opacity, atop,
   frame clip; a2 a3 the frame's screen-to-local matrix and box, a4 its radii */
"float4 ps_compose(VO i) : SV_Target {\n"
"    float2 px = i.pos.xy;\n"
"    float4 s = t0.SampleLevel(lin, px / a1.x * a1.yz, 0) * a0.y;\n"
"    if (a0.w > 0.5) { float2 l = float2(a2.x * px.x + a2.z * px.y + a3.x, a2.y * px.x + a2.w * px.y + a3.y);\n"
"        s *= cover(sd_rect(l - a3.zw * 0.5, a3.zw * 0.5, a4, 1.0)); }\n"
"    if (a1.w < 0.5) return s;\n"
"    return blend(t1.Load(int3(px, 0)), s, (int)a0.x, a0.z > 0.5);\n"
"}\n"
/* Reduce: each pixel the average of an f x f block of t0 (a0.x f; a1.xy t0's texel), shaped (a0.y): 0 as it
   is, 1 its alpha spread (a0.z), 2 the inverse of that */
"float4 shape(float4 c, float m, float spread) {\n"
"    if (m < 0.5) return c;\n"
"    float a = saturate(c.a / max(1.0 - spread, 1e-3));\n"
"    return float4(0.0, 0.0, 0.0, m < 1.5 ? a : saturate((1.0 - c.a) / max(1.0 - spread, 1e-3)));\n"
"}\n"
"float4 ps_down(VO i) : SV_Target {\n"
"    float2 o = floor(i.pos.xy) * a0.x;\n"
"    if (a0.x < 1.5) return shape(t0.Load(int3(o, 0)), a0.y, a0.z);\n"
"    float4 sum = 0.0; int n = (int)(a0.x * 0.5);\n"
"    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x)\n"
"        sum += shape(t0.SampleLevel(lin, (o + float2(2 * x + 1, 2 * y + 1)) * a1.xy, 0), a0.y, a0.z);\n"
"    return sum / (float)(n * n);\n"
"}\n"
/* Blur along a0.xy, sigma a0.z texels, a0.w taps each side */
"float4 ps_blur(VO i) : SV_Target {\n"
"    int2 p = int2(i.pos.xy);\n"
"    int r = (int)a0.w; float k = -0.5 / max(a0.z * a0.z, 1e-6);\n"
"    float4 sum = t0.Load(int3(p, 0)); float wsum = 1.0;\n"
"    for (int j = 1; j <= r; ++j) {\n"
"        float w = exp(k * j * j); int2 o = int2(a0.xy) * j;\n"
"        sum += (t0.Load(int3(p + o, 0)) + t0.Load(int3(p - o, 0))) * w; wsum += 2.0 * w;\n"
"    }\n"
"    return sum / wsum;\n"
"}\n"
/* A style: t0 the blurred shape (reduced a1.z, texel a3.xy), at an offset (a1.xy pixels); t1 the layer (an
   inner style only where it is); t2 what is below. a0 mode, inner, atop, read below; a2 colour */
"float4 ps_effect(VO i) : SV_Target {\n"
"    float2 px = i.pos.xy;\n"
"    float a = t0.SampleLevel(lin, (px - a1.xy) / a1.z * a3.xy, 0).a;\n"
"    if (a0.y > 0.5) a *= t1.Load(int3(px, 0)).a;\n"
"    float4 s = a2 * a;\n"
"    if (a0.w < 0.5) return s;\n"
"    return blend(t2.Load(int3(px, 0)), s, (int)a0.x, a0.z > 0.5);\n"
"}\n"
/* A processing step (scene/gr_proc): t0 what came before, t1 its blurred part (a9: its reduction, its texel;
   glow, sharpen), both read at px. a0 what, canvas pixels to screen, seed; a1 a2 its values; a3 a4 its colours;
   a5 a6 the screen-to-local matrix and the layer's box; a7 a8 the way back, and t0's texel (a8.zw) */
"float2 to_local(float2 px) { return float2(a5.x * px.x + a5.z * px.y + a6.x, a5.y * px.x + a5.w * px.y + a6.y); }\n"
"float2 to_px(float2 l) { return float2(a7.x * l.x + a7.z * l.y + a8.x, a7.y * l.x + a7.w * l.y + a8.y); }\n"
"float4 at(float2 px) { return t0.SampleLevel(lin, px * a8.zw, 0); }\n"
"static const float3 LW = float3(0.2126, 0.7152, 0.0722);\n"
"float hash(float2 p, float s) { float3 q = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973) + s); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }\n"
"float4 ps_proc(VO i) : SV_Target {\n"
"    float2 px = i.pos.xy; int what = (int)a0.x; float k = a0.y; float4 c = t0.Load(int3(px, 0));\n"
"    if (what == 4) {\n"                                         /* motion blur: what lies along a line */
"        float2 d = float2(cos(a1.y), sin(a1.y)) * a1.x * k; int n = (int)clamp(ceil(length(d)), 1.0, 96.0); float4 s = 0.0;\n"
"        for (int j = 0; j < n; ++j) s += at(px + d * ((j + 0.5) / n - 0.5));\n"
"        return s / n;\n"
"    }\n"
"    if (what == 11) {\n"                                        /* pixelate: the average of its square */
"        float2 l = to_local(px), q = floor(l / a1.x) * a1.x; float4 s = 0.0;\n"
"        for (int y = 0; y < 6; ++y) for (int x = 0; x < 6; ++x) s += at(to_px(q + (float2(x, y) + 0.5) / 6.0 * a1.x));\n"
"        return s / 36.0;\n"
"    }\n"
"    if (what == 13) {\n"                                        /* RGB split */
"        float2 d = float2(cos(a1.y), sin(a1.y)) * a1.x * k; float4 r = at(px - d), b = at(px + d);\n"
"        return float4(r.r, c.g, b.b, max(c.a, max(r.a, b.a)));\n"
"    }\n"
"    if (what == 14) { float2 l = to_local(px); if (a1.x > 0.5) l.x = a6.z - l.x; if (a1.y > 0.5) l.y = a6.w - l.y; return at(to_px(l)); }\n"
"    if (what == 5) { float4 b = t1.SampleLevel(lin, px / a9.x * a9.yz, 0); c.rgb = max(c.rgb + (c.rgb - b.rgb) * a1.x, 0.0); return c; }\n"
"    if (what == 6) {\n"                                         /* glow: light added, over nothing too */
"        float3 g = t1.SampleLevel(lin, px / a9.x * a9.yz, 0).rgb * a3.rgb * a1.z;\n"
"        return float4(c.rgb + g, max(c.a, saturate(max(g.r, max(g.g, g.b)))));\n"
"    }\n"
"    if (c.a <= 0.0) return 0.0;\n"
"    float3 v = c.rgb / c.a; float a = c.a;\n"
"    if (what == 100) return float4(v * smoothstep(a1.x - 0.1, a1.x + 0.1, dot(v, LW)) * a, a);\n"   /* a glow's bright parts */
"    if (what == 1) {\n"                                         /* colour: the light's, then the picture's */
"        float3 li = pow(max(v, 0.0), 2.2) * exp2(a1.x) * float3(1.0 + 0.35 * a1.w + 0.1 * a2.x, 1.0 - 0.2 * a2.x, 1.0 - 0.35 * a1.w + 0.1 * a2.x);\n"
"        v = pow(max(li, 0.0), 1.0 / 2.2);\n"
"        v = (v - 0.5) * (a1.y >= 0.0 ? 1.0 + a1.y * 2.0 : 1.0 + a1.y) + 0.5;\n"
"        float y = dot(v, LW), ch = cos(a2.y), sh = sin(a2.y); float2 cc = float2((v.b - y) / 1.8556, (v.r - y) / 1.5748) * a1.z;\n"
"        cc = float2(cc.x * ch - cc.y * sh, cc.x * sh + cc.y * ch);\n"
"        v = max(float3(y + 1.5748 * cc.y, y - 0.187324 * cc.x - 0.468124 * cc.y, y + 1.8556 * cc.x), 0.0);\n"
"    }\n"
"    else if (what == 2) v = lerp(a1.w, a2.x, pow(max((v - a1.x) / max(a1.y - a1.x, 1e-3), 0.0), 1.0 / max(a1.z, 0.01)));\n"
"    else if (what == 7) {\n"                                    /* chroma key, and what spills of it taken out */
"        const float3 Y = float3(0.299, 0.587, 0.114); float y = dot(v, Y), yk = dot(a3.rgb, Y);\n"
"        float2 cs = float2(v.b - y, v.r - y), ck = float2(a3.b - yk, a3.r - yk); float d = length(cs - ck), n = max(length(ck), 1e-4);\n"
"        cs -= ck / n * max(dot(cs, ck) / n, 0.0) * (1.0 - smoothstep(0.0, a1.x * 2.0 + a1.y * 2.0, d)) * a1.z;\n"
"        v = max(float3(y + cs.y, y - cs.x * 0.194 - cs.y * 0.509, y + cs.x), 0.0); a *= smoothstep(a1.x, a1.x + a1.y, d);\n"
"    }\n"
"    else if (what == 8) { float s = smoothstep(a1.x, a1.x + a1.y, dot(v, LW)); a *= a1.z > 0.5 ? 1.0 - s : s; }\n"
"    else if (what == 9) { float2 u = to_local(px) / a6.zw - 0.5; v = lerp(v, a3.rgb, smoothstep(a1.y, a1.y + a1.z, length(u) / 0.70710678) * a1.x); }\n"
"    else if (what == 10) v = lerp(v, lerp(a3.rgb, a4.rgb, saturate(dot(v, LW))), a1.x);\n"
"    else if (what == 12) v = max(v + (hash(floor(px / max(a1.y * k, 1.0)), a0.z) - 0.5) * a1.x, 0.0);\n"
"    else if (what == 15) v = lerp(v, max(1.0 - v, 0.0), a1.x);\n"
"    return float4(v * a, a);\n"
"}\n"
"float4 ps_final(VO i) : SV_Target { float4 c = t0.Load(int3(i.pos.xy, 0)); c.a = saturate(c.a); c.rgb = clamp(c.rgb, 0.0, c.a); return c; }\n";

enum { PS_ITEM, PS_COMPOSE, PS_DOWN, PS_BLUR, PS_EFFECT, PS_FINAL, PS_PICTURE, PS_PROC, NPS };
static const char* const kEntries[NPS] = { "ps_item", "ps_compose", "ps_down", "ps_blur", "ps_effect", "ps_final", "ps_picture", "ps_proc" };

static GrBytecode    s_vs, s_vsi, s_ps[NPS];
static volatile LONG s_state;          /* 0 not started, 1 compiling, 2 ready, 3 failed */

static void compile_all(void* arg) {
    (void)arg;
    bool ok = gr_shader_compile(kHlsl, "vs", "vs_5_0", &s_vs) && gr_shader_compile(kHlsl, "vs_item", "vs_5_0", &s_vsi);
    for (int i = 0; ok && i < NPS; ++i) ok = gr_shader_compile(kHlsl, kEntries[i], "ps_5_0", &s_ps[i]);
    MemoryBarrier();
    InterlockedExchange(&s_state, ok ? 2 : 3);
}

void gr_design_warm(void) {
    if (InterlockedCompareExchange(&s_state, 1, 0) != 0) return;
    if (!gr_jobs_run(compile_all, NULL)) compile_all(NULL);
}

/* ---- State ---- */

typedef struct Tex { ID3D11Texture2D* t; ID3D11RenderTargetView* rtv; ID3D11ShaderResourceView* srv; int w, h; } Tex;
typedef struct Box { int x0, y0, x1, y1; } Box;
static void tex_free(Tex* t) { GR_RELEASE(t->srv); GR_RELEASE(t->rtv); GR_RELEASE(t->t); t->w = t->h = 0; }
typedef struct Shelf { int y, h, x; } Shelf;

typedef struct Need Need;
struct GrDesign {
    GR_VEC(Need) needs;                 /* masks to make before a picture is drawn */
    GrMap queued;
    ID3D11Device* dev;
    ID3D11DeviceContext* cx;
    ID3D11VertexShader* vs, *vsi;
    /* elements waiting to be drawn together: the same target and blending */
    ID3D11Buffer* ibuf;
    ID3D11ShaderResourceView* ibuf_srv;
    size_t ibuf_cap;
    GR_VEC(float) batch;                /* 56 floats an element: its quad and a0..a12 */
    Tex* batch_to;
    ID3D11BlendState* batch_bs;
    ID3D11ShaderResourceView* batch_pic;
    const GrDrawItem* items;            /* the run being drawn, and its items' pictures */
    const GrDesignPic* pics;
    ID3D11VertexShader* cur_vs;
    ID3D11PixelShader* ps[NPS];
    ID3D11SamplerState* lin;
    ID3D11Buffer* cb;
    ID3D11BlendState* over, *atop, *add;
    ID3D11RasterizerState* rs;
    Tex layer[MAXD + 1];               /* [0] the picture being made; the rest groups and sets drawn apart */
    Tex P1, P2;                         /* a layer being processed, one step in each in turn */
    Tex S, D, F, T1, T2;                /* an item drawn apart; a copy of what is below; a layer with its inner styles; blurs */
    Tex out[SLOTS];
    uint32_t out_used[SLOTS];           /* the frame each slot was last taken in */
    uint32_t frame;
    int next_slot;
    ID3D11Texture2D* staging;
    int vw, vh;                         /* the picture being drawn */
    int cw, ch;                         /* the working textures' size: grown in steps, never shrunk, so a view being
                                           resized doesn't make them again every frame */
    int out_w[SLOTS], out_h[SLOTS];     /* each slot's last picture, in the top left of its texture */
    /* coverage masks */
    ID3D11Texture2D* atlas;
    ID3D11ShaderResourceView* atlas_srv;
    GrMap masks;                       /* key -> x | y << 16 | w << 32 | h << 48 */
    GR_VEC(Shelf) shelves;
    int atlas_bottom;
    size_t rasterised;
    GrPath path, outline, tmp;
    uint8_t* scratch;
    size_t scratch_cap;
    /* gradients */
    ID3D11Texture2D* ramp;
    ID3D11ShaderResourceView* ramp_srv;
    GrMap ramp_rows;                   /* paint key -> row, this picture */
    int rows;
    /* the picture being made */
    GrDesignView v;
    Box dirty[MAXD + 1];
    /* what is set on the card now (pass sets only what changes) */
    bool bound;
    ID3D11RenderTargetView* cur_rtv;
    ID3D11ShaderResourceView* cur_srv[3];
    ID3D11BlendState* cur_bs;
    D3D11_RECT cur_sc;
    int cur_ps, cur_w, cur_h;
    const GrDrawItem* mark[MAXD + 1];
};

bool gr_design_wait(int ms) {
    gr_design_warm();
    for (int t = 0; s_state == 1 && t < ms; ++t) Sleep(1);
    return s_state == 2;
}

int gr_design_slot(GrDesign* g, uint32_t frame) {
    if (!g) return -1;
    if (frame != g->frame) {
        g->frame = frame;
        g->next_slot = 0;
        for (int i = 0; i < SLOTS; ++i) if (g->out[i].t && frame - g->out_used[i] > 600u) tex_free(&g->out[i]);
    }
    if (g->next_slot >= SLOTS) return -1;
    g->out_used[g->next_slot] = frame;
    return g->next_slot++;
}

GrDesign* gr_design_create(void) {
    gr_design_warm();
    if (s_state != 2) return NULL;
    MemoryBarrier();
    return (GrDesign*)calloc(1, sizeof(GrDesign));
}


static void free_sized(GrDesign* g) {
    for (int i = 0; i <= MAXD; ++i) tex_free(&g->layer[i]);
    tex_free(&g->S); tex_free(&g->D); tex_free(&g->F); tex_free(&g->T1); tex_free(&g->T2); tex_free(&g->P1); tex_free(&g->P2);
    g->vw = g->vh = 0;
    g->cw = g->ch = 0;
}

void gr_design_lost(GrDesign* g) {
    if (!g) return;
    free_sized(g);
    for (int i = 0; i < SLOTS; ++i) tex_free(&g->out[i]);
    GR_RELEASE(g->staging);
    GR_RELEASE(g->atlas_srv); GR_RELEASE(g->atlas);
    GR_RELEASE(g->ramp_srv); GR_RELEASE(g->ramp);
    gr_map_clear(&g->masks);
    g->shelves.count = 0;
    g->atlas_bottom = 0;
    GR_RELEASE(g->rs); GR_RELEASE(g->over); GR_RELEASE(g->atop); GR_RELEASE(g->add);
    GR_RELEASE(g->cb); GR_RELEASE(g->lin);
    for (int i = 0; i < NPS; ++i) GR_RELEASE(g->ps[i]);
    GR_RELEASE(g->vs); GR_RELEASE(g->vsi);
    GR_RELEASE(g->ibuf_srv); GR_RELEASE(g->ibuf);
    g->ibuf_cap = 0;
    g->batch.count = 0;
    g->dev = NULL;
    g->cx = NULL;
}

void gr_design_destroy(GrDesign* g) {
    if (!g) return;
    gr_design_lost(g);
    gr_map_free(&g->masks);
    gr_map_free(&g->ramp_rows);
    gr_vec_free(&g->shelves);
    gr_vec_free(&g->batch);
    gr_vec_free(&g->needs);
    gr_map_free(&g->queued);
    gr_path_free(&g->path); gr_path_free(&g->outline); gr_path_free(&g->tmp);
    free(g->scratch);
    free(g);
}

static bool make_tex(ID3D11Device* dv, Tex* t, int w, int h, DXGI_FORMAT fmt, bool rt) {
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (rt ? D3D11_BIND_RENDER_TARGET : 0);
    if (FAILED(dv->lpVtbl->CreateTexture2D(dv, &td, NULL, &t->t)) ||
        (rt && FAILED(dv->lpVtbl->CreateRenderTargetView(dv, (ID3D11Resource*)t->t, NULL, &t->rtv))) ||
        FAILED(dv->lpVtbl->CreateShaderResourceView(dv, (ID3D11Resource*)t->t, NULL, &t->srv))) { tex_free(t); return false; }
    t->w = w; t->h = h;
    return true;
}

/* A working texture of the picture's size, made when first needed */
static Tex* work(GrDesign* g, Tex* t) {
    if (t->t) return t;
    return make_tex(g->dev, t, g->cw, g->ch, DXGI_FORMAT_R16G16B16A16_FLOAT, true) ? t : NULL;
}

static bool bind(GrDesign* g, GrDevice* d) {
    if (g->dev == d->dev && g->vs) { g->cx = d->ctx; return true; }
    gr_design_lost(g);
    ID3D11Device* dv = d->dev;
    bool ok = SUCCEEDED(dv->lpVtbl->CreateVertexShader(dv, s_vs.data, s_vs.size, NULL, &g->vs)) &&
              SUCCEEDED(dv->lpVtbl->CreateVertexShader(dv, s_vsi.data, s_vsi.size, NULL, &g->vsi));
    for (int i = 0; ok && i < NPS; ++i) ok = SUCCEEDED(dv->lpVtbl->CreatePixelShader(dv, s_ps[i].data, s_ps[i].size, NULL, &g->ps[i]));
    D3D11_SAMPLER_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC bd = { 256, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
    D3D11_BLEND_DESC bl;
    memset(&bl, 0, sizeof bl);
    D3D11_RENDER_TARGET_BLEND_DESC* rt = &bl.RenderTarget[0];
    rt->BlendEnable = TRUE; rt->RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    rt->BlendOp = rt->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt->SrcBlend = D3D11_BLEND_ONE; rt->DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt->SrcBlendAlpha = D3D11_BLEND_ONE; rt->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    ok = ok && SUCCEEDED(dv->lpVtbl->CreateBlendState(dv, &bl, &g->over));
    rt->SrcBlend = D3D11_BLEND_DEST_ALPHA; rt->SrcBlendAlpha = D3D11_BLEND_ZERO; rt->DestBlendAlpha = D3D11_BLEND_ONE;
    ok = ok && SUCCEEDED(dv->lpVtbl->CreateBlendState(dv, &bl, &g->atop));
    rt->SrcBlend = D3D11_BLEND_ONE; rt->DestBlend = D3D11_BLEND_ONE; rt->SrcBlendAlpha = D3D11_BLEND_ONE; rt->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    ok = ok && SUCCEEDED(dv->lpVtbl->CreateBlendState(dv, &bl, &g->add));
    D3D11_RASTERIZER_DESC rd;
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.ScissorEnable = TRUE; rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(dv->lpVtbl->CreateRasterizerState(dv, &rd, &g->rs)) &&
         SUCCEEDED(dv->lpVtbl->CreateSamplerState(dv, &sd, &g->lin)) && SUCCEEDED(dv->lpVtbl->CreateBuffer(dv, &bd, NULL, &g->cb));
    Tex a = { 0 }, r = { 0 };
    ok = ok && make_tex(dv, &a, ATLAS, ATLAS, DXGI_FORMAT_R8_UNORM, false) && make_tex(dv, &r, RAMP_W, RAMP_ROWS, DXGI_FORMAT_R16G16B16A16_FLOAT, false);
    g->atlas = a.t; g->atlas_srv = a.srv; g->ramp = r.t; g->ramp_srv = r.srv;
    if (!ok) { gr_design_lost(g); return false; }
    g->dev = dv;
    g->cx = d->ctx;
    return true;
}

/* ---- Passes ---- */

static Box box_and(Box a, Box b) { return (Box){ GR_MAX(a.x0, b.x0), GR_MAX(a.y0, b.y0), GR_MIN(a.x1, b.x1), GR_MIN(a.y1, b.y1) }; }
static Box box_or(Box a, Box b) {
    if (a.x1 <= a.x0 || a.y1 <= a.y0) return b;
    if (b.x1 <= b.x0 || b.y1 <= b.y0) return a;
    return (Box){ GR_MIN(a.x0, b.x0), GR_MIN(a.y0, b.y0), GR_MAX(a.x1, b.x1), GR_MAX(a.y1, b.y1) };
}
static bool box_empty(Box b) { return b.x1 <= b.x0 || b.y1 <= b.y0; }
static Box box_grow(Box b, int m) { return (Box){ b.x0 - m, b.y0 - m, b.x1 + m, b.y1 + m }; }

/* One quad over `area` of `to` (whose size is w x h), through a pixel shader, reading srv (t2..t4) */
/* The card's state for a draw: only what changed is set again; a new target first lets go of every texture
   read (one of them may be it) */
static void setup(GrDesign* g, ID3D11RenderTargetView* to, int w, int h, Box scissor, ID3D11BlendState* bs, int ps, ID3D11VertexShader* vs,
                  ID3D11ShaderResourceView* const* in3) {
    ID3D11DeviceContext* cx = g->cx;
    if (!g->bound || g->cur_rtv != to) {
        ID3D11ShaderResourceView* none[3] = { NULL, NULL, NULL };
        cx->lpVtbl->PSSetShaderResources(cx, 2, 3, none);
        memset(g->cur_srv, 0, sizeof g->cur_srv);
        cx->lpVtbl->OMSetRenderTargets(cx, 1, &to, NULL);
        g->cur_rtv = to;
    }
    if (!g->bound || g->cur_w != w || g->cur_h != h) {
        const D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
        cx->lpVtbl->RSSetViewports(cx, 1, &vp);
        g->cur_w = w; g->cur_h = h;
    }
    scissor = box_and(scissor, (Box){ 0, 0, w, h });
    const D3D11_RECT sr = { scissor.x0, scissor.y0, GR_MAX(scissor.x0, scissor.x1), GR_MAX(scissor.y0, scissor.y1) };
    if (!g->bound || memcmp(&sr, &g->cur_sc, sizeof sr)) { cx->lpVtbl->RSSetScissorRects(cx, 1, &sr); g->cur_sc = sr; }
    if (!g->bound || g->cur_bs != bs) { cx->lpVtbl->OMSetBlendState(cx, bs, NULL, 0xFFFFFFFFu); g->cur_bs = bs; }
    if (!g->bound) {
        ID3D11ShaderResourceView* fixed[2] = { g->atlas_srv, g->ramp_srv };
        cx->lpVtbl->PSSetShaderResources(cx, 0, 2, fixed);
    }
    if (memcmp(in3, g->cur_srv, sizeof g->cur_srv)) { cx->lpVtbl->PSSetShaderResources(cx, 2, 3, in3); memcpy(g->cur_srv, in3, sizeof g->cur_srv); }
    if (!g->bound || g->cur_ps != ps) { cx->lpVtbl->PSSetShader(cx, g->ps[ps], NULL, 0); g->cur_ps = ps; }
    if (!g->bound || g->cur_vs != vs) { cx->lpVtbl->VSSetShader(cx, vs, NULL, 0); g->cur_vs = vs; }
    g->bound = true;
}

/* The elements waiting, drawn: one instanced draw */
static void flush(GrDesign* g) {
    const size_t n = g->batch.count / 56;
    if (!n) return;
    g->batch.count = 0;
    ID3D11DeviceContext* cx = g->cx;
    if (n > g->ibuf_cap) {
        GR_RELEASE(g->ibuf_srv); GR_RELEASE(g->ibuf);
        size_t cap = 256;
        while (cap < n) cap *= 2;
        D3D11_BUFFER_DESC bd = { (UINT)(cap * 224), D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE,
                                 D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 224 };
        if (FAILED(g->dev->lpVtbl->CreateBuffer(g->dev, &bd, NULL, &g->ibuf)) ||
            FAILED(g->dev->lpVtbl->CreateShaderResourceView(g->dev, (ID3D11Resource*)g->ibuf, NULL, &g->ibuf_srv))) {
            GR_RELEASE(g->ibuf_srv); GR_RELEASE(g->ibuf); g->ibuf_cap = 0;
            return;
        }
        g->ibuf_cap = cap;
        cx->lpVtbl->VSSetShaderResources(cx, 5, 1, &g->ibuf_srv);
        cx->lpVtbl->PSSetShaderResources(cx, 5, 1, &g->ibuf_srv);
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(cx->lpVtbl->Map(cx, (ID3D11Resource*)g->ibuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, g->batch.items, n * 224);
    cx->lpVtbl->Unmap(cx, (ID3D11Resource*)g->ibuf, 0);
    Tex* to = g->batch_to;
    ID3D11ShaderResourceView* in[3] = { g->batch_pic, NULL, NULL };
    setup(g, to->rtv, to->w, to->h, (Box){ 0, 0, to->w, to->h }, g->batch_bs, g->batch_pic ? PS_PICTURE : PS_ITEM, g->vsi, in);
    /* the constant buffer holds the target's size for the vertex shader */
    D3D11_MAPPED_SUBRESOURCE c;
    if (SUCCEEDED(cx->lpVtbl->Map(cx, (ID3D11Resource*)g->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &c))) {
        float* cb = (float*)c.pData;
        memset(cb, 0, 256);
        cb[4] = (float)to->w; cb[5] = (float)to->h;
        cx->lpVtbl->Unmap(cx, (ID3D11Resource*)g->cb, 0);
    }
    cx->lpVtbl->DrawInstanced(cx, 4, (UINT)n, 0, 0);
}

/* An element to draw into `to`: its quad and values, drawn with the others like it */
static void batch_add(GrDesign* g, Tex* to, ID3D11BlendState* bs, ID3D11ShaderResourceView* pic, Box q, const float* k52) {
    if (g->batch.count && (g->batch_to != to || g->batch_bs != bs || g->batch_pic != pic)) flush(g);
    if (!gr_vec_reserve(&g->batch, g->batch.count + 56)) return;
    float* p = g->batch.items + g->batch.count;
    p[0] = (float)q.x0; p[1] = (float)q.y0; p[2] = (float)q.x1; p[3] = (float)q.y1;
    memcpy(p + 4, k52, 52 * sizeof(float));
    g->batch.count += 56;
    g->batch_to = to;
    g->batch_bs = bs;
    g->batch_pic = pic;
}

/* One quad over `area` of `to` (whose size is w x h), through a pixel shader, reading srv (t2..t4) */
static void pass(GrDesign* g, int ps, ID3D11RenderTargetView* to, int w, int h, Box area, ID3D11ShaderResourceView* const* srv, int nsrv,
                 ID3D11BlendState* bs, const float* k14, Box scissor) {
    flush(g);
    ID3D11DeviceContext* cx = g->cx;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(cx->lpVtbl->Map(cx, (ID3D11Resource*)g->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    float* cb = (float*)m.pData;
    cb[0] = (float)area.x0; cb[1] = (float)area.y0; cb[2] = (float)area.x1; cb[3] = (float)area.y1;
    cb[4] = (float)w; cb[5] = (float)h; cb[6] = 1.0f / ATLAS; cb[7] = 1.0f / ATLAS;
    if (k14) memcpy(cb + 8, k14, 56 * sizeof(float)); else memset(cb + 8, 0, 56 * sizeof(float));
    cx->lpVtbl->Unmap(cx, (ID3D11Resource*)g->cb, 0);
    ID3D11ShaderResourceView* in[3] = { nsrv > 0 ? srv[0] : NULL, nsrv > 1 ? srv[1] : NULL, nsrv > 2 ? srv[2] : NULL };
    setup(g, to, w, h, scissor, bs, ps, g->vs, in);
    cx->lpVtbl->Draw(cx, 4, 0);
}
static void clear(GrDesign* g, Tex* t, Box b) {
    /* only what will be used: a quad of nothing, written as it is */
    b = box_and(b, (Box){ 0, 0, t->w, t->h });
    if (box_empty(b)) return;
    const float k[56] = { 0 };
    float zero[56];
    memcpy(zero, k, sizeof zero);
    zero[4] = 1.0f;                             /* compose of nothing (no texture), at opacity 0 */
    pass(g, PS_COMPOSE, t->rtv, t->w, t->h, b, NULL, 0, NULL, zero, b);
}

static void copy_box(GrDesign* g, Tex* to, Tex* from, Box b) {
    b = box_and(b, (Box){ 0, 0, from->w, from->h });
    if (box_empty(b)) return;
    const D3D11_BOX src = { (UINT)b.x0, (UINT)b.y0, 0, (UINT)b.x1, (UINT)b.y1, 1 };
    flush(g);
    ID3D11RenderTargetView* nort = NULL;
    g->cx->lpVtbl->OMSetRenderTargets(g->cx, 1, &nort, NULL);
    g->cur_rtv = NULL;
    g->cx->lpVtbl->CopySubresourceRegion(g->cx, (ID3D11Resource*)to->t, 0, (UINT)b.x0, (UINT)b.y0, 0, (ID3D11Resource*)from->t, 0, &src);
}

/* ---- Paints ---- */

static void color4(GrColor c, float k, float* o) {
    const float a = (float)(c >> 24) / 255.0f * k;
    o[0] = (float)((c >> 16) & 0xFF) / 255.0f * a;
    o[1] = (float)((c >> 8) & 0xFF) / 255.0f * a;
    o[2] = (float)(c & 0xFF) / 255.0f * a;
    o[3] = a;
}

static uint16_t half_of(float f) {
    union { float f; uint32_t u; } v = { f };
    const uint32_t s = (v.u >> 16) & 0x8000u;
    int e = (int)((v.u >> 23) & 0xFF) - 127 + 15;
    uint32_t m = v.u & 0x7FFFFFu;
    if (e <= 0) return (uint16_t)s;
    if (e >= 31) return (uint16_t)(s | 0x7C00u);
    m += 0x1000u;
    if (m & 0x800000u) { m = 0; e++; if (e >= 31) return (uint16_t)(s | 0x7C00u); }
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001B3ull; }
    return h;
}
#define FNV0 0xCBF29CE484222325ull

/* A gradient's row in the ramp texture: its stops, premultiplied and interpolated, 256 steps. -1: none left. */
static int ramp_row(GrDesign* g, const GrPaint* p) {
    const int n = GR_CLAMP(p->stops, 1, GR_STOPS);
    const uint64_t key = fnv(FNV0, p->stop, sizeof(GrStop) * (size_t)n) & ~1ull;
    uint64_t row;
    if (gr_map_get(&g->ramp_rows, key, &row)) return (int)row;
    if (g->rows >= RAMP_ROWS) return -1;
    static uint16_t px[RAMP_W * 4];
    for (int i = 0; i < RAMP_W; ++i) {
        const float t = (float)i / (RAMP_W - 1);
        int k = 0;
        while (k + 1 < n && p->stop[k + 1].at <= t) k++;
        float c[4];
        if (t <= p->stop[0].at || n == 1) color4(p->stop[0].color, 1.0f, c);
        else if (k + 1 >= n) color4(p->stop[n - 1].color, 1.0f, c);
        else {
            float a[4], b[4];
            color4(p->stop[k].color, 1.0f, a);
            color4(p->stop[k + 1].color, 1.0f, b);
            const float span = p->stop[k + 1].at - p->stop[k].at, u = span > 1e-6f ? (t - p->stop[k].at) / span : 0.0f;
            for (int j = 0; j < 4; ++j) c[j] = a[j] + (b[j] - a[j]) * u;
        }
        for (int j = 0; j < 4; ++j) px[i * 4 + j] = half_of(c[j]);
    }
    const D3D11_BOX b = { 0, (UINT)g->rows, 0, RAMP_W, (UINT)g->rows + 1, 1 };
    g->cx->lpVtbl->UpdateSubresource(g->cx, (ID3D11Resource*)g->ramp, 0, &b, px, RAMP_W * 8, 0);
    gr_map_put(&g->ramp_rows, key, (uint64_t)g->rows);
    return g->rows++;
}

/* A paint into four values for the shader: kind, angle, centre; then scale and row; and its solid colour */
static void paint_args(GrDesign* g, const GrPaint* p, float* k, float* scale_row, float* solid) {
    k[0] = (float)p->kind; k[1] = p->angle * 3.14159265f / 180.0f; k[2] = p->cx; k[3] = p->cy;
    scale_row[0] = p->scale; scale_row[1] = 0.0f;
    color4(p->color, 1.0f, solid);
    if (p->kind >= GR_PAINT_LINEAR) {
        const int r = ramp_row(g, p);
        if (r < 0) { k[0] = (float)GR_PAINT_SOLID; color4(p->stop[0].color, 1.0f, solid); }
        else scale_row[1] = ((float)r + 0.5f) / RAMP_ROWS;
    }
}

/* ---- Coverage masks ---- */

/* A place in the atlas for w x h; false: full (it is emptied and the caller asks again) */
static bool atlas_place(GrDesign* g, int w, int h, int* x, int* y) {
    if (w > ATLAS || h > ATLAS) return false;
    for (size_t i = 0; i < g->shelves.count; ++i) {
        Shelf* s = &g->shelves.items[i];
        if (s->h >= h && s->h <= h + h / 2 + 4 && s->x + w <= ATLAS) { *x = s->x; *y = s->y; s->x += w + 1; return true; }
    }
    if (g->atlas_bottom + h > ATLAS) return false;
    const Shelf s = { g->atlas_bottom, h, w + 1 };
    gr_vec_push(&g->shelves, s);
    *x = 0; *y = g->atlas_bottom;
    g->atlas_bottom += h + 1;
    return true;
}

static void mat_mul(const float* a, const float* b, float* o) {
    const float r[6] = { a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1], a[0] * b[2] + a[2] * b[3], a[1] * b[2] + a[3] * b[3],
                         a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5] };
    memcpy(o, r, sizeof r);
}
static bool mat_inv(const float* m, float* o) {
    const float det = m[0] * m[3] - m[1] * m[2];
    if (fabsf(det) < 1e-12f) return false;
    const float id = 1.0f / det;
    o[0] = m[3] * id; o[1] = -m[1] * id; o[2] = -m[2] * id; o[3] = m[0] * id;
    o[4] = -(o[0] * m[4] + o[2] * m[5]);
    o[5] = -(o[1] * m[4] + o[3] * m[5]);
    return true;
}

/* A shape's outline in its own space */
static void shape_path(const GrLayer* l, int kind, float w, float h, GrPath* p) {
    switch (kind) {
        case GR_LK_ELLIPSE: gr_shape_ellipse(p, 0, 0, w, h); break;
        case GR_LK_POLYGON: gr_shape_polygon(p, 0, 0, w, h, l->sides); break;
        case GR_LK_STAR:    gr_shape_star(p, 0, 0, w, h, l->sides, l->inner); break;
        case GR_LK_PATH:    gr_shape_points(p, 0, 0, w, h, l->pts.items, l->pts.count); break;
        case GR_LK_TEXT: {
            const GrTextStyle st = { l->font, l->font_size, l->line, l->tracking, l->weight, l->italic, l->upper, l->align, l->valign, l->fit };
            gr_text_outline(l->text, &st, w, h, p, NULL);
            break;
        }
        default:            gr_shape_rect(p, 0, 0, w, h, l->radius); break;
    }
}

/* A mask in the cache: 1 found (its offset from the screen into the atlas, and where it lies on the screen),
   0 known to be empty (nothing of it on the screen), -1 not there */
static int mask_find(GrDesign* g, uint64_t key, int* ox, int* oy, Box* got) {
    uint64_t v, at;
    if (!gr_map_get(&g->masks, key, &v) || !gr_map_get(&g->masks, key ^ 1ull, &at)) return -1;
    const int x = (int)(v & 0xFFFF), y = (int)((v >> 16) & 0xFFFF), w = (int)((v >> 32) & 0xFFFF), h = (int)(v >> 48);
    if (w <= 0 || h <= 0) return 0;
    const int sx = (int)(int16_t)(at & 0xFFFF), sy = (int)(int16_t)((at >> 16) & 0xFFFF);
    *ox = x - sx; *oy = y - sy;
    *got = (Box){ sx, sy, sx + w, sy + h };
    return 1;
}

/* Path p (in screen pixels) rasterised inside `lim`, into *buf (grown as needed; tmp: room to work in). Touches
   nothing shared: workers call it. 1: done, *b where it lies (at most ATLAS square); 0: nothing on the screen;
   -1: out of memory */
static int mask_raster(const GrPath* p, Box lim, GrPath* tmp, uint8_t** buf, size_t* cap, Box* b) {
    float x0, y0, x1, y1;
    Box r = { 0 };
    if (gr_path_bounds(p, &x0, &y0, &x1, &y1)) r = box_and((Box){ (int)floorf(x0) - 1, (int)floorf(y0) - 1, (int)ceilf(x1) + 1, (int)ceilf(y1) + 1 }, lim);
    if (box_empty(r)) return 0;
    const int w = GR_MIN(r.x1 - r.x0, ATLAS), h = GR_MIN(r.y1 - r.y0, ATLAS);
    const size_t need = (size_t)w * (size_t)h;
    if (need > *cap) {
        uint8_t* n = (uint8_t*)realloc(*buf, need);
        if (!n) return -1;
        *buf = n;
        *cap = need;
    }
    gr_path_clear(tmp);
    if (!gr_vec_reserve(&tmp->xy, p->xy.count) || !gr_vec_reserve(&tmp->ends, p->ends.count)) return -1;
    for (size_t i = 0; i + 1 < p->xy.count; i += 2) { tmp->xy.items[i] = p->xy.items[i] - (float)r.x0; tmp->xy.items[i + 1] = p->xy.items[i + 1] - (float)r.y0; }
    tmp->xy.count = p->xy.count;
    memcpy(tmp->ends.items, p->ends.items, p->ends.count * sizeof(uint32_t));
    tmp->ends.count = p->ends.count;
    if (!gr_raster_fill(tmp, false, w, h, *buf)) return -1;
    *b = (Box){ r.x0, r.y0, r.x0 + w, r.y0 + h };
    return 1;
}

/* A mask rasterised (state as mask_raster's) into the atlas and the cache; as mask_find */
static int mask_store(GrDesign* g, uint64_t key, int state, Box b, const uint8_t* px, int* ox, int* oy, Box* got) {
    if (state < 0) return 0;
    if (state == 0) { gr_map_put(&g->masks, key, 0); gr_map_put(&g->masks, key ^ 1ull, 0); return 0; }
    const int w = b.x1 - b.x0, h = b.y1 - b.y0;
    int ax, ay;
    if (!atlas_place(g, w, h, &ax, &ay)) {
        /* full: emptied (what waits to be drawn from it, drawn first), and filled again from what is drawn from now on */
        flush(g);
        gr_map_clear(&g->masks);
        g->shelves.count = 0;
        g->atlas_bottom = 0;
        if (!atlas_place(g, w, h, &ax, &ay)) return 0;
    }
    const D3D11_BOX db = { (UINT)ax, (UINT)ay, 0, (UINT)(ax + w), (UINT)(ay + h), 1 };
    g->cx->lpVtbl->UpdateSubresource(g->cx, (ID3D11Resource*)g->atlas, 0, &db, px, (UINT)w, 0);
    g->rasterised++;
    gr_map_put(&g->masks, key, (uint64_t)ax | (uint64_t)ay << 16 | (uint64_t)w << 32 | (uint64_t)h << 48);
    gr_map_put(&g->masks, key ^ 1ull, (uint64_t)(uint16_t)(int16_t)b.x0 | (uint64_t)(uint16_t)(int16_t)b.y0 << 16);
    *ox = ax - b.x0; *oy = ay - b.y0;
    *got = b;
    return 1;
}

static int mask_make(GrDesign* g, uint64_t key, const GrPath* p, Box lim, int* ox, int* oy, Box* got) {
    Box b;
    const int st = mask_raster(p, lim, &g->tmp, &g->scratch, &g->scratch_cap, &b);
    return mask_store(g, key, st, b, g->scratch, ox, oy, got);
}
/* ---- Items ---- */

static Box view_box(const GrDesign* g) { return (Box){ 0, 0, g->vw, g->vh }; }

/* The item's own space onto the picture */
static void screen_mat(const GrDesign* g, const GrDrawItem* it, float* s) {
    const float v[6] = { g->v.k, 0, 0, g->v.k, -g->v.ox * g->v.k, -g->v.oy * g->v.k };
    mat_mul(v, it->m, s);
}

static Box item_clip(const GrDesign* g, const GrDrawItem* it) {
    Box c = view_box(g);
    if (it->clip_w > 0.0f) {
        const float k = g->v.k;
        const Box n = { (int)floorf((it->clip_x - g->v.ox) * k), (int)floorf((it->clip_y - g->v.oy) * k),
                        (int)ceilf((it->clip_x + it->clip_w - g->v.ox) * k), (int)ceilf((it->clip_y + it->clip_h - g->v.oy) * k) };
        c = box_and(c, n);
    }
    return c;
}

static Box local_box(const float* s, float x0, float y0, float x1, float y1) {
    const float xs[4] = { x0, x1, x1, x0 }, ys[4] = { y0, y0, y1, y1 };
    float a = 1e30f, b = 1e30f, c = -1e30f, d = -1e30f;
    for (int i = 0; i < 4; ++i) {
        const float X = s[0] * xs[i] + s[2] * ys[i] + s[4], Y = s[1] * xs[i] + s[3] * ys[i] + s[5];
        a = fminf(a, X); b = fminf(b, Y); c = fmaxf(c, X); d = fmaxf(d, Y);
    }
    return (Box){ (int)floorf(a) - 2, (int)floorf(b) - 2, (int)ceilf(c) + 2, (int)ceilf(d) + 2 };
}

static bool has_styles(const GrLayer* l) {
    if (!l) return false;
    if (l->blur > 0.0f || gr_proc_active(l)) return true;
    for (int i = 0; i < GR_FX_KINDS; ++i) if (l->fx[i].on && l->fx[i].opacity > 0.0f) return true;
    return false;
}

static float mat_scale(const float* s) { return sqrtf(fabsf(s[0] * s[3] - s[1] * s[2])); }

/* The keys of an element's masks in the cache: its shape and where it is on the screen */
typedef struct ElemKeys { uint64_t fill, stroke; GrStrokeStyle ss; } ElemKeys;
static void elem_keys(const GrDrawItem* it, const GrLayer* l, int kind, const float* s, Box clip, ElemKeys* e) {
    const float lw = it->lw, lh = it->lh;
    const GrStroke* st = &l->stroke;
    uint64_t h = FNV0;
    h = fnv(h, &kind, sizeof kind);
    h = fnv(h, s, sizeof(float) * 6);
    h = fnv(h, &lw, sizeof lw); h = fnv(h, &lh, sizeof lh);
    h = fnv(h, &clip, sizeof clip);
    h = fnv(h, l->radius, sizeof l->radius);
    h = fnv(h, &l->sides, sizeof l->sides); h = fnv(h, &l->inner, sizeof l->inner);
    if (l->pts.count) h = fnv(h, l->pts.items, l->pts.count * sizeof *l->pts.items);
    if (kind == GR_LK_TEXT) {
        if (l->text) h = fnv(h, l->text, wcslen(l->text) * sizeof(wchar_t));
        h = fnv(h, l->font, sizeof l->font);
        h = fnv(h, &l->font_size, sizeof(float) * 3);
        h = fnv(h, &l->weight, sizeof(int32_t) * 4);
        h = fnv(h, &l->italic, 2);
    }
    e->fill = (h ^ 0x51ull) & ~1ull;
    /* inside and outside strokes: twice as wide, then kept within (or without) the fill */
    const GrStrokeStyle ss = { st->align == GR_STROKE_CENTER ? st->width : st->width * 2.0f, st->join, st->cap, st->miter, st->dash, st->gap };
    e->ss = ss;
    e->stroke = (fnv(h, &ss, sizeof ss) ^ 0x57ull) & ~1ull;
}

/* Which masks an element draws from */
static void elem_needs(const GrDrawItem* it, const GrLayer* l, int kind, bool* fill_mask, bool* stroke_mask) {
    const GrStroke* st = &l->stroke;
    const bool stroke_on = st->paint.kind != GR_PAINT_NONE && st->width > 0.0f;
    const bool fill_on = l->fill.kind != GR_PAINT_NONE;
    const bool rect = kind == GR_LK_RECT || kind == GR_LK_GROUP;
    *fill_mask = !rect && (fill_on || (stroke_on && st->align != GR_STROKE_CENTER));
    *stroke_mask = stroke_on && (!rect || st->dash > 0.0f);
    (void)it;
}

/* ---- Masks made on the workers ---- */

/* One mask to make: what it is of, and what came of it */
struct Need {
    uint64_t key;
    const GrLayer* l;
    int kind;
    bool stroke;
    float lw, lh, s[6];
    GrStrokeStyle ss;
    Box clip;
    int state;                          /* as mask_raster's */
    Box b;
    uint8_t* px;
};

/* Shared by the threads making them; the last to let go frees it */
typedef struct Work {
    Need* needs;
    LONG n;
    volatile LONG next, done, refs;
} Work;

static void work_release(Work* w) {
    if (InterlockedDecrement(&w->refs)) return;
    for (LONG i = 0; i < w->n; ++i) free(w->needs[i].px);
    free(w->needs);
    free(w);
}

static void need_make(Need* n) {
    GrPath p, o, tmp;
    memset(&p, 0, sizeof p); memset(&o, 0, sizeof o); memset(&tmp, 0, sizeof tmp);
    p.tol = 0.05f / fmaxf(mat_scale(n->s), 1e-3f);
    shape_path(n->l, n->kind, n->lw, n->lh, &p);
    p.tol = 0.0f;
    GrPath* src = &p;
    if (n->stroke) { gr_stroke_outline(&p, &n->ss, &o); src = &o; }
    gr_path_transform(src, n->s);
    size_t cap = 0;
    n->state = mask_raster(src, n->clip, &tmp, &n->px, &cap, &n->b);
    gr_path_free(&p); gr_path_free(&o); gr_path_free(&tmp);
}

static void work_loop(Work* w) {
    LONG i;
    while ((i = InterlockedIncrement(&w->next) - 1) < w->n) {
        need_make(&w->needs[i]);
        InterlockedIncrement(&w->done);
    }
}
static void work_job(void* arg) { work_loop((Work*)arg); work_release((Work*)arg); }
static void work_dropped(void* arg) { work_release((Work*)arg); }

/* Draws one element into `to` with blend state bs; returns the area it covered (empty: nothing). margin >= 0:
   `to` is a texture of its own, cleared first that far around it */
static Box draw_element(GrDesign* g, const GrDrawItem* it, Tex* to, ID3D11BlendState* bs, float opacity, int margin) {
    const GrLayer* l = it->look;
    if (!l) return (Box){ 0 };
    const int kind = (it->flags & GR_ITEM_FRAME) ? GR_LK_RECT : it->kind;
    float s[6], inv[6];
    screen_mat(g, it, s);
    if (!mat_inv(s, inv)) return (Box){ 0 };
    const float lw = it->lw, lh = it->lh;
    const GrStroke* st = &l->stroke;
    const bool stroke_on = st->paint.kind != GR_PAINT_NONE && st->width > 0.0f;
    const bool fill_on = l->fill.kind != GR_PAINT_NONE;
    if (!stroke_on && !fill_on) return (Box){ 0 };
    const Box clip = item_clip(g, it);
    float k[56];
    memset(k, 0, sizeof k);
    /* a0 a1: screen to local, and the box */
    k[0] = inv[0]; k[1] = inv[1]; k[2] = inv[2]; k[3] = inv[3]; k[4] = inv[4]; k[5] = inv[5]; k[6] = lw; k[7] = lh;
    for (int i = 0; i < 4; ++i) k[8 + i] = l->radius[i];
    const bool rect = kind == GR_LK_RECT || kind == GR_LK_GROUP;
    k[12] = rect ? 0.0f : 1.0f; k[13] = st->width; k[14] = (float)st->align; k[15] = (float)st->join;
    paint_args(g, &l->fill, k + 16, k + 20, k + 24);
    k[16] = fill_on ? k[16] : 0.0f;
    k[22] = opacity; k[23] = stroke_on ? 1.0f : 0.0f;
    paint_args(g, &st->paint, k + 28, k + 32, k + 36);
    /* how far the stroke reaches past the outline */
    const float reach = !stroke_on ? 0.0f : st->align == GR_STROKE_INSIDE ? 0.0f : st->align == GR_STROKE_CENTER ? st->width * 0.5f : st->width;
    Box area = { 0 };
    const bool need_fill_mask = !rect && (fill_on || (stroke_on && st->align != GR_STROKE_CENTER));
    const bool stroke_mask = stroke_on && (!rect || st->dash > 0.0f);
    if (rect) {
        const float pad = reach * (st->join == GR_JOIN_MITER ? 1.42f : 1.0f);
        area = local_box(s, -pad, -pad, lw + pad, lh + pad);
    }
    if (need_fill_mask || stroke_mask) {
        /* the shape itself is made only when a mask isn't in the cache already (gr_design_draw has had the
           missing ones made on the workers first: this makes any still missing) */
        bool made = false;
#define SHAPE() do { if (!made) { gr_path_clear(&g->path); g->path.tol = 0.05f / fmaxf(mat_scale(s), 1e-3f); /* a twentieth of a pixel */ \
                                  shape_path(l, kind, lw, lh, &g->path); g->path.tol = 0.0f; made = true; } } while (0)
        ElemKeys e;
        elem_keys(it, l, kind, s, clip, &e);
        if (need_fill_mask) {
            int ox, oy, f;
            Box got;
            if ((f = mask_find(g, e.fill, &ox, &oy, &got)) < 0) {
                SHAPE();
                gr_path_clear(&g->outline);
                if (!gr_vec_reserve(&g->outline.xy, g->path.xy.count) || !gr_vec_reserve(&g->outline.ends, g->path.ends.count)) return (Box){ 0 };
                memcpy(g->outline.xy.items, g->path.xy.items, g->path.xy.count * sizeof(float));
                g->outline.xy.count = g->path.xy.count;
                memcpy(g->outline.ends.items, g->path.ends.items, g->path.ends.count * sizeof(uint32_t));
                g->outline.ends.count = g->path.ends.count;
                gr_path_transform(&g->outline, s);
                f = mask_make(g, e.fill, &g->outline, clip, &ox, &oy, &got);
            }
            if (f > 0) { k[34] = 1.0f; k[40] = (float)ox; k[41] = (float)oy; k[44] = (float)got.x0; k[45] = (float)got.y0; k[46] = (float)got.x1; k[47] = (float)got.y1; area = box_or(area, got); }
            else if (!stroke_on) return (Box){ 0 };
            else { k[34] = 1.0f; k[40] = -1e6f; k[41] = -1e6f; }       /* nothing of the fill is on the screen */
        }
        if (stroke_mask) {
            int ox, oy, f;
            Box got;
            if ((f = mask_find(g, e.stroke, &ox, &oy, &got)) < 0) {
                SHAPE();
                gr_path_clear(&g->outline);
                gr_stroke_outline(&g->path, &e.ss, &g->outline);
                gr_path_transform(&g->outline, s);
                f = mask_make(g, e.stroke, &g->outline, clip, &ox, &oy, &got);
            }
            if (f > 0) { k[35] = 1.0f; k[42] = (float)ox; k[43] = (float)oy; k[48] = (float)got.x0; k[49] = (float)got.y0; k[50] = (float)got.x1; k[51] = (float)got.y1; area = box_or(area, got); }
            else if (!fill_on || box_empty(area)) return (Box){ 0 };
            else { k[35] = 1.0f; k[42] = -1e6f; k[43] = -1e6f; }
        }
#undef SHAPE
    }
    area = box_and(area, clip);
    if (box_empty(area)) return area;
    /* drawn apart: what will be read of `to` (the styles reach `margin` past it) cleared first */
    if (margin >= 0) clear(g, to, box_grow(area, margin));
    const GrDesignPic* pic = g->pics && it->op == GR_OP_ITEM ? &g->pics[it - g->items] : NULL;
    if (pic && pic->srv) {
        k[20] = pic->opaque ? 1.0f : 0.0f;
        k[24] = it->crop_l; k[25] = it->crop_t; k[26] = fmaxf(0.0f, 1.0f - it->crop_l - it->crop_r); k[27] = fmaxf(0.0f, 1.0f - it->crop_t - it->crop_b);
        k[28] = it->blend == GR_BLEND_LUMA_KEY ? 1.0f : it->blend == GR_BLEND_CHROMA_KEY ? 2.0f : 0.0f;
        k[29] = l->key_tol;
        color4(l->key_color | 0xFF000000u, 1.0f, k + 36);
    }
    batch_add(g, to, bs, pic ? pic->srv : NULL, area, k);
    return area;
}

/* ---- Layers drawn apart: styles and composing ---- */

/* A blur of `src` over `area` (picture pixels): returns the texture holding it and its reduction */
static Tex* blur(GrDesign* g, Tex* src, Box area, float sigma, int shape, float spread, int* f_out) {
    int f = 1;
    while (sigma / (float)f > 6.0f && f < 16) f *= 2;
    const float sg = sigma / (float)f;
    const int r = GR_CLAMP((int)ceilf(sg * 3.0f), 1, 40);
    Tex* a = work(g, &g->T1), *b = work(g, &g->T2);
    if (!a || !b) return NULL;
    /* in the reduced texture: the area wanted, and around it what the taps read */
    const Box R = box_and((Box){ area.x0 / f - 1, area.y0 / f - 1, area.x1 / f + 2, area.y1 / f + 2 }, (Box){ 0, 0, a->w, a->h });
    const Box P = box_and(box_grow(R, r), (Box){ 0, 0, a->w, a->h });
    float k[56];
    memset(k, 0, sizeof k);
    k[0] = (float)f; k[1] = (float)shape; k[2] = spread; k[4] = 1.0f / (float)src->w; k[5] = 1.0f / (float)src->h;
    pass(g, PS_DOWN, a->rtv, a->w, a->h, P, &src->srv, 1, NULL, k, P);
    memset(k, 0, sizeof k);
    k[0] = 1.0f; k[1] = 0.0f; k[2] = sg; k[3] = (float)r;
    const Box H = box_and((Box){ R.x0, P.y0, R.x1, P.y1 }, (Box){ 0, 0, a->w, a->h });
    pass(g, PS_BLUR, b->rtv, b->w, b->h, H, &a->srv, 1, NULL, k, H);
    k[0] = 0.0f; k[1] = 1.0f;
    pass(g, PS_BLUR, a->rtv, a->w, a->h, R, &b->srv, 1, NULL, k, R);
    *f_out = f;
    return a;
}

/* One style of layer `lay` (its content over `area`) composed into `to` */
static void style(GrDesign* g, const GrEffect* e, bool inner, Tex* lay, Box area, Tex* to, float k_scale, float opacity) {
    const float sigma = fmaxf(0.3f, e->size * 0.5f * k_scale);
    const float dist = e->distance * k_scale, ang = e->angle * 3.14159265f / 180.0f;
    const float dx = -cosf(ang) * dist, dy = sinf(ang) * dist;
    const int m = (int)ceilf(sigma * 3.0f + fabsf(dx) + fabsf(dy)) + 2;
    const Box out = inner ? area : box_and(box_grow(area, m), (Box){ 0, 0, to->w, to->h });
    /* the shape is read where the style lands, moved back by the offset */
    const Box src = box_grow((Box){ out.x0 - (int)ceilf(fabsf(dx)), out.y0 - (int)ceilf(fabsf(dy)), out.x1 + (int)ceilf(fabsf(dx)), out.y1 + (int)ceilf(fabsf(dy)) }, 2);
    int f = 1;
    Tex* bl = blur(g, lay, src, sigma, inner ? 2 : 1, GR_CLAMP(e->spread, 0.0f, 0.99f), &f);
    if (!bl) return;
    const bool plain = e->blend == GR_BLEND_NORMAL || e->blend == GR_BLEND_ADD;
    Tex* D = NULL;
    if (!plain && (D = work(g, &g->D)) != NULL) copy_box(g, D, to, out);
    float k[56];
    memset(k, 0, sizeof k);
    k[0] = (float)e->blend; k[1] = inner ? 1.0f : 0.0f; k[2] = inner ? 1.0f : 0.0f; k[3] = plain ? 0.0f : 1.0f;
    k[4] = dx; k[5] = dy; k[6] = (float)f;
    color4(e->color, e->opacity * opacity, k + 8);
    k[12] = 1.0f / (float)bl->w; k[13] = 1.0f / (float)bl->h;
    ID3D11ShaderResourceView* srv[3] = { bl->srv, lay->srv, D ? D->srv : NULL };
    ID3D11BlendState* bs = !plain ? NULL : e->blend == GR_BLEND_ADD ? g->add : inner ? g->atop : g->over;
    pass(g, PS_EFFECT, to->rtv, to->w, to->h, out, srv, 3, bs, k, out);
}

/* A layer's processing (scene/gr_proc): its content, in `lay` over *area, through each effect in turn, each
   from the one before as it came out, in floating point. Returns where the last one left it, and *area grown to it.
   it: the layer, for effects that know where its box is */
static Tex* process(GrDesign* g, const GrDrawItem* it, Tex* lay, Box* area) {
    const GrLayer* l = it->look;
    float s[6], inv[6];
    screen_mat(g, it, s);
    if (!mat_inv(s, inv)) return lay;
    /* (what lies just off the edges of the picture being made is wanted too, for what reaches inward: there is
       no more of it than was drawn) */
    const float kk = g->v.k;
    int tail = 34;
    for (int i = 0; i < GR_PROCS && l->proc[i].kind; ++i) tail += (int)ceilf(gr_proc_reach(&l->proc[i]) * kk);
    Tex* src = lay;
    for (int i = 0; i < GR_PROCS && l->proc[i].kind; ++i) {
        const GrProc* p = &l->proc[i];
        if (!p->on || (p->kind == GR_PROC_BLUR && p->v[0] * kk < 0.2f)) continue;
        Tex* dst = work(g, src == &g->P1 ? &g->P2 : &g->P1);
        if (!dst) return src;
        Box out = box_grow(*area, (int)ceilf(gr_proc_reach(p) * kk));
        if (p->kind == GR_PROC_MIRROR) out = box_or(out, local_box(s, 0.0f, 0.0f, it->lw, it->lh));
        out = box_and(out, (Box){ 0, 0, dst->w, dst->h });
        if (box_empty(out)) return src;
        /* all of `out` will be drawn over: only around it is cleared */
        const Box far_out = box_grow(out, tail);
        clear(g, dst, (Box){ far_out.x0, far_out.y0, far_out.x1, out.y0 });
        clear(g, dst, (Box){ far_out.x0, out.y1, far_out.x1, far_out.y1 });
        clear(g, dst, (Box){ far_out.x0, out.y0, out.x0, out.y1 });
        clear(g, dst, (Box){ out.x1, out.y0, far_out.x1, out.y1 });
        float k[56];
        if (p->kind == GR_PROC_BLUR) {
            int f = 1;
            Tex* b = blur(g, src, out, fmaxf(p->v[0], 0.0f) * 0.5f * kk, 0, 0.0f, &f);
            if (!b) return src;
            memset(k, 0, sizeof k);
            k[1] = 1.0f; k[4] = (float)f; k[5] = 1.0f / (float)b->w; k[6] = 1.0f / (float)b->h;
            pass(g, PS_COMPOSE, dst->rtv, dst->w, dst->h, out, &b->srv, 1, NULL, k, out);
        } else {
            memset(k, 0, sizeof k);
            k[0] = (float)p->kind; k[1] = kk; k[2] = (float)(GetTickCount() / 40u % 1000u) * 0.001f;
            for (int j = 0; j < GR_PROC_VALUES; ++j) k[4 + j] = p->v[j];
            const float rad = 3.14159265f / 180.0f;
            if (p->kind == GR_PROC_MOTION || p->kind == GR_PROC_SPLIT) k[5] *= rad;
            if (p->kind == GR_PROC_COLOR) k[9] *= rad;
            if (p->kind == GR_PROC_PIXELATE) k[4] = fmaxf(k[4], 1.0f);
            color4(p->c[0] | 0xFF000000u, 1.0f, k + 12);
            color4(p->c[1] | 0xFF000000u, 1.0f, k + 16);
            memcpy(k + 20, inv, sizeof inv);
            k[26] = fmaxf(it->lw, 1e-3f); k[27] = fmaxf(it->lh, 1e-3f);
            memcpy(k + 28, s, sizeof s);
            k[34] = 1.0f / (float)src->w; k[35] = 1.0f / (float)src->h;
            ID3D11ShaderResourceView* in[2] = { src->srv, NULL };
            if (p->kind == GR_PROC_SHARPEN || p->kind == GR_PROC_GLOW) {
                const float sigma = fmaxf(p->v[1], 0.5f) * 0.5f * kk;
                Tex* from = src;
                if (p->kind == GR_PROC_GLOW) {              /* its bright parts first, drawn over by the end */
                    k[0] = 100.0f;
                    pass(g, PS_PROC, dst->rtv, dst->w, dst->h, out, in, 1, NULL, k, out);
                    k[0] = (float)p->kind;
                    from = dst;
                }
                int f = 1;
                Tex* b = blur(g, from, out, sigma, 0, 0.0f, &f);
                if (!b) return src;
                in[1] = b->srv;
                k[36] = (float)f; k[37] = 1.0f / (float)b->w; k[38] = 1.0f / (float)b->h;
            }
            pass(g, PS_PROC, dst->rtv, dst->w, dst->h, out, in, 2, NULL, k, out);
        }
        src = dst;
        *area = out;
    }
    return src;
}

/* Layer `lay` (drawn apart, its content over `area`) composed into `to`: its processing first, then its styles from its raw coverage,
   its blur, then itself with opacity and blend (atop: only where `to` has coverage); frame: a group's frame
   clipping its content */
static void compose(GrDesign* g, Tex* lay, Box area, Tex* to, const GrDrawItem* self, bool styles, float opacity, int blend, bool atop,
                    const GrDrawItem* frame, Box* to_dirty) {
    if (box_empty(area)) return;
    const GrLayer* look = self->look;
    if (styles && look && gr_proc_active(look)) lay = process(g, self, lay, &area);
    float k_scale = g->v.k;
    Box reach = area;
    if (styles && look) {
        /* beneath: drop shadow, then outer glow, each from the layer's own coverage */
        const int outer[2] = { GR_FX_SHADOW, GR_FX_GLOW };
        for (int i = 0; i < 2; ++i) {
            const GrEffect* e = &look->fx[outer[i]];
            if (!e->on || e->opacity <= 0.0f) continue;
            const float sigma = fmaxf(0.3f, e->size * 0.5f * k_scale);
            reach = box_or(reach, box_grow(area, (int)ceilf(sigma * 3.0f + e->distance * k_scale) + 2));
            style(g, e, false, lay, area, to, k_scale, opacity);
        }
    }
    Tex* content = lay;
    int f = 1;
    if (styles && look && look->blur > 0.0f) {
        /* the content blurred (its styles came from it as it was) */
        const float sigma = look->blur * 0.5f * k_scale;
        const Box grown = box_and(box_grow(area, (int)ceilf(sigma * 3.0f) + 2), (Box){ 0, 0, to->w, to->h });
        Tex* b = blur(g, lay, grown, sigma, 0, 0.0f, &f);
        if (b) { content = b; area = grown; reach = box_or(reach, grown); }
    }
    const bool inner = styles && look && ((look->fx[GR_FX_INNER_SHADOW].on && look->fx[GR_FX_INNER_SHADOW].opacity > 0.0f) ||
                                          (look->fx[GR_FX_INNER_GLOW].on && look->fx[GR_FX_INNER_GLOW].opacity > 0.0f));
    if (inner) {
        /* within: the content into F, the inner styles atop it (from the layer's raw coverage) */
        Tex* F = work(g, &g->F);
        if (F) {
            clear(g, F, area);
            float k[56];
            memset(k, 0, sizeof k);
            k[0] = 0.0f; k[1] = 1.0f; k[4] = (float)f; k[5] = 1.0f / (float)content->w; k[6] = 1.0f / (float)content->h;
            pass(g, PS_COMPOSE, F->rtv, F->w, F->h, area, &content->srv, 1, g->over, k, area);
            if (look->fx[GR_FX_INNER_SHADOW].on) style(g, &look->fx[GR_FX_INNER_SHADOW], true, lay, area, F, k_scale, 1.0f);
            if (look->fx[GR_FX_INNER_GLOW].on) style(g, &look->fx[GR_FX_INNER_GLOW], true, lay, area, F, k_scale, 1.0f);
            content = F;
            f = 1;
        }
    }
    const bool plain = blend == GR_BLEND_NORMAL || blend == GR_BLEND_ADD || blend >= GR_BLEND_LUMA_KEY;
    Tex* D = NULL;
    if (!plain && (D = work(g, &g->D)) != NULL) copy_box(g, D, to, area);
    float k[56];
    memset(k, 0, sizeof k);
    k[0] = plain ? 0.0f : (float)blend; k[1] = opacity; k[2] = atop ? 1.0f : 0.0f;
    k[4] = (float)f; k[5] = 1.0f / (float)content->w; k[6] = 1.0f / (float)content->h; k[7] = plain ? 0.0f : 1.0f;
    if (frame && frame->look) {
        float s[6], inv[6];
        screen_mat(g, frame, s);
        if (mat_inv(s, inv)) {
            k[3] = 1.0f;
            memcpy(k + 8, inv, sizeof inv);
            k[14] = frame->lw; k[15] = frame->lh;
            memcpy(k + 16, frame->look->radius, sizeof(float) * 4);
        }
    }
    ID3D11BlendState* bs = !plain ? NULL : (blend == GR_BLEND_ADD && !atop) ? g->add : atop ? g->atop : g->over;
    ID3D11ShaderResourceView* srv[2] = { content->srv, D ? D->srv : NULL };
    pass(g, PS_COMPOSE, to->rtv, to->w, to->h, area, srv, 2, bs, k, area);
    if (to_dirty) *to_dirty = box_or(*to_dirty, atop ? area : reach);
}

/* ---- The picture ---- */

static bool sized(GrDesign* g, int w, int h) {
    if (g->vw == w && g->vh == h) return true;
    if (w <= g->cw && h <= g->ch) {
        /* what an earlier, larger picture left past this one's edges is cleared: blurs read up to them */
        g->vw = w; g->vh = h;
        Tex* all[] = { &g->S, &g->D, &g->F, &g->T1, &g->T2, &g->P1, &g->P2 };
        for (size_t i = 0; i < GR_COUNT(all); ++i)
            if (all[i]->rtv) g->cx->lpVtbl->ClearRenderTargetView(g->cx, all[i]->rtv, (const float[4]){ 0, 0, 0, 0 });
        return true;
    }
    const int cw = GR_MAX(w, g->cw), ch = GR_MAX(h, g->ch);
    free_sized(g);
    g->cw = (cw + 255) / 256 * 256; g->ch = (ch + 255) / 256 * 256;
    g->vw = w; g->vh = h;
    return work(g, &g->layer[0]) != NULL;
}

static void draw_item(GrDesign* g, const GrDrawItem* it, int depth) {
    Tex* to = &g->layer[depth];
    const GrLayer* l = it->look;
    const bool clipped = (it->flags & GR_ITEM_CLIPPED) != 0;
    const bool styles = !(it->flags & (GR_ITEM_FRAME | GR_ITEM_BASE)) && has_styles(l);
    const int blend = it->blend;
    const bool plain = blend == GR_BLEND_NORMAL || blend >= GR_BLEND_LUMA_KEY || (blend == GR_BLEND_ADD && !clipped);
    if (!styles && plain) {
        const Box a = draw_element(g, it, to, clipped ? g->atop : blend == GR_BLEND_ADD ? g->add : g->over, it->opacity, -1);
        if (!clipped) g->dirty[depth] = box_or(g->dirty[depth], a);
        return;
    }
    /* apart: drawn into S, then composed with its styles and blend */
    Tex* S = work(g, &g->S);
    if (!S) return;
    /* how far its styles read around it */
    int margin = 4;
    if (styles) {
        for (int i = 0; i < GR_FX_KINDS; ++i)
            if (l->fx[i].on) margin = GR_MAX(margin, (int)ceilf(3.0f * fmaxf(0.3f, l->fx[i].size * 0.5f * g->v.k) + l->fx[i].distance * g->v.k) + 34);
        if (l->blur > 0.0f) margin = GR_MAX(margin, (int)ceilf(3.0f * l->blur * 0.5f * g->v.k) + 34);
        float grow = 0.0f;
        for (int i = 0; i < GR_PROCS && l->proc[i].kind; ++i) grow += gr_proc_reach(&l->proc[i]);
        if (grow > 0.0f) margin += (int)ceilf(grow * g->v.k) + 34;
    }
    const Box a = draw_element(g, it, S, g->over, 1.0f, margin);
    if (box_empty(a)) return;
    compose(g, S, a, to, it, styles, it->opacity, blend, clipped, NULL, clipped ? NULL : &g->dirty[depth]);
    /* S is drawn on again by the next item: what was used of it is cleared then */
}

/* The masks a run draws from that the cache lacks, made all at once: on the workers and on this thread */
static void prefetch(GrDesign* g, const GrDrawList* list, size_t from, size_t to) {
    g->needs.count = 0;
    gr_map_clear(&g->queued);
    for (size_t i = from; i < to; ++i) {
        const GrDrawItem* it = &list->items[i];
        if (it->op != GR_OP_ITEM || !it->look || (it->state & GR_ITEM_HIDDEN)) continue;
        if (it->kind == GR_LK_SOURCE && !(it->flags & GR_ITEM_FRAME)) continue;
        const GrLayer* l = it->look;
        const int kind = (it->flags & GR_ITEM_FRAME) ? GR_LK_RECT : it->kind;
        bool fm, sm;
        elem_needs(it, l, kind, &fm, &sm);
        if (!fm && !sm) continue;
        float s[6];
        screen_mat(g, it, s);
        if (fabsf(s[0] * s[3] - s[1] * s[2]) < 1e-12f) continue;
        const Box clip = item_clip(g, it);
        ElemKeys e;
        elem_keys(it, l, kind, s, clip, &e);
        for (int m = 0; m < 2; ++m) {
            if (m == 0 ? !fm : !sm) continue;
            const uint64_t key = m ? e.stroke : e.fill;
            uint64_t v;
            if (gr_map_get(&g->masks, key, &v) || gr_map_get(&g->queued, key, &v)) continue;
            gr_map_put(&g->queued, key, 1);
            Need n;
            memset(&n, 0, sizeof n);
            n.key = key; n.l = l; n.kind = kind; n.stroke = m == 1;
            n.lw = it->lw; n.lh = it->lh;
            memcpy(n.s, s, sizeof n.s);
            n.ss = e.ss;
            n.clip = clip;
            n.state = -1;
            gr_vec_push(&g->needs, n);
        }
    }
    const LONG n = (LONG)g->needs.count;
    if (n < 2) return;                          /* one is made where it is drawn */
    Work* w = (Work*)calloc(1, sizeof *w);
    Need* needs = (Need*)malloc((size_t)n * sizeof(Need));
    if (!w || !needs) { free(w); free(needs); return; }
    memcpy(needs, g->needs.items, (size_t)n * sizeof(Need));
    w->needs = needs;
    w->n = n;
    const int helpers = GR_MIN(GR_MIN(gr_jobs_workers(), (int)n - 1), 15);
    w->refs = 1 + GR_MAX(helpers, 0);
    for (int i = 0; i < helpers; ++i) {
        const GrJob j = { work_job, w, GR_PRIO_CRITICAL, 0, work_dropped };
        if (!gr_jobs_submit(&j)) InterlockedDecrement(&w->refs);
    }
    work_loop(w);
    /* what the workers took is a shape or two each, being made now */
    while (w->done < w->n) SwitchToThread();
    for (LONG i = 0; i < n; ++i) {
        int ox, oy;
        Box got;
        mask_store(g, needs[i].key, needs[i].state, needs[i].b, needs[i].px, &ox, &oy, &got);
    }
    work_release(w);
}

ID3D11ShaderResourceView* gr_design_draw(GrDesign* g, GrDevice* d, const GrDrawList* list, const GrDesignPic* pics, size_t from, size_t to,
                                         const GrDesignView* v, GrColor under, int slot) {
    if (!g || !d || !list || !v || v->w <= 0 || v->h <= 0 || slot < 0 || slot >= SLOTS || !bind(g, d)) return NULL;
    const int w = GR_MIN(v->w, 8192), h = GR_MIN(v->h, 8192);
    if (!sized(g, w, h)) return NULL;
    g->v = *v;
    g->rows = 0;
    gr_map_clear(&g->ramp_rows);
    g->rasterised = 0;
    g->items = list->items;
    g->pics = pics;
    ID3D11DeviceContext* cx = g->cx;
    cx->lpVtbl->IASetInputLayout(cx, NULL);
    cx->lpVtbl->IASetPrimitiveTopology(cx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    cx->lpVtbl->VSSetConstantBuffers(cx, 0, 1, &g->cb);
    cx->lpVtbl->PSSetConstantBuffers(cx, 0, 1, &g->cb);
    cx->lpVtbl->PSSetSamplers(cx, 0, 1, &g->lin);
    cx->lpVtbl->RSSetState(cx, g->rs);
    g->bound = false;
    g->batch.count = 0;
    if (g->ibuf_srv) { cx->lpVtbl->VSSetShaderResources(cx, 5, 1, &g->ibuf_srv); cx->lpVtbl->PSSetShaderResources(cx, 5, 1, &g->ibuf_srv); }
    float c[4];
    color4(under, 1.0f, c);
    cx->lpVtbl->ClearRenderTargetView(cx, g->layer[0].rtv, c);
    g->dirty[0] = view_box(g);
    int depth = 0, skipped = 0;                 /* skipped: BEGINs past the deepest level, whose ENDs are passed over */
    to = GR_MIN(to, list->count);
    prefetch(g, list, from, to);
    for (size_t i = from; i < to; ++i) {
        const GrDrawItem* it = &list->items[i];
        if (it->op == GR_OP_BEGIN) {
            if (depth >= MAXD || !work(g, &g->layer[depth + 1])) { skipped++; continue; }
            depth++;
            g->mark[depth] = it;
            g->dirty[depth] = (Box){ 0 };
            flush(g);
            cx->lpVtbl->ClearRenderTargetView(cx, g->layer[depth].rtv, (const float[4]){ 0, 0, 0, 0 });
            continue;
        }
        if (it->op == GR_OP_END) {
            if (skipped) { skipped--; continue; }
            if (!depth) continue;               /* begun before this run */
            const GrDrawItem* mk = g->mark[depth];
            const bool set = (mk->flags & GR_ITEM_SET) != 0;
            const bool base = (mk->flags & GR_ITEM_BASE) != 0;
            const bool clipped = (mk->flags & GR_ITEM_CLIPPED) != 0;
            /* a set takes its base's styles; a group its own, unless it is a set's base (the set takes them) */
            const bool styles = !base && has_styles(mk->look);
            const GrDrawItem* frame = (!set && mk->look && mk->look->clip_content) ? mk : NULL;
            depth--;
            compose(g, &g->layer[depth + 1], g->dirty[depth + 1], &g->layer[depth], mk, styles,
                    base ? 1.0f : mk->opacity, base ? GR_BLEND_NORMAL : mk->blend, clipped, frame, clipped ? NULL : &g->dirty[depth]);
            continue;
        }
        if (it->kind == GR_LK_SOURCE && !(it->flags & GR_ITEM_FRAME)) continue;
        if (it->state & GR_ITEM_HIDDEN) continue;
        draw_item(g, it, depth);
    }
    while (depth > 0) {
        const GrDrawItem* mk = g->mark[depth];
        depth--;
        compose(g, &g->layer[depth + 1], g->dirty[depth + 1], &g->layer[depth], mk, has_styles(mk->look), mk->opacity, mk->blend,
                false, NULL, &g->dirty[depth]);
    }
    /* The one conversion: into 8 bits for the screen */
    Tex* o = &g->out[slot];
    if (o->w < w || o->h < h) {
        const int ow = (GR_MAX(w, o->w) + 255) / 256 * 256, oh = (GR_MAX(h, o->h) + 255) / 256 * 256;
        tex_free(o);
        if (!make_tex(g->dev, o, ow, oh, DXGI_FORMAT_B8G8R8A8_UNORM, true)) return NULL;
    }
    g->out_w[slot] = w; g->out_h[slot] = h;
    const Box all = view_box(g);
    pass(g, PS_FINAL, o->rtv, w, h, all, &g->layer[0].srv, 1, NULL, NULL, all);
    ID3D11ShaderResourceView* none[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
    cx->lpVtbl->PSSetShaderResources(cx, 0, 6, none);
    cx->lpVtbl->VSSetShaderResources(cx, 5, 1, none);
    ID3D11RenderTargetView* nort = NULL;
    cx->lpVtbl->OMSetRenderTargets(cx, 1, &nort, NULL);
    cx->lpVtbl->RSSetState(cx, NULL);
    cx->lpVtbl->OMSetBlendState(cx, NULL, NULL, 0xFFFFFFFFu);
    g->bound = false;
    g->pics = NULL;
    return o->srv;
}

bool gr_design_read(GrDesign* g, GrDevice* d, int slot, uint32_t* out) {
    if (!g || slot < 0 || slot >= SLOTS || !g->out[slot].t || !bind(g, d)) return false;
    Tex* o = &g->out[slot];
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)o->w; td.Height = (UINT)o->h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    GR_RELEASE(g->staging);
    if (FAILED(g->dev->lpVtbl->CreateTexture2D(g->dev, &td, NULL, &g->staging))) return false;
    g->cx->lpVtbl->CopyResource(g->cx, (ID3D11Resource*)g->staging, (ID3D11Resource*)o->t);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g->cx->lpVtbl->Map(g->cx, (ID3D11Resource*)g->staging, 0, D3D11_MAP_READ, 0, &m))) return false;
    const int w = g->out_w[slot], h = g->out_h[slot];
    for (int y = 0; y < h; ++y) memcpy(out + (size_t)y * w, (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
    g->cx->lpVtbl->Unmap(g->cx, (ID3D11Resource*)g->staging, 0);
    return true;
}

void gr_design_uv(const GrDesign* g, int slot, float* u, float* v) {
    *u = *v = 1.0f;
    if (!g || slot < 0 || slot >= SLOTS || !g->out[slot].t) return;
    *u = (float)g->out_w[slot] / (float)g->out[slot].w;
    *v = (float)g->out_h[slot] / (float)g->out[slot].h;
}

size_t gr_design_rasterised(const GrDesign* g) { return g ? g->rasterised : 0; }
size_t gr_design_cached(const GrDesign* g) { return g ? g->masks.count / 2 : 0; }
