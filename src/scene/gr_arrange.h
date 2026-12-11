#ifndef GR_ARRANGE_H
#define GR_ARRANGE_H

/* Arranging a scene's layers, apart from any interface (the Scene Composer, a control surface or a script):
   the layers as a tree to list, the layer under a point, a box drawn with a tool, a layer dropped somewhere
   else in the tree, and aligning and distributing layers against the selection, their container, the
   canvas or one of them. Layers inside groups are in their group's space (docs/design.md): everything here
   works across groups, turned layers included. */

#include "scene/gr_scene.h"

/* ---- The tree, as a list: top first, each group followed by what it holds ---- */
typedef struct GrLayerRow {
    uint32_t index;                 /* in the scene's layers */
    uint16_t depth;                 /* 0: at the top level */
    bool     group, open, kids;     /* a group; shown open; holding anything */
    int8_t   proc;                  /* for a list that shows processing too: its place in the layer's (-1: the layer itself) */
} GrLayerRow;
/* Rows of the layers that can be seen (inside closed groups, not); closed: ids of groups shown closed (NULL:
   all open). Returns how many; out may hold fewer (cap), the count is all of them. */
size_t gr_arrange_rows(const GrScene* sc, const GrObjId* closed, size_t nclosed, GrLayerRow* out, size_t cap);

/* ---- Where a layer is ---- */
/* Its own space (0..w, 0..h) onto the scene's canvas: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5 */
void   gr_arrange_matrix(GrScene* sc, const GrLayer* l, float* m);
/* The box it covers on the canvas (turned: the box around it) */
GrRectF gr_arrange_bounds(GrScene* sc, const GrLayer* l);
/* The topmost layer of a flattened plan (gr_scene_plan) under canvas point (x, y), at most `slop` canvas pixels
   off; hidden ones are passed over, locked ones count. 0: none. Group frames count as their group. */
GrObjId gr_arrange_pick(const GrDrawList* plan, float x, float y, float slop);
/* A move of (dx, dy) on the canvas as a move of the layer's own x and y (its group may be turned) */
void   gr_arrange_delta(GrScene* sc, const GrLayer* l, float dx, float dy, float* lx, float* ly);
/* A canvas point in the space of group `parent` (0: the canvas itself) */
void   gr_arrange_into(GrScene* sc, GrObjId parent, float x, float y, float* px, float* py);
/* The outermost group holding the layer (itself at the top level), and the one just under `inside` on the way */
GrObjId gr_arrange_top(GrScene* sc, GrObjId id);
GrObjId gr_arrange_below(GrScene* sc, GrObjId id, GrObjId inside);

/* ---- Drawing with a tool ---- */
/* The box from where a drag began to where it is: square (or round) with `even`, grown from the first point
   both ways with `centred` */
GrRectF gr_arrange_box(float x0, float y0, float x1, float y1, bool even, bool centred);

/* ---- Moving in the tree ---- */
typedef enum GrDrop { GR_DROP_ABOVE, GR_DROP_BELOW, GR_DROP_INTO } GrDrop;
/* Layer id put above or below target (as the list shows them: above is drawn over it), or into a group
   (on top of what it holds). It keeps where it is on the canvas. False: not possible (into itself...) */
bool   gr_arrange_drop(GrProduction* P, GrScene* sc, GrObjId id, GrObjId target, GrDrop where);

/* ---- Aligning ---- */
typedef enum GrAlign {
    GR_ALIGN_LEFT, GR_ALIGN_HCENTER, GR_ALIGN_RIGHT, GR_ALIGN_TOP, GR_ALIGN_VCENTER, GR_ALIGN_BOTTOM,
    GR_DISTRIBUTE_H, GR_DISTRIBUTE_V,       /* centres evenly apart, the outermost two staying */
    GR_SPACE_H, GR_SPACE_V,                 /* the same gap between each, the outermost two staying */
    GR_ALIGNS
} GrAlign;
typedef enum GrAlignTo {
    GR_TO_SELECTION,                        /* the box around all of them (one alone: its container) */
    GR_TO_CONTAINER,                        /* each one's group (the canvas at the top level) */
    GR_TO_CANVAS,
    GR_TO_KEY,                              /* one of them, which stays (one alone: its container) */
    GR_ALIGN_TOS
} GrAlignTo;
extern const wchar_t* const gr_align_labels[GR_ALIGNS];
extern const wchar_t* const gr_align_to_labels[GR_ALIGN_TOS];
/* Moves the layers (locked ones stay); distributing needs three (spacing two, against a container or the
   canvas: then they spread across it). Returns how many moved. */
int    gr_arrange_align(GrProduction* P, GrScene* sc, const GrObjId* ids, size_t n, GrAlign how, GrAlignTo to, GrObjId key);

#endif
