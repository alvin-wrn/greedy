#ifndef GR_GRADEEDIT_H
#define GR_GRADEEDIT_H

/* Editing a source's grade in the production, apart from any interface: which source keeps the grade of a
   device or a file (made the first time something is changed), and every change, kept in bounds and marked
   so the production is saved and its watchers hear of it. Any tool (the Preview's tabs today, a control
   surface or a task tomorrow) edits through these. */

#include "scene/gr_scene.h"

/* The source that keeps the grade of a device (res) or of a file (path): 0 if there is none and make is false */
GrObjId gr_grade_source(GrProduction* P, GrResId res, const wchar_t* path, bool make);
/* Its grade as the card takes it (a neutral one for 0 or a source that is gone) */
void    gr_grade_of(GrProduction* P, GrObjId src, GrGrade* out);

typedef enum GrLevel {
    GR_LEVEL_IN_BLACK, GR_LEVEL_GAMMA, GR_LEVEL_IN_WHITE, GR_LEVEL_OUT_BLACK, GR_LEVEL_OUT_WHITE, GR_LEVEL_SATURATION, GR_LEVELS
} GrLevel;
float   gr_level_get(const GrLevels* l, GrLevel which);
/* Set and kept in bounds: a black never passes its white, the gamma stays 0.1..10, saturation 0..4 */
void    gr_grade_set_level(GrProduction* P, GrObjId src, GrLevel which, float v);
/* The gamma that puts the input midtone at position t (0..1) between the input black and white */
float   gr_level_gamma_at(float t);
float   gr_level_gamma_pos(float gamma);    /* and back */
/* White balance: gains as gr_balance_from gives them; or from a colour of the picture (sRGB 0..1) that should
   be neutral, false if it can't stand for neutral */
void    gr_grade_set_balance(GrProduction* P, GrObjId src, const float gains[3]);
bool    gr_grade_balance_pick(GrProduction* P, GrObjId src, const float rgb[3]);
bool    gr_grade_balance_pick_light(GrProduction* P, GrObjId src, const float lin[3]);   /* from linear light (HDR) */
void    gr_grade_set_bypass(GrProduction* P, GrObjId src, bool bypass);
void    gr_grade_reset_levels(GrProduction* P, GrObjId src);           /* bypass is left as it is */
void    gr_grade_reset_curve(GrProduction* P, GrObjId src, int curve);
/* Points of a curve (GrCurveId): as gr_curve_add, gr_curve_move, gr_curve_remove; -1 if it could not */
int     gr_grade_point_add(GrProduction* P, GrObjId src, int curve, float x, float y);
int     gr_grade_point_move(GrProduction* P, GrObjId src, int curve, int i, float x, float y);
void    gr_grade_point_remove(GrProduction* P, GrObjId src, int curve, int i);

#endif
