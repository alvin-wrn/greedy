#ifndef GR_BUSWIRE_H
#define GR_BUSWIRE_H

/* EXPERIMENTAL. One of Greedy's buses drawn as wiring, live and not editable: the programs that have it
   open and the bus's channels (Greedy's own: the wires end there), with a wire for every way the sound
   can go. A wire is only as
   opaque (and as thick) as the sound going through it right now, so what is playing where reads at a
   glance. Two maps, side by side when there is room (the channels facing each other in the middle):
   what programs play into the bus's outputs, and what Greedy sends to the programs (the bus's inputs,
   the same for every program). Many channels are drawn in groups, each as
   loud as its loudest channel.

   It only reads what the bus service measures (gr_bus_clients, gr_bus_client_levels);
   remove this file and its one caller and nothing else changes. */

#include "asio/gr_buses.h"
#include "ui/gr_ui.h"

#define GR_BUSWIRE_BINS 48

typedef struct GrBusWire {
    uint32_t        bus;
    GrBusInfo       info;
    bool            have;
    GrBusClientInfo progs[GR_BUS_CLIENTS];
    int             nprogs;
    int             bins_out, bins_in, per_out, per_in;      /* groups, and channels in each */
    float           prog[GR_BUS_CLIENTS][GR_BUSWIRE_BINS];   /* what each program plays into each group, held and let fall */
    float           out[GR_BUSWIRE_BINS], in[GR_BUSWIRE_BINS];
} GrBusWire;

void gr_buswire_update(GrBusWire* w, uint32_t bus);         /* reads the levels: call it at the meters' pace */
void gr_buswire_draw(const GrBusWire* w, GrUi* ui, GrRectF r);

#endif
