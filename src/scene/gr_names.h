#ifndef GR_NAMES_H
#define GR_NAMES_H

/* Ids and classes: a short handle to any layer, source or scene (#score, one thing's own), and to several at
   once (.sponsor, as many as carry it). A step or a track of a task that acts on "#score" or ".sponsor" acts
   on all it finds, wherever they are and whatever they are called now, so one task does the work of many.
   Several may be listed: "#score, .sponsor". Not a style sheet: handles, nothing more. */

#include "scene/gr_scene.h"

typedef struct GrTarget { GrObjType type; void* obj; GrObjId id, scene; } GrTarget;      /* scene: a layer's */
typedef struct GrTargets { GrTarget* at; size_t n, cap; GrTarget few[16]; } GrTargets;   /* few: no memory asked for while they fit */

/* What a step's target means now: "#id", ".class", several of them, or a name (a layer's path first). Drafts
   are left out, unless `within` is one: then its layers are taken instead of the live scene's. The pointers
   last until the production changes. */
void  gr_targets(GrProduction* P, const wchar_t* text, GrObjId within, GrTargets* out);
void  gr_targets_free(GrTargets* t);
/* What a task should call this: its id if it has one, its name if that finds it, or else an id made for it */
void  gr_target_text(GrProduction* P, GrObjType type, GrObjId id, GrObjId scene, wchar_t* out, int cap);
void* gr_object_named(GrProduction* P, const wchar_t* name, GrObjType* type);

/* A text as an id or as classes should be written (no #, no dots, dashes for spaces); false: the id is
   another's already (error says whose) */
bool  gr_name_tidy(GrProduction* P, GrObjType type, const void* obj, bool classes, const wchar_t* text, wchar_t out[96]);

/* Every id and class there is, ids first, in alphabetical order */
typedef struct GrNameEntry { wchar_t name[32]; bool cls; int uses; /* things carrying it */ int steps; /* steps and tracks using it */ } GrNameEntry;
typedef GR_VEC(GrNameEntry) GrNameList;
void  gr_names_list(GrProduction* P, GrNameList* out);
/* Renamed everywhere, the tasks that use it too; an empty name takes it off everything (tasks are left as
   they are). False: that id exists already */
bool  gr_names_rename(GrProduction* P, bool cls, const wchar_t* old, const wchar_t* to);
/* Something was called `old` and isn't any more: the tasks that named it name it as it is now */
void  gr_name_follow(GrProduction* P, GrObjType type, GrObjId id, const wchar_t* old);
/* A task made for another scene (0: none in particular): what it acted on in the one before, by name, it acts
   on in this one */
void  gr_task_rescene(GrProduction* P, GrObjId task, GrObjId scene);
bool  gr_class_has(const wchar_t* classes, const wchar_t* cls);
void  gr_class_set(GrProduction* P, GrObjType type, void* obj, const wchar_t* cls, bool on);
/* The id and classes of an object that can have them (NULL: it can't) */
wchar_t* gr_name_id(GrObjType type, void* obj);
wchar_t* gr_name_classes(GrObjType type, void* obj);

#endif
