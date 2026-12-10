#ifndef GR_MIXER_PANEL_H
#define GR_MIXER_PANEL_H

/* The Mixer: a strip for every source with sound (scene/gr_sound), the programme and the monitor. It only
   draws and routes: the mix itself is engine/gr_mixer, what each source does is its properties. */

#include "ui/gr_panel.h"

GrPanel* gr_mixer_panel_create(void);
void     gr_mixer_panel_destroy(GrPanel* p);

#endif
