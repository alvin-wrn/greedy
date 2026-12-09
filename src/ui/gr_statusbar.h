#ifndef GR_STATUSBAR_H
#define GR_STATUSBAR_H

/* The status bar: short segments on the left and right. When they don't all fit, the least important
   ones are left out, never cut in half. */

#include "ui/gr_ui.h"

typedef enum GrStatusSide { GR_STATUS_LEFT, GR_STATUS_RIGHT } GrStatusSide;

typedef struct GrStatusItem {
    wchar_t      text[160];      /* empty: left out */
    GrStatusSide side;
    int          priority;      /* lower stays longer */
    GrColor      dot;           /* a coloured dot before the text; 0 = none */
} GrStatusItem;

typedef struct GrStatusbar {
    GrStatusItem* items;
    int           count;
} GrStatusbar;

float gr_statusbar_height(const GrUi* ui);
void  gr_statusbar_draw(const GrStatusbar* s, GrUi* ui, GrRectF r);

#endif
