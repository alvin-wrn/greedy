#ifndef GR_CONTROLS_H
#define GR_CONTROLS_H

/* The controls panels are made of. Each one draws itself and records its hit region in the panel, with
   the id given; its hover and press come from the panel (p->hot, p->active). The panel turns presses
   into actions by id.

   Picked for the job: a segmented control for a few exclusive choices, a switch for on and off, a
   stepper (buttons, wheel and drag) for counts, chips for filters that combine, a two-handled slider on
   a logarithmic scale for sizes, and a scroll bar whose thumb can be dragged through any length. */

#include "ui/gr_panel.h"

/* An icon centred in r */
void  gr_draw_icon(GrUi* ui, GrIconId icon, GrRectF r, float dip, GrColor color);

/* A text button; returns its width. primary: tinted with the accent (the main action, quietly). */
float gr_button_width(GrUi* ui, const wchar_t* label, GrIconId icon);
void  gr_button(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, GrIconId icon, bool primary, bool enabled);
void  gr_icon_button(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, GrIconId icon, bool on);

/* Tabs across r, one id each: gr_id(kind, i). Returns nothing; the selected one is underlined. */
void  gr_tabs(GrUi* ui, GrPanel* p, uint32_t kind, GrRectF r, const wchar_t* const* labels, int n, int selected);
/* A segmented control: a few exclusive choices in one field */
void  gr_segmented(GrUi* ui, GrPanel* p, uint32_t kind, GrRectF r, const wchar_t* const* labels, int n, int selected, bool enabled);
/* An on/off switch with its label on the left, across r */
void  gr_switch_row(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, bool on, bool enabled);
/* A filter chip: label and an optional count; returns its width */
float gr_chip_width(GrUi* ui, const wchar_t* label, const wchar_t* count);
void  gr_chip(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, const wchar_t* count, bool on);
/* A stepper: [−] value [+]. Ids: id (the value, dragged or wheeled), id + 1 (−), id + 2 (+). */
void  gr_stepper(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* value, bool enabled);
/* A labelled control row: the label on the left, returns the rect for the control on the right */
GrRectF gr_field_row(GrUi* ui, float x, float y, float w, float h, const wchar_t* label, float control_w);

/* ---- Scrolling ---- */
typedef struct GrScroll {
    float pos;              /* pixels scrolled */
    float content, view;    /* heights */
    float grab;             /* where the thumb was taken, from its top */
} GrScroll;

bool    gr_scroll_by(GrScroll* s, float dy);              /* true if it moved */
void    gr_scroll_clamp(GrScroll* s);
GrRectF gr_scroll_track(const GrUi* ui, GrRectF view);    /* the bar along the right of a view */
GrRectF gr_scroll_thumb(const GrScroll* s, const GrUi* ui, GrRectF view);
/* id: the thumb's hit region. Draws nothing if everything fits. */
void    gr_scroll_draw(GrUi* ui, GrPanel* p, uint32_t id, const GrScroll* s, GrRectF view);
void    gr_scroll_press(GrScroll* s, const GrUi* ui, GrRectF view, float y);
bool    gr_scroll_drag(GrScroll* s, const GrUi* ui, GrRectF view, float y);

/* ---- A one-line text field ---- */
#define GR_TEXT_MAX 260
typedef struct GrTextBox {
    wchar_t text[GR_TEXT_MAX];
    int     len, caret, anchor;     /* anchor != caret: a selection */
    float   offset;                 /* pixels the text is scrolled left */
    bool    plain;                  /* as last drawn: no icon before the text */
} GrTextBox;

void gr_textbox_set(GrTextBox* t, const wchar_t* s);
/* true if the text changed; *moved: the caret or the selection did */
bool gr_textbox_key(GrTextBox* t, UINT vk, bool ctrl, bool shift, bool* moved);
bool gr_textbox_char(GrTextBox* t, wchar_t c);
void gr_textbox_click(GrTextBox* t, GrUi* ui, GrRectF r, float x, bool shift, int clicks);
void gr_textbox_drag(GrTextBox* t, GrUi* ui, GrRectF r, float x);
void gr_textbox(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, GrTextBox* t, const wchar_t* placeholder, GrIconId icon, bool focused);

/* ---- A range on a logarithmic scale, two handles ---- */
typedef struct GrRange { float lo, hi; } GrRange;      /* 0..1; lo 0 = no lower end, hi 1 = no upper end */
/* Ids: id (the track), id + 1 (low handle), id + 2 (high handle) */
void  gr_range(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const GrRange* v);
/* Moves the handle `which` (1 low, 2 high) to the mouse; true if it moved */
bool  gr_range_drag(GrRange* v, GrRectF r, const GrUi* ui, int which, float x);
int   gr_range_nearest(const GrRange* v, GrRectF r, const GrUi* ui, float x);

#endif
