#ifndef GR_DOCK_H
#define GR_DOCK_H

/* A panel, as panels are in image and video editors: a header with its name, a button that takes it
   out into a window of its own (or back), and a close button; a body that scrolls with the wheel.
   Docked on either side of the work area, its inner edge is dragged to resize it; floating, it fills
   its own window. What goes in the body is drawn by its owner. */
#include "ui/gr_ui.h"

typedef enum GrDockHit { GR_DOCK_NONE, GR_DOCK_BODY, GR_DOCK_HEADER, GR_DOCK_CLOSE, GR_DOCK_AUX, GR_DOCK_SPLITTER } GrDockHit;

typedef struct GrDock {
    float     width_dip;
    float     scroll;               /* pixels the body is scrolled down */
    float     content_h;            /* height of what the body holds, from the last draw */
    bool      floating;             /* in a window of its own: fills it, no splitter */
    bool      left;                 /* docked on the left of the work area instead of the right */
    GrRectF   rect, header, body, close, aux, splitter;
    GrDockHit hover, press;         /* press: a button held down */
    bool      dragging;             /* the splitter */
    float     drag_offset;          /* mouse x minus the panel's inner edge when the drag began */
} GrDock;

void      gr_dock_init(GrDock* d);
/* area: the whole work area when docked, the window when floating */
void      gr_dock_layout(GrDock* d, const GrUi* ui, GrRectF area);
GrDockHit gr_dock_hit(const GrDock* d, float x, float y);
void      gr_dock_draw(const GrDock* d, GrUi* ui, const wchar_t* title);
void      gr_dock_draw_scrollbar(const GrDock* d, GrUi* ui);
bool      gr_dock_scroll(GrDock* d, float dy);                       /* true if it moved */
void      gr_dock_drag(GrDock* d, const GrUi* ui, float mouse_x, GrRectF area);
/* The parts that change with the mouse: header, edge and scroll bar, not the content */
void      gr_dock_chrome(const GrDock* d, const GrUi* ui, GrRectF out[3]);

#endif
