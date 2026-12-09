#ifndef GR_PREVIEW_PANEL_H
#define GR_PREVIEW_PANEL_H

/* The Preview: shows what media/gr_preview has as its source (a screen, an image, a bus as live wiring),
   fitted to the panel. A double click on a resource in the browsers sends it here. */

#include "ui/gr_panel.h"

GrPanel* gr_preview_panel_create(void);
void     gr_preview_panel_destroy(GrPanel* p);

#endif
