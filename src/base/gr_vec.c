#include "base/gr_vec.h"
#include <string.h>

bool gr_vec_grow_(void* items_ptr, size_t* cap, size_t need, size_t elem) {
    if (need <= *cap) return true;
    size_t nc = *cap ? *cap : 16u;
    while (nc < need) {
        if (nc > SIZE_MAX / 2u / elem) return false;
        nc *= 2u;
    }
    void* old;
    memcpy(&old, items_ptr, sizeof old);          /* the caller's T*, read without aliasing it */
    void* p = realloc(old, nc * elem);
    if (!p) return false;
    memcpy(items_ptr, &p, sizeof p);
    *cap = nc;
    return true;
}
