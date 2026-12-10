/* gr_gradetest: the grade pass (gfx/gr_gradepass) on the card against the same grade worked out in memory,
   then timed on HD and UHD pictures with the card's own clock. */

#include "gfx/gr_device.h"
#include "gfx/gr_gradepass.h"
#include "scene/gr_grade.h"
#include "base/gr_clock.h"
#include "base/gr_hdr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)

static float lut_at(const float* row, float x, bool wrap) {
    /* the card's linear sampling of a table at texel centres */
    float u = wrap ? x * GR_LUT_N : x * (GR_LUT_N - 1);
    int i0 = (int)floorf(u);
    const float f = u - (float)i0;
    int i1 = i0 + 1;
    if (wrap) { i0 = ((i0 % GR_LUT_N) + GR_LUT_N) % GR_LUT_N; i1 = i1 % GR_LUT_N; }
    else { i0 = GR_CLAMP(i0, 0, GR_LUT_N - 1); i1 = GR_CLAMP(i1, 0, GR_LUT_N - 1); }
    return row[i0] + (row[i1] - row[i0]) * f;
}

static void reference(const float* lut, bool hue, float sat, const float in[3], float out[3]) {
    float rgb[3];
    for (int c = 0; c < 3; ++c) rgb[c] = lut_at(lut + c * GR_LUT_N, in[c], false);
    if (hue) {
        float ch, y;
        const float h = gr_hue_of(rgb[0], rgb[1], rgb[2], &ch, &y);
        const float dh = lut_at(lut + 3 * GR_LUT_N, h, true) - 0.5f;
        const float ks = lut_at(lut + 4 * GR_LUT_N, h, true) * 2.0f * sat;
        float t = GR_CLAMP(ch / 0.08f, 0.0f, 1.0f);
        const float dl = (lut_at(lut + 5 * GR_LUT_N, h, true) - 0.5f) * t * t * (3 - 2 * t);
        gr_hue_color(h + dh, ch * ks, y + dl, rgb);
    }
    for (int c = 0; c < 3; ++c) out[c] = GR_CLAMP(rgb[c], 0.0f, 1.0f);
}

/* As the Preview holds a picture: with all its mip levels */
static ID3D11ShaderResourceView* picture(GrDevice* d, const uint32_t* px, int w, int h, ID3D11Texture2D** tex) {
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 0; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11ShaderResourceView* srv = NULL;
    if (FAILED(d->dev->lpVtbl->CreateTexture2D(d->dev, &td, NULL, tex))) return NULL;
    d->ctx->lpVtbl->UpdateSubresource(d->ctx, (ID3D11Resource*)*tex, 0, NULL, px, (UINT)w * 4, 0);
    d->dev->lpVtbl->CreateShaderResourceView(d->dev, (ID3D11Resource*)*tex, NULL, &srv);
    d->ctx->lpVtbl->GenerateMips(d->ctx, srv);
    return srv;
}

static void make_grade(GrGrade* g) {
    gr_grade_default(g);
    g->lv.in_black = 0.05f; g->lv.gamma = 1.2f; g->lv.saturation = 1.1f;
    gr_curve_add(&g->curve[GR_CURVE_MASTER], false, 0.3f, 0.22f);
    gr_curve_add(&g->curve[GR_CURVE_MASTER], false, 0.7f, 0.8f);
    gr_curve_add(&g->curve[GR_CURVE_B], false, 0.5f, 0.56f);
    gr_curve_add(&g->curve[GR_CURVE_HUE_HUE], true, 0.55f, 0.56f);
    gr_curve_add(&g->curve[GR_CURVE_HUE_SAT], true, 0.1f, 0.7f);
    gr_curve_add(&g->curve[GR_CURVE_HUE_LUMA], true, 0.8f, 0.42f);
}

