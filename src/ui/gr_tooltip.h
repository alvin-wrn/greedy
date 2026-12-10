#ifndef GR_TOOLTIP_H
#define GR_TOOLTIP_H

/* Tooltips: when the mouse rests on a control that has one (gr_hit_tip), a small card says what it is and
   what it does. One at a time in all of Greedy. It waits a moment before showing (so passing over controls
   shows nothing), follows the control it belongs to, and goes at a click, a drag or when the mouse leaves.
   A text with a line break shows its first line as a title. Drawn last by the window the control is in, kept
   inside that window. */

#include "ui/gr_panel.h"

void gr_tooltip_track(GrPanel* p, uint32_t hot, float x, float y);   /* the mouse over a panel, on hit `hot` */
void gr_tooltip_hide(void);
void gr_tooltip_forget(GrPanel* p);                                  /* the mouse left it, or it goes away */
/* Called by a window at the end of its frame: draws the tooltip if it belongs to a panel drawn on this
   canvas. w, h: the window's size in pixels. */
void gr_tooltip_draw(GrUi* ui, float w, float h);

#endif
