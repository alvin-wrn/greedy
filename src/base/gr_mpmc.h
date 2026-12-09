#ifndef GR_MPMC_H
#define GR_MPMC_H

/* A bounded queue any number of threads push to and pop from without locks (Vyukov's sequence-per-slot
   design): one atomic increment per operation, no allocation after it is made, no system calls. Safe
   from real-time threads (audio callbacks): a full queue refuses the push instead of waiting. */

#include "base/gr_base.h"

typedef struct GrMpmc {
    uint8_t*          slots;        /* cap × stride: a sequence number, then the element */
    size_t            cap, mask, elem, stride;
    char              pad0[64];
    volatile int64_t  head;         /* next to pop; its own cache line */
    char              pad1[64];
    volatile int64_t  tail;         /* next to push */
    char              pad2[64];
} GrMpmc;

bool gr_mpmc_init(GrMpmc* q, size_t cap, size_t elem);   /* cap: rounded up to a power of two */
void gr_mpmc_free(GrMpmc* q);
bool gr_mpmc_push(GrMpmc* q, const void* e);              /* false: full */
bool gr_mpmc_pop(GrMpmc* q, void* out);                   /* false: empty */

#endif
