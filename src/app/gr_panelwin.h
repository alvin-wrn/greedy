#ifndef GR_PANELWIN_H
#define GR_PANELWIN_H

/* A group of panels taken out of the main window into a window of its own, as in image and video
   editors: no Windows frame, the group's header is its caption (its tabs are clicked and dragged),
   resized from every edge, owned by the main window (above it, minimised with it, not on the
   taskbar). It draws with the main window's device, shaders, atlas and caches into a surface of its
   own, and like the main window draws again only what changed. Input in the body goes to the panel
   shown; what the window can't decide (close, dock, tear a tab out) goes to its host. */

#include "app/gr_pace.h"
#include "app/gr_framestat.h"
#include "gfx/gr_swapchain.h"
#include "ui/gr_group.h"

typedef enum GrPanelEvent {
    GR_PANEL_CLOSE,             /* close button (point.x 0: the panel shown) or Alt+F4 (1: all of them) */
    GR_PANEL_DOCK,              /* dock button, or a double click on the header */
    GR_PANEL_MOVING,            /* being dragged; the point is the cursor on the screen */
    GR_PANEL_MOVED,             /* the drag ended there */
    GR_PANEL_ACTIVE,            /* the app became active (point.x = 1) or inactive (0) through this window */
    GR_PANEL_KEY,               /* a key nothing in it used: point.x is the virtual key */
    GR_PANEL_TAB,               /* a tab was clicked: point.x is its index */
    GR_PANEL_TEAR,              /* a tab was dragged out: point.x is its index */
} GrPanelEvent;

typedef struct GrPanelWin GrPanelWin;

typedef struct GrPanelHost {
    void*     ctx;
    void      (*event)(void* ctx, GrPanelWin* w, GrPanelEvent e, POINT p);
    GrDevice* dev;
    GrCanvas* canvas;
    GrFonts*  fonts;
    GrIcons*  icons;
} GrPanelHost;

struct GrPanelWin {
    HWND           hwnd;
    GrPanelHost    host;
    GrGroup*       group;
    GrSwap         swap;
    GrCanvasTarget target;
    int            w, h;
    UINT           dpi;
    GrRectI        damage, prev_damage;
    int            stale_buffers;
    bool           full_present, frame_token;
    GrPace         pace;            /* its frames, told by message (see gr_pace.h) */
    bool           draw_posted;
    int64_t        damage_since;                 /* ticks: when what is waiting to be drawn first came (0: nothing) */
    bool           healed;                       /* the watchdog stepped in for this wait (logged once) */
    bool           active, reduced_motion, minimized;
    bool           tracking;
    bool           body_down;       /* a press in the body goes on */
    int            tab_down;        /* a tab pressed: it may be dragged; -1 */
    POINT          press;
    /* Moved by its header with the window's own code, not Windows' move loop: the thread keeps running */
    bool           dragging, moved;
    bool        rescaling;              /* taking another screen's scale: not asked again meanwhile */
    bool           occluded;        /* nothing of it to see: it looks again now and then */
    GrFrameStat    fstat;
    POINT          grab;            /* the cursor's offset from the window's top left corner */
    RECT           drag_from;       /* where it was: Escape puts it back */
};

/* outer: the whole window on the screen. False: it couldn't be made. */
bool gr_panelwin_open(GrPanelWin* p, const GrPanelHost* host, GrGroup* g, HWND owner, RECT outer);
void gr_panelwin_close(GrPanelWin* p);
bool gr_panelwin_is_open(const GrPanelWin* p);
/* The size of the window that gives a panel of w × h pixels at this scale, and the panel's
   offset inside it (where its top left corner is) */
void gr_panelwin_outer_for(UINT dpi, int w, int h, int* outer_w, int* outer_h, int* left_inset);
void gr_panelwin_invalidate(GrPanelWin* p, GrRectI r);      /* empty: all of it */
bool gr_panelwin_wants_frame(const GrPanelWin* p);
void gr_panelwin_render(GrPanelWin* p);
/* Asks for its next frame if it has something to draw (after the card caught up) */
void gr_panelwin_kick(GrPanelWin* p);
/* The watchdog: a window that has waited too long to draw starts over (now: gr_clock_ticks) */
void gr_panelwin_watch(GrPanelWin* p, int64_t now);
void gr_panelwin_unstarve(GrPanelWin* p, int64_t now);   /* see gr_pace_sent */
void gr_panelwin_render_now(GrPanelWin* p);
void gr_panelwin_set_active(GrPanelWin* p, bool active);    /* the app is active: the header shows it */
void gr_panelwin_set_motion(GrPanelWin* p, bool reduced);
/* Starts moving it with the mouse button still held down, as if its header had been grabbed */
void gr_panelwin_grab(GrPanelWin* p);
/* The device is about to go (its swap chain and surface go first), or a new one is ready */
void gr_panelwin_device_lost(GrPanelWin* p);
bool gr_panelwin_device_new(GrPanelWin* p, GrDevice* d);

#endif
