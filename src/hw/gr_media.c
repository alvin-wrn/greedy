#include "hw/gr_media.h"
#include "base/gr_clock.h"
#include "base/gr_vec.h"
#include <d3d11.h>
#include <dxgi1_4.h>
#include <mfapi.h>
#include <mftransform.h>
#include <string.h>
#include <wchar.h>

/* GUIDs defined here, so nothing depends on how recent the SDK headers are */
static const GUID kSubtypeAV1  = { 0x31305641, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };  /* 'AV01' */
static const GUID kSubtypeVP9  = { 0x30395056, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };  /* 'VP90' */
static const GUID kSubtypeH264 = { 0x34363248, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };  /* 'H264' */
static const GUID kSubtypeHEVC = { 0x43564548, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };  /* 'HEVC' */
static const GUID kMediaVideo  = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };  /* 'vids' */
static const GUID kCatEncoder  = { 0xf79eac7d, 0xe545, 0x4387, { 0xbd, 0xee, 0xd6, 0x47, 0xd7, 0xbd, 0xe4, 0x2a } };
static const GUID kFriendly    = { 0x314ffbae, 0x5b41, 0x4c95, { 0x9c, 0x19, 0x4e, 0x7d, 0x58, 0x6f, 0xac, 0xe3 } };
static const GUID kAdapterLuid = { 0x1d39518c, 0xe220, 0x4da8, { 0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1 } };

static const GUID kDecH264    = { 0x1b81be68, 0xa0c7, 0x11d3, { 0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5 } };
static const GUID kDecHEVC    = { 0x5b11d51b, 0x2f4c, 0x4452, { 0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0 } };
static const GUID kDecHEVC10  = { 0x107af0e0, 0xef1a, 0x4d19, { 0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13 } };
static const GUID kDecVP9     = { 0x463707f8, 0xa1d0, 0x4585, { 0x87, 0x6d, 0x83, 0xaa, 0x6d, 0x60, 0xb8, 0x9e } };
static const GUID kDecVP9_10  = { 0xa4c749ef, 0x6ecf, 0x48aa, { 0x84, 0x48, 0x50, 0xa7, 0xa1, 0x16, 0x5f, 0xf7 } };
static const GUID kDecAV1     = { 0xb8be4ccb, 0xcf53, 0x46ba, { 0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a } };

static const GUID* const kSubtype[GR_CODEC_COUNT] = { &kSubtypeH264, &kSubtypeHEVC, &kSubtypeAV1, &kSubtypeVP9 };

static uint32_t decode_caps(LUID luid, uint32_t* level) {
    static const D3D_FEATURE_LEVEL lv[] = { D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1,
                                            D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got = (D3D_FEATURE_LEVEL)0;
    IDXGIFactory4* f = NULL;
    IDXGIAdapter1* a = NULL;
    ID3D11Device* dev = NULL;
    ID3D11VideoDevice* vd = NULL;
    uint32_t caps = 0;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory4, (void**)&f))) return 0;
    if (SUCCEEDED(f->lpVtbl->EnumAdapterByLuid(f, luid, &IID_IDXGIAdapter1, (void**)&a)) &&
        SUCCEEDED(D3D11CreateDevice((IDXGIAdapter*)a, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                    lv, (UINT)GR_COUNT(lv), D3D11_SDK_VERSION, &dev, &got, NULL)) &&
        SUCCEEDED(dev->lpVtbl->QueryInterface(dev, &IID_ID3D11VideoDevice, (void**)&vd))) {
        UINT n = vd->lpVtbl->GetVideoDecoderProfileCount(vd);
        for (UINT i = 0; i < n; ++i) {
            GUID g;
            if (FAILED(vd->lpVtbl->GetVideoDecoderProfile(vd, i, &g))) continue;
            if (IsEqualGUID(&g, &kDecH264))   caps |= GR_DEC_H264;
            if (IsEqualGUID(&g, &kDecHEVC))   caps |= GR_DEC_HEVC;
            if (IsEqualGUID(&g, &kDecHEVC10)) caps |= GR_DEC_HEVC10;
            if (IsEqualGUID(&g, &kDecVP9))    caps |= GR_DEC_VP9;
            if (IsEqualGUID(&g, &kDecVP9_10)) caps |= GR_DEC_VP9_10;
            if (IsEqualGUID(&g, &kDecAV1))    caps |= GR_DEC_AV1;
        }
    }
    *level = (uint32_t)got;
    GR_RELEASE(vd);
    GR_RELEASE(dev);
    GR_RELEASE(a);
    GR_RELEASE(f);
    return caps;
}

