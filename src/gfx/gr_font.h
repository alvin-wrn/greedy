#ifndef GR_FONT_H
#define GR_FONT_H

/* Text with DirectWrite (part of Windows): glyphs rasterised in grayscale at quarter-pixel horizontal
   positions, so spacing is exact and text doesn't wobble when it moves. Each glyph is drawn once into
   the atlas; the cache grows with what is used. */

#include "gfx/gr_atlas.h"

typedef struct GrFonts GrFonts;
typedef struct GrFont  GrFont;

typedef struct GrGlyph {
    GrAtlasSlot slot;
    int16_t     left, top;          /* from the pen position on the baseline to the slot's corner */
    float       advance;
    bool        empty;              /* a space: nothing to draw */
} GrGlyph;

GrFonts* gr_fonts_create(GrAtlas* atlas);
void     gr_fonts_destroy(GrFonts* f);
/* A family at a weight (400 regular, 600 semibold) and size in pixels; the first existing family
   of a list separated by ';' is used. The same request returns the same font. */
GrFont*  gr_font_get(GrFonts* f, const wchar_t* families, int weight, float px);

float gr_font_ascent(const GrFont* f);
float gr_font_descent(const GrFont* f);
float gr_font_cap(const GrFont* f);       /* height of capitals */
float gr_font_width(GrFont* f, const wchar_t* s, int n);           /* n < 0: up to the terminator */
bool  gr_font_glyph(GrFont* f, uint32_t codepoint, float x, GrGlyph* out);   /* x: pen position, for the subpixel phase */

#endif
