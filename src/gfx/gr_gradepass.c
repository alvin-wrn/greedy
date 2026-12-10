#include "gfx/gr_gradepass.h"
#include "gfx/gr_shader.h"
#include "scene/gr_grade.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PROBE_W    256
#define PROBE_RING 3
#define IMAGES     4

/* The three tone tables, then one by hue that holds what the pass needs as it is: the chroma's turn and gain
   as cos and sin, and the luma's lift. The hue axis and YCbCr are scene/gr_grade's.
   The picture is read at the mip level that fits where it is shown, so a UHD picture seen in a 1 000 pixel
   view is graded at HD and no mips are made after. */
static const char kHlsl[] =
"Texture2D<float4> src : register(t0);\n"
"Texture2D<float> lut : register(t1);\n"
"Texture1D<float4> hlut : register(t2);\n"
"SamplerState pt : register(s0);\n"
"SamplerState lin : register(s1);\n"
"SamplerState wrap : register(s2);\n"
"cbuffer G : register(b0) { float4 p; };\n"                      /* x: hue part on, y: saturation, z: the level read */
"struct VO { float4 pos : SV_Position; float2 uv : UV; };\n"
"VO vs(uint id : SV_VertexID) {\n"
"    VO o; float2 t = float2((id << 1) & 2, id & 2);\n"
"    o.uv = t; o.pos = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0); return o;\n"
"}\n"
"static const float N = 1024.0;\n"
"float tone(float x, float row) { return lut.SampleLevel(lin, float2(saturate(x) * ((N - 1.0) / N) + 0.5 / N, (row + 0.5) / 3.0), 0); }\n"
"float4 grade(float4 c) {\n"
"    float a = c.a;\n"
"    float3 rgb = a > 0.0 ? saturate(c.rgb / a) : 0.0;\n"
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
"    return float4(saturate(rgb) * a, a);\n"
"}\n"
"float4 ps(VO i) : SV_Target { return grade(src.SampleLevel(pt, i.uv, p.z)); }\n"
"float4 copy(VO i) : SV_Target { return src.SampleLevel(pt, i.uv, p.z); }\n";

typedef struct Image { ID3D11Texture2D* tex; ID3D11ShaderResourceView* srv; int w, h; } Image;

