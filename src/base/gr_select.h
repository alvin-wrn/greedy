#ifndef GR_SELECT_H
#define GR_SELECT_H

/* What the operator has selected: one thing at a time, Greedy-wide (a resource in the I/O Browser, a file in
   the Media Browser). Browsers set it; the Properties panel shows it and edits it; anything may read it.
   No interface here: a change is posted as an event (gr_select_topic, a = kind, b = resource), so the views
   follow it without knowing who changed it. UI thread. */

#include "base/gr_res.h"
#include <windows.h>

typedef enum GrSelKind { GR_SEL_NONE, GR_SEL_RESOURCE, GR_SEL_FILE, GR_SEL_OBJECT /* of the production: scene/gr_scene */ } GrSelKind;

typedef struct GrSelection {
    GrSelKind kind;
    GrResId   res;                  /* GR_SEL_RESOURCE */
    wchar_t   path[MAX_PATH];       /* GR_SEL_FILE */
    int       obj_type;             /* GR_SEL_OBJECT: its GrObjType ... */
    uint32_t  obj, scene;           /* ... its id, and a layer's scene */
    uint32_t  seq;                  /* changes with every selection */
} GrSelection;

void        gr_select_resource(GrResId id);         /* 0: nothing */
void        gr_select_file(const wchar_t* path);
void        gr_select_object(int type, uint32_t id, uint32_t scene);   /* id 0: nothing */
void        gr_select_clear(void);
GrSelection gr_selection(void);
uint32_t    gr_select_topic(void);

#endif
