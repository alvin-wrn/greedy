#include "gfx/gr_gradepass.h"
#include "gfx/gr_shader.h"
#include "base/gr_hdr.h"
#include "base/gr_jobs.h"
#include "scene/gr_grade.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PROBE_W    256
#define PROBE_RING 3
#define IMAGES     4
#define SCR_N      4096

/* The three tone tables, then one by hue that holds what the pass needs as it is: the chroma's turn and gain
   as cos and sin, and the luma's lift. The hue axis and YCbCr are scene/gr_grade's.
   The picture is read at the mip level that fits where it is shown, so a UHD picture seen in a 1 000 pixel
   view is graded at HD and no mips are made after. */
static const char kHlsl[] =
"Texture2D<float4> src : register(t0);\n"
"Texture2D<float> lut : register(t1);\n"
"Texture1D<float4> hlut : register(t2);\n"
"Texture2D<float> scr : register(t3);\n"                         /* HDR: row 0 a PQ signal's light / 400 nits, row 1 the tone map's gain by the brightest channel's signal */
"SamplerState pt : register(s0);\n"
"SamplerState lin : register(s1);\n"
"SamplerState wrap : register(s2);\n"
"cbuffer G : register(b0) { float4 p; float4 q; };\n"            /* p.x: hue part on, y: saturation, z: the level read */
                                                                 /* q.x: HDR (scRGB in), y: its peak in nits, z: 1 = the PQ signal out, not the screen's */
"struct VO { float4 pos : SV_Position; float2 uv : UV; };\n"
"VO vs(uint id : SV_VertexID) {\n"
"    VO o; float2 t = float2((id << 1) & 2, id & 2);\n"
"    o.uv = t; o.pos = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0); return o;\n"
"}\n"
"static const float N = 1024.0;\n"
"float tone(float x, float row) { return lut.SampleLevel(lin, float2(saturate(x) * ((N - 1.0) / N) + 0.5 / N, (row + 0.5) / 3.0), 0); }\n"
/* base/gr_hdr's sums, the same here */
"float3 pq_enc(float3 n) { float3 ym = pow(saturate(n / 10000.0), 0.1593017578125);\n"
"    return pow((0.8359375 + 18.8515625 * ym) / (1.0 + 18.6875 * ym), 78.84375); }\n"

"float3 srgb(float3 v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055; }\n"
/* A PQ signal as an SDR screen shows it: its light and the tone map's gain from a table (PQ is monotonic, so
   the brightest channel's signal finds the gain), then sRGB */
