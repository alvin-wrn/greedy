#ifndef GR_TASKS_PANEL_H
#define GR_TASKS_PANEL_H

/* Tasks: the list of tasks, ready to run live, and the timeline of the one being edited (scene/gr_taskedit):
   a lane per thing it acts on, its steps at their moments, moves spanning their durations; steps added
   from a menu at the cursor, dragged in time, their duration and curve and value edited below. */

#include "ui/gr_panel.h"

GrPanel* gr_tasks_panel_create(void);
void     gr_tasks_panel_destroy(GrPanel* p);

#endif
