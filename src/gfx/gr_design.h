#ifndef GR_DESIGN_H
#define GR_DESIGN_H

/* Design elements drawn on the card (docs/design.md, Rendering): a flattened list's shapes, text, groups
   and clipping sets, composed in 16-bit floating point and turned into 8 bits once, at the very end.

   - Rectangles (and group frames): exact distance fields, fill and stroke, any corner radii; joins exact
     on sharp corners. Everything else: coverage rasterised on the processor (gfx/gr_raster, gfx/gr_textpath)
     in the picture's own pixels, cached until the shape or its place changes.
   - Paints: solid, linear, radial, angular and diamond gradients, evaluated per pixel in the element's space.
   - Blend modes: normal and add by the card's blending, the rest (W3C's formulas) by reading what is below.
   - Clipping: a set drawn apart; clipped layers only where it already has coverage, the base's opacity, blend
     and styles over the whole.
   - Groups drawn apart when they must be (opacity, a blend mode, clipping their content, styles).
   - Styles, all from the layer's own raw coverage (the raw chain): drop shadow and outer glow beneath, inner
     shadow and inner glow within; a layer blur on its content. Separable Gaussian blurs, made at a reduced
     size for large radii.

   Sources are given as rectangles with their pictures (GrDesignPic); one that isn't is not drawn. */

#include "gfx/gr_device.h"
#include "scene/gr_scene.h"

typedef struct GrDesign GrDesign;
#define GR_DESIGN_SLOTS 24

/* The shaders compile once, on a worker; NULL until then: ask again later */
void      gr_design_warm(void);
bool      gr_design_wait(int ms);              /* waits up to ms for them; true: ready */
GrDesign* gr_design_create(void);
void      gr_design_destroy(GrDesign* g);
void      gr_design_lost(GrDesign* g);          /* lets go of everything on the device */

/* The picture: w x h pixels; the canvas point (ox, oy) at its top left; k pixels per canvas pixel */
typedef struct GrDesignView { int w, h; float k, ox, oy; } GrDesignView;

/* A source's picture, drawn in place of its item's fill (the item given as a rectangle): premultiplied; opaque:
   its alpha is not read. Cropped as the item says, keyed by its look's key when its blend is a key. */
typedef struct GrDesignPic { ID3D11ShaderResourceView* srv; bool opaque; } GrDesignPic;

/* Items [from, to) of a flattened list (pics: one for each item of the list, or NULL) into picture `slot` (0..GR_DESIGN_SLOTS-1), over `under` (0: transparent; the
   scene's background when nothing else is below, so blend modes have something to work on). Returns the
   picture, premultiplied BGRA, valid until the slot is drawn again; NULL if it couldn't be drawn. */
ID3D11ShaderResourceView* gr_design_draw(GrDesign* g, GrDevice* d, const GrDrawList* list, const GrDesignPic* pics, size_t from, size_t to,
                                         const GrDesignView* v, GrColor under, int slot);

/* A free picture slot for frame rame (slots taken in an earlier frame are free again, its pictures shown);
   -1: all taken. Slots unused for a while let go of their memory. */
int    gr_design_slot(GrDesign* g, uint32_t frame);

/* The picture lies in the top left of its slot's texture (which only grows): the part of it, 0..1, to show */
void   gr_design_uv(const GrDesign* g, int slot, float* u, float* v);

/* For tests: a slot's last picture read back (waits for the card), w x h BGRA, premultiplied */
bool   gr_design_read(GrDesign* g, GrDevice* d, int slot, uint32_t* out);
/* Shapes rasterised in the last draw (not found in the cache), and masks kept */
size_t gr_design_rasterised(const GrDesign* g);
size_t gr_design_cached(const GrDesign* g);

#endif
