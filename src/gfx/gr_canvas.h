#ifndef GR_CANVAS_H
#define GR_CANVAS_H

/* The 2D renderer of the interface. Everything is an instanced quad shaded on the GPU: rounded
   rectangles with borders and lines are exact distance fields (sharp at any scale, no tessellation),
   glyphs and icons come from the atlas. A frame is one upload and one draw per clip change, so tens of
   thousands of shapes cost about what a few do. Nothing has a fixed limit: the buffers grow. */

#include "gfx/gr_atlas.h"
#include "gfx/gr_device.h"

typedef struct GrCanvas GrCanvas;

GrCanvas* gr_canvas_create(void);                    /* compiles the shaders; no device needed yet */
void      gr_canvas_destroy(GrCanvas* c);
bool      gr_canvas_bind(GrCanvas* c, GrDevice* d);  /* its GPU objects on this device */
void      gr_canvas_unbind(GrCanvas* c);
GrAtlas*  gr_canvas_atlas(GrCanvas* c);

void gr_canvas_begin(GrCanvas* c, int w, int h);
void gr_canvas_clip(GrCanvas* c, GrRectI clip);       /* until the next clip; an empty rect = all */
void gr_canvas_rect(GrCanvas* c, GrRectF r, GrColor fill, float radius);
void gr_canvas_frame(GrCanvas* c, GrRectF r, GrColor fill, float radius, float border, GrColor border_color);
void gr_canvas_line(GrCanvas* c, float x0, float y0, float x1, float y1, float width, GrColor color);
void gr_canvas_mask(GrCanvas* c, int x, int y, GrAtlasSlot s, GrColor color);   /* an atlas piece, pixel for pixel */
/* Draws it all. False: the atlas was emptied during the frame, so draw the frame again. */
bool gr_canvas_end(GrCanvas* c, GrDevice* d, ID3D11RenderTargetView* rtv, GrColor clear);
size_t gr_canvas_shapes(const GrCanvas* c);           /* shapes of the last frame */

#endif
