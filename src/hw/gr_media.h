#ifndef GR_MEDIA_H
#define GR_MEDIA_H

/* Video hardware: the encoders of each card (Media Foundation hardware encoders) and the formats each
   card decodes (its Direct3D video decoder profiles). Slower to find than the rest (Windows loads the
   drivers' encoders), so it runs on a worker. */

#include "hw/gr_gpu.h"

typedef enum GrCodec { GR_CODEC_H264, GR_CODEC_HEVC, GR_CODEC_AV1, GR_CODEC_VP9, GR_CODEC_COUNT } GrCodec;

enum {                               /* bits of GrMedia.decode */
    GR_DEC_H264   = 1u << 0,
    GR_DEC_HEVC   = 1u << 1,
    GR_DEC_HEVC10 = 1u << 2,
    GR_DEC_VP9    = 1u << 3,
    GR_DEC_VP9_10 = 1u << 4,
    GR_DEC_AV1    = 1u << 5,
};

typedef struct GrEncoder {
    GrCodec codec;
    wchar_t name[96];
    int     gpu;                     /* index in the GrGpuList, -1 = unknown */
} GrEncoder;

typedef struct GrMedia {
    GrEncoder* enc;
    int        enc_count;
    uint32_t*  decode;               /* one per GPU of the list it was made from */
    uint32_t*  level;                /* D3D_FEATURE_LEVEL of each GPU, 0 = no Direct3D 11 */
    int        gpu_count;
    double     ms;                   /* how long finding it took */
} GrMedia;

void        gr_media_detect(GrMedia* m, const GrGpuList* gpus);
void        gr_media_free(GrMedia* m);
const char* gr_codec_name(GrCodec c);
bool        gr_media_encodes(const GrMedia* m, GrCodec c, int gpu);   /* gpu -1 = any */

#endif
