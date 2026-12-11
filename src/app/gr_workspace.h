#ifndef GR_WORKSPACE_H
#define GR_WORKSPACE_H

/* The workspace: where the panels are, as in video and image editors. Panels live in groups (tabs).
   The main window has four zones: left, right, bottom (between the sides) and center (what is left).
   Each zone holds a stack of groups (top to bottom; the bottom zone left to right), each group with
   its own tabs; a group can also float in a window of its own, anywhere.
   - A tab or a group's header dragged out of the main window floats it under the cursor.
   - A floating window dragged over the main window shows where it would dock, and docks there when
     let go: on a group's header, as more tabs of it; near a group's top or bottom edge (left or right
     in the bottom zone), as a new group above or below it; near an edge of the main window, into
     that zone when it is empty; on the target in the middle, into the center. Anywhere else it just
     moves, and with Ctrl held it never docks.
   - The sides hold columns side by side, as in image editors: a window dropped near a docked side group's
     left or right edge opens a new column there. The line between two columns sizes both; a side's inner
     edge sizes the column nearest the center.
   - A tab dragged out of a floating group takes that panel into a window of its own.
   Where every panel was (zone, place in the stack, share of it, window, tab order, which tab is
   shown) is kept in the workspace settings, so the next start and the next opening put it back.

   The workspace knows panels only as GrPanel: what a panel shows is its own business. */

#include "app/gr_panelwin.h"

typedef struct GrWsHost {
    void*     ctx;
    HWND      hwnd;                                       /* the main window */
    void      (*invalidate)(void* ctx, GrRectI r);         /* in the main window */
    void      (*render_now)(void* ctx);                    /* draw the main window at its next frame */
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
    GrPlace  home;              /* the zone it was last docked in: where its dock button sends it */
    RECT     float_rect;        /* its window, when it floats */
    int      key;               /* panels with the same key open in the same group */
    int      slot;              /* docked: its group's place in the zone's stack */
    int      col;               /* docked in a side: its group's column */
    float    weight;            /* docked: its group's share of the stack */
} GrWsPanel;

#define GR_WS_ZONES 4           /* GR_PLACE_LEFT .. GR_PLACE_CENTER */
#define GR_WS_COLS  8           /* columns a side can hold */

typedef struct GrWsZone {
    GR_VEC(GrWsGroup*) groups;  /* left, right: column by column (left to right), top to bottom in each;
                                   center: top to bottom; bottom: left to right */
    float   size_dip;           /* bottom: height (kept while it is empty) */
    float   col_dip[GR_WS_COLS];    /* left, right: each column's width */
    GrRectF col_rect[GR_WS_COLS];   /* from the last layout */
    GrRectF rect;               /* from the last layout; empty while the zone is */
} GrWsZone;

/* A line between parts that is dragged: a zone's inner edge (index -1), the line after group i (index >= 0,
   between two groups of one column) or, in a side, the line after column c (index -2 - c) */
typedef struct GrWsSplit { int zone, index; } GrWsSplit;

typedef enum GrWsDropKind { GR_WS_DROP_NONE, GR_WS_DROP_TABS, GR_WS_DROP_BEFORE, GR_WS_DROP_AFTER, GR_WS_DROP_ZONE,
                            GR_WS_DROP_LEFT, GR_WS_DROP_RIGHT /* a side: a new column beside the group's */ } GrWsDropKind;
typedef struct GrWsDrop {
    GrWsDropKind kind;
    int          zone, index;   /* the zone, and the group it joins or goes beside */
    GrRectF      show;          /* where it would go */
} GrWsDrop;

