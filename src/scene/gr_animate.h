#ifndef GR_ANIMATE_H
#define GR_ANIMATE_H

/* Animating by doing: while it is on, the scene being edited stands as the task's points say at the cursor's
   moment, and whatever is changed on its layers (moved, sized, faded, coloured, an effect turned up) becomes a
   point there. Off again, every layer goes back to what it was: only the points stay. Nothing here knows an
   interface; whoever shows it calls tick often. */

#include "scene/gr_scene.h"

typedef struct GrPosed { GrObjType type; GrObjId obj, scene; const GrProp* prop; double was; } GrPosed;
typedef struct GrAnimator {
    bool     on, playing;
    GrObjId  task, scene;           /* the scene whose layers are watched (a draft, while preparing) */
    float    at_ms;                 /* the cursor */
    GrTime   t0;                    /* playing: when it began, and from where */
    float    from_ms;
    uint32_t version;               /* the production's, when last looked at */
    GR_VEC(GrPosed) posed;          /* what each property was before */
    GR_VEC(GrLayer) seen;           /* the layers as last seen: plain values only, their pointers are not theirs */
} GrAnimator;

bool gr_animate_start(GrAnimator* a, GrProduction* P, GrObjId task, GrObjId scene, float at_ms);
void gr_animate_stop(GrAnimator* a, GrProduction* P);
/* What it has posed put back as it was, and posed again at the next call: to keep the production as it is */
void gr_animate_lift(GrAnimator* a, GrProduction* P);
void gr_animate_seek(GrAnimator* a, GrProduction* P, float ms);     /* the scene as it is at that moment */
void gr_animate_play(GrAnimator* a, GrProduction* P, GrTime now);   /* from the cursor; again: stops there */
/* Plays, and turns what was changed into points. True: something moved */
bool gr_animate_tick(GrAnimator* a, GrProduction* P, GrTime now);
/* Can the property of a layer have points */
bool gr_animate_prop(const GrProp* p);

#endif