"static const float SN = 4096.0;\n"
"float scr_at(float x, float row) { return scr.SampleLevel(lin, float2(saturate(x) * ((SN - 1.0) / SN) + 0.5 / SN, (row + 0.5) / 2.0), 0); }\n"
"float3 screen(float3 sig) {\n"
"    float3 n = float3(scr_at(sig.r, 0.0), scr_at(sig.g, 0.0), scr_at(sig.b, 0.0));\n"
"    n *= scr_at(max(sig.r, max(sig.g, sig.b)), 1.0);\n"
"    return srgb(saturate(n));\n"
"}\n"
/* Two builds of the same: SDR, and HDR (scRGB in), so neither pays for the other's sums */
"float3 signal_of(float4 c) {\n"                                 /* what the tables take */
"    float a = c.a;\n"
"#if HDR\n"
"    return pq_enc(max(a > 0.0 ? c.rgb / a : 0.0, 0.0) * 80.0);\n"
"#else\n"
"    return a > 0.0 ? saturate(c.rgb / a) : 0.0;\n"
"#endif\n"
"}\n"
"float3 out_of(float3 sig) {\n"
"#if HDR\n"
"    [branch] if (q.z < 0.5) return screen(sig);\n"
"#endif\n"
"    return sig;\n"
"}\n"
"float4 grade(float4 c) {\n"
"    float a = c.a;\n"
"    float3 rgb = signal_of(c);\n"
"    rgb = float3(tone(rgb.r, 0.0), tone(rgb.g, 1.0), tone(rgb.b, 2.0));\n"
"    if (p.x > 0.5) {\n"
"        float y = dot(rgb, float3(0.2126, 0.7152, 0.0722));\n"
"        float2 cc = float2((rgb.b - y) / 1.8556, (rgb.r - y) / 1.5748);\n"
"        float s = length(cc);\n"
"        float h = frac((atan2(cc.y, cc.x) - 1.79613) / 6.2831853);\n"
"        float4 k = hlut.SampleLevel(wrap, h + 0.5 / N, 0);\n"
"        cc = float2(cc.x * k.x - cc.y * k.y, cc.x * k.y + cc.y * k.x) * p.y;\n"
"        y += k.z * smoothstep(0.0, 0.08, s);\n"                  /* greys keep their brightness */
"        rgb = float3(y + 1.5748 * cc.y, y - 0.187324 * cc.x - 0.468124 * cc.y, y + 1.8556 * cc.x);\n"
"    }\n"
"    return float4(out_of(saturate(rgb)) * a, a);\n"
"}\n"
"float4 ps(VO i) : SV_Target { return grade(src.SampleLevel(pt, i.uv, p.z)); }\n"
"float4 copy(VO i) : SV_Target { float4 c = src.SampleLevel(pt, i.uv, p.z);\n"
"#if HDR\n"
"    return float4(out_of(signal_of(c)) * c.a, c.a);\n"
"#else\n"
"    return c;\n"
"#endif\n"
"}\n";

typedef struct Image { ID3D11Texture2D* tex; ID3D11ShaderResourceView* srv; int w, h; } Image;

struct GrGradePass {
    GrBytecode vs_code, ps_code[2], copy_code[2];  /* [1]: the HDR build */
    ID3D11Device* dev;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps_b[2];
    ID3D11PixelShader* copy_b[2];
    ID3D11PixelShader* ps;                     /* the builds for what is given now (gr_gradepass_signal) */
    ID3D11PixelShader* copy;
    ID3D11SamplerState* samp[3];
    ID3D11Buffer* cb;
    ID3D11Texture2D* lut;                      /* 1024 x 3: red, green, blue */
    ID3D11ShaderResourceView* lut_srv;
    ID3D11Texture1D* hlut;                     /* 1024: cos and sin of the turn times the gain, the lift */
    ID3D11ShaderResourceView* hlut_srv;
    ID3D11Texture2D* scr;                      /* HDR to the screen: 4096 x 2 (gr_gradepass.c's shader says what) */
    ID3D11ShaderResourceView* scr_srv;
    float scr_peak;
    uint32_t lut_ver;
    bool lut_set;
    bool grading;                              /* the last run had tables: the probe's after is graded */
    float key[3];                              /* hue on, saturation, level of the last result */
    bool hdr;                                  /* what the pictures given are (gr_gradepass_signal) */
    float peak;
    bool key_hdr;
    float key_peak;
    /* the plain picture (HDR shown with no grade) */
    ID3D11Texture2D* plain;
    ID3D11RenderTargetView* plain_rtv;
    ID3D11ShaderResourceView* plain_srv;
    int plw, plh;
    ID3D11ShaderResourceView* plain_in;
    uint64_t plain_frame;
    float plain_key[3];
    /* the result */
    ID3D11Texture2D* out;
    ID3D11RenderTargetView* out_rtv;
    ID3D11ShaderResourceView* out_srv;
    int ow, oh;
    ID3D11ShaderResourceView* last_in;
    uint64_t last_frame;
    bool have;
    /* the probe */
    ID3D11Texture2D* probe;
    ID3D11RenderTargetView* probe_rtv;
    ID3D11Texture2D* staging[PROBE_RING];
    bool pending[PROBE_RING];
    int ring;
    int pw, ph;
    uint32_t* cpu;
    size_t cpu_cap;
    Image img[IMAGES];
};

