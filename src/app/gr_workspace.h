#ifndef GR_WORKSPACE_H
#define GR_WORKSPACE_H

/* The workspace: where the panels are. Panels live in groups (tabs); a group is docked on the left or
   the right of the main window or floats in a window of its own, as in image and video editors:
   - a tab or a group's header dragged out of the main window floats it under the cursor;
   - a floating window dragged near either edge of the main window docks there (a highlight shows
     where), joining the group already docked on that side as more tabs;
   - a tab dragged out of a floating group takes that panel into a window of its own.
   Where every panel was (side, window position, size, tab order, which tab is shown) is kept in the
   workspace settings, so the next start and the next opening of a panel put it back.

   The workspace knows panels only as GrPanel: what a panel shows is its own business. */

#include "app/gr_panelwin.h"

typedef struct GrWsHost {
    void*     ctx;
    HWND      hwnd;                                       /* the main window */
    void      (*invalidate)(void* ctx, GrRectI r);         /* in the main window */
    void      (*render_now)(void* ctx);                    /* draw the main window now (move loops) */
    void      (*relayout)(void* ctx);                      /* the work area changed */
    GrUi      (*ui)(void* ctx);                            /* the main window's */
    GrDevice* (*device)(void* ctx);
    void      (*active)(void* ctx, bool on);               /* the app became active or inactive through a panel window */
    void      (*key)(void* ctx, UINT vk);                  /* a key no panel used */
} GrWsHost;

typedef struct GrWsGroup GrWsGroup;

typedef struct GrWsPanel {
    GrPanel* panel;
    GrPlace  place;             /* where it goes when it opens */
    RECT     float_rect;        /* its window, when it floats */
    int      key;               /* panels with the same key float together */
} GrWsPanel;

typedef struct GrWorkspace {
    GrWsHost         host;
    GR_VEC(GrWsPanel) panels;
    GrWsGroup*       side[2];               /* docked: [0] left, [1] right */
    GR_VEC(GrWsGroup*) floats;
    float            side_w[2];             /* DIP, kept while a side is empty */
    GrRectF          area;                  /* where docked groups go, from the last layout */
    int              preview;               /* a floating group would dock here: -1 left, 1 right */
    bool             active, reduced_motion;
    int              next_key;
    /* What the mouse is doing in the main window */
    GrWsGroup*       hover;
    GrWsGroup*       pressed;               /* a button, a tab or the header held down */
    int              press_tab;
    bool             header_down;
    float            press_x, press_y;
    GrWsGroup*       sizing;                /* its splitter is dragged */
    GrWsGroup*       body;                  /* a press in its body goes on */
    GrPanel*         focus;                 /* takes the keyboard in the main window */
} GrWorkspace;

void     gr_ws_init(GrWorkspace* ws, const GrWsHost* host);
void     gr_ws_free(GrWorkspace* ws);
void     gr_ws_add(GrWorkspace* ws, GrPanel* p, GrPlace place);    /* known, not open */
void     gr_ws_open(GrWorkspace* ws, GrPanel* p, bool open);
bool     gr_ws_is_open(const GrWorkspace* ws, const GrPanel* p);
void     gr_ws_restore(GrWorkspace* ws);         /* from the settings */
void     gr_ws_save(GrWorkspace* ws);            /* into the settings */

/* The main window: lay the docked groups out in `area`; returns what is left for the work */
GrRectF  gr_ws_layout(GrWorkspace* ws, GrUi* ui, GrRectF area);
void     gr_ws_draw(GrWorkspace* ws, GrUi* ui);
/* Input in the main window's client area; true: the workspace took it */
bool     gr_ws_mouse_move(GrWorkspace* ws, float x, float y);
bool     gr_ws_mouse_down(GrWorkspace* ws, float x, float y, int clicks);
bool     gr_ws_mouse_up(GrWorkspace* ws, float x, float y);
void     gr_ws_mouse_leave(GrWorkspace* ws);
bool     gr_ws_wheel(GrWorkspace* ws, float x, float y, float dy);
bool     gr_ws_key(GrWorkspace* ws, UINT vk, bool ctrl, bool shift);
bool     gr_ws_char(GrWorkspace* ws, wchar_t c);
bool     gr_ws_set_cursor(GrWorkspace* ws, float x, float y);
void     gr_ws_capture_lost(GrWorkspace* ws);
bool     gr_ws_dragging(const GrWorkspace* ws);  /* a splitter or a press is held */

/* Floating windows */
int      gr_ws_frames(GrWorkspace* ws, HANDLE* wait, GrPanelWin** who, int cap);   /* those with something to draw */
void     gr_ws_set_active(GrWorkspace* ws, bool active);
void     gr_ws_set_motion(GrWorkspace* ws, bool reduced);
bool     gr_ws_owns(const GrWorkspace* ws, HWND h);
void     gr_ws_device_lost(GrWorkspace* ws);
void     gr_ws_device_new(GrWorkspace* ws, GrDevice* d);

#endif
