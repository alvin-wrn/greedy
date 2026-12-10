#include "gfx/gr_canvas.h"
#include "base/gr_log.h"
#include "base/gr_vec.h"
#include "gfx/gr_shader.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { KIND_BOX = 0, KIND_MASK = 1, KIND_LINE = 2, KIND_IMAGE = 3, KIND_GRAD = 4 };

typedef struct Shape {          /* one instance: 56 bytes */
    float    rect[4];           /* x y w h; a line: x0 y0 x1 y1 */
    float    uv[4];             /* atlas pixels: x y w h */
    GrColor  color, border_color;
    float    p[4];              /* radius or half width, border, kind, unused */
} Shape;

/* Shapes drawn together: one clip, and at most one picture (a texture of someone else's, alive until the frame ends) */
typedef struct Batch { uint32_t first, count; GrRectI clip; ID3D11ShaderResourceView* img; } Batch;

typedef struct FrameCB { float inv_size[2]; float atlas_inv[2]; } FrameCB;

struct GrCanvas {
    GR_VEC(Shape) shapes;
    GR_VEC(Batch) batches;
    GrRectI       clip;          /* the clip asked for */
    GrRectI       damage;        /* what this frame draws again */
    GrRectI       cut;           /* clip and damage together: nothing outside it is drawn */
    int           w, h;
    size_t        last_count, culled, last_culled;
    GrAtlas       atlas;
    uint32_t      atlas_gen_at_begin;
    uint32_t      serial;
    GrBytecode    vs, ps;

    GrDevice*                 dev;      /* bound device, or NULL */
    ID3D11VertexShader*       vsh;
    ID3D11PixelShader*        psh;
    ID3D11InputLayout*        layout;
    ID3D11Buffer*             inst;
    size_t                    inst_cap;
    ID3D11Buffer*             cb;
    ID3D11BlendState*         blend;
    ID3D11RasterizerState*    raster;
    ID3D11SamplerState*       sampler;
    ID3D11SamplerState*       smooth;     /* pictures: trilinear, from their mip levels */
    ID3D11Texture2D*          tex;
    ID3D11ShaderResourceView* srv;
    int                       tex_size;
    GrCanvasTarget            own;        /* the last image, kept between frames */
    GrCanvasTarget*           t;          /* the target in use: own, or a window's */
};