static bool g_hue = true;
static double gpu_ms(GrDevice* d, GrGradePass* gp, ID3D11ShaderResourceView* in, int w, int h, int level, const float* lut, int reps) {
    ID3D11Query *dis, *q0, *q1;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    d->dev->lpVtbl->CreateQuery(d->dev, &qd, &dis);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    d->dev->lpVtbl->CreateQuery(d->dev, &qd, &q0);
    d->dev->lpVtbl->CreateQuery(d->dev, &qd, &q1);
    gr_gradepass_run(gp, d, in, w, h, level, 0, lut, 1, true, 1.1f);      /* warm */
    d->ctx->lpVtbl->Begin(d->ctx, (ID3D11Asynchronous*)dis);
    d->ctx->lpVtbl->End(d->ctx, (ID3D11Asynchronous*)q0);
    for (int r = 0; r < reps; ++r) gr_gradepass_run(gp, d, in, w, h, level, (uint64_t)r + 1, lut, 1, g_hue, 1.1f);
    d->ctx->lpVtbl->End(d->ctx, (ID3D11Asynchronous*)q1);
    d->ctx->lpVtbl->End(d->ctx, (ID3D11Asynchronous*)dis);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
    UINT64 t0 = 0, t1 = 0;
    while (d->ctx->lpVtbl->GetData(d->ctx, (ID3D11Asynchronous*)dis, &dj, sizeof dj, 0) != S_OK) Sleep(0);
    while (d->ctx->lpVtbl->GetData(d->ctx, (ID3D11Asynchronous*)q0, &t0, sizeof t0, 0) != S_OK) Sleep(0);
    while (d->ctx->lpVtbl->GetData(d->ctx, (ID3D11Asynchronous*)q1, &t1, sizeof t1, 0) != S_OK) Sleep(0);
    GR_RELEASE(dis); GR_RELEASE(q0); GR_RELEASE(q1);
    return dj.Disjoint ? -1.0 : (double)(t1 - t0) / (double)dj.Frequency * 1000.0 / reps;
}