/* The shaders, compiled once for the process on a worker (tens of milliseconds: never on the window's
   thread), shared by every pass. 0 not started, 1 compiling, 2 ready, 3 failed. */
static GrBytecode    s_vs, s_ps[2], s_copy[2];
static volatile LONG s_state;

static void compile_all(void* arg) {
    (void)arg;
    static const char kSdr[] = "#define HDR 0\n", kHdr[] = "#define HDR 1\n";
    char* src[2] = { (char*)malloc(sizeof kSdr + sizeof kHlsl), (char*)malloc(sizeof kHdr + sizeof kHlsl) };
    bool ok = src[0] && src[1];
    if (ok) {
        memcpy(src[0], kSdr, sizeof kSdr - 1); memcpy(src[0] + sizeof kSdr - 1, kHlsl, sizeof kHlsl);
        memcpy(src[1], kHdr, sizeof kHdr - 1); memcpy(src[1] + sizeof kHdr - 1, kHlsl, sizeof kHlsl);
        ok = gr_shader_compile(src[0], "vs", "vs_5_0", &s_vs);
        for (int k = 0; ok && k < 2; ++k)
            ok = gr_shader_compile(src[k], "ps", "ps_5_0", &s_ps[k]) && gr_shader_compile(src[k], "copy", "ps_5_0", &s_copy[k]);
    }
    free(src[0]);
    free(src[1]);
    MemoryBarrier();
    InterlockedExchange(&s_state, ok ? 2 : 3);
}

void gr_gradepass_warm(void) {
    if (InterlockedCompareExchange(&s_state, 1, 0) != 0) return;
    if (!gr_jobs_run(compile_all, NULL)) compile_all(NULL);      /* no workers (a test): here */
}

GrGradePass* gr_gradepass_create(void) {
    gr_gradepass_warm();
    if (s_state != 2) return NULL;                            /* not yet: the caller shows the picture as it is */
    MemoryBarrier();
    GrGradePass* g = (GrGradePass*)calloc(1, sizeof *g);
    if (!g) return NULL;
    g->vs_code = s_vs;                                        /* shared: never freed by a pass */
    for (int k = 0; k < 2; ++k) { g->ps_code[k] = s_ps[k]; g->copy_code[k] = s_copy[k]; }
    return g;
}

static void release_result(GrGradePass* g) {
    GR_RELEASE(g->out_srv); GR_RELEASE(g->out_rtv); GR_RELEASE(g->out);
    g->ow = g->oh = 0;
    g->have = false;
}

static void release_plain(GrGradePass* g) {
    GR_RELEASE(g->plain_srv); GR_RELEASE(g->plain_rtv); GR_RELEASE(g->plain);
    g->plw = g->plh = 0;
    g->plain_in = NULL;
}

static void release_probe(GrGradePass* g) {
    GR_RELEASE(g->probe_rtv); GR_RELEASE(g->probe);
    for (int i = 0; i < PROBE_RING; ++i) { GR_RELEASE(g->staging[i]); g->pending[i] = false; }
    g->pw = g->ph = 0;
}

void gr_gradepass_lost(GrGradePass* g) {
    if (!g) return;
    release_result(g);
    release_plain(g);
    release_probe(g);
    for (int i = 0; i < IMAGES; ++i) { GR_RELEASE(g->img[i].srv); GR_RELEASE(g->img[i].tex); g->img[i].w = g->img[i].h = 0; }
    GR_RELEASE(g->lut_srv); GR_RELEASE(g->lut); GR_RELEASE(g->hlut_srv); GR_RELEASE(g->hlut); GR_RELEASE(g->cb);
    GR_RELEASE(g->scr_srv); GR_RELEASE(g->scr);
    g->scr_peak = 0.0f;
    for (int i = 0; i < 3; ++i) GR_RELEASE(g->samp[i]);
    for (int k = 0; k < 2; ++k) { GR_RELEASE(g->copy_b[k]); GR_RELEASE(g->ps_b[k]); }
    g->copy = NULL; g->ps = NULL;
    GR_RELEASE(g->vs);
    g->lut_set = false;
    g->last_in = NULL;
    g->dev = NULL;
}

