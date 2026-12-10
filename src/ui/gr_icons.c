#include "ui/gr_icons.h"
#include "base/gr_map.h"
#include "base/gr_vec.h"
#include <stdlib.h>

/* The logo, from assets/greedy_logo.svg */
static const char* const kLogo[] = {
    "M603.65,478.66c-7.33,6.85-19.27,15.18-27.33,21.5-1.18,50.26,62.2,80.14,110.54,56.59,19.02-6.83,24.81,13.06,20.4,25.96"
    "-16.32,73.42-121.79,95.79-187.02,57.76-42.26-21.16-70.76-56.84-94.12-93.2,2.38,55.03-9.11,124.35-71.26,149.5"
    "-33.49,15.82-75.46,15.48-109.64,1.21-15.65-6.39-32.48-20.9-24.34-32.74,1.74-2.53,5.2-5.7,8.37-7.09,24.49-10.73,"
    "38.26-18.52,46.71-43.22,6.91-22.63,7.31-46.63,5.25-69.91-29.86,56.75-85.87,112.06-161.04,113.85-52.47,2.04-100.43"
    "-24.88-117.27-69.73-4.24-11.3-4.89-28.15,5.35-32.54,10.22-4.39,19.49,4.77,39.67,7.47,46.05,7.22,84.77-24.52,87.52"
    "-64.03-30.14-27.21-68.97-60.14-85.19-95.97-42.82-87.33-28.24-194.35,27.67-272.25,50.27-70.05,272.03-234.62,491.1"
    "-40.04,8.96,7.96,20.04,18.36,28.96,26.35,4.26,5.59,14.18,18.87,17.46,24.84,6.32,8.49,15.2,28.59,19.18,38.18,1.76,"
    "4.05-3.63,8.08-6.83,9.53-7.35,3.15-70.56,31.7-79.69,35.6-5.12,2.28-10.45.41-13.17-3.66-5.74-8.59-11.27-17.19-19.14"
    "-24.37C304.63,5.74,20.74,299.04,259.61,440.81c92.54,54.92,229.21,30.61,273.51-61.25-5.6-5.75-98.35-1.5-109.46-2.88"
    "-3.81,0-7.39-2.62-7.41-6.37,0,0-.39-65.46-.39-65.46-.77-9.45,11.38-9.2,18.96-9.83,0,0,197.64.26,197.64.26,11.77.01,"
    "23.64,4.45,31.14,11.7,17.2,18.57,12.56,45.59,7.63,67.39C661.88,414.1,635.73,450.33,603.65,478.66Z",
    "M257.24,293.29s43.12,23.63,65.3,34.25c-4.28,35.55,60.18,33.47,60.18,33.47-1.43,3.3-.46,7.29-2.71,9.6"
    "C319.74,432.13,225.22,364.57,257.24,293.29Z",
};

/* Caption buttons: a 10×10 grid with 1-unit lines, snapped to pixels */
static const char* const kMinimize[] = { "M.5 5H9.5" };
static const char* const kMaximize[] = { "M.5 .5H9.5V9.5H.5Z" };
static const char* const kRestore[]  = { "M.5 2.5H7.5V9.5H.5Z", "M2.5 2.5V.5H9.5V7.5H7.5" };
static const char* const kClose[]    = { "M.5 .5L9.5 9.5", "M9.5 .5L.5 9.5" };
static const char* const kCheck[]    = { "M1 5.2L3.8 8L9 2" };
static const char* const kUndock[]   = { "M4.5 1.5H.5V9.5H8.5V5.5", "M6.5 .5H9.5V3.5", "M9.5 .5L5 5" };
static const char* const kDock[]     = { "M.5 .5H9.5V9.5H.5Z", "M6.5 .5V9.5", "M7.5 2.5H8.5", "M7.5 4.5H8.5" };

