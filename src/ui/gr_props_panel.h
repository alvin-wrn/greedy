#ifndef GR_PROPS_PANEL_H
#define GR_PROPS_PANEL_H

/* Properties: everything about what is selected (base/gr_select), in one place, as a tool's details panel.
   A Greedy bus: its whole editor (channels, access, format, timing and the latency it makes, the programs on
   it, every channel's level, the health of its transport). Any other resource: what Greedy knows of it. A
   file: what it is, how big, when it changed. Sections fold, and stay folded. */

#include "ui/gr_panel.h"

GrPanel* gr_props_panel_create(void);
void     gr_props_panel_destroy(GrPanel* p);

#endif
