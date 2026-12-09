#include "gfx/gr_atlas.h"
#include <stdlib.h>
#include <string.h>

#define ATLAS_MAX 8192

bool gr_atlas_init(GrAtlas* a, int size) {
    memset(a, 0, sizeof(*a));
    a->pixels = (uint8_t*)calloc((size_t)size * (size_t)size, 1);
    if (!a->pixels) return false;
    a->size = size;
    a->shelf_w = size;
    a->resized = true;
    a->generation = 1;
    return true;
}

void gr_atlas_free(GrAtlas* a) {
    free(a->pixels);
    memset(a, 0, sizeof(*a));
}

void gr_atlas_reset(GrAtlas* a) {
    memset(a->pixels, 0, (size_t)a->size * (size_t)a->size);
    a->shelf_x = a->shelf_y = a->shelf_h = 0;
    a->shelf_w = a->size;
    a->dirty = (GrRectI){ 0, 0, a->size, a->size };
    a->generation++;
}

static bool grow(GrAtlas* a) {
    if (a->size >= ATLAS_MAX) return false;
    const int ns = a->size * 2;
    uint8_t* p = (uint8_t*)calloc((size_t)ns * (size_t)ns, 1);
    if (!p) return false;
    for (int y = 0; y < a->size; ++y) memcpy(p + (size_t)y * (size_t)ns, a->pixels + (size_t)y * (size_t)a->size, (size_t)a->size);
    free(a->pixels);
    a->pixels = p;
    a->size = ns;
    a->resized = true;
    return true;
}

bool gr_atlas_alloc(GrAtlas* a, int w, int h, GrAtlasSlot* out) {
    const int pw = w + 1, ph = h + 1;
    for (int tries = 0; tries < 8; ++tries) {
        if (a->shelf_x + pw > a->shelf_w) {                 /* next shelf */
            a->shelf_y += a->shelf_h;
            a->shelf_x = 0;
            a->shelf_h = 0;
            a->shelf_w = a->size;
        }
        if (pw <= a->shelf_w && a->shelf_y + ph <= a->size) {
            out->x = (uint16_t)a->shelf_x;
            out->y = (uint16_t)a->shelf_y;
            out->w = (uint16_t)w;
            out->h = (uint16_t)h;
            a->shelf_x += pw;
            if (ph > a->shelf_h) a->shelf_h = ph;
            return true;
        }
        if (!grow(a)) {
            if (tries) return false;                        /* emptied once already */
            gr_atlas_reset(a);
        }
    }
    return false;
}

void gr_atlas_put(GrAtlas* a, GrAtlasSlot s, const uint8_t* src, int pitch) {
    for (int y = 0; y < s.h; ++y)
        memcpy(a->pixels + (size_t)(s.y + y) * (size_t)a->size + s.x, src + (size_t)y * (size_t)pitch, s.w);
    GrRectI r = { s.x, s.y, s.x + s.w, s.y + s.h };
    a->dirty = gr_recti_union(a->dirty, r);
}
