#ifndef GR_NAMES_PANEL_H
#define GR_NAMES_PANEL_H

/* Ids and classes (scene/gr_names): those of what is selected, to be written or ticked, and the list of all
   there are, with who carries each, to rename or take away everywhere at once. */

#include "ui/gr_panel.h"

GrPanel* gr_names_panel_create(void);
void     gr_names_panel_destroy(GrPanel* p);

#endif
