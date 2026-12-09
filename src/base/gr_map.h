#ifndef GR_MAP_H
#define GR_MAP_H

/* A hash map from 64-bit keys to 64-bit values: open addressing, linear probing, and it doubles before
   it is 70% full, so lookups stay a probe or two at any size. The key UINT64_MAX is reserved. */

#include "base/gr_base.h"

typedef struct GrMap {
    uint64_t* keys;
    uint64_t* vals;
    size_t    cap;      /* power of two, 0 = empty */
    size_t    count;
} GrMap;

bool gr_map_get(const GrMap* m, uint64_t key, uint64_t* val);
bool gr_map_put(GrMap* m, uint64_t key, uint64_t val);    /* false: out of memory */
void gr_map_clear(GrMap* m);                              /* keeps the memory */
void gr_map_free(GrMap* m);

#endif