typedef struct GrWorkspace {
    GrWsHost         host;
    GR_VEC(GrWsPanel) panels;
    GrWsZone         zone[GR_WS_ZONES];
    GR_VEC(GrWsGroup*) floats;
    GrRectF          area;                  /* where docked groups go, from the last layout */
    GrRectF          work;                  /* what is left: empty when the center holds groups */
    GrRectF          target;                /* the center's target, shown while a window is dragged */
    GrWsDrop         drop;                  /* where the window dragged now would dock */
    bool             dragging;              /* a floating window is being moved */
    bool             active, reduced_motion;
    int              next_key;
    bool             restoring;             /* panels reopened as they were: zones keep the sizes saved */
    /* What the mouse is doing in the main window */
    GrWsGroup*       hover;
    GrWsGroup*       pressed;               /* a button, a tab or the header held down */
    int              press_tab;
    bool             header_down;
    float            press_x, press_y;
    bool             sizing, split_hot;     /* a line is dragged; the mouse is over one */
    GrWsSplit        split, hot_split;
    float            split_offset;          /* the mouse minus the line when the drag began */
    bool             side_full[2];          /* left, right: the side runs the whole height, past the bottom zone (by default the bottom has the corner) */
    int              corner_hot, corner_press;   /* the junction under the mouse / pressed: 0 left, 1 right, -1 none */
    GrWsGroup*       body;                  /* a press in its body goes on */
    GrPanel*         focus;                 /* takes the keyboard in the main window */
} GrWorkspace;

void     gr_ws_init(GrWorkspace* ws, const GrWsHost* host);
void     gr_ws_free(GrWorkspace* ws);
void     gr_ws_add(GrWorkspace* ws, GrPanel* p, GrPlace place);    /* known, not open */
void     gr_ws_open(GrWorkspace* ws, GrPanel* p, bool open);
/* In a small window of its own by the mouse, this size (device-independent pixels); already open: as it is */
void     gr_ws_open_small(GrWorkspace* ws, GrPanel* p, float w_dip, float h_dip);
bool     gr_ws_is_open(const GrWorkspace* ws, const GrPanel* p);
void     gr_ws_restore(GrWorkspace* ws);         /* from the settings */
void     gr_ws_save(GrWorkspace* ws);            /* into the settings */

/* The main window: lay the docked groups out in `area`; returns what is left for the work (empty when
   the center holds groups) */
GrRectF  gr_ws_layout(GrWorkspace* ws, GrUi* ui, GrRectF area);
void     gr_ws_draw(GrWorkspace* ws, GrUi* ui);
/* Input in the main window's client area; true: the workspace took it */
bool     gr_ws_mouse_move(GrWorkspace* ws, float x, float y);
bool     gr_ws_mouse_down(GrWorkspace* ws, float x, float y, int clicks);
bool     gr_ws_mouse_up(GrWorkspace* ws, float x, float y);
bool     gr_ws_context(GrWorkspace* ws, float x, float y);      /* the right button let go */
void     gr_ws_mouse_leave(GrWorkspace* ws);
bool     gr_ws_wheel(GrWorkspace* ws, float x, float y, float dy);
/* The keyboard to a panel that can be seen; true: it is docked in the main window, false: in one of its own (or nowhere) */
bool     gr_ws_focus(GrWorkspace* ws, GrPanel* p);
bool     gr_ws_key(GrWorkspace* ws, UINT vk, bool ctrl, bool shift);
bool     gr_ws_char(GrWorkspace* ws, wchar_t c);
bool     gr_ws_set_cursor(GrWorkspace* ws, float x, float y);
void     gr_ws_capture_lost(GrWorkspace* ws);
bool     gr_ws_dragging(const GrWorkspace* ws);  /* a splitter or a press is held */

/* The windows as dragging between panels sees them (ui/gr_dnd) */
bool     gr_ws_to_screen(GrWorkspace* ws, const GrPanel* p, float x, float y, POINT* out);
GrPanel* gr_ws_panel_at(GrWorkspace* ws, POINT screen, float* x, float* y);
/* Floating windows */
void     gr_ws_set_active(GrWorkspace* ws, bool active);
void     gr_ws_set_motion(GrWorkspace* ws, bool reduced);
bool     gr_ws_owns(const GrWorkspace* ws, HWND h);
void     gr_ws_device_lost(GrWorkspace* ws);
void     gr_ws_device_new(GrWorkspace* ws, GrDevice* d);
/* The card caught up: floating windows holding a frame back draw it now */
void     gr_ws_kick(GrWorkspace* ws);
void     gr_ws_watch(GrWorkspace* ws, int64_t now);     /* every float's watchdog */
void     gr_ws_unstarve(GrWorkspace* ws, int64_t now);

#endif
