#ifndef GR_GROUP_H
#define GR_GROUP_H

/* A group of panels shown together as tabs: docked in one of the main window's zones (stacked with
   other groups there) or floating in a window of its own. Which panels, in which order, and which one
   is shown. */

#include "ui/gr_dock.h"
#include "ui/gr_panel.h"

/* The zones of the main window, as in video editors (the first four), or a window of its own */
typedef enum GrPlace { GR_PLACE_LEFT, GR_PLACE_RIGHT, GR_PLACE_BOTTOM, GR_PLACE_CENTER, GR_PLACE_FLOAT } GrPlace;

typedef struct GrGroup {
    GrPanel* panels[GR_DOCK_TABS];
    int      count;
    int      active;
    GrPlace  place;
    GrDock   dock;
} GrGroup;

static inline GrPanel* gr_group_panel(const GrGroup* g) {
    return g->count > 0 && g->active >= 0 && g->active < g->count ? g->panels[g->active] : NULL;
}

/* The frame's tabs follow the group */
static inline void gr_group_sync(GrGroup* g) {
    g->dock.tabs = g->count;
    for (int i = 0; i < g->count; ++i) g->dock.title[i] = g->panels[i]->title;
    g->dock.active = g->active;
    g->dock.floating = g->place == GR_PLACE_FLOAT;
}

static inline int gr_group_find(const GrGroup* g, const GrPanel* p) {
    for (int i = 0; i < g->count; ++i) if (g->panels[i] == p) return i;
    return -1;
}

#endif