void gr_gradepass_destroy(GrGradePass* g) {
    if (!g) return;
    gr_gradepass_lost(g);
    free(g->cpu);
    free(g);
}

static bool bind(GrGradePass* g, GrDevice* d) {
    if (g->dev == d->dev && g->vs) {
        g->ps = g->ps_b[g->hdr];
        g->copy = g->copy_b[g->hdr];
        return true;
    }
    gr_gradepass_lost(g);
    ID3D11Device* dv = d->dev;
    bool made = SUCCEEDED(dv->lpVtbl->CreateVertexShader(dv, g->vs_code.data, g->vs_code.size, NULL, &g->vs));
    for (int k = 0; made && k < 2; ++k)
        made = SUCCEEDED(dv->lpVtbl->CreatePixelShader(dv, g->ps_code[k].data, g->ps_code[k].size, NULL, &g->ps_b[k])) &&
               SUCCEEDED(dv->lpVtbl->CreatePixelShader(dv, g->copy_code[k].data, g->copy_code[k].size, NULL, &g->copy_b[k]));
    if (!made) { gr_gradepass_lost(g); return false; }
    g->ps = g->ps_b[g->hdr];
    g->copy = g->copy_b[g->hdr];
    D3D11_SAMPLER_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_SAMPLER_DESC sl = sd;
    sl.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    D3D11_SAMPLER_DESC sw = sl;
    sw.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    D3D11_BUFFER_DESC bd = { 32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = GR_LUT_N; td.Height = 3; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_TEXTURE1D_DESC hd = { GR_LUT_N, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
    if (FAILED(dv->lpVtbl->CreateSamplerState(dv, &sd, &g->samp[0])) || FAILED(dv->lpVtbl->CreateSamplerState(dv, &sl, &g->samp[1])) ||
        FAILED(dv->lpVtbl->CreateSamplerState(dv, &sw, &g->samp[2])) || FAILED(dv->lpVtbl->CreateBuffer(dv, &bd, NULL, &g->cb)) ||
        FAILED(dv->lpVtbl->CreateTexture2D(dv, &td, NULL, &g->lut)) ||
        FAILED(dv->lpVtbl->CreateShaderResourceView(dv, (ID3D11Resource*)g->lut, NULL, &g->lut_srv)) ||
        FAILED(dv->lpVtbl->CreateTexture1D(dv, &hd, NULL, &g->hlut)) ||
        FAILED(dv->lpVtbl->CreateShaderResourceView(dv, (ID3D11Resource*)g->hlut, NULL, &g->hlut_srv))) { gr_gradepass_lost(g); return false; }
    td.Width = SCR_N; td.Height = 2;
    if (FAILED(dv->lpVtbl->CreateTexture2D(dv, &td, NULL, &g->scr)) ||
        FAILED(dv->lpVtbl->CreateShaderResourceView(dv, (ID3D11Resource*)g->scr, NULL, &g->scr_srv))) { gr_gradepass_lost(g); return false; }
    g->dev = dv;
    return true;
}

/* A texture to draw into and read from */
static bool target(ID3D11Device* dv, int w, int h, ID3D11Texture2D** tex, ID3D11RenderTargetView** rtv, ID3D11ShaderResourceView** srv) {
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dv->lpVtbl->CreateTexture2D(dv, &td, NULL, tex))) return false;
    if (FAILED(dv->lpVtbl->CreateRenderTargetView(dv, (ID3D11Resource*)*tex, NULL, rtv))) return false;
    if (srv && FAILED(dv->lpVtbl->CreateShaderResourceView(dv, (ID3D11Resource*)*tex, NULL, srv))) return false;
    return true;
}

