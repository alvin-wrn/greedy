#ifndef GR_COMPOSE_H
#define GR_COMPOSE_H

/* Composing a scene, apart from any interface: what becomes a source (the same one each time a device or a
   file is used again), the layers added on top, Greedy's own graphics made with sensible starting texts,
   scenes nested inside others. The Scene Composer, a control surface or a script all compose through these. */

#include "scene/gr_scene.h"

/* The source of a device (res) or a file (path), made the first time; 0 if neither can be found */
GrObjId gr_compose_source(GrProduction* P, GrResId res, const wchar_t* path);
/* A layer showing a source on top of the scene, fitted to the canvas; returns its id (0: refused, error says why) */
GrObjId gr_compose_add(GrProduction* P, GrObjId scene, GrObjId source);
/* A matte (GR_SRC_COLOR) or a title of a kind, new, named after its kind ("Lower third 2"), as a layer */
GrObjId gr_compose_add_made(GrProduction* P, GrObjId scene, GrSrcKind kind, GrTitleKind title);
/* Another scene inside this one, half size, centred at (cx, cy) on the canvas (cx < 0: the centre) */
GrObjId gr_compose_nest(GrProduction* P, GrObjId scene, GrObjId inner, float cx, float cy);

extern const wchar_t* const gr_title_labels[GR_TITLE_KINDS];       /* "Lower third", "Full-screen graphic"... */

#endif
