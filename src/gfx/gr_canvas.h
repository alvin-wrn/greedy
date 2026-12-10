#ifndef GR_CANVAS_H
#define GR_CANVAS_H

/* The 2D renderer of the interface. Everything is an instanced quad shaded on the GPU: rounded
   rectangles with borders and lines are exact distance fields (sharp at any scale, no tessellation),
   glyphs and icons come from the atlas. A frame is one upload and one draw per clip change, so tens of
   thousands of shapes cost about what a few do. Nothing has a fixed limit: the buffers grow.

   Only what changed is drawn again. The canvas keeps the last image in its own surface; a frame names
   the damaged area, shapes outside it (or outside the clip) are dropped before they reach the GPU, and
   the GPU only touches pixels inside it. The finished area is then copied to the window's buffer. */

#include "gfx/gr_atlas.h"
#include "gfx/gr_device.h"

typedef struct GrCanvas GrCanvas;

/* Where frames are drawn: a surface that keeps the last image of one window. The canvas has its own;
   another window gets one of these, so every window shares the shaders, the atlas and the caches. */
typedef struct GrCanvasTarget {
    ID3D11Texture2D*        surf;
    ID3D11RenderTargetView* rtv;
    int                     w, h;
} GrCanvasTarget;

GrCanvas* gr_canvas_create(void);                    /* compiles the shaders; no device needed yet */
void      gr_canvas_destroy(GrCanvas* c);
bool      gr_canvas_bind(GrCanvas* c, GrDevice* d);  /* its GPU objects on this device */
void      gr_canvas_unbind(GrCanvas* c);
GrAtlas*  gr_canvas_atlas(GrCanvas* c);
/* The surface the next frames go to and are copied from; NULL: the canvas' own */
void      gr_canvas_target(GrCanvas* c, GrCanvasTarget* t);
void      gr_canvas_target_free(GrCanvasTarget* t);

/* damage: the area to draw again (empty = all of it), filled with clear first */
void gr_canvas_begin(GrCanvas* c, int w, int h, GrRectI damage, GrColor clear);
bool gr_canvas_visible(const GrCanvas* c, GrRectF r);   /* would anything of r be drawn? skip building it if not */
GrRectI gr_canvas_cut(const GrCanvas* c);              /* the pixels anything can be drawn into now: clip and damage */
uint32_t gr_canvas_serial(const GrCanvas* c);          /* frames begun: pictures made for one live until its end */
void gr_canvas_clip(GrCanvas* c, GrRectI clip);       /* until the next clip; an empty rect = all */
/* A clip inside the current one; returns the current one, for gr_canvas_clip to put back */
GrRectI gr_canvas_clip_push(GrCanvas* c, GrRectI clip);
void gr_canvas_rect(GrCanvas* c, GrRectF r, GrColor fill, float radius);
void gr_canvas_frame(GrCanvas* c, GrRectF r, GrColor fill, float radius, float border, GrColor border_color);
void gr_canvas_line(GrCanvas* c, float x0, float y0, float x1, float y1, float width, GrColor color);
/* A box shaded from one colour to another (blended premultiplied, as design gradients are): across, down, or
   across and darkening to black downwards (a colour picker's saturation and value square) */
typedef enum GrGradMode { GR_GRAD_ACROSS, GR_GRAD_ACROSS_DARKEN, GR_GRAD_DOWN } GrGradMode;
void gr_canvas_gradient(GrCanvas* c, GrRectF r, GrColor from, GrColor to, float radius, GrGradMode mode);
void gr_canvas_mask(GrCanvas* c, int x, int y, GrAtlasSlot s, GrColor color);   /* an atlas piece, pixel for pixel */
/* A picture (premultiplied, on the canvas' device; with mip levels it shrinks smoothly) into r; uv: the part
   of it, 0..1. The view must stay alive until gr_canvas_end. */
void gr_canvas_image(GrCanvas* c, GrRectF r, ID3D11ShaderResourceView* srv, GrRectF uv, float alpha);
/* The same, each picture pixel a sharp square: for looking closer than 1:1 */
void gr_canvas_image_sharp(GrCanvas* c, GrRectF r, ID3D11ShaderResourceView* srv, GrRectF uv, float alpha);
/* Draws the frame into the canvas' surface. False: the atlas was emptied meanwhile: draw the frame again. */
bool gr_canvas_end(GrCanvas* c, GrDevice* d);
/* Copies an area of the surface into a texture of the same size (the window's back buffer) */
void gr_canvas_copy(GrCanvas* c, GrDevice* d, ID3D11Texture2D* dst, GrRectI area);
size_t gr_canvas_shapes(const GrCanvas* c);           /* shapes drawn in the last frame */
size_t gr_canvas_culled(const GrCanvas* c);           /* shapes dropped in it as unseen */

#endif
