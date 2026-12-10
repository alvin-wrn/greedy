#ifndef GR_AUDIOPROC_PANEL_H
#define GR_AUDIOPROC_PANEL_H

/* Audio Processing: the channel strip of the sound source being previewed (dsp/gr_strip), stage by stage:
   noise reduction (learned, preset or adaptive), gate / expander / ducker, an 8-band EQ drawn as its
   response, the compressor drawn as its curve, the true-peak limiter; with meters before and after (peaks,
   EBU R128 loudness) and what each stage takes away, measured on what the Preview listens to
   (media/gr_fxmon). The settings belong to the source in the production, like its picture's processing. */

#include "ui/gr_panel.h"

GrPanel* gr_audioproc_panel_create(void);
void     gr_audioproc_panel_destroy(GrPanel* p);

#endif
