#ifndef GR_GRADEPASS_H
#define GR_GRADEPASS_H

/* A picture processed on the card through a grade's six tables (scene/gr_grade): one full-screen pass, read
   from the picture's own mip level that fits where it is shown, so it is graded only as large as it is seen.
   Done again only when the picture, the level or the tables change. Also a small copy of the picture before
   and after, read back to memory without ever
   waiting for the card (a few frames late), for histograms and scopes. */

#include "gfx/gr_device.h"

typedef struct GrGradePass GrGradePass;

/* NULL until the shaders are compiled (started by gr_gradepass_warm, on a worker): ask again later */
GrGradePass* gr_gradepass_create(void);
void         gr_gradepass_warm(void);
void         gr_gradepass_destroy(GrGradePass* g);
void         gr_gradepass_lost(GrGradePass* g);      /* lets go of everything on the device */

/* level: the picture's mip level to grade (the result is w >> level by h >> level; 0 = all of it).
   luts: GR_LUT_ROWS x GR_LUT_N; tables_ver changes when they do; frame: changes with each new picture.
   saturation: applied with the hue curves (hue: they are in use). Returns the processed picture, or NULL.
   luts NULL: no processing (the probe then shows the picture as it is). */
ID3D11ShaderResourceView* gr_gradepass_run(GrGradePass* g, GrDevice* d, ID3D11ShaderResourceView* in, int w, int h, int level, uint64_t frame,
                                           const float* luts, uint32_t tables_ver, bool hue, float saturation);

/* Asks for a small copy of `in` before and after the last run's grade (its mip level at most 256 wide); true
   when one arrived, a few frames late and never waited for: before and after are w x h BGRA (premultiplied),
   valid until the next call */
bool         gr_gradepass_probe(GrGradePass* g, GrDevice* d, ID3D11ShaderResourceView* in, int w, int h,
                                const uint32_t** before, const uint32_t** after, int* pw, int* ph);

/* What the pictures given are, for the calls after: SDR (sRGB-encoded, the default) or HDR, linear scRGB
   (1.0 = 80 nits) mastered up to peak nits. An HDR picture is graded on its PQ signal (the tables made with
   gr_grade_luts_pq) and shown tone mapped into an SDR screen (base/gr_hdr's gr_hdr_to_sdr); its probe holds
   the PQ signal, before and after, for scopes in nits. */
void         gr_gradepass_signal(GrGradePass* g, bool hdr, float peak_nits);
/* The picture with no grade, as the screen shows it: NULL for SDR (it is shown as it is), the tone mapped
   picture for HDR */
ID3D11ShaderResourceView* gr_gradepass_plain(GrGradePass* g, GrDevice* d, ID3D11ShaderResourceView* in, int w, int h, int level, uint64_t frame);

/* A picture made in memory (a scope) as a texture on the device; slot: which of a few kept */
ID3D11ShaderResourceView* gr_gradepass_image(GrGradePass* g, GrDevice* d, int slot, const uint32_t* bgra, int w, int h);

#endif
