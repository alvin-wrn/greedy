#ifndef GR_LAYOUT_H
#define GR_LAYOUT_H

/* Layouts: where the pictures of a scene go, worked out apart from any interface. A layout is a set of cells
   on the canvas (full frame, side by side, picture in picture in any corner, one main and a column of
   others, an automatic grid); each picture goes into its cell kept to its own shape (fitted, centred) or
   filling it (cropped evenly, as a multiview does). Margins keep pictures inside the title-safe area;
   gaps keep them apart.

   Applied to a scene, the layers that show pictures (devices, files, scenes, replays; visible and not
   locked; mattes and titles stay where they are) are taken bottom to top: the first is the main picture,
   the background of a picture in picture. */

#include "scene/gr_scene.h"

typedef enum GrLayoutKind {
    GR_LAYOUT_FULL,                 /* every picture fills the frame (one shows) */
    GR_LAYOUT_SIDE,                 /* two side by side */
    GR_LAYOUT_STACK,                /* two one above the other */
    GR_LAYOUT_PIP_TR, GR_LAYOUT_PIP_TL, GR_LAYOUT_PIP_BR, GR_LAYOUT_PIP_BL,   /* main full, others inset in a corner */
    GR_LAYOUT_MAIN_RIGHT,           /* a main picture and a column of the others on the right */
    GR_LAYOUT_MAIN_BOTTOM,          /* a main picture and a row of the others below */
    GR_LAYOUT_GRID,                 /* as many as there are, in the squarest grid */
    GR_LAYOUT_KINDS
} GrLayoutKind;

extern const wchar_t* const gr_layout_names[GR_LAYOUT_KINDS];
extern const wchar_t* const gr_layout_tips[GR_LAYOUT_KINDS];

typedef struct GrCell { float x, y, w, h; } GrCell;

/* The cells of a layout for n pictures on a w x h canvas; margin and gap as fractions of the height
   (0.05 = title safe). Returns how many cells (at most cap). */
int     gr_layout_cells(GrLayoutKind k, int n, float w, float h, float margin, float gap, GrCell* out, int cap);
/* A picture of aspect a (w / h) in a cell: fitted inside, or filling it (crop says how much of the
   picture to cut on each side, 0..0.5) */
GrCell  gr_layout_fit(GrCell cell, float aspect, bool fill, float* crop_x, float* crop_y);
/* Arranges a scene's picture layers; returns how many were placed. Changes go through the property table
   (saved, told, recordable). */
int     gr_layout_apply(GrProduction* P, GrScene* sc, GrLayoutKind k, float margin, float gap, bool fill);

#endif
