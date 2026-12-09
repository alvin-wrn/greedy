#ifndef GR_PANELWIN_H
#define GR_PANELWIN_H

/* A panel taken out of the main window into a window of its own, as in image and video editors: no
   Windows frame, the panel's header is its caption, resized from every edge, owned by the main window
   (above it, minimised with it, not on the taskbar). It draws with the main window's device, shaders,
   atlas and caches into a surface of its own, and like the main window draws again only what changed. */

#include "gfx/gr_swapchain.h"
#include "ui/gr_dock.h"

typedef enum GrPanelEvent {
    GR_PANEL_CLOSE,             /* its close button or Alt+F4 */
    GR_PANEL_DOCK,              /* its dock button, or a double click on its header */
    GR_PANEL_MOVING,            /* being dragged; the point is the cursor on the screen */
    GR_PANEL_MOVED,             /* the drag ended there */
    GR_PANEL_ACTIVE,            /* the app became active (point.x = 1) or inactive (0) through this window */
    GR_PANEL_KEY,               /* a key it doesn't use: point.x is the virtual key */
} GrPanelEvent;

typedef struct GrPanelHost {
    void*  ctx;
    /* Draws the body scrolled by `scroll`; returns the height of what it holds */
    float  (*draw)(void* ctx, GrUi* ui, GrRectF body, float scroll);
    void   (*event)(void* ctx, GrPanelEvent e, POINT p);
    GrDevice* dev;
    GrCanvas* canvas;
    GrFonts*  fonts;
    GrIcons*  icons;
} GrPanelHost;

typedef struct GrPanelWin {
    HWND           hwnd;
    GrPanelHost    host;
    const wchar_t* title;
    GrSwap         swap;
    GrCanvasTarget target;
    GrDock         dock;
    int            w, h;
    UINT           dpi;
    GrRectI        damage, prev_damage;
    int            stale_buffers;
    bool           full_present, frame_token;
    bool           active, reduced_motion, minimized;
    bool           tracking, moving, moved;
} GrPanelWin;

/* outer: the whole window on the screen. False: it couldn't be made. */
bool gr_panelwin_open(GrPanelWin* p, const GrPanelHost* host, HWND owner, RECT outer, const wchar_t* title, float scroll);
void gr_panelwin_close(GrPanelWin* p);
bool gr_panelwin_is_open(const GrPanelWin* p);
/* The size of the window that gives a panel of w × h pixels at this scale, and the panel's
   offset inside it (where its top left corner is) */
void gr_panelwin_outer_for(UINT dpi, int w, int h, int* outer_w, int* outer_h, int* left_inset);
void gr_panelwin_invalidate(GrPanelWin* p, GrRectI r);      /* empty: all of it */
void gr_panelwin_invalidate_body(GrPanelWin* p);
bool gr_panelwin_wants_frame(const GrPanelWin* p);
void gr_panelwin_render(GrPanelWin* p);
void gr_panelwin_set_active(GrPanelWin* p, bool active);    /* the app is active: the header shows it */
void gr_panelwin_set_motion(GrPanelWin* p, bool reduced);
/* Starts moving it with the mouse button still held down, as if its header had been grabbed */
void gr_panelwin_grab(GrPanelWin* p);
/* The device is about to go (its swap chain and surface go first), or a new one is ready */
void gr_panelwin_device_lost(GrPanelWin* p);
bool gr_panelwin_device_new(GrPanelWin* p, GrDevice* d);

#endif
