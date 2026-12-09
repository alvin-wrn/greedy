#ifndef GR_ATLAS_H
#define GR_ATLAS_H

/* One 8-bit texture holding every glyph and icon the interface draws, packed in shelves. It starts
   small and doubles when full (up to 8192²); only beyond that is it emptied, and the caches see that
   in `generation` and draw their pieces again. A copy stays in memory, so a new device gets it whole. */

#include "base/gr_base.h"

typedef struct GrAtlasSlot { uint16_t x, y, w, h; } GrAtlasSlot;

typedef struct GrAtlas {
    uint8_t* pixels;
    int      size;                  /* square, power of two */
    int      shelf_x, shelf_y, shelf_h;
    int      shelf_w;               /* width shelves were opened with: the atlas may be wider now */
    GrRectI  dirty;                 /* changed since the GPU copy */
    bool     resized;               /* the GPU texture must be made again */
    uint32_t generation;            /* changes when the atlas is emptied */
} GrAtlas;

bool gr_atlas_init(GrAtlas* a, int size);
void gr_atlas_free(GrAtlas* a);
/* Room for w×h pixels (with a 1-pixel gap). False: it cannot fit even at the largest size. */
bool gr_atlas_alloc(GrAtlas* a, int w, int h, GrAtlasSlot* out);
void gr_atlas_put(GrAtlas* a, GrAtlasSlot s, const uint8_t* src, int pitch);
void gr_atlas_reset(GrAtlas* a);

#endif
