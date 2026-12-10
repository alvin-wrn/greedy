#ifndef GR_TASKEDIT_H
#define GR_TASKEDIT_H

/* Editing tasks as timelines, apart from any interface. A timeline shows one lane per thing a task acts on
   (the switcher, a layer's visibility, a layer's opacity, a title's field, a sound's gain, other tasks), in
   the order they first appear; each step sits in its lane at its moment, and a move spans its duration.
   Steps are kept in time order; edits are marked so the production is saved and its watchers hear. */

#include "scene/gr_scene.h"

typedef enum GrStepCat { GR_CAT_SWITCHER, GR_CAT_LAYERS, GR_CAT_MOVES, GR_CAT_SOUND, GR_CAT_TITLES, GR_CAT_SOURCES, GR_CAT_TASKS, GR_CATS } GrStepCat;
extern const wchar_t* const gr_cat_names[GR_CATS];

GrStepCat gr_step_cat(const GrStep* s);
/* The lane a step belongs in: key (what makes two steps share it) and a label to show */
void      gr_step_lane(const GrStep* s, wchar_t* key, int key_cap, wchar_t* label, int label_cap);
/* What it does, short: "Cut", "Preview Scene 1", "Show", "\x2192 0 over 1 s" (the lane names the property), "home = $team" */
void      gr_step_summary(const GrStep* s, wchar_t* out, int cap);

/* Steps added, timed, removed; each returns the step's index after re-sorting (-1: could not) */
int       gr_task_add_at(GrProduction* P, GrObjId task, const GrStep* s);
int       gr_task_retime(GrProduction* P, GrObjId task, int index, float at_ms, float dur_ms);
int       gr_task_set_step(GrProduction* P, GrObjId task, int index, const GrStep* s);
void      gr_task_remove_step(GrProduction* P, GrObjId task, int index);

/* The lanes of a task, in order: count, and for each step the lane it is in (lane_of has steps.count slots) */
int       gr_task_lanes(const GrTask* t, int* lane_of, wchar_t (*labels)[64], int cap);

#endif