void gr_media_detect(GrMedia* m, const GrGpuList* gpus) {
    const double t0 = gr_clock_ms();
    gr_media_free(m);
    GR_VEC(GrEncoder) enc = { 0 };
    const bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));

    /* MFTEnum2 asks per card (MFTEnumEx doesn't say which card an encoder belongs to); it is in
       mfplat.dll since Windows 10 1703, found by name so older headers also build */
    typedef HRESULT (WINAPI* MFTEnum2Fn)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*,
                                         IMFAttributes*, IMFActivate***, UINT32*);
    HMODULE mfplat = GetModuleHandleW(L"mfplat.dll");
    MFTEnum2Fn enum2 = mfplat ? (MFTEnum2Fn)(void*)GetProcAddress(mfplat, "MFTEnum2") : NULL;
    for (int g = 0; mf && enum2 && g < gpus->count; ++g) {
        IMFAttributes* attr = NULL;
        if (FAILED(MFCreateAttributes(&attr, 1))) continue;
        attr->lpVtbl->SetBlob(attr, &kAdapterLuid, (const UINT8*)&gpus->gpu[g].luid, sizeof(LUID));
        for (int c = 0; c < GR_CODEC_COUNT; ++c) {
            MFT_REGISTER_TYPE_INFO out = { kMediaVideo, *kSubtype[c] };
            IMFActivate** acts = NULL;
            UINT32 n = 0;
            if (FAILED(enum2(kCatEncoder, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, NULL, &out, attr, &acts, &n))) continue;
            for (UINT32 i = 0; i < n; ++i) {
                GrEncoder e;
                memset(&e, 0, sizeof e);
                e.codec = (GrCodec)c;
                e.gpu = g;
                UINT32 len = 0;
                if (FAILED(acts[i]->lpVtbl->GetString(acts[i], &kFriendly, e.name, (UINT32)GR_COUNT(e.name), &len)))
                    wcscpy(e.name, L"Hardware encoder");
                bool seen = false;
                for (size_t k = 0; k < enc.count && !seen; ++k)
                    seen = enc.items[k].codec == e.codec && enc.items[k].gpu == e.gpu && !wcscmp(enc.items[k].name, e.name);
                if (!seen) gr_vec_push(&enc, e);
                acts[i]->lpVtbl->Release(acts[i]);
            }
            CoTaskMemFree(acts);
        }
        GR_RELEASE(attr);
    }
    if (mf) MFShutdown();

    m->enc = enc.items;
    m->enc_count = (int)enc.count;
    m->gpu_count = gpus->count;
    m->decode = (uint32_t*)calloc(gpus->count ? (size_t)gpus->count : 1u, sizeof(uint32_t));
    m->level = (uint32_t*)calloc(gpus->count ? (size_t)gpus->count : 1u, sizeof(uint32_t));
    for (int g = 0; m->decode && m->level && g < gpus->count; ++g) m->decode[g] = decode_caps(gpus->gpu[g].luid, &m->level[g]);
    m->ms = gr_clock_ms() - t0;
}

void gr_media_free(GrMedia* m) {
    free(m->enc);
    free(m->decode);
    free(m->level);
    memset(m, 0, sizeof(*m));
}

const char* gr_codec_name(GrCodec c) {
    static const char* const k[GR_CODEC_COUNT] = { "H.264", "HEVC", "AV1", "VP9" };
    return (int)c >= 0 && c < GR_CODEC_COUNT ? k[c] : "?";
}

bool gr_media_encodes(const GrMedia* m, GrCodec c, int gpu) {
    for (int i = 0; i < m->enc_count; ++i)
        if (m->enc[i].codec == c && (gpu < 0 || m->enc[i].gpu == gpu)) return true;
    return false;
}
