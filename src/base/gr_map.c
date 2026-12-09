#include "base/gr_map.h"
#include <stdlib.h>
#include <string.h>

#define EMPTY UINT64_MAX

static size_t slot_of(uint64_t k, size_t cap) {
    k ^= k >> 33; k *= 0xFF51AFD7ED558CCDull;     /* murmur3 finaliser: spreads close keys */
    k ^= k >> 33; k *= 0xC4CEB9FE1A85EC53ull;
    k ^= k >> 33;
    return (size_t)k & (cap - 1u);
}

static bool rehash(GrMap* m, size_t cap) {
    uint64_t* nk = (uint64_t*)malloc(cap * sizeof(uint64_t));
    uint64_t* nv = (uint64_t*)malloc(cap * sizeof(uint64_t));
    if (!nk || !nv) { free(nk); free(nv); return false; }
    memset(nk, 0xFF, cap * sizeof(uint64_t));
    for (size_t i = 0; i < m->cap; ++i) {
        if (m->keys[i] == EMPTY) continue;
        size_t s = slot_of(m->keys[i], cap);
        while (nk[s] != EMPTY) s = (s + 1u) & (cap - 1u);
        nk[s] = m->keys[i];
        nv[s] = m->vals[i];
    }
    free(m->keys); free(m->vals);
    m->keys = nk; m->vals = nv; m->cap = cap;
    return true;
}

bool gr_map_get(const GrMap* m, uint64_t key, uint64_t* val) {
    if (!m->cap) return false;
    for (size_t s = slot_of(key, m->cap);; s = (s + 1u) & (m->cap - 1u)) {
        if (m->keys[s] == key) { if (val) *val = m->vals[s]; return true; }
        if (m->keys[s] == EMPTY) return false;
    }
}

bool gr_map_put(GrMap* m, uint64_t key, uint64_t val) {
    if ((m->count + 1u) * 10u > m->cap * 7u && !rehash(m, m->cap ? m->cap * 2u : 64u)) return false;
    size_t s = slot_of(key, m->cap);
    while (m->keys[s] != EMPTY && m->keys[s] != key) s = (s + 1u) & (m->cap - 1u);
    if (m->keys[s] == EMPTY) m->count++;
    m->keys[s] = key;
    m->vals[s] = val;
    return true;
}

void gr_map_clear(GrMap* m) {
    if (m->cap) memset(m->keys, 0xFF, m->cap * sizeof(uint64_t));
    m->count = 0;
}

void gr_map_free(GrMap* m) {
    free(m->keys); free(m->vals);
    memset(m, 0, sizeof(*m));
}
