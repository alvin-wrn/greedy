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
    /* 16 x 16: panels, lists and trees */
    GR_ICON_CHEVRON_RIGHT,
    GR_ICON_CHEVRON_DOWN,
    GR_ICON_FOLDER,
    GR_ICON_FILE,
    GR_ICON_FILE_VIDEO,
    GR_ICON_FILE_AUDIO,
    GR_ICON_FILE_IMAGE,
    GR_ICON_DRIVE,
    GR_ICON_REFRESH,
    GR_ICON_SEARCH,
    GR_ICON_PLUS,
    GR_ICON_MINUS,
    GR_ICON_MIC,
    GR_ICON_SPEAKER,
    GR_ICON_LOOPBACK,
    GR_ICON_MONITOR,
    GR_ICON_CAMERA,
    GR_ICON_WINDOW,
    GR_ICON_BUS,
    GR_ICON_FILTER,
    GR_ICON_SHIELD,
    GR_ICON_PLAY,
    GR_ICON_PAUSE,
    GR_ICON_STEP_BACK,          /* a frame back */
    GR_ICON_STEP_FWD,
    /* layers */
    GR_ICON_EYE,
    GR_ICON_EYE_OFF,
    GR_ICON_LOCK,
    GR_ICON_UNLOCK,
    GR_ICON_TRASH,
    GR_ICON_ARROW_UP,
    GR_ICON_ARROW_DOWN,
    GR_ICON_GROUP,
    /* drawing tools */
    GR_ICON_POINTER,
    GR_ICON_RECT,
    GR_ICON_ELLIPSE,
    GR_ICON_POLYGON,
    GR_ICON_STAR,
    GR_ICON_TEXT,
    /* aligning, in GrAlign's order */
    GR_ICON_ALIGN_LEFT,
    GR_ICON_ALIGN_HCENTER,
    GR_ICON_ALIGN_RIGHT,
    GR_ICON_ALIGN_TOP,
    GR_ICON_ALIGN_VCENTER,
    GR_ICON_ALIGN_BOTTOM,
    GR_ICON_DIST_H,
    GR_ICON_DIST_V,
    GR_ICON_SPACE_H,
    GR_ICON_SPACE_V,
    GR_ICON_SWAP, GR_ICON_STOP, GR_ICON_RECORD, GR_ICON_KEY, GR_ICON_TAG, GR_ICON_FX, GR_ICON_KEYFRAME, GR_ICON_SLIDERS, GR_ICON_MORE,
    GR_ICON_DUPLICATE, GR_ICON_PENCIL,
    GR_ICON_COUNT
} GrIconId;

const GrSvg* gr_icon_svg(GrIconId id);

typedef struct GrIcons GrIcons;

GrIcons* gr_icons_create(GrAtlas* atlas);
void     gr_icons_destroy(GrIcons* ic);
bool     gr_icon(GrIcons* ic, GrIconId id, int px, GrAtlasSlot* out);   /* px × px */

#endif
