#include "engine/gr_latency.h"
#include <stdlib.h>
#include <string.h>

/* Scratch: every node array has cap_nodes + 1 entries, every link array cap_links */
static bool size_scratch(GrLatGraph* g, uint32_t N, uint32_t L, uint32_t groups) {
    if (N + 1 > g->cap_nodes) {
        const uint32_t c = N + 1 + (N + 1) / 2 + 64;
        uint32_t** arr[] = { &g->order, &g->first, &g->out_first, &g->pending };
        for (size_t i = 0; i < sizeof arr / sizeof arr[0]; ++i) {
            uint32_t* q = (uint32_t*)realloc(*arr[i], (size_t)c * sizeof(uint32_t));
            if (!q) return false;
            *arr[i] = q;
        }
        g->cap_nodes = c;
    }
    if (L > g->cap_links || !g->by_to) {
        const uint32_t c = L + L / 2 + 64;
        uint32_t** arr[] = { &g->by_to, &g->by_from };
        for (size_t i = 0; i < sizeof arr / sizeof arr[0]; ++i) {
            uint32_t* q = (uint32_t*)realloc(*arr[i], (size_t)c * sizeof(uint32_t));
            if (!q) return false;
            *arr[i] = q;
        }
        g->cap_links = c;
    }
    if (groups > g->cap_groups || !g->group_out) {
        const uint32_t c = groups + 16;
        GrTime* q = (GrTime*)realloc(g->group_out, (size_t)c * sizeof(GrTime));
        if (!q) return false;
        g->group_out = q;
        g->cap_groups = c;
    }
    return true;
}

/* Links into and out of each node gathered once (CSR), then graph order (Kahn) */
static void csr(const GrLatGraph* g, uint32_t* first, uint32_t* list, bool by_to) {
    const uint32_t N = g->node_count, L = g->link_count;
    memset(first, 0, (size_t)(N + 1) * sizeof(uint32_t));
    for (uint32_t l = 0; l < L; ++l) {
        const GrLatLink* k = &g->links[l];
        if (k->to < N && k->from < N) first[(by_to ? k->to : k->from) + 1]++;
    }
    for (uint32_t n = 0; n < N; ++n) first[n + 1] += first[n];
    for (uint32_t l = 0; l < L; ++l) {
        const GrLatLink* k = &g->links[l];
        if (k->to < N && k->from < N) list[first[by_to ? k->to : k->from]++] = l;
    }
    for (uint32_t n = N; n > 0; --n) first[n] = first[n - 1];   /* the fill moved each start to the next one's */
    first[0] = 0;
}

static bool order(GrLatGraph* g) {
    const uint32_t N = g->node_count;
    csr(g, g->first, g->by_to, true);
    csr(g, g->out_first, g->by_from, false);
    uint32_t head = 0, tail = 0;
    for (uint32_t n = 0; n < N; ++n) { g->pending[n] = g->first[n + 1] - g->first[n]; if (!g->pending[n]) g->order[tail++] = n; }
    while (head < tail) {
        const uint32_t n = g->order[head++];
        for (uint32_t i = g->out_first[n]; i < g->out_first[n + 1]; ++i) {
            const uint32_t t = g->links[g->by_from[i]].to;
            if (--g->pending[t] == 0) g->order[tail++] = t;
        }
    }
    return tail == N;                       /* fewer: a loop */
}
GrLatResult gr_lat_solve(GrLatGraph* g) {
    GrLatResult r = { false, 0, 0 };
    const uint32_t N = g->node_count, L = g->link_count;
    if (!N) { r.ok = true; return r; }
    uint32_t groups = 0;
    for (uint32_t n = 0; n < N; ++n) if (g->nodes[n].group >= groups) groups = g->nodes[n].group + 1;
    if (!size_scratch(g, N, L, groups) || !order(g)) return r;

    /* One pass in graph order: when each node's inputs line up and its output is ready */
    for (uint32_t i = 0; i < N; ++i) {
        const uint32_t n = g->order[i];
        GrLatNode* nd = &g->nodes[n];
        GrTime t = 0, any = 0;
        bool coordinated = false;
        for (uint32_t k = g->first[n]; k < g->first[n + 1]; ++k) {
            const GrLatLink* lk = &g->links[g->by_to[k]];
            const GrTime at = g->nodes[lk->from].out + lk->transport;
            if (at > any) any = at;
            if (g->nodes[lk->from].policy != GR_LAT_FAST && (!coordinated || at > t)) { t = at; coordinated = true; }
        }
        nd->in = coordinated ? t : any;     /* only FAST inputs: nothing to line up, it runs when they come */
        nd->out = nd->in + nd->self + (nd->policy == GR_LAT_DELAYED ? nd->hold : 0);
    }
    /* Groups: each member's delivery held to the group's latest. Only the delivery: what flows on from a
       member is not held, so a member may feed another of its group and the answer still exists. */
    if (groups) {
        memset(g->group_out, 0, (size_t)groups * sizeof(GrTime));
        for (uint32_t n = 0; n < N; ++n) {
            const GrLatNode* nd = &g->nodes[n];
            if (nd->group && nd->policy != GR_LAT_FAST && nd->out > g->group_out[nd->group]) g->group_out[nd->group] = nd->out;
        }
    }
    /* What each input waits, and the totals */
    for (uint32_t n = 0; n < N; ++n) {
        GrLatNode* nd = &g->nodes[n];
        nd->group_wait = nd->group && nd->policy != GR_LAT_FAST ? g->group_out[nd->group] - nd->out : 0;
        nd->deliver = nd->out + nd->group_wait;
        r.induced += nd->group_wait;
        if (nd->deliver > r.worst) r.worst = nd->deliver;
        for (uint32_t k = g->first[n]; k < g->first[n + 1]; ++k) {
            GrLatLink* lk = &g->links[g->by_to[k]];
            const GrTime at = g->nodes[lk->from].out + lk->transport;
            lk->wait = g->nodes[lk->from].policy == GR_LAT_FAST || at >= nd->in ? 0 : nd->in - at;
            r.induced += lk->wait;
        }
    }    r.ok = true;
    return r;
}

void gr_lat_free(GrLatGraph* g) {
    free(g->order); free(g->first); free(g->by_to); free(g->out_first); free(g->by_from); free(g->pending); free(g->group_out);
    g->order = g->first = g->by_to = g->out_first = g->by_from = g->pending = NULL;
    g->group_out = NULL;
    g->cap_nodes = g->cap_links = g->cap_groups = 0;
}
