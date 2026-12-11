#ifndef GR_RENAME_H
#define GR_RENAME_H

/* Renaming in place: the name in a list becomes a field, over the row it is in. Enter (or a click anywhere else)
   gives the name, Esc leaves it as it was. What lists scenes, layers, tasks or sources uses it, so it works the
   same everywhere. */

#include "scene/gr_scene.h"
#include "ui/gr_controls.h"

typedef struct GrRename {
    bool      on;
    GrObjType type;
    GrObjId   id, scene;                /* scene: a layer's */
    uint32_t  hit;                      /* its field */
    GrTextBox box;
    GrRectF   r;                        /* where it was last drawn */
} GrRename;

void gr_rename_start(GrRename* e, GrPanel* p, uint32_t hit, GrObjType type, GrObjId id, GrObjId scene);
bool gr_rename_is(const GrRename* e, GrObjType type, GrObjId id);
void gr_rename_draw(GrRename* e, GrUi* ui, GrPanel* p, GrRectF r);
/* At the start of the panel's own handlers: true, it was for the field */
bool gr_rename_press(GrRename* e, GrPanel* p, uint32_t id, float x, int clicks, bool shift);   /* a press elsewhere gives the name, and goes on */
bool gr_rename_drag(GrRename* e, GrPanel* p, uint32_t id, float x);
bool gr_rename_key(GrRename* e, GrPanel* p, UINT vk, bool ctrl, bool shift);
bool gr_rename_chr(GrRename* e, GrPanel* p, wchar_t c);
void gr_rename_end(GrRename* e, GrPanel* p, bool keep);

#endif