static void draw_into(GrGradePass* g, ID3D11DeviceContext* cx, ID3D11RenderTargetView* rtv, D3D11_VIEWPORT vp, ID3D11PixelShader* ps,
                      ID3D11ShaderResourceView* in, float hue, float sat, float level, float signal_out) {
    const float cb[8] = { hue, sat, level, 0, g->hdr ? 1.0f : 0.0f, fmaxf(g->peak, 100.0f), signal_out, 0 };
    cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)g->cb, 0, NULL, cb, 0, 0);
    cx->lpVtbl->OMSetRenderTargets(cx, 1, &rtv, NULL);
    cx->lpVtbl->RSSetViewports(cx, 1, &vp);
    cx->lpVtbl->RSSetState(cx, NULL);
    cx->lpVtbl->OMSetBlendState(cx, NULL, NULL, 0xFFFFFFFFu);
    cx->lpVtbl->IASetInputLayout(cx, NULL);
    cx->lpVtbl->IASetPrimitiveTopology(cx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cx->lpVtbl->VSSetShader(cx, g->vs, NULL, 0);
    cx->lpVtbl->PSSetShader(cx, ps, NULL, 0);
    if (g->hdr && g->scr_peak != g->peak) {
        /* The screen's table for this peak: base/gr_hdr's sums, sampled where the card will read them */
        static float t[SCR_N * 2];
        for (int i = 0; i < SCR_N; ++i) {
            const float s = (float)i / (SCR_N - 1), n = gr_pq_decode(s);
            t[i] = n / GR_HDR_SDR_FIT_NITS;
            const float e = gr_pq_decode(gr_eetf(s, fmaxf(g->peak, 100.0f), GR_HDR_SDR_FIT_NITS));
            t[SCR_N + i] = n > 0.0f ? e / n : 1.0f;
        }
        cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)g->scr, 0, NULL, t, SCR_N * sizeof(float), 0);
        g->scr_peak = g->peak;
    }
    ID3D11ShaderResourceView* srvs[4] = { in, g->lut_srv, g->hlut_srv, g->scr_srv };
    cx->lpVtbl->PSSetShaderResources(cx, 0, 4, srvs);
    cx->lpVtbl->PSSetSamplers(cx, 0, 3, g->samp);
    cx->lpVtbl->PSSetConstantBuffers(cx, 0, 1, &g->cb);
    cx->lpVtbl->Draw(cx, 3, 0);
    ID3D11ShaderResourceView* none[4] = { NULL, NULL, NULL, NULL };
    cx->lpVtbl->PSSetShaderResources(cx, 0, 4, none);
    ID3D11RenderTargetView* nort = NULL;
    cx->lpVtbl->OMSetRenderTargets(cx, 1, &nort, NULL);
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

static void upload_tables(GrGradePass* g, ID3D11DeviceContext* cx, const float* luts) {
    cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)g->lut, 0, NULL, luts, GR_LUT_N * sizeof(float), 0);
    static float h[GR_LUT_N * 4];
    const float* hh = luts + 3 * GR_LUT_N;
    const float* hs = luts + 4 * GR_LUT_N;
    const float* hl = luts + 5 * GR_LUT_N;
    for (int i = 0; i < GR_LUT_N; ++i) {
        const float turn = (hh[i] - 0.5f) * 6.28318530718f, gain = hs[i] * 2.0f;
        h[i * 4 + 0] = cosf(turn) * gain;
        h[i * 4 + 1] = sinf(turn) * gain;
        h[i * 4 + 2] = hl[i] - 0.5f;
        h[i * 4 + 3] = 0.0f;
    }
    static uint16_t hf[GR_LUT_N * 4];
    for (int i = 0; i < GR_LUT_N * 4; ++i) hf[i] = half_of(h[i]);
    cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)g->hlut, 0, NULL, hf, 0, 0);
}

