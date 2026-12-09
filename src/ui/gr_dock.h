#ifndef GR_DOCK_H
#define GR_DOCK_H

/* The frame of a group of panels, as in image and video editors: a header with a tab for each panel
   in the group, a button that takes the group out into a window of its own (or back), and a close
   button for the panel shown; below, the body the panel shown draws in. It fills the rectangle it is
   given (a place in a docked stack, or its own window); the workspace sizes it and draws what lies
   between frames. The frame knows nothing of what the panels are: it is given their names. */

#include "ui/gr_ui.h"

#define GR_DOCK_TABS 16

typedef enum GrDockHit { GR_DOCK_NONE, GR_DOCK_BODY, GR_DOCK_HEADER, GR_DOCK_TAB, GR_DOCK_CLOSE, GR_DOCK_AUX } GrDockHit;

typedef struct GrDock {
    bool           floating;            /* in a window of its own: its button docks it */
    int            tabs;
    const wchar_t* title[GR_DOCK_TABS];
    int            active;              /* the tab shown */
    GrRectF        rect, header, body, close, aux;
    GrRectF        tab[GR_DOCK_TABS];
    GrDockHit      hover, press;        /* press: a button held down */
    int            hover_tab;
} GrDock;

void      gr_dock_init(GrDock* d);
void      gr_dock_layout(GrDock* d, GrUi* ui, GrRectF rect);
GrDockHit gr_dock_hit(const GrDock* d, float x, float y, int* tab);
void      gr_dock_draw(const GrDock* d, GrUi* ui);

#endif