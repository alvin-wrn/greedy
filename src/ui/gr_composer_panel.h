#ifndef GR_COMPOSER_PANEL_H
#define GR_COMPOSER_PANEL_H

/* Scene Composer: where scenes are built and switched, as the desk of a vision mixer with a layout editor in
   the middle. A bank across the top (preview and program, cut, auto, the transition, its time, a T-bar, task
   recording, the output to the Preview); scenes and tasks on the left; the scene being edited in the middle,
   as a layout (every layer's box: select, move, resize, snapped to the canvas, its centre and the other
   layers, with the safe areas); its layers on the right (shown, locked, order, added from what is selected
   anywhere in Greedy, mattes and titles). A scene dragged from the list onto the stage goes in as a nested
   scene. The picture itself is the Preview's: this is the plan of it. What is selected here is Greedy's
   selection, so Properties edits every property of it. */

#include "ui/gr_panel.h"

GrPanel* gr_composer_panel_create(void);
void     gr_composer_panel_destroy(GrPanel* p);

#endif
