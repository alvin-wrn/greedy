#ifndef GR_ICONS_H
#define GR_ICONS_H

/* The icons of Greedy, all SVG, and a cache of them rasterised in the atlas at each size used. */

#include "gfx/gr_atlas.h"
#include "gfx/gr_svg.h"

typedef enum GrIconId {
    GR_ICON_LOGO,
    GR_ICON_MINIMIZE,
    GR_ICON_MAXIMIZE,
    GR_ICON_RESTORE,
    GR_ICON_CLOSE,
    GR_ICON_CHECK,
    GR_ICON_UNDOCK,             /* a panel out into a window of its own */
    GR_ICON_DOCK,               /* and back to the side of the main window */
    GR_ICON_COUNT
} GrIconId;

const GrSvg* gr_icon_svg(GrIconId id);

typedef struct GrIcons GrIcons;

GrIcons* gr_icons_create(GrAtlas* atlas);
void     gr_icons_destroy(GrIcons* ic);
bool     gr_icon(GrIcons* ic, GrIconId id, int px, GrAtlasSlot* out);   /* px × px */

#endif
