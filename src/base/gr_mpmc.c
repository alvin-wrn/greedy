#include "base/gr_mpmc.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

static volatile int64_t* seq_of(GrMpmc* q, int64_t pos) {
    return (volatile int64_t*)(q->slots + (size_t)(pos & (int64_t)q->mask) * q->stride);
}

bool gr_mpmc_init(GrMpmc* q, size_t cap, size_t elem) {
    memset(q, 0, sizeof *q);
    size_t c = 2;
    while (c < cap) c <<= 1;
    q->cap = c;
    q->mask = c - 1u;
    q->elem = elem;
    q->stride = (sizeof(int64_t) + elem + 7u) & ~(size_t)7u;
    q->slots = (uint8_t*)_aligned_malloc(c * q->stride, 64);
    if (!q->slots) return false;
    for (size_t i = 0; i < c; ++i) *seq_of(q, (int64_t)i) = (int64_t)i;
    return true;
}

void gr_mpmc_free(GrMpmc* q) {
    _aligned_free(q->slots);
    q->slots = NULL;
}

bool gr_mpmc_push(GrMpmc* q, const void* e) {
    if (!q->slots) return false;
    int64_t pos = InterlockedCompareExchange64((volatile LONG64*)&q->tail, 0, 0);
    for (;;) {
        volatile int64_t* s = seq_of(q, pos);
        const int64_t seq = InterlockedCompareExchange64((volatile LONG64*)s, 0, 0);
        const int64_t d = seq - pos;
        if (d == 0) {
            const int64_t was = InterlockedCompareExchange64((volatile LONG64*)&q->tail, pos + 1, pos);
            if (was == pos) {
                memcpy((void*)(s + 1), e, q->elem);
                InterlockedExchange64((volatile LONG64*)s, pos + 1);     /* published */
                return true;
            }
            pos = was;
        } else if (d < 0) {
            return false;                                                 /* full */
        } else {
            pos = InterlockedCompareExchange64((volatile LONG64*)&q->tail, 0, 0);
        }
    }
}

bool gr_mpmc_pop(GrMpmc* q, void* out) {
    if (!q->slots) return false;
    int64_t pos = InterlockedCompareExchange64((volatile LONG64*)&q->head, 0, 0);
    for (;;) {
        volatile int64_t* s = seq_of(q, pos);
        const int64_t seq = InterlockedCompareExchange64((volatile LONG64*)s, 0, 0);
        const int64_t d = seq - (pos + 1);
        if (d == 0) {
            const int64_t was = InterlockedCompareExchange64((volatile LONG64*)&q->head, pos + 1, pos);
            if (was == pos) {
                memcpy(out, (const void*)(s + 1), q->elem);
                InterlockedExchange64((volatile LONG64*)s, pos + (int64_t)q->cap);   /* free for the next lap */
                return true;
            }
            pos = was;
        } else if (d < 0) {
            return false;                                                 /* empty */
        } else {
            pos = InterlockedCompareExchange64((volatile LONG64*)&q->head, 0, 0);
        }
    }
}
