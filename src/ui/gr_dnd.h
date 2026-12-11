#ifndef GR_DND_H
#define GR_DND_H

/* Dragging a thing from one panel to another, across Greedy's windows: a device or a file from a browser
   into a scene, its list of layers... The panel it comes from holds the mouse the whole way and passes it on
   (gr_dnd_move from its drag, gr_dnd_end from its release); the panel under it hears through its `drop`. A
   small label follows the mouse. Escape gives up. Interface thread. */

#include "ui/gr_panel.h"
#include "base/gr_res.h"

typedef enum GrDragKind { GR_DRAG_RES = 1, GR_DRAG_FILE, GR_DRAG_SCENE } GrDragKind;

typedef struct GrDragItem {
    GrDragKind kind;
    GrResId    res;
    uint32_t   scene;                   /* a scene of the production */
    wchar_t    path[MAX_PATH];
    wchar_t    name[128];
} GrDragItem;

typedef enum GrDropPhase { GR_DROP_OVER, GR_DROP_LEAVE, GR_DROP_HERE } GrDropPhase;

/* Who knows the windows: from a point of one panel to the screen, and from the screen to the panel there (NULL:
   none, or another program's window) and its point */
typedef struct GrDndHost {
    void*    ctx;
    HWND     owner;
    bool     (*to_screen)(void* ctx, const GrPanel* p, float x, float y, POINT* out);
    GrPanel* (*panel_at)(void* ctx, POINT screen, float* x, float* y);
} GrDndHost;

void gr_dnd_init(const GrDndHost* host);
bool gr_dnd_begin(GrPanel* from, const GrDragItem* item);
bool gr_dnd_active(const GrPanel* from);           /* something of this panel's is being dragged */
bool gr_dnd_elsewhere(const GrPanel* from);        /* it is over another panel now, not the one it comes from */
void gr_dnd_move(GrPanel* from, float x, float y);
bool gr_dnd_end(GrPanel* from, float x, float y);  /* true: there was a drag (so the release isn't a click) */
void gr_dnd_cancel(void);

#endif