ID3D11ShaderResourceView* gr_gradepass_run(GrGradePass* g, GrDevice* d, ID3D11ShaderResourceView* in, int w, int h, int level, uint64_t frame,
                                           const float* luts, uint32_t tables_ver, bool hue, float saturation) {
    if (g && !luts) { g->have = false; g->grading = false; return NULL; }
    if (!g || !in || w <= 0 || h <= 0 || !bind(g, d)) return NULL;
    ID3D11DeviceContext* cx = d->ctx;
    if (!g->lut_set || tables_ver != g->lut_ver) {
        upload_tables(g, cx, luts);
        g->lut_ver = tables_ver;
        g->lut_set = true;
        g->have = false;
    }
    g->grading = true;
    level = GR_CLAMP(level, 0, 15);
    const int ow = GR_MAX(1, w >> level), oh = GR_MAX(1, h >> level);
    const float key[3] = { hue ? 1.0f : 0.0f, saturation, (float)level };
    if (g->have && g->last_in == in && g->last_frame == frame && !memcmp(key, g->key, sizeof key) && g->ow == ow && g->oh == oh &&
        g->key_hdr == g->hdr && g->key_peak == g->peak) return g->out_srv;
    if (g->ow != ow || g->oh != oh) {
        release_result(g);
        if (!target(g->dev, ow, oh, &g->out, &g->out_rtv, &g->out_srv)) { release_result(g); return NULL; }
        g->ow = ow; g->oh = oh;
    }
    draw_into(g, cx, g->out_rtv, (D3D11_VIEWPORT){ 0, 0, (float)ow, (float)oh, 0, 1 }, g->ps, in, key[0], key[1], key[2], 0.0f);
    memcpy(g->key, key, sizeof key);
    g->key_hdr = g->hdr;
    g->key_peak = g->peak;
    g->last_in = in;
    g->last_frame = frame;
    g->have = true;
    return g->out_srv;
}

