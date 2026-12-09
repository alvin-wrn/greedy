#ifndef GR_VEC_H
#define GR_VEC_H

/* Growable arrays of any type, so nothing in Greedy has a fixed limit it doesn't need.
   GR_VEC(T) is a struct with items, count and cap; zero-initialised it is empty. Capacity doubles. */

#include "base/gr_base.h"
#include <stdlib.h>
#include <string.h>

#define GR_VEC(T) struct { T* items; size_t count, cap; }

/* Makes room for `need` items. False: out of memory (the array is unchanged). */
bool gr_vec_grow_(void* items_ptr, size_t* cap, size_t need, size_t elem);

#define gr_vec_reserve(v, n)  ((size_t)(n) <= (v)->cap || gr_vec_grow_(&(v)->items, &(v)->cap, (size_t)(n), sizeof(*(v)->items)))
#define gr_vec_push(v, x)     (gr_vec_reserve((v), (v)->count + 1) ? ((v)->items[(v)->count++] = (x), true) : false)
#define gr_vec_clear(v)       ((v)->count = 0)
#define gr_vec_remove(v, i)   (memmove(&(v)->items[i], &(v)->items[(i) + 1], ((v)->count - (i) - 1) * sizeof(*(v)->items)), (v)->count--)
#define gr_vec_free(v)        (free((v)->items), (v)->items = NULL, (v)->count = (v)->cap = 0)

#endif
