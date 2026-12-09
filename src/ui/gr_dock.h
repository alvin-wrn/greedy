#ifndef GR_DOCK_H
#define GR_DOCK_H

/* A panel docked to the right of the work area, as panels are in image and video editors: a header
   with its name and a close button, a body that scrolls with the wheel, and a left edge that is dragged
   to resize it. What goes in the body is drawn by its owner. */

#include "ui/gr_ui.h"

typedef enum GrDockHit { GR_DOCK_NONE, GR_DOCK_BODY, GR_DOCK_HEADER, GR_DOCK_CLOSE, GR_DOCK_SPLITTER } GrDockHit;

typedef struct GrDock {
    float     width_dip;
    float     scroll;               /* pixels the body is scrolled down */
    float     content_h;            /* height of what the body holds, from the last draw */
    GrRectF   rect, header, body, close, splitter;
    GrDockHit hover;
    bool      close_press;
    bool      dragging;
    float     drag_offset;          /* mouse x minus the panel's left edge when the drag began */
} GrDock;

void      gr_dock_init(GrDock* d);
void      gr_dock_layout(GrDock* d, const GrUi* ui, GrRectF area);     /* area: the whole work area */
GrDockHit gr_dock_hit(const GrDock* d, float x, float y);
void      gr_dock_draw(const GrDock* d, GrUi* ui, const wchar_t* title);
void      gr_dock_draw_scrollbar(const GrDock* d, GrUi* ui);
bool      gr_dock_scroll(GrDock* d, float dy);                       /* true if it moved */
void      gr_dock_drag(GrDock* d, const GrUi* ui, float mouse_x, GrRectF area);

#endif