static const char kHlsl[] =
"cbuffer Frame : register(b0) { float2 inv_size; float2 atlas_inv; };\n"
"Texture2D<float> atlas : register(t0);\n"
"Texture2D<float4> img : register(t1);\n"
"SamplerState pt : register(s0);\n"
"SamplerState lin : register(s1);\n"
"struct In { float4 rect : RECT; float4 uv : UV; float4 col : COLOR0; float4 bcol : COLOR1; float4 p : PARAMS; uint vid : SV_VertexID; };\n"
"struct Out { float4 pos : SV_Position; float2 uv : UV; nointerpolation float4 col : COLOR0;\n"
"             nointerpolation float4 bcol : COLOR1; nointerpolation float4 rect : RECT; nointerpolation float4 p : PARAMS; };\n"
"Out vs(In i) {\n"
"    Out o;\n"
"    float2 c = float2(i.vid & 1, i.vid >> 1);\n"
"    float2 lo, hi;\n"
"    if (i.p.z > 2.5) { lo = i.rect.xy; hi = i.rect.xy + i.rect.zw; }\n"
"    else if (i.p.z > 1.5) { float pad = i.p.x + 1.0; lo = min(i.rect.xy, i.rect.zw) - pad; hi = max(i.rect.xy, i.rect.zw) + pad; }\n"
"    else if (i.p.z > 0.5) { lo = i.rect.xy; hi = i.rect.xy + i.rect.zw; }\n"
"    else { lo = i.rect.xy - 1.0; hi = i.rect.xy + i.rect.zw + 1.0; }\n"
"    float2 px = lerp(lo, hi, c);\n"
"    o.pos = float4(px * inv_size * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
"    o.uv = i.p.z > 3.5 ? c : i.p.z > 2.5 ? i.uv.xy + c * i.uv.zw : (i.uv.xy + (px - i.rect.xy)) * atlas_inv;\n"
"    o.col = i.col; o.bcol = i.bcol; o.rect = i.rect; o.p = i.p;\n"
"    return o;\n"
"}\n"
"float box(float2 p, float2 h, float r) { float2 q = abs(p) - h + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }\n"
"float4 ps(Out i) : SV_Target {\n"
"    float4 c = float4(i.col.rgb * i.col.a, i.col.a);\n"
"    if (i.p.z > 3.5) {\n"
"        float4 b = float4(i.bcol.rgb * i.bcol.a, i.bcol.a);\n"
"        float4 g = lerp(c, b, i.p.w > 1.5 ? i.uv.y : i.uv.x);\n"
"        if (i.p.w > 0.5 && i.p.w < 1.5) g.rgb *= 1.0 - i.uv.y;\n"
"        float2 gh = i.rect.zw * 0.5;\n"
"        return g * saturate(0.5 - box(i.pos.xy - (i.rect.xy + gh), gh, min(i.p.x, min(gh.x, gh.y))));\n"
"    }\n"
"    if (i.p.z > 2.5) return (i.p.w > 0.5 ? img.Sample(pt, i.uv) : img.Sample(lin, i.uv)) * i.col.a;\n"
"    if (i.p.z > 1.5) {\n"
"        float2 a = i.rect.xy, pa = i.pos.xy - a, ba = i.rect.zw - a;\n"
"        float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6));\n"
"        return c * saturate(i.p.x + 0.5 - length(pa - ba * h));\n"
"    }\n"
"    if (i.p.z > 0.5) return c * atlas.Sample(pt, i.uv);\n"
"    float2 hs = i.rect.zw * 0.5;\n"
"    float d = box(i.pos.xy - (i.rect.xy + hs), hs, min(i.p.x, min(hs.x, hs.y)));\n"
"    float4 f = c;\n"
"    if (i.p.y > 0.0) { float4 b = float4(i.bcol.rgb * i.bcol.a, i.bcol.a); f = lerp(b, c, saturate(0.5 - d - i.p.y)); }\n"
"    return f * saturate(0.5 - d);\n"
"}\n";

GrCanvas* gr_canvas_create(void) {
    GrCanvas* c = (GrCanvas*)calloc(1, sizeof *c);
    if (!c) return NULL;
    if (!gr_atlas_init(&c->atlas, 1024) ||
        !gr_shader_compile(kHlsl, "vs", "vs_5_0", &c->vs) ||
        !gr_shader_compile(kHlsl, "ps", "ps_5_0", &c->ps)) {
        gr_canvas_destroy(c);
        return NULL;
    }
    return c;
}

void gr_canvas_destroy(GrCanvas* c) {
    if (!c) return;
    gr_canvas_unbind(c);
    gr_vec_free(&c->shapes);
    gr_vec_free(&c->batches);
    gr_atlas_free(&c->atlas);
    gr_bytecode_free(&c->vs);
    gr_bytecode_free(&c->ps);
    free(c);
}

void gr_canvas_unbind(GrCanvas* c) {
    gr_canvas_target_free(&c->own);
    GR_RELEASE(c->srv);
    GR_RELEASE(c->tex);
    GR_RELEASE(c->smooth);
    GR_RELEASE(c->sampler);
    GR_RELEASE(c->raster);
    GR_RELEASE(c->blend);
    GR_RELEASE(c->cb);
    GR_RELEASE(c->inst);
    GR_RELEASE(c->layout);
    GR_RELEASE(c->psh);
    GR_RELEASE(c->vsh);
    c->inst_cap = 0;
    c->tex_size = 0;
    c->dev = NULL;
}

