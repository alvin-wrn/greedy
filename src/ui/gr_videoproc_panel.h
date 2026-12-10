#ifndef GR_VIDEOPROC_PANEL_H
#define GR_VIDEOPROC_PANEL_H

/* Video Processing: the processing of the picture source being previewed, in a window of its own. The
   processing belongs to the source (scene/gr_grade), so it applies wherever the source is used: in every
   scene, on air, in recordings. The Preview only monitors the result; it is edited here, beside the source's
   picture and its scopes, never over the monitor. */

#include "ui/gr_panel.h"

GrPanel* gr_videoproc_panel_create(void);
void     gr_videoproc_panel_destroy(GrPanel* p);

#endif
