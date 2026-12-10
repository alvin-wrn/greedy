#ifndef GR_RASTER_H
#define GR_RASTER_H

/* Vector shapes to coverage, on the processor, apart from any interface (docs/design.md, Rendering).

   - Paths: figures of lines and Bézier curves, flattened to within a tenth of a pixel.
   - Fills: exact area coverage per pixel (each edge's signed area accumulated along its row), by the
     nonzero or the even-odd rule. Any overlap, any self-intersection.
   - Strokes: outlined as pieces that all turn the same way (a quad per segment, a join per corner, caps
     at open ends), so filling them by the nonzero rule gives their union exactly: no seams, no holes.
     Joins miter (with its limit), round or bevel; caps butt, round or square; dashes along the length.
   - Shapes: polygons, stars and Greedy's paths (points with handles, 0..1 of a box), built to a box. */

#include "base/gr_base.h"
#include "base/gr_vec.h"

typedef struct GrPath {
    GR_VEC(float)    xy;            /* points, x y after x y */
    GR_VEC(uint32_t) ends;          /* where each figure ends (a point count), top bit: closed */
    float            tol;           /* flattening tolerance, pixels (0: 0.1) */
} GrPath;
#define GR_PATH_CLOSED 0x80000000u

void gr_path_clear(GrPath* p);
void gr_path_free(GrPath* p);
void gr_path_move(GrPath* p, float x, float y);
void gr_path_line(GrPath* p, float x, float y);
void gr_path_quad(GrPath* p, float cx, float cy, float x, float y);
void gr_path_cubic(GrPath* p, float c1x, float c1y, float c2x, float c2y, float x, float y);
void gr_path_close(GrPath* p);
/* Its points' bounds; false if empty */
bool gr_path_bounds(const GrPath* p, float* x0, float* y0, float* x1, float* y1);
/* Every point moved by an affine (x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5) */
void gr_path_transform(GrPath* p, const float* m);

/* Coverage of the filled path into out (w * h bytes, row after row): 255 inside. Points are pixel
   positions (0,0 the first pixel's corner). False: out of memory. */
bool gr_raster_fill(const GrPath* p, bool evenodd, int w, int h, uint8_t* out);

typedef struct GrStrokeStyle {
    float width;
    int   join, cap;                /* GrJoin, GrCap (scene/gr_scene.h): 0 miter/butt, 1 round, 2 bevel/square */
    float miter;                    /* miter limit, in widths (as SVG) */
    float dash, gap;                /* dash 0: solid */
} GrStrokeStyle;
/* The stroke of `in` as pieces (appended to out) to be filled by the nonzero rule */
void gr_stroke_outline(const GrPath* in, const GrStrokeStyle* s, GrPath* out);

/* Shapes into a w x h box at (x, y): a regular polygon, a star (inner: 0..1 of the outer radius), each
   inscribed in the box's ellipse with a point at the top; Greedy's path points (0..1 of the box) */
void gr_shape_polygon(GrPath* p, float x, float y, float w, float h, int sides);
void gr_shape_star(GrPath* p, float x, float y, float w, float h, int points, float inner);
typedef struct GrPathPt GrPathPt;
void gr_shape_points(GrPath* p, float x, float y, float w, float h, const GrPathPt* pts, size_t n);
/* A rectangle with corner radii (tl, tr, br, bl) and an ellipse, for when a shape is needed as a path */
void gr_shape_rect(GrPath* p, float x, float y, float w, float h, const float* radius);
void gr_shape_ellipse(GrPath* p, float x, float y, float w, float h);

#endif
