#ifndef GR_SCENEDRAW_H
#define GR_SCENEDRAW_H

/* A scene of the production drawn on the canvas, fitted into a box: as a layout (every layer's box, named,
   for the composer) or as the result (mattes, titles with their texts, the scene's background; device and
   file sources with their live pictures (scene/gr_pictures), a labelled slate while one has none). A bank's output is
   drawn with its transition as it stands: mix, dip, wipe, push. */

#include "scene/gr_scene.h"
#include "ui/gr_ui.h"

/* Where a canvas of w × h lands inside box, kept to its shape */
GrRectF gr_scene_fit(GrRectF box, int w, int h);
/* stage: where the scene's canvas is on screen (from gr_scene_fit) */
/* Items a view draws of one scene at most (a frame's worth on the window's thread): the topmost */
#define GR_SCENE_DRAW_MAX 3000
/* Of those, the topmost this many get their name written on them (text costs more than shapes) */
#define GR_SCENE_LABEL_MAX 160
void    gr_scene_draw(GrUi* ui, GrProduction* P, GrObjId scene, GrRectF stage, bool layout, float alpha, GrDrawList* scratch);
/* Design elements are drawn on the card: on losing the device, and at the end */
void    gr_scene_draw_lost(void);
void    gr_scene_draw_free(void);
/* A bank's program as it is on air now, transition included */
void    gr_bank_draw(GrUi* ui, GrProduction* P, const GrBank* b, GrRectF box, GrDrawList* scratch);

#endif