struct GrGradePass {
    GrBytecode vs_code, ps_code, copy_code;
    ID3D11Device* dev;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11PixelShader* copy;
    ID3D11SamplerState* samp[3];
    ID3D11Buffer* cb;
    ID3D11Texture2D* lut;                      /* 1024 x 3: red, green, blue */
    ID3D11ShaderResourceView* lut_srv;
    ID3D11Texture1D* hlut;                     /* 1024: cos and sin of the turn times the gain, the lift */
    ID3D11ShaderResourceView* hlut_srv;
    uint32_t lut_ver;
    bool lut_set;
    bool grading;                              /* the last run had tables: the probe's after is graded */
    float key[3];                              /* hue on, saturation, level of the last result */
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

GrGradePass* gr_gradepass_create(void) {
    GrGradePass* g = (GrGradePass*)calloc(1, sizeof *g);
    if (!g) return NULL;
    if (!gr_shader_compile(kHlsl, "vs", "vs_5_0", &g->vs_code) || !gr_shader_compile(kHlsl, "ps", "ps_5_0", &g->ps_code) ||
        !gr_shader_compile(kHlsl, "copy", "ps_5_0", &g->copy_code)) {
        gr_gradepass_destroy(g);
        return NULL;
    }
    return g;
}

static void release_result(GrGradePass* g) {
    GR_RELEASE(g->out_srv); GR_RELEASE(g->out_rtv); GR_RELEASE(g->out);
    g->ow = g->oh = 0;
    g->have = false;
}

static void release_probe(GrGradePass* g) {
    GR_RELEASE(g->probe_rtv); GR_RELEASE(g->probe);
    for (int i = 0; i < PROBE_RING; ++i) { GR_RELEASE(g->staging[i]); g->pending[i] = false; }
    g->pw = g->ph = 0;
}

void gr_gradepass_lost(GrGradePass* g) {
    if (!g) return;
    release_result(g);
    release_probe(g);
    for (int i = 0; i < IMAGES; ++i) { GR_RELEASE(g->img[i].srv); GR_RELEASE(g->img[i].tex); g->img[i].w = g->img[i].h = 0; }
    GR_RELEASE(g->lut_srv); GR_RELEASE(g->lut); GR_RELEASE(g->hlut_srv); GR_RELEASE(g->hlut); GR_RELEASE(g->cb);
    for (int i = 0; i < 3; ++i) GR_RELEASE(g->samp[i]);
    GR_RELEASE(g->copy); GR_RELEASE(g->ps); GR_RELEASE(g->vs);
    g->lut_set = false;
    g->last_in = NULL;
    g->dev = NULL;
}

void gr_gradepass_destroy(GrGradePass* g) {
    if (!g) return;
    gr_gradepass_lost(g);
    gr_bytecode_free(&g->vs_code); gr_bytecode_free(&g->ps_code); gr_bytecode_free(&g->copy_code);
    free(g->cpu);
    free(g);
}

static bool bind(GrGradePass* g, GrDevice* d) {
    if (g->dev == d->dev && g->vs) return true;
    gr_gradepass_lost(g);
    ID3D11Device* dv = d->dev;
    if (FAILED(dv->lpVtbl->CreateVertexShader(dv, g->vs_code.data, g->vs_code.size, NULL, &g->vs)) ||
        FAILED(dv->lpVtbl->CreatePixelShader(dv, g->ps_code.data, g->ps_code.size, NULL, &g->ps)) ||
        FAILED(dv->lpVtbl->CreatePixelShader(dv, g->copy_code.data, g->copy_code.size, NULL, &g->copy))) { gr_gradepass_lost(g); return false; }
    D3D11_SAMPLER_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_SAMPLER_DESC sl = sd;
    sl.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    D3D11_SAMPLER_DESC sw = sl;
    sw.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    D3D11_BUFFER_DESC bd = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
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
                      ID3D11ShaderResourceView* in, float hue, float sat, float level) {
    const float cb[4] = { hue, sat, level, 0 };
    cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)g->cb, 0, NULL, cb, 0, 0);
    cx->lpVtbl->OMSetRenderTargets(cx, 1, &rtv, NULL);
    cx->lpVtbl->RSSetViewports(cx, 1, &vp);
    cx->lpVtbl->RSSetState(cx, NULL);
    cx->lpVtbl->OMSetBlendState(cx, NULL, NULL, 0xFFFFFFFFu);
    cx->lpVtbl->IASetInputLayout(cx, NULL);
    cx->lpVtbl->IASetPrimitiveTopology(cx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cx->lpVtbl->VSSetShader(cx, g->vs, NULL, 0);
    cx->lpVtbl->PSSetShader(cx, ps, NULL, 0);
    ID3D11ShaderResourceView* srvs[3] = { in, g->lut_srv, g->hlut_srv };
    cx->lpVtbl->PSSetShaderResources(cx, 0, 3, srvs);
    cx->lpVtbl->PSSetSamplers(cx, 0, 3, g->samp);
    cx->lpVtbl->PSSetConstantBuffers(cx, 0, 1, &g->cb);
    cx->lpVtbl->Draw(cx, 3, 0);
    ID3D11ShaderResourceView* none[3] = { NULL, NULL, NULL };
    cx->lpVtbl->PSSetShaderResources(cx, 0, 3, none);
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
    if (g->have && g->last_in == in && g->last_frame == frame && !memcmp(key, g->key, sizeof key) && g->ow == ow && g->oh == oh) return g->out_srv;
    if (g->ow != ow || g->oh != oh) {
        release_result(g);
        if (!target(g->dev, ow, oh, &g->out, &g->out_rtv, &g->out_srv)) { release_result(g); return NULL; }
        g->ow = ow; g->oh = oh;
    }
    draw_into(g, cx, g->out_rtv, (D3D11_VIEWPORT){ 0, 0, (float)ow, (float)oh, 0, 1 }, g->ps, in, key[0], key[1], key[2]);
    memcpy(g->key, key, sizeof key);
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
    draw_into(g, cx, g->probe_rtv, (D3D11_VIEWPORT){ 0, 0, (float)sw, (float)sh, 0, 1 }, g->copy, in, 0, 1, (float)lv);
    draw_into(g, cx, g->probe_rtv, (D3D11_VIEWPORT){ 0, (float)sh, (float)sw, (float)sh, 0, 1 }, g->grading ? g->ps : g->copy, in,
              g->key[0], g->key[1], (float)lv);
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