/* Panel icons: a 12×12 grid, 1-unit strokes */
static const char* const kChevR[]   = { "M4.5 2.5L8 6L4.5 9.5" };
static const char* const kChevD[]   = { "M2.5 4.5L6 8L9.5 4.5" };
static const char* const kFolder[]  = { "M1.5 2.5H4.5L5.7 3.7H10.5V9.5H1.5Z" };
static const char* const kFile[]    = { "M2.5 1.5H7L9.5 4V10.5H2.5Z", "M6.5 1.5V4.5H9.5" };
static const char* const kFileV[]   = { "M2.5 1.5H7L9.5 4V10.5H2.5Z", "M5 5.6L7.6 7.3L5 9Z" };
static const char* const kFileA[]   = { "M2.5 1.5H7L9.5 4V10.5H2.5Z", "M7 8.6V5.2L8.2 5.7", "M4.8 8.6a1.1 1.1 0 1 0 2.2 0a1.1 1.1 0 1 0 -2.2 0" };
static const char* const kFileI[]   = { "M2.5 1.5H7L9.5 4V10.5H2.5Z", "M3.6 9.4L5.2 7.2L6.5 8.6L7.3 7.7L8.4 9.4" };
static const char* const kDrive[]   = { "M1.5 6.5H10.5V9.5H1.5Z", "M2.5 6.5L3.5 2.5H8.5L9.5 6.5", "M8 8H8.6" };
static const char* const kRefresh[] = { "M9.6 6.4A3.6 3.6 0 1 1 8.5 3.3", "M8.8 1.2V3.6H6.4" };
static const char* const kSearch[]  = { "M1.8 5.2a3.4 3.4 0 1 0 6.8 0a3.4 3.4 0 1 0 -6.8 0", "M7.6 7.6L10.6 10.6" };
static const char* const kPlus[]    = { "M6 2V10", "M2 6H10" };
static const char* const kMinus[]   = { "M2 6H10" };
static const char* const kMic[]     = { "M4.5 2.6a1.5 1.5 0 0 1 3 0V5.8a1.5 1.5 0 0 1 -3 0Z", "M2.8 5.4a3.2 3.2 0 0 0 6.4 0", "M6 8.6V10.6" };
static const char* const kSpeaker[] = { "M1.5 4.5H3.5L6.5 2V10L3.5 7.5H1.5Z", "M8.3 4.2a2.5 2.5 0 0 1 0 3.6", "M9.6 2.8a4.4 4.4 0 0 1 0 6.4" };
static const char* const kLoop[]    = { "M2.6 4.5H8.3a2.1 2.1 0 0 1 0 4.2H3.4", "M4.6 2.6L2.6 4.5L4.6 6.4" };
static const char* const kMonitor[] = { "M1.5 2H10.5V8H1.5Z", "M4 10.5H8", "M6 8V10.5" };
static const char* const kCamera[]  = { "M1.5 3.5H7.5V8.5H1.5Z", "M7.5 5.2L10.5 3.6V8.4L7.5 6.8" };
static const char* const kWindow[]  = { "M1.5 2H10.5V10H1.5Z", "M1.5 4.2H10.5" };
static const char* const kBus[]     = { "M2 3.5V8.5", "M4.67 2V10", "M7.33 4V8", "M10 3V9" };
static const char* const kFilter[]  = { "M1.5 2.5H10.5L7 6.5V10L5 9V6.5Z" };
static const char* const kShield[]  = { "M6 1.5L10 3V6C10 8.2 8.3 9.7 6 10.5C3.7 9.7 2 8.2 2 6V3Z" };
static const char* const kPlay[]    = { "M3.8 2.4L9.6 6L3.8 9.6Z" };
static const char* const kPause[]   = { "M4.2 2.6V9.4", "M7.8 2.6V9.4" };
static const char* const kStepB[]   = { "M3 2.6V9.4", "M9.4 2.8L5 6L9.4 9.2Z" };
static const char* const kStepF[]   = { "M9 2.6V9.4", "M2.6 2.8L7 6L2.6 9.2Z" };

static const char* const kEye[]     = { "M1 6C2.6 3.4 4.2 2.5 6 2.5C7.8 2.5 9.4 3.4 11 6C9.4 8.6 7.8 9.5 6 9.5C4.2 9.5 2.6 8.6 1 6Z",
                                        "M4.6 6a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0" };