int main(void) {
    gr_clock_init();
    GrDevice d;
    if (!gr_device_create(&d, NULL)) { printf("no Direct3D device\n"); return 1; }
    wprintf(L"Grade pass on %ls:\n", d.name);
    GrGradePass* gp = gr_gradepass_create();
    CHECK(gp != NULL, "the shaders compile");
    if (!gp) return 1;

    /* 256 x 64 of every kind of colour, so the probe reads it back pixel for pixel */
    enum { W = 256, H = 64 };
    static uint32_t px[W * H];
    srand(7);
    for (int i = 0; i < W * H; ++i) {
        const uint32_t r = (uint32_t)(rand() & 255), g = (uint32_t)(rand() & 255), b = (uint32_t)(rand() & 255);
        px[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    for (int i = 0; i < 256; ++i) px[i] = 0xFF000000u | ((uint32_t)i * 0x010101u);  /* a grey ramp on top */
    ID3D11Texture2D* tex = NULL;
    ID3D11ShaderResourceView* in = picture(&d, px, W, H, &tex);
    GrGrade g;
    make_grade(&g);
    static float lut[GR_LUT_ROWS * GR_LUT_N];
    gr_grade_luts(&g, lut);
    const bool hue = gr_grade_hue_active(&g);
    CHECK(gr_gradepass_run(gp, &d, in, W, H, 0, 1, lut, 1, hue, g.lv.saturation) != NULL, "the pass runs");
    const uint32_t *before = NULL, *after = NULL;
    int pw = 0, ph = 0;
    bool got = false;
    for (int k = 0; k < 50 && !got; ++k) { got = gr_gradepass_probe(gp, &d, in, W, H, &before, &after, &pw, &ph); if (!got) Sleep(2); }
    CHECK(got && pw == W && ph == H, "the probe comes back without waiting on the card");
    if (got) {
        int worst = 0, worst_b = 0;
        for (int i = 0; i < W * H; ++i) {
            worst_b = GR_MAX(worst_b, abs((int)(before[i] & 0xFFFFFF) - (int)(px[i] & 0xFFFFFF)) ? 1 : 0);
            const float c[3] = { ((px[i] >> 16) & 255) / 255.0f, ((px[i] >> 8) & 255) / 255.0f, (px[i] & 255) / 255.0f };
            float o[3];
            reference(lut, hue, g.lv.saturation, c, o);
            const int got3[3] = { (int)((after[i] >> 16) & 255), (int)((after[i] >> 8) & 255), (int)(after[i] & 255) };
            for (int k = 0; k < 3; ++k) worst = GR_MAX(worst, abs(got3[k] - (int)lrintf(o[k] * 255.0f)));
        }
        printf("  the card against the reference in memory: at most %d of 255 apart\n", worst);
        CHECK(worst_b == 0, "the probe's before is the picture itself");
        CHECK(worst <= 2, "the card grades as the reference does (within 2 of 255)");
    }

    /* HDR: light in half floats, graded on its PQ signal and shown tone mapped, against base/gr_hdr */
    {
        enum { HW = 256, HH = 4 };
        static uint16_t hx[HW * HH * 4];
        static float nits[HW * HH][3];
        for (int i = 0; i < HW * HH; ++i) {
            const float t = (float)(i % HW) / (HW - 1), row = (float)(i / HW);
            const float n = 4000.0f * t * t * t;                     /* 0 to 4 000 nits, dense in the shadows */
            const float tint[4][3] = { { 1, 1, 1 }, { 1, 0.6f, 0.3f }, { 0.3f, 0.7f, 1 }, { 0.5f, 1, 0.4f } };
            for (int k = 0; k < 3; ++k) {
                nits[i][k] = n * tint[(int)row][k];
                hx[i * 4 + k] = gr_half_from(nits[i][k] / GR_SCRGB_NITS);
            }
            hx[i * 4 + 3] = gr_half_from(1.0f);
        }
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = HW; td.Height = HH; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA sd = { hx, HW * 8, 0 };
        ID3D11Texture2D* ht = NULL;
        ID3D11ShaderResourceView* hin = NULL;
        d.dev->lpVtbl->CreateTexture2D(d.dev, &td, &sd, &ht);
        d.dev->lpVtbl->CreateShaderResourceView(d.dev, (ID3D11Resource*)ht, NULL, &hin);
        const float peak = 4000.0f;
        gr_gradepass_signal(gp, true, peak);
        static float hl[GR_LUT_ROWS * GR_LUT_N];
        gr_grade_luts_pq(&g, hl);
        /* What the screen shows with no grade: read back */
        ID3D11ShaderResourceView* pl = gr_gradepass_plain(gp, &d, hin, HW, HH, 0, 1);
        CHECK(pl != NULL, "HDR shown with no grade");
        int worst_plain = 99;
        if (pl) {
            ID3D11Resource* res = NULL;
            pl->lpVtbl->GetResource(pl, &res);
            D3D11_TEXTURE2D_DESC st;
            memset(&st, 0, sizeof st);
            st.Width = HW; st.Height = HH; st.MipLevels = 1; st.ArraySize = 1; st.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            st.SampleDesc.Count = 1; st.Usage = D3D11_USAGE_STAGING; st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* stg = NULL;
            d.dev->lpVtbl->CreateTexture2D(d.dev, &st, NULL, &stg);
            d.ctx->lpVtbl->CopyResource(d.ctx, (ID3D11Resource*)stg, res);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(d.ctx->lpVtbl->Map(d.ctx, (ID3D11Resource*)stg, 0, D3D11_MAP_READ, 0, &m))) {
                worst_plain = 0;
                for (int i = 0; i < HW * HH; ++i) {
                    const uint32_t v = ((const uint32_t*)((const char*)m.pData + (size_t)(i / HW) * m.RowPitch))[i % HW];
                    float o[3];
                    gr_hdr_to_sdr(nits[i], peak, o);
                    const int got3[3] = { (int)((v >> 16) & 255), (int)((v >> 8) & 255), (int)(v & 255) };
                    for (int k = 0; k < 3; ++k) worst_plain = GR_MAX(worst_plain, abs(got3[k] - (int)lrintf(o[k] * 255.0f)));
                }
                d.ctx->lpVtbl->Unmap(d.ctx, (ID3D11Resource*)stg, 0);
            }
            GR_RELEASE(stg);
            GR_RELEASE(res);
        }
        printf("  HDR tone mapped to SDR, the card against base/gr_hdr: at most %d of 255 apart\n", worst_plain);
        CHECK(worst_plain <= 2, "HDR is tone mapped as base/gr_hdr does (within 2 of 255)");
        /* Graded: the probe holds the PQ signal before and after */
        CHECK(gr_gradepass_run(gp, &d, hin, HW, HH, 0, 2, hl, 2, hue, g.lv.saturation) != NULL, "HDR is graded");
        got = false;
        for (int k = 0; k < 50 && !got; ++k) { got = gr_gradepass_probe(gp, &d, hin, HW, HH, &before, &after, &pw, &ph); if (!got) Sleep(2); }
        int worst_sig = 99, worst_grade = 99;
        if (got && pw == HW && ph == HH) {
            worst_sig = worst_grade = 0;
            for (int i = 0; i < HW * HH; ++i) {
                float sig[3], o[3];
                for (int k = 0; k < 3; ++k) sig[k] = gr_pq_encode(gr_half_to(hx[i * 4 + k]) * GR_SCRGB_NITS);
                const int b3[3] = { (int)((before[i] >> 16) & 255), (int)((before[i] >> 8) & 255), (int)(before[i] & 255) };
                for (int k = 0; k < 3; ++k) worst_sig = GR_MAX(worst_sig, abs(b3[k] - (int)lrintf(sig[k] * 255.0f)));
                reference(hl, hue, g.lv.saturation, sig, o);
                const int a3[3] = { (int)((after[i] >> 16) & 255), (int)((after[i] >> 8) & 255), (int)(after[i] & 255) };
                for (int k = 0; k < 3; ++k) worst_grade = GR_MAX(worst_grade, abs(a3[k] - (int)lrintf(o[k] * 255.0f)));
            }
        }
        printf("  HDR probe: PQ signal at most %d of 255 off, graded at most %d of 255 off\n", worst_sig, worst_grade);
        CHECK(worst_sig <= 1, "the HDR probe holds the PQ signal");
        CHECK(worst_grade <= 2, "HDR is graded on its PQ signal as the reference does");
        /* Timed at UHD */
        static uint16_t row[3840 * 4];
        uint16_t* big = (uint16_t*)malloc((size_t)3840 * 2160 * 8);
        for (int y = 0; big && y < 2160; ++y) {
            for (int x = 0; x < 3840; ++x)
                for (int k = 0; k < 4; ++k) row[x * 4 + k] = k == 3 ? gr_half_from(1.0f) : hx[((x % HW) + (y % HH) * HW) * 4 + k];
            memcpy(big + (size_t)y * 3840 * 4, row, sizeof row);
        }
        td.Width = 3840; td.Height = 2160; td.MipLevels = 0;          /* with its mip levels, as the Preview holds it */
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* bt = NULL;
        ID3D11ShaderResourceView* bin = NULL;
        if (big && SUCCEEDED(d.dev->lpVtbl->CreateTexture2D(d.dev, &td, NULL, &bt))) {
            d.ctx->lpVtbl->UpdateSubresource(d.ctx, (ID3D11Resource*)bt, 0, NULL, big, 3840 * 8, 0);
            d.dev->lpVtbl->CreateShaderResourceView(d.dev, (ID3D11Resource*)bt, NULL, &bin);
            d.ctx->lpVtbl->GenerateMips(d.ctx, bin);
            g_hue = hue;
            printf("  HDR 3840x2160 full: %.2f ms, at 1920x1080: %.2f ms\n", gpu_ms(&d, gp, bin, 3840, 2160, 0, hl, 60), gpu_ms(&d, gp, bin, 3840, 2160, 1, hl, 60));
        }
        GR_RELEASE(bin); GR_RELEASE(bt);
        free(big);
        gr_gradepass_signal(gp, false, 0.0f);
        GR_RELEASE(hin); GR_RELEASE(ht);
    }

    /* Timing on real sizes */
    /* the last: UHD of noise, every pixel another hue, the worst a picture can be */
    const int sizes[3][2] = { { 1920, 1080 }, { 3840, 2160 }, { 3840, 2160 } };
    for (int s = 0; s < 3; ++s) {
        const int w = sizes[s][0], h = sizes[s][1];
        uint32_t* big = (uint32_t*)malloc((size_t)w * h * 4);
        /* Like a picture: colour that changes slowly across it (sky, faces, grass), with a little grain */
        const bool noise = s >= 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                if (noise) { big[(size_t)y * w + x] = px[(y * w + x) % (W * H)]; continue; }
                const float fx = (float)x / w, fy = (float)y / h, n = (float)((x * 7919 + y * 104729) & 15) / 255.0f;
                float rgb[3];
                gr_hue_color(fx * 0.7f + 0.1f * fy, 0.15f + 0.1f * fy, 0.25f + 0.5f * fy + n, rgb);
                uint32_t c = 0xFF000000u;
                for (int k = 0; k < 3; ++k) c |= (uint32_t)(GR_CLAMP(rgb[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
                big[(size_t)y * w + x] = c;
            }
        ID3D11Texture2D* bt = NULL;
        ID3D11ShaderResourceView* bin = picture(&d, big, w, h, &bt);
        for (int level = 0; level <= (s == 2 ? 0 : 2); ++level) {
            const double ms = gpu_ms(&d, gp, bin, w, h, level, lut, 60);
            g_hue = false;
            const double tone = gpu_ms(&d, gp, bin, w, h, level, lut, 60);
            g_hue = true;
            printf("  %d x %d%s graded at %d x %d: %.3f ms on the card (%.3f ms with tone only)\n", w, h, s == 2 ? " of noise" : "", w >> level, h >> level, ms, tone);
        }
        uint64_t t0 = gr_clock_ticks();
        gr_gradepass_run(gp, &d, bin, w, h, 0, 999, lut, 1, true, 1.1f);
        printf("             %.3f ms of the interface's time to ask for one\n", gr_clock_ticks_ms(gr_clock_ticks() - t0));        double worst_ms = 0;
        int arrived = 0;
        for (int r = 0; r < 60; ++r) {
            const uint64_t a = gr_clock_ticks();
            arrived += gr_gradepass_probe(gp, &d, bin, w, h, &before, &after, &pw, &ph);
            worst_ms = fmax(worst_ms, gr_clock_ticks_ms(gr_clock_ticks() - a));
            Sleep(16);
        }
        printf("             the probe once a frame: worst %.3f ms to ask for and take one, %d of 60 arrived\n", worst_ms, arrived);
        GR_RELEASE(bin); GR_RELEASE(bt);
        free(big);
    }
    GR_RELEASE(in); GR_RELEASE(tex);
    gr_gradepass_destroy(gp);
    gr_device_destroy(&d);
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
