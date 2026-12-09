#ifndef GR_DOCK_H
#define GR_DOCK_H

/* The frame of a group of panels, as in image and video editors: a header with a tab for each panel
   in the group, a button that takes the group out into a window of its own (or back), and a close
   button for the panel shown; below, the body the panel shown draws in. Docked on either side of the
   work area, its inner edge is dragged to resize it; floating, it fills its own window. The frame
   knows nothing of what the panels are: it is given their names. */

#include "ui/gr_ui.h"

#define GR_DOCK_TABS 16

typedef enum GrDockHit { GR_DOCK_NONE, GR_DOCK_BODY, GR_DOCK_HEADER, GR_DOCK_TAB, GR_DOCK_CLOSE, GR_DOCK_AUX, GR_DOCK_SPLITTER } GrDockHit;

typedef struct GrDock {
    float          width_dip;
    bool           floating;            /* in a window of its own: fills it, no splitter */
    bool           left;                /* docked on the left of the work area instead of the right */
    int            tabs;
    const wchar_t* title[GR_DOCK_TABS];
    int            active;              /* the tab shown */
    GrRectF        rect, header, body, close, aux, splitter;
    GrRectF        tab[GR_DOCK_TABS];
    GrDockHit      hover, press;        /* press: a button held down */
    int            hover_tab;
    bool           dragging;            /* the splitter */
    float          drag_offset;         /* mouse x minus the inner edge when the drag began */
} GrDock;

void      gr_dock_init(GrDock* d);
/* area: the whole space for docking (it takes its width from one side), or the window when floating */
void      gr_dock_layout(GrDock* d, GrUi* ui, GrRectF area);
float     gr_dock_width(const GrDock* d, const GrUi* ui, GrRectF area);
GrDockHit gr_dock_hit(const GrDock* d, float x, float y, int* tab);
void      gr_dock_draw(const GrDock* d, GrUi* ui);
void      gr_dock_drag(GrDock* d, const GrUi* ui, float mouse_x, GrRectF area);
/* The parts that change with the mouse: the header and the edge */
void      gr_dock_chrome(const GrDock* d, GrRectF out[2]);

#endif
