#ifndef GR_UI_H
#define GR_UI_H

/* What every part of the interface receives to lay itself out and draw: the canvas, the text and icon
   caches, the scale of the screen, and the time since the last frame for animations. */

#include "gfx/gr_text.h"
#include "ui/gr_icons.h"
#include "ui/gr_theme.h"
#include <math.h>

typedef struct GrUi {
    GrCanvas* canvas;
    GrFonts*  fonts;
    GrIcons*  icons;
    float     scale;            /* DPI / 96 */
    float     dt;               /* seconds since the last frame */
    bool      active;           /* the window has the focus */
    bool      reduced_motion;   /* Windows' animations are off, or battery saver is on */
    GrDevice* dev;              /* the device it draws with: for pictures made on the card */
    const void* window;         /* which window it draws: tooltips go to the one their control is in */
} GrUi;

/* DIPs to whole pixels */
static inline float gr_px(const GrUi* ui, float dip) { return roundf(dip * ui->scale); }

#endif
