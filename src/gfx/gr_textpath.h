#ifndef GR_TEXTPATH_H
#define GR_TEXTPATH_H

/* Text as outlines (docs/design.md, Rendering): laid out by DirectWrite in a box (wrapping, alignment, line
   height, letter spacing, fallback fonts for any script) and each glyph's outline taken as curves into a
   GrPath, to be filled by gfx/gr_raster like any shape: exact at any size, turned or scaled. */

#include "gfx/gr_raster.h"

typedef struct GrTextStyle {
    const wchar_t* font;            /* family; "" or NULL: Segoe UI */
    float size;                     /* px */
    float line;                     /* line height, in sizes */
    float tracking;                 /* letter spacing, thousandths of a size */
    int   weight;                   /* 100..900 */
    bool  italic, upper;
    int   align, valign, fit;       /* GrTextAlign, GrTextVAlign, GrTextFit (scene/gr_scene.h) */
} GrTextStyle;

/* The outline of `text` laid out in a w x h box, in the box's own space (0,0 its top left corner).
   size_used: the size it was set at (smaller than asked when the style shrinks it to fit). False: no
   DirectWrite, or nothing to lay out. */
bool gr_text_outline(const wchar_t* text, const GrTextStyle* st, float w, float h, GrPath* out, float* size_used);

#endif
