#ifndef GR_SVG_H
#define GR_SVG_H

/* SVG paths ('d' attributes: every command, arcs included) rasterised to 8-bit coverage, exactly:
   fills by the nonzero rule with 16 sub-rows and exact horizontal coverage, strokes as distance fields
   with square ends on the pixel grid, round ends off it. Several paths are combined as layers. Stroked icons can be snapped to the pixel
   grid, so a 1-pixel line stays one pixel wide and sharp at any scale. */

#include "base/gr_base.h"

typedef struct GrSvg {
    const char* const* paths;
    int                count;
    float              view_w, view_h;
    float              stroke;      /* in viewBox units; 0 = filled */
    bool               snap;        /* strokes on the pixel grid */
} GrSvg;

/* Into out (w*h bytes). stroke_px: the stroke width in pixels (0 = stroke scaled with the icon). */
bool gr_svg_raster(const GrSvg* svg, int w, int h, float stroke_px, uint8_t* out);

#endif
