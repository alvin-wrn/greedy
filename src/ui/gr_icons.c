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

static const GrSvg kIcons[GR_ICON_COUNT] = {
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