static const char* const kEyeOff[]  = { "M1 6C2.6 3.4 4.2 2.5 6 2.5C7.8 2.5 9.4 3.4 11 6C9.4 8.6 7.8 9.5 6 9.5C4.2 9.5 2.6 8.6 1 6Z", "M2 10.5L10 1.5" };
static const char* const kLock[]    = { "M2.5 5.5H9.5V10.5H2.5Z", "M4 5.5V3.8a2 2 0 0 1 4 0V5.5" };
static const char* const kUnlock[]  = { "M2.5 5.5H9.5V10.5H2.5Z", "M4 5.5V3.8a2 2 0 0 1 3.9 -0.6" };
static const char* const kTrash[]   = { "M1.8 3.5H10.2", "M4.5 3.5V1.8H7.5V3.5", "M3 3.5L3.6 10.5H8.4L9 3.5", "M5 5.6V8.6", "M7 5.6V8.6" };
static const char* const kArrowU[]  = { "M6 10.2V2.4", "M2.8 5.6L6 2.4L9.2 5.6" };
static const char* const kArrowD[]  = { "M6 1.8V9.6", "M2.8 6.4L6 9.6L9.2 6.4" };
static const char* const kGroup[]   = { "M1.5 1.5H7.5V7.5H1.5Z", "M4.5 4.5H10.5V10.5H4.5Z" };
static const char* const kPointer[] = { "M3 1.5V10L5.3 7.9L6.8 11L8.2 10.3L6.7 7.3H9.8Z" };
static const char* const kRect[]    = { "M1.5 2.5H10.5V9.5H1.5Z" };
static const char* const kEllipse[] = { "M1.5 6a4.5 3.8 0 1 0 9 0a4.5 3.8 0 1 0 -9 0" };
static const char* const kPolygon[] = { "M6 1.5L10 3.8V8.2L6 10.5L2 8.2V3.8Z" };
static const char* const kStar[]    = { "M6 1.2L7.4 4.3L10.8 4.6L8.2 6.8L9 10.1L6 8.4L3 10.1L3.8 6.8L1.2 4.6L4.6 4.3Z" };
static const char* const kText[]    = { "M2 2.5H10", "M6 2.5V10.5", "M4.5 10.5H7.5" };
static const char* const kAlL[]     = { "M1.5 1V11", "M3.5 2.5H9.5V5H3.5Z", "M3.5 7H7V9.5H3.5Z" };
static const char* const kAlHC[]    = { "M6 1V11", "M2.5 2.5H9.5V5H2.5Z", "M4 7H8V9.5H4Z" };
static const char* const kAlR[]     = { "M10.5 1V11", "M2.5 2.5H8.5V5H2.5Z", "M5 7H8.5V9.5H5Z" };
static const char* const kAlT[]     = { "M1 1.5H11", "M2.5 3.5H5V9.5H2.5Z", "M7 3.5H9.5V7H7Z" };
static const char* const kAlVC[]    = { "M1 6H11", "M2.5 2.5H5V9.5H2.5Z", "M7 4H9.5V8H7Z" };
static const char* const kAlB[]     = { "M1 10.5H11", "M2.5 2.5H5V8.5H2.5Z", "M7 5H9.5V8.5H7Z" };
static const char* const kDistH[]   = { "M1.5 1V11", "M10.5 1V11", "M4.5 3.5H7.5V8.5H4.5Z" };
static const char* const kDistV[]   = { "M1 1.5H11", "M1 10.5H11", "M3.5 4.5H8.5V7.5H3.5Z" };
static const char* const kSpaceH[]  = { "M1.5 3H3.5V9H1.5Z", "M8.5 3H10.5V9H8.5Z", "M4.8 6H7.2", "M5 4.8V7.2", "M7 4.8V7.2" };
static const char* const kSpaceV[]  = { "M3 1.5V3.5H9V1.5Z", "M3 8.5V10.5H9V8.5Z", "M6 4.8V7.2", "M4.8 5H7.2", "M4.8 7H7.2" };
static const char* const kSwap[]    = { "M1.5 4H10.5", "M8.5 2L10.5 4L8.5 6", "M10.5 8H1.5", "M3.5 6L1.5 8L3.5 10" };

