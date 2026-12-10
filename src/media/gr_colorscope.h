#ifndef GR_COLORSCOPE_H
#define GR_COLORSCOPE_H

/* What a picture holds, apart from any interface: histograms (luma, red, green, blue, and hue weighted by how
   colourful each pixel is) and the scopes a colourist reads (waveform, RGB parade, vectorscope, histogram)
   drawn into images with transparency, to lie over the picture. Pictures are BGRA, premultiplied, as the card
   gives them; luma, chroma and hue are Rec. 709, as scene/gr_grade has them. */

#include "base/gr_base.h"

#define GR_CSCOPE_BINS 256

typedef struct GrColorStats {
    float luma[GR_CSCOPE_BINS], r[GR_CSCOPE_BINS], g[GR_CSCOPE_BINS], b[GR_CSCOPE_BINS];
    float hue[GR_CSCOPE_BINS];          /* by hue from red, each pixel counting its chroma: greys count nothing */
} GrColorStats;

void gr_color_stats(const uint32_t* bgra, int n, GrColorStats* out);
/* A pixel's colour, 0..1, unpremultiplied */
void gr_color_px(uint32_t bgra, float rgb[3]);

typedef enum GrCScope { GR_CSCOPE_WAVEFORM, GR_CSCOPE_PARADE, GR_CSCOPE_VECTOR, GR_CSCOPE_HISTOGRAM, GR_CSCOPES } GrCScope;
void gr_cscope_size(GrCScope kind, int* w, int* h);
/* Draws the scope of a pw x ph picture into out (gr_cscope_size, premultiplied BGRA: clear where nothing fell).
   The vectorscope puts Cb across and Cr up, 0.5 at 0.45 of its size from the middle (gr_cscope_vector_k) */
void gr_cscope_render(GrCScope kind, const uint32_t* bgra, int pw, int ph, uint32_t* out);
#define gr_cscope_vector_k 0.9f

#endif
