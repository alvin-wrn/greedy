#ifndef GR_PROC_PANEL_H
#define GR_PROC_PANEL_H

/* Processors: a layer's effects, in a window of its own opened from the layer. At one side every processor there
   is, with a box to tick: those in use first, in the order the picture goes through them (dragged to another
   place, duplicated, thrown away), the rest after. At the other, the settings of the one selected: sliders, dials
   for angles, switches, colours; and for a layer with a picture, its source's curves, hue and levels with the
   picture they act on. What it edits is the layer (scene/gr_proc) and its source (scene/gr_gradeedit). */

#include "ui/gr_panel.h"
#include "scene/gr_scene.h"

/* The window, made once: the app gives it its place and says how it is opened or closed */
GrPanel* gr_proc_panel_create(void);
void     gr_proc_panel_destroy(GrPanel* p);
typedef struct GrProcHost { void* ctx; void (*open)(void* ctx, GrPanel* p, bool open); bool (*is_open)(void* ctx, GrPanel* p); } GrProcHost;
void     gr_proc_panel_host(const GrProcHost* host);

/* A scene's layer, at its effect `at` (-1: the first it has) */
void     gr_proc_panel_show(GrObjId scene, GrObjId layer, int at);
/* The layer's effects changed places (to -1: it was taken away): the window follows */
void     gr_proc_panel_moved(GrObjId layer, int from, int to);

#endif