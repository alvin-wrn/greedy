#ifndef GR_UNDO_H
#define GR_UNDO_H

/* Undo and redo of a production: how it was before each change, kept as text (gr_prod_snapshot). What is on
   air, what runs and what the devices say is not part of it: undoing never switches a scene, and a step that
   would take the scene on air away is refused. Whoever owns the production says when a change is over (a
   drag let go, a moment of quiet) with gr_undo_note: everything since the last time is one step. */

#include "scene/gr_scene.h"

typedef struct GrUndoText { char* p; size_t n; } GrUndoText;
typedef struct GrUndo {
    GR_VEC(GrUndoText) past, future;            /* the nearest last */
    GrUndoText now;                             /* as it was when last noted */
    uint32_t   version;                         /* the production's then */
    size_t     bytes, max_bytes;                /* of them all; at most (0: 64 MB): the oldest go */
} GrUndo;

void gr_undo_reset(GrUndo* u, GrProduction* P); /* as it is now: nothing to undo */
bool gr_undo_note(GrUndo* u, GrProduction* P);  /* what changed since the last time is a step; false: nothing did */
bool gr_undo_back(GrUndo* u, GrProduction* P);  /* false: nothing to undo, or it can't be now (error says why) */
bool gr_undo_forward(GrUndo* u, GrProduction* P);
void gr_undo_free(GrUndo* u);

#endif