static const GrSvg kIcons[GR_ICON_COUNT] = {
    [GR_ICON_EYE]           = { kEye,     2, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_EYE_OFF]       = { kEyeOff,  2, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_LOCK]          = { kLock,    2, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_UNLOCK]        = { kUnlock,  2, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_TRASH]         = { kTrash,   5, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_ARROW_UP]      = { kArrowU,  2, 12.0f, 12.0f, 1.1f, false },
    [GR_ICON_ARROW_DOWN]    = { kArrowD,  2, 12.0f, 12.0f, 1.1f, false },
    [GR_ICON_GROUP]         = { kGroup,   2, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_POINTER]       = { kPointer, 1, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_RECT]          = { kRect,    1, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_ELLIPSE]       = { kEllipse, 1, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_POLYGON]       = { kPolygon, 1, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_STAR]          = { kStar,    1, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_TEXT]          = { kText,    3, 12.0f, 12.0f, 1.1f, true },
    [GR_ICON_ALIGN_LEFT]    = { kAlL,     3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_ALIGN_HCENTER] = { kAlHC,    3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_ALIGN_RIGHT]   = { kAlR,     3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_ALIGN_TOP]     = { kAlT,     3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_ALIGN_VCENTER] = { kAlVC,    3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_ALIGN_BOTTOM]  = { kAlB,     3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_DIST_H]        = { kDistH,   3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_DIST_V]        = { kDistV,   3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_SPACE_H]       = { kSpaceH,  5, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_SPACE_V]       = { kSpaceV,  5, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_SWAP]          = { kSwap,    4, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_CHEVRON_RIGHT] = { kChevR,   1, 12.0f, 12.0f, 1.2f, false },
    [GR_ICON_CHEVRON_DOWN]  = { kChevD,   1, 12.0f, 12.0f, 1.2f, false },
    [GR_ICON_FOLDER]        = { kFolder,  1, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_FILE]          = { kFile,    2, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_FILE_VIDEO]    = { kFileV,   2, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_FILE_AUDIO]    = { kFileA,   3, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_FILE_IMAGE]    = { kFileI,   2, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_DRIVE]         = { kDrive,   3, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_REFRESH]       = { kRefresh, 2, 12.0f, 12.0f, 1.1f, false },
    [GR_ICON_SEARCH]        = { kSearch,  2, 12.0f, 12.0f, 1.1f, false },
    [GR_ICON_PLUS]          = { kPlus,    2, 12.0f, 12.0f, 1.1f, true },
    [GR_ICON_MINUS]         = { kMinus,   1, 12.0f, 12.0f, 1.1f, true },
    [GR_ICON_MIC]           = { kMic,     3, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_SPEAKER]       = { kSpeaker, 3, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_LOOPBACK]      = { kLoop,    2, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_MONITOR]       = { kMonitor, 3, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_CAMERA]        = { kCamera,  2, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_WINDOW]        = { kWindow,  2, 12.0f, 12.0f, 1.0f, true },
    [GR_ICON_BUS]           = { kBus,     4, 12.0f, 12.0f, 1.2f, false },
    [GR_ICON_FILTER]        = { kFilter,  1, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_SHIELD]        = { kShield,  1, 12.0f, 12.0f, 1.0f, false },
    [GR_ICON_PLAY]          = { kPlay,    1, 12.0f, 12.0f, 1.1f, false },
    [GR_ICON_PAUSE]         = { kPause,   2, 12.0f, 12.0f, 1.4f, true },
    [GR_ICON_STEP_BACK]     = { kStepB,   2, 12.0f, 12.0f, 1.1f, true },
    [GR_ICON_STEP_FWD]      = { kStepF,   2, 12.0f, 12.0f, 1.1f, true },
    [GR_ICON_LOGO]     = { kLogo,     2, 708.66f, 708.66f, 0.0f, false },
    [GR_ICON_MINIMIZE] = { kMinimize, 1, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_MAXIMIZE] = { kMaximize, 1, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_RESTORE]  = { kRestore,  2, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_CLOSE]    = { kClose,    2, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_CHECK]    = { kCheck,    1, 10.0f, 10.0f, 1.2f, false },
    [GR_ICON_UNDOCK]   = { kUndock,   3, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_DOCK]     = { kDock,     4, 10.0f, 10.0f, 1.0f, true },
};

const GrSvg* gr_icon_svg(GrIconId id) { return (int)id >= 0 && id < GR_ICON_COUNT ? &kIcons[id] : NULL; }

struct GrIcons {
    GrAtlas*            atlas;
    GrMap               index;          /* id | px << 8 -> position in `slots` */
    GR_VEC(GrAtlasSlot) slots;
    uint32_t            generation;
};

GrIcons* gr_icons_create(GrAtlas* atlas) {
    GrIcons* ic = (GrIcons*)calloc(1, sizeof *ic);
    if (ic) { ic->atlas = atlas; ic->generation = atlas->generation; }
    return ic;
}

void gr_icons_destroy(GrIcons* ic) {
    if (!ic) return;
    gr_map_free(&ic->index);
    gr_vec_free(&ic->slots);
    free(ic);
}

bool gr_icon(GrIcons* ic, GrIconId id, int px, GrAtlasSlot* out) {
    if (px <= 0 || px > 1024 || (int)id < 0 || id >= GR_ICON_COUNT) return false;
    if (ic->generation != ic->atlas->generation) {
        gr_map_clear(&ic->index);
        gr_vec_clear(&ic->slots);
        ic->generation = ic->atlas->generation;
    }
    const uint64_t key = (uint64_t)id | ((uint64_t)px << 8);
    uint64_t at;
    if (gr_map_get(&ic->index, key, &at)) { *out = ic->slots.items[at]; return true; }
    uint8_t* buf = (uint8_t*)malloc((size_t)px * (size_t)px);
    if (!buf) return false;
    bool ok = gr_svg_raster(&kIcons[id], px, px, 0.0f, buf) && gr_atlas_alloc(ic->atlas, px, px, out);
    if (ok) {
        gr_atlas_put(ic->atlas, *out, buf, px);
        if (gr_vec_push(&ic->slots, *out)) gr_map_put(&ic->index, key, ic->slots.count - 1u);
    }
    free(buf);
    return ok;
}