bool gr_gradepass_probe(GrGradePass* g, GrDevice* d, ID3D11ShaderResourceView* in, int w, int h,
                        const uint32_t** before, const uint32_t** after, int* pw, int* ph) {
    if (!g || !in || w <= 0 || h <= 0 || !bind(g, d)) return false;
    ID3D11DeviceContext* cx = d->ctx;
    /* The picture's own mip level that is at most PROBE_W wide: every pixel of it is an average, none skipped */
    int lv = 0;
    while ((w >> lv) > PROBE_W && lv < 15) lv++;
    const int sw = GR_MAX(1, w >> lv), sh = GR_MAX(1, h >> lv);
    if (sw != g->pw || sh != g->ph) {
        release_probe(g);
        if (!target(g->dev, sw, sh * 2, &g->probe, &g->probe_rtv, NULL)) { release_probe(g); return false; }
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = (UINT)sw; td.Height = (UINT)(sh * 2); td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (int i = 0; i < PROBE_RING; ++i) if (FAILED(g->dev->lpVtbl->CreateTexture2D(g->dev, &td, NULL, &g->staging[i]))) { release_probe(g); return false; }
        g->pw = sw; g->ph = sh;
    }
    /* Before on top, after below (graded from the same pixels); then into the ring */
    draw_into(g, cx, g->probe_rtv, (D3D11_VIEWPORT){ 0, 0, (float)sw, (float)sh, 0, 1 }, g->copy, in, 0, 1, (float)lv, 1.0f);
    draw_into(g, cx, g->probe_rtv, (D3D11_VIEWPORT){ 0, (float)sh, (float)sw, (float)sh, 0, 1 }, g->grading ? g->ps : g->copy, in,
              g->key[0], g->key[1], (float)lv, 1.0f);
    const int at = g->ring;
    cx->lpVtbl->CopyResource(cx, (ID3D11Resource*)g->staging[at], (ID3D11Resource*)g->probe);
    g->pending[at] = true;
    g->ring = (g->ring + 1) % PROBE_RING;
    /* The oldest copy the card has finished: never a wait */
    bool got = false;
    for (int k = 1; k < PROBE_RING && !got; ++k) {
        const int i = (at + k) % PROBE_RING;           /* oldest first */
        if (!g->pending[i]) continue;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(cx->lpVtbl->Map(cx, (ID3D11Resource*)g->staging[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) continue;
        const size_t need = (size_t)sw * sh * 2;
        if (need > g->cpu_cap) { uint32_t* n = (uint32_t*)realloc(g->cpu, need * 4); if (n) { g->cpu = n; g->cpu_cap = need; } }
        if (need <= g->cpu_cap) {
            for (int y = 0; y < sh * 2; ++y) memcpy(g->cpu + (size_t)y * sw, (const char*)m.pData + (size_t)y * m.RowPitch, (size_t)sw * 4);
            got = true;
        }
        cx->lpVtbl->Unmap(cx, (ID3D11Resource*)g->staging[i], 0);
        g->pending[i] = false;
    }
    if (!got) return false;
    *before = g->cpu;
    *after = g->cpu + (size_t)sw * sh;
    *pw = sw;
    *ph = sh;
    return true;
}
void gr_gradepass_signal(GrGradePass* g, bool hdr, float peak_nits) {
    if (!g) return;
    g->hdr = hdr;
    g->peak = hdr ? GR_CLAMP(peak_nits, 100.0f, 10000.0f) : 0.0f;
}

ID3D11ShaderResourceView* gr_gradepass_plain(GrGradePass* g, GrDevice* d, ID3D11ShaderResourceView* in, int w, int h, int level, uint64_t frame) {
    if (!g || !g->hdr || !in || w <= 0 || h <= 0 || !bind(g, d)) return NULL;
    level = GR_CLAMP(level, 0, 15);
    const int ow = GR_MAX(1, w >> level), oh = GR_MAX(1, h >> level);
    const float key[3] = { (float)level, g->peak, 1.0f };
    if (g->plain_in == in && g->plain_frame == frame && !memcmp(key, g->plain_key, sizeof key) && g->plw == ow && g->plh == oh) return g->plain_srv;
    if (g->plw != ow || g->plh != oh) {
        release_plain(g);
        if (!target(g->dev, ow, oh, &g->plain, &g->plain_rtv, &g->plain_srv)) { release_plain(g); return NULL; }
        g->plw = ow; g->plh = oh;
    }
    draw_into(g, d->ctx, g->plain_rtv, (D3D11_VIEWPORT){ 0, 0, (float)ow, (float)oh, 0, 1 }, g->copy, in, 0, 1, (float)level, 0.0f);
    g->plain_in = in;
    g->plain_frame = frame;
    memcpy(g->plain_key, key, sizeof key);
    return g->plain_srv;
}

ID3D11ShaderResourceView* gr_gradepass_image(GrGradePass* g, GrDevice* d, int slot, const uint32_t* bgra, int w, int h) {
    if (!g || slot < 0 || slot >= IMAGES || w <= 0 || h <= 0 || !bind(g, d)) return NULL;
    Image* im = &g->img[slot];
    if (im->w != w || im->h != h) {
        GR_RELEASE(im->srv); GR_RELEASE(im->tex);
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g->dev->lpVtbl->CreateTexture2D(g->dev, &td, NULL, &im->tex)) ||
            FAILED(g->dev->lpVtbl->CreateShaderResourceView(g->dev, (ID3D11Resource*)im->tex, NULL, &im->srv))) { GR_RELEASE(im->tex); return NULL; }
        im->w = w; im->h = h;
    }
    d->ctx->lpVtbl->UpdateSubresource(d->ctx, (ID3D11Resource*)im->tex, 0, NULL, bgra, (UINT)w * 4, 0);
    return im->srv;
}