bool gr_canvas_bind(GrCanvas* c, GrDevice* d) {
    gr_canvas_unbind(c);
    ID3D11Device* dv = d->dev;
    static const D3D11_INPUT_ELEMENT_DESC el[] = {
        { "RECT",   0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "UV",     0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "COLOR",  0, DXGI_FORMAT_B8G8R8A8_UNORM,     0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "COLOR",  1, DXGI_FORMAT_B8G8R8A8_UNORM,     0, 36, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "PARAMS", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
    };
    D3D11_BUFFER_DESC cbd = { sizeof(FrameCB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_BLEND_DESC bd;
    memset(&bd, 0, sizeof bd);
    bd.RenderTarget[0].BlendEnable = TRUE;                       /* premultiplied alpha */
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_RASTERIZER_DESC rd;
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE;
    rd.DepthClipEnable = TRUE;
    D3D11_SAMPLER_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_SAMPLER_DESC sm = sd;
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;

    if (FAILED(dv->lpVtbl->CreateVertexShader(dv, c->vs.data, c->vs.size, NULL, &c->vsh)) ||
        FAILED(dv->lpVtbl->CreatePixelShader(dv, c->ps.data, c->ps.size, NULL, &c->psh)) ||
        FAILED(dv->lpVtbl->CreateInputLayout(dv, el, (UINT)GR_COUNT(el), c->vs.data, c->vs.size, &c->layout)) ||
        FAILED(dv->lpVtbl->CreateBuffer(dv, &cbd, NULL, &c->cb)) ||
        FAILED(dv->lpVtbl->CreateBlendState(dv, &bd, &c->blend)) ||
        FAILED(dv->lpVtbl->CreateRasterizerState(dv, &rd, &c->raster)) ||
        FAILED(dv->lpVtbl->CreateSamplerState(dv, &sd, &c->sampler)) ||
        FAILED(dv->lpVtbl->CreateSamplerState(dv, &sm, &c->smooth))) {
        gr_log("Canvas   could not make its GPU objects");
        gr_canvas_unbind(c);
        return false;
    }
    c->dev = d;
    c->atlas.resized = true;                   /* the texture is made again on the next frame */
    return true;
}

GrAtlas* gr_canvas_atlas(GrCanvas* c) { return &c->atlas; }

void gr_canvas_target(GrCanvas* c, GrCanvasTarget* t) { c->t = t ? t : &c->own; }

void gr_canvas_target_free(GrCanvasTarget* t) {
    GR_RELEASE(t->rtv);
    GR_RELEASE(t->surf);
    t->w = t->h = 0;
}

static GrRectI intersect(GrRectI a, GrRectI b) {
    GrRectI r = { GR_MAX(a.x0, b.x0), GR_MAX(a.y0, b.y0), GR_MIN(a.x1, b.x1), GR_MIN(a.y1, b.y1) };
    return r;
}

static void push(GrCanvas* c, const Shape* s);

void gr_canvas_begin(GrCanvas* c, int w, int h, GrRectI damage, GrColor clear) {
    gr_vec_clear(&c->shapes);
    gr_vec_clear(&c->batches);
    c->w = w;
    c->h = h;
    c->serial++;
    const GrRectI all = { 0, 0, w, h };
    /* A new or resized surface holds no image yet: all of it is drawn */
    if (!c->t) c->t = &c->own;
    const bool fresh = !c->t->surf || c->t->w != w || c->t->h != h;
    c->damage = (gr_recti_empty(damage) || fresh) ? all : intersect(damage, all);
    c->clip = all;
    c->cut = c->damage;
    c->culled = 0;
    c->atlas_gen_at_begin = c->atlas.generation;
    /* The damaged area starts from the background: only it is cleared, the rest keeps the last image */
    Shape bg = { { (float)c->damage.x0, (float)c->damage.y0, (float)(c->damage.x1 - c->damage.x0), (float)(c->damage.y1 - c->damage.y0) },
                 { 0, 0, 0, 0 }, clear | 0xFF000000u, 0, { 0, 0, KIND_BOX, 0 } };
    push(c, &bg);
}

void gr_canvas_clip(GrCanvas* c, GrRectI clip) {
    c->clip = gr_recti_empty(clip) ? (GrRectI){ 0, 0, c->w, c->h } : clip;
    c->cut = intersect(c->clip, c->damage);
}

GrRectI gr_canvas_clip_push(GrCanvas* c, GrRectI clip) {
    const GrRectI prev = c->clip;
    GrRectI r = intersect(clip, c->clip);
    if (gr_recti_empty(r)) r = (GrRectI){ c->clip.x0, c->clip.y0, c->clip.x0, c->clip.y0 };   /* nothing, not everything */
    c->clip = r;
    c->cut = intersect(c->clip, c->damage);
    return prev;
}

GrRectI gr_canvas_cut(const GrCanvas* c) { return c->cut; }
uint32_t gr_canvas_serial(const GrCanvas* c) { return c->serial; }

bool gr_canvas_visible(const GrCanvas* c, GrRectF r) {
    GrRectI b = gr_recti_of(r);
    return !gr_recti_empty(intersect(b, c->cut));
}

/* The pixels a shape can touch */
static GrRectI bounds(const Shape* s) {
    float x0, y0, x1, y1;
    if (s->p[2] > 1.5f && s->p[2] < 2.5f) {
        float pad = s->p[0] + 1.0f;
        x0 = GR_MIN(s->rect[0], s->rect[2]) - pad; x1 = GR_MAX(s->rect[0], s->rect[2]) + pad;
        y0 = GR_MIN(s->rect[1], s->rect[3]) - pad; y1 = GR_MAX(s->rect[1], s->rect[3]) + pad;
    } else {
        float pad = s->p[2] > 0.5f ? 0.0f : 1.0f;
        x0 = s->rect[0] - pad; y0 = s->rect[1] - pad;
        x1 = s->rect[0] + s->rect[2] + pad; y1 = s->rect[1] + s->rect[3] + pad;
    }
    GrRectI r = { (int)floorf(x0), (int)floorf(y0), (int)ceilf(x1), (int)ceilf(y1) };
    return r;
}

static void push_img(GrCanvas* c, const Shape* s, ID3D11ShaderResourceView* img) {
    if (gr_recti_empty(intersect(bounds(s), c->cut))) { c->culled++; return; }   /* not seen: not drawn */
    Batch* b = c->batches.count ? &c->batches.items[c->batches.count - 1] : NULL;
    /* Other shapes don't look at the picture: only another picture starts a batch */
    if (!b || memcmp(&b->clip, &c->cut, sizeof c->cut) != 0 || (img && b->img && b->img != img)) {
        Batch nb = { (uint32_t)c->shapes.count, 0, c->cut, NULL };
        if (!gr_vec_push(&c->batches, nb)) return;
        b = &c->batches.items[c->batches.count - 1];
    }
    if (img) b->img = img;
    if (gr_vec_push(&c->shapes, *s)) b->count++;
}

static void push(GrCanvas* c, const Shape* s) { push_img(c, s, NULL); }

static void image(GrCanvas* c, GrRectF r, ID3D11ShaderResourceView* srv, GrRectF uv, float alpha, bool sharp) {
    if (!srv || r.w <= 0.0f || r.h <= 0.0f || alpha <= 0.0f) return;
    const uint32_t a = (uint32_t)(GR_CLAMP(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    Shape s = { { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.w, uv.h }, (a << 24) | 0xFFFFFFu, 0, { 0, 0, KIND_IMAGE, sharp ? 1.0f : 0.0f } };
    push_img(c, &s, srv);
}

void gr_canvas_image(GrCanvas* c, GrRectF r, ID3D11ShaderResourceView* srv, GrRectF uv, float alpha) { image(c, r, srv, uv, alpha, false); }
void gr_canvas_image_sharp(GrCanvas* c, GrRectF r, ID3D11ShaderResourceView* srv, GrRectF uv, float alpha) { image(c, r, srv, uv, alpha, true); }
void gr_canvas_frame(GrCanvas* c, GrRectF r, GrColor fill, float radius, float border, GrColor border_color) {
    if (r.w <= 0.0f || r.h <= 0.0f || (!(fill >> 24) && (border <= 0.0f || !(border_color >> 24)))) return;
    Shape s = { { r.x, r.y, r.w, r.h }, { 0, 0, 0, 0 }, fill, border_color, { radius, border, KIND_BOX, 0 } };
    push(c, &s);
}

void gr_canvas_rect(GrCanvas* c, GrRectF r, GrColor fill, float radius) {
    gr_canvas_frame(c, r, fill, radius, 0.0f, 0);
}

void gr_canvas_gradient(GrCanvas* c, GrRectF r, GrColor from, GrColor to, float radius, GrGradMode mode) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    Shape s = { { r.x, r.y, r.w, r.h }, { 0, 0, 0, 0 }, from, to, { radius, 0, KIND_GRAD, (float)mode } };
    push(c, &s);
}

void gr_canvas_line(GrCanvas* c, float x0, float y0, float x1, float y1, float width, GrColor color) {
    if (!(color >> 24)) return;
    Shape s = { { x0, y0, x1, y1 }, { 0, 0, 0, 0 }, color, 0, { width * 0.5f, 0, KIND_LINE, 0 } };
    push(c, &s);
}

void gr_canvas_mask(GrCanvas* c, int x, int y, GrAtlasSlot a, GrColor color) {
    if (!a.w || !a.h || !(color >> 24)) return;
    Shape s = { { (float)x, (float)y, (float)a.w, (float)a.h }, { (float)a.x, (float)a.y, (float)a.w, (float)a.h },
                color, 0, { 0, 0, KIND_MASK, 0 } };
    push(c, &s);
}

static bool sync_atlas(GrCanvas* c) {
    ID3D11Device* dv = c->dev->dev;
    ID3D11DeviceContext* cx = c->dev->ctx;
    GrAtlas* a = &c->atlas;
    if (a->resized || !c->tex || c->tex_size != a->size) {
        GR_RELEASE(c->srv);
        GR_RELEASE(c->tex);
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = td.Height = (UINT)a->size;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init = { a->pixels, (UINT)a->size, 0 };
        if (FAILED(dv->lpVtbl->CreateTexture2D(dv, &td, &init, &c->tex)) ||
            FAILED(dv->lpVtbl->CreateShaderResourceView(dv, (ID3D11Resource*)c->tex, NULL, &c->srv))) return false;
        c->tex_size = a->size;
        a->resized = false;
        a->dirty = (GrRectI){ 0, 0, 0, 0 };
    } else if (!gr_recti_empty(a->dirty)) {
        D3D11_BOX box = { (UINT)a->dirty.x0, (UINT)a->dirty.y0, 0, (UINT)a->dirty.x1, (UINT)a->dirty.y1, 1 };
        const uint8_t* src = a->pixels + (size_t)a->dirty.y0 * (size_t)a->size + (size_t)a->dirty.x0;
        cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)c->tex, 0, &box, src, (UINT)a->size, 0);
        a->dirty = (GrRectI){ 0, 0, 0, 0 };
    }
    return true;
}

static bool upload(GrCanvas* c) {
    ID3D11Device* dv = c->dev->dev;
    ID3D11DeviceContext* cx = c->dev->ctx;
    const size_t n = c->shapes.count;
    if (n > c->inst_cap) {
        size_t cap = c->inst_cap ? c->inst_cap : 4096u;
        while (cap < n) cap *= 2u;
        GR_RELEASE(c->inst);
        D3D11_BUFFER_DESC bd = { (UINT)(cap * sizeof(Shape)), D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
        if (FAILED(dv->lpVtbl->CreateBuffer(dv, &bd, NULL, &c->inst))) { c->inst_cap = 0; return false; }
        c->inst_cap = cap;
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(cx->lpVtbl->Map(cx, (ID3D11Resource*)c->inst, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    memcpy(m.pData, c->shapes.items, n * sizeof(Shape));
    cx->lpVtbl->Unmap(cx, (ID3D11Resource*)c->inst, 0);
    return true;
}

static bool ensure_surface(GrCanvas* c) {
    GrCanvasTarget* t = c->t ? c->t : &c->own;
    if (t->surf && t->w == c->w && t->h == c->h) return true;
    gr_canvas_target_free(t);
    ID3D11Device* dv = c->dev->dev;
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)c->w;
    td.Height = (UINT)c->h;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(dv->lpVtbl->CreateTexture2D(dv, &td, NULL, &t->surf)) ||
        FAILED(dv->lpVtbl->CreateRenderTargetView(dv, (ID3D11Resource*)t->surf, NULL, &t->rtv))) {
        gr_canvas_target_free(t);
        return false;
    }
    t->w = c->w;
    t->h = c->h;
    return true;
}

bool gr_canvas_end(GrCanvas* c, GrDevice* d) {
    c->last_count = c->shapes.count;
    c->last_culled = c->culled;
    if (!c->dev || c->dev != d || c->w <= 0 || c->h <= 0 || !ensure_surface(c)) return true;
    ID3D11DeviceContext* cx = d->ctx;
    cx->lpVtbl->OMSetRenderTargets(cx, 1, &c->t->rtv, NULL);
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)c->w, (float)c->h, 0.0f, 1.0f };
    cx->lpVtbl->RSSetViewports(cx, 1, &vp);
    if (!c->shapes.count) return true;
    if (!sync_atlas(c) || !upload(c)) return true;

    FrameCB cb = { { 1.0f / (float)c->w, 1.0f / (float)c->h }, { 1.0f / (float)c->tex_size, 1.0f / (float)c->tex_size } };
    cx->lpVtbl->UpdateSubresource(cx, (ID3D11Resource*)c->cb, 0, NULL, &cb, 0, 0);
    const UINT stride = sizeof(Shape), offset = 0;
    cx->lpVtbl->IASetInputLayout(cx, c->layout);
    cx->lpVtbl->IASetPrimitiveTopology(cx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    cx->lpVtbl->IASetVertexBuffers(cx, 0, 1, &c->inst, &stride, &offset);
    cx->lpVtbl->VSSetShader(cx, c->vsh, NULL, 0);
    cx->lpVtbl->VSSetConstantBuffers(cx, 0, 1, &c->cb);
    cx->lpVtbl->PSSetShader(cx, c->psh, NULL, 0);
    cx->lpVtbl->PSSetShaderResources(cx, 0, 1, &c->srv);
    ID3D11SamplerState* samplers[2] = { c->sampler, c->smooth };
    cx->lpVtbl->PSSetSamplers(cx, 0, 2, samplers);
    const float bf[4] = { 0, 0, 0, 0 };
    cx->lpVtbl->OMSetBlendState(cx, c->blend, bf, 0xFFFFFFFFu);
    cx->lpVtbl->RSSetState(cx, c->raster);
    for (size_t i = 0; i < c->batches.count; ++i) {
        const Batch* b = &c->batches.items[i];
        if (!b->count) continue;
        D3D11_RECT sr = { b->clip.x0, b->clip.y0, b->clip.x1, b->clip.y1 };
        cx->lpVtbl->RSSetScissorRects(cx, 1, &sr);
        if (b->img) cx->lpVtbl->PSSetShaderResources(cx, 1, 1, &b->img);
        cx->lpVtbl->DrawInstanced(cx, 4, b->count, 0, b->first);
    }
    ID3D11ShaderResourceView* none = NULL;
    cx->lpVtbl->PSSetShaderResources(cx, 1, 1, &none);            /* pictures may go before the next frame */
    return c->atlas.generation == c->atlas_gen_at_begin;
}

void gr_canvas_copy(GrCanvas* c, GrDevice* d, ID3D11Texture2D* dst, GrRectI r) {
    const GrCanvasTarget* t = c->t ? c->t : &c->own;
    if (!t->surf || !dst || c->dev != d) return;
    r = intersect(r, (GrRectI){ 0, 0, t->w, t->h });
    if (gr_recti_empty(r)) return;
    D3D11_BOX box = { (UINT)r.x0, (UINT)r.y0, 0, (UINT)r.x1, (UINT)r.y1, 1 };
    d->ctx->lpVtbl->CopySubresourceRegion(d->ctx, (ID3D11Resource*)dst, 0, (UINT)r.x0, (UINT)r.y0, 0, (ID3D11Resource*)t->surf, 0, &box);
}

size_t gr_canvas_shapes(const GrCanvas* c) { return c->last_count; }
size_t gr_canvas_culled(const GrCanvas* c) { return c->last_culled; }
