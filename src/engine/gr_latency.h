#ifndef GR_LATENCY_H
#define GR_LATENCY_H

/* Latency compensation for the live engine: when every signal arrives, and how much each must wait so that
   what has to meet does meet, with as little added delay as possible.

   The engine is a graph: sources (a camera, a microphone, a screen, a program's return on a bus), nodes
   that process (a compositor, a mix, an effect) and outputs (a bus send, a speaker, a program feed). Each
   node says how far behind its inputs its output is (its own latency), each link how long the way between
   two nodes takes (a bus margin, a queue, a copy between cards). From these the solver works out, in one
   pass in graph order:

   - when each node's output is ready, counted from the moment its sources caught what they caught;
   - where inputs meet, the delay each needs to line up with the latest one: latency the engine adds on
     purpose (induced), never more than the meeting needs;
   - sync groups: nodes that must come out together whatever their paths (a scene's picture and its sound,
     so lips match; every output of a programme feed): each one's delivery is held to the latest of them.
     Only the delivery: what flows on from a member is not held, so members may feed one another.

   How a node takes part is its policy, as for the buses: COORDINATED lines up with the others; FAST is
   never held back and never makes anyone wait (monitoring, talkback, a click track); DELAYED lines up and
   is then held back by a set time (a broadcast delay). A graph with a loop is refused.

   One pass in graph order, linear in nodes and links, pure arithmetic on the master timeline (ns), no
   allocation once sized: cheap enough to run again on every change of the graph (tools/gr_latbench.c). */

#include "base/gr_mclock.h"

typedef enum GrLatPolicy { GR_LAT_COORDINATED, GR_LAT_FAST, GR_LAT_DELAYED } GrLatPolicy;

typedef struct GrLatNode {
    GrTime      self;           /* its own latency: output behind input (a source: capture to delivery) */
    GrTime      hold;           /* DELAYED: held back this much more */
    GrLatPolicy policy;
    uint32_t    group;          /* nodes sharing a group (not 0) come out together */
    /* Results */
    GrTime      in;             /* when its inputs are all lined up (the latest coordinated one) */
    GrTime      out;            /* when its output is ready: what the nodes after it see */
    GrTime      group_wait;     /* added to its delivery to meet its group */
    GrTime      deliver;        /* when it is delivered: out + group_wait */
} GrLatNode;

typedef struct GrLatLink {
    uint32_t from, to;          /* node indices */
    GrTime   transport;         /* the way itself */
    /* Result */
    GrTime   wait;              /* induced: how long this input is held to meet the others (0 for FAST) */
} GrLatLink;

typedef struct GrLatGraph {
    GrLatNode* nodes;
    GrLatLink* links;
    uint32_t   node_count, link_count;
    /* Scratch the solver keeps (sized on first use, freed by gr_lat_free) */
    uint32_t*  order;
    uint32_t*  first;           /* links into each node, as a CSR index */
    uint32_t*  by_to;
    uint32_t*  out_first;       /* links out of each node */
    uint32_t*  by_from;
    uint32_t*  pending;
    GrTime*    group_out;
    uint32_t   cap_nodes, cap_links, cap_groups;
} GrLatGraph;

typedef struct GrLatResult {
    bool     ok;                /* false: the graph has a loop (nothing solved) or memory ran out */
    GrTime   worst;             /* the latest delivery of all */
    GrTime   induced;           /* the sum of every wait added (links and groups): the cost of lining up */
} GrLatResult;

GrLatResult gr_lat_solve(GrLatGraph* g);
void        gr_lat_free(GrLatGraph* g);     /* the scratch only: nodes and links are the caller's */

#endif
