#ifndef GR_TITLEBAR_H
#define GR_TITLEBAR_H

/* The title bar: the logo (it opens the window menu, as in any Windows app), the title, and the
   minimise, maximise and close buttons. It only lays out, answers what is under a point, and draws;
   the window turns its answers into what Windows expects (snap layouts included). */

#include "ui/gr_ui.h"

typedef enum GrTitleHit {
    GR_TITLE_NONE,              /* not in the bar */
    GR_TITLE_CAPTION,           /* drag the window */
    GR_TITLE_MENU,              /* the logo */
    GR_TITLE_MIN,
    GR_TITLE_MAX,
    GR_TITLE_CLOSE,
} GrTitleHit;

typedef struct GrTitlebar {
    const wchar_t* title;
    bool           maximized;
    GrTitleHit     hover, press;
    float          fade[3];     /* hover of min, max, close: 0..1 */
    float          height;      /* pixels, from the last layout */
    float          width;
    float          button_w, logo_x, logo_size, menu_w;
    float          text_x0;     /* where the title may start: after the menu bar, set by the owner */
} GrTitlebar;

void       gr_titlebar_layout(GrTitlebar* t, const GrUi* ui, float width);
GrTitleHit gr_titlebar_hit(const GrTitlebar* t, float x, float y);
GrRectF    gr_titlebar_button(const GrTitlebar* t, GrTitleHit b);    /* the button's whole area */
/* Draws it; true while a fade is still moving */
bool       gr_titlebar_draw(GrTitlebar* t, GrUi* ui);

#endif
