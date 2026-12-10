#ifndef GR_GRADEPASS_H
#define GR_GRADEPASS_H

/* A picture processed on the card through a grade's six tables (scene/gr_grade): one full-screen pass, read
   from the picture's own mip level that fits where it is shown, so it is graded only as large as it is seen.
   Done again only when the picture, the level or the tables change. Also a small copy of the picture before
   and after, read back to memory without ever
   waiting for the card (a few frames late), for histograms and scopes. */

#include "gfx/gr_device.h"

typedef struct GrGradePass GrGradePass;

GrGradePass* gr_gradepass_create(void);              /* compiles the shaders */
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

/* A picture made in memory (a scope) as a texture on the device; slot: which of a few kept */
ID3D11ShaderResourceView* gr_gradepass_image(GrGradePass* g, GrDevice* d, int slot, const uint32_t* bgra, int w, int h);

#endif
