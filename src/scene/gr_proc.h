#ifndef GR_PROC_H
#define GR_PROC_H

/* Processing layers: the effects a layer's picture goes through, one after another, each on the raw output of
   the one before (the card computes them in 16-bit floating point, nothing rounded or cut in between:
   gfx/gr_design). What effects there are, what each one's values are called, their range and where they start;
   adding, removing and ordering a layer's. They are properties of the layer like any other (proc1.a...), so
   tasks, the timeline and expressions can move them. */

#include "scene/gr_scene.h"

typedef enum GrProcUnit { GR_PU_NONE, GR_PU_PX, GR_PU_DEG, GR_PU_PCT, GR_PU_EV, GR_PU_X, GR_PU_SWITCH } GrProcUnit;
typedef struct GrProcValue { const wchar_t* label; float lo, hi, def; GrProcUnit unit; const wchar_t* tip; } GrProcValue;
typedef struct GrProcInfo {
    const wchar_t* label;
    const wchar_t* tip;                         /* what it does */
    GrProcValue    v[GR_PROC_VALUES];           /* the first with no label ends them */
    const wchar_t* color[2];                    /* the colours it takes (NULL: none) */
    GrColor        color_def[2];
} GrProcInfo;

const GrProcInfo* gr_proc_info(int kind);       /* never NULL */
int   gr_proc_count(const GrLayer* l);          /* how many it has */
bool  gr_proc_active(const GrLayer* l);         /* any of them on */
float gr_proc_reach(const GrProc* p);           /* how far past the layer it can draw, canvas pixels (off: 0) */
/* A new one last, with its starting values: its place (0..), or -1 (no room) */
int   gr_proc_add(GrProduction* P, GrLayer* l, GrProcKind kind);
/* A copy of one right after it, with its settings: its place, or -1 (no room) */
int   gr_proc_dup(GrProduction* P, GrLayer* l, int at);
void  gr_proc_remove(GrProduction* P, GrLayer* l, int at);
void  gr_proc_move(GrProduction* P, GrLayer* l, int from, int to);
void  gr_proc_reset(GrProduction* P, GrLayer* l, int at);       /* its starting values again */
/* A value as text ("24 px", "35%") */
void  gr_proc_value_text(const GrProcValue* pv, float v, wchar_t* out, int cap);
/* The property of value `i` of step `at`: "proc1.a" */
void  gr_proc_prop(int at, int i, char out[24]);
/* What a property of a layer is called, for people ("Blur: Radius"); false: not a processing one */
bool  gr_proc_prop_label(const GrLayer* l, const char* prop, wchar_t* out, int cap);

#endif
