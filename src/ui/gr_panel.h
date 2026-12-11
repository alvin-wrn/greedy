#ifndef GR_PANEL_H
#define GR_PANEL_H

/* A panel is a view: it shows the state of a part of Greedy that lives elsewhere, without a UI (the
   file scanner, the device registry, the performance sampler), and turns clicks into commands or calls
   on that part. A panel keeps only what is about showing (its scroll, its hovered row); everything
   else can be rebuilt from the model, so a panel can be redesigned, replaced or shown twice without
   touching what it shows.

   To the workspace that docks and floats it, a panel is a title, a body it draws, and the input that
   lands in that body. While it draws, a panel records where its controls are (hit regions, each with
   an id; every control records its region even when the partial redraw doesn't reach it). The mouse
   is matched against those regions without drawing anything: when it moves onto another control only
   the two controls are drawn again, and a press, a drag or a release reaches the panel as the
   control's id. A panel draws only what it can see (lists are virtual: rows off screen are not even
   laid out) and asks for exactly the area that changed to be drawn again. */

#include "base/gr_vec.h"
#include "ui/gr_ui.h"

#define GR_HIT_NONE 0u
#define GR_POPUP_COVER 0xFFFFFEu            /* the index of the hit an open menu (ui/gr_popup) covers the panel with */

typedef enum GrCursor { GR_CURSOR_ARROW, GR_CURSOR_HAND, GR_CURSOR_IBEAM, GR_CURSOR_SIZEWE, GR_CURSOR_CROSS, GR_CURSOR_SIZENS } GrCursor;

typedef struct GrHit { uint32_t id; GrRectF r; uint8_t cursor; int32_t tip; } GrHit;   /* tip: offset in the panel's tips, -1 none */

typedef struct GrPanel GrPanel;
struct GrDragItem;

struct GrPanel {
    const char*    id;                  /* stable: settings keys ("media") */
    const wchar_t* title;
    void*          ctx;                 /* the view's own state */
    /* What the panel provides; any may be NULL */
    void  (*draw)(GrPanel* p, GrUi* ui, GrRectF body);
    void  (*press)(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl);
    void  (*drag)(GrPanel* p, uint32_t id, float x, float y);
    void  (*release)(GrPanel* p, uint32_t id, float x, float y, bool inside);
    bool  (*wheel)(GrPanel* p, float x, float y, float dy);         /* dy in pixels, down positive */
    bool  (*key)(GrPanel* p, UINT vk, bool ctrl, bool shift);       /* true: used */
    bool  (*chr)(GrPanel* p, wchar_t c);
    void  (*visible)(GrPanel* p, bool on);                          /* it can be seen, or not any more */
    void  (*hover)(GrPanel* p, uint32_t before, uint32_t now);      /* NULL: both controls are redrawn */
    void  (*move)(GrPanel* p, float x, float y, bool inside);       /* the mouse over the body, or gone (inside false); may be NULL */
    /* Something dragged from another panel (ui/gr_dnd) is over it, has left, or is let go (GrDropPhase): true if it
       takes it there */
    bool  (*drop)(GrPanel* p, const struct GrDragItem* item, int phase, float x, float y);
    bool           typing;         /* a text field of it has the keyboard, as last drawn */
    /* The right button let go over the body (id: the control under it): a menu of its own */
    void  (*context)(GrPanel* p, uint32_t id, float x, float y);
    /* Set by the workspace */
    int            comp;                /* its component: a crash in it stops only it (see gr_fault) */
    void*          host;
    void           (*damage)(void* host, GrPanel* p, GrRectF r);   /* r empty: the whole body */
    /* Kept by the workspace and the helpers below */
    GR_VEC(GrHit)  hits;
    GR_VEC(wchar_t) tips;               /* the hits' tooltips, made again with them at each draw */
    uint32_t       hot, active;         /* under the mouse; held down */
    bool           focused;             /* takes the keyboard */
    bool           shown;               /* visible now */
    int            clicks;              /* of the press going on: 2 = double click */
    GrRectF        body;                /* where it was last drawn */
    GrUi           ui;                  /* what it was last drawn with: for measuring between draws (ui.window: where) */
};

/* ---- For the panel, while drawing ---- */
void     gr_hit_add(GrPanel* p, uint32_t id, GrRectF r, GrCursor cursor);
GrRectF  gr_hit_rect(const GrPanel* p, uint32_t id);              /* empty if it isn't there */
/* A tooltip for the hit just added, or for the last one with this id: what it is and what it does, shown when
   the mouse rests on it (ui/gr_tooltip). The text is copied. */
void     gr_hit_tip(GrPanel* p, const wchar_t* text);
void     gr_hit_tip_id(GrPanel* p, uint32_t id, const wchar_t* text);
const wchar_t* gr_hit_tip_of(const GrPanel* p, uint32_t id);      /* NULL: none */
void     gr_panel_damage(GrPanel* p, GrRectF r);
void     gr_panel_damage_all(GrPanel* p);
void     gr_panel_damage_hit(GrPanel* p, uint32_t id);

/* Ids built from a kind and an index, so lists of thousands of rows need no table */
static inline uint32_t gr_id(uint32_t kind, uint32_t index) { return (kind << 24) | (index & 0xFFFFFFu); }
static inline uint32_t gr_id_kind(uint32_t id) { return id >> 24; }
static inline uint32_t gr_id_index(uint32_t id) { return id & 0xFFFFFFu; }

/* ---- For the window that shows it ---- */
void     gr_panel_draw(GrPanel* p, GrUi* ui, GrRectF body);       /* records the regions again */
uint32_t gr_hit_at(const GrPanel* p, float x, float y, GrCursor* cursor);
void     gr_panel_mouse_move(GrPanel* p, float x, float y);
void     gr_panel_mouse_down(GrPanel* p, float x, float y, int clicks, bool shift, bool ctrl);
void     gr_panel_mouse_up(GrPanel* p, float x, float y);
void     gr_panel_mouse_leave(GrPanel* p);
bool     gr_panel_wheel(GrPanel* p, float x, float y, float dy);
bool     gr_panel_key(GrPanel* p, UINT vk, bool ctrl, bool shift);
bool     gr_panel_char(GrPanel* p, wchar_t c);
void     gr_panel_context(GrPanel* p, float x, float y);
/* The one last pressed (the Edit menu acts on it); NULL: none, or it can't be seen any more */
GrPanel* gr_panel_last(void);
bool     gr_panel_drop(GrPanel* p, const struct GrDragItem* item, int phase, float x, float y);
GrCursor gr_panel_cursor(const GrPanel* p, float x, float y);
void     gr_panel_set_visible(GrPanel* p, bool on);
void     gr_panel_free(GrPanel* p);

#endif
