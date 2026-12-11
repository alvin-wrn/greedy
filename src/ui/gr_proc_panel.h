#ifndef GR_PROC_PANEL_H
#define GR_PROC_PANEL_H

/* A processing layer's settings, in a small window of its own: what the effect does, its values as sliders,
   dials for angles, switches and colours, and whether it is on. Several can be open at once, one per effect;
   when all are, the one opened longest ago shows the new one. What it edits is the layer (scene/gr_proc). */

#include "ui/gr_panel.h"
#include "scene/gr_scene.h"

#define GR_PROC_PANELS 4

/* The windows, made once: the app gives them their place and says how one is opened or closed */
GrPanel* gr_proc_panel_create(int i);
void     gr_proc_panel_destroy(GrPanel* p);
typedef struct GrProcHost { void* ctx; void (*open)(void* ctx, GrPanel* p, bool open, float h_dip /* as tall as it needs */); bool (*is_open)(void* ctx, GrPanel* p); } GrProcHost;
void     gr_proc_panel_host(const GrProcHost* host);

/* Effect `at` of a scene's layer */
void     gr_proc_panel_show(GrObjId scene, GrObjId layer, int at);
/* The layer's effects changed places (to -1: it was taken away): its windows follow */
void     gr_proc_panel_moved(GrObjId layer, int from, int to);

#endif
