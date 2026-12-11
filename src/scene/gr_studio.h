#ifndef GR_STUDIO_H
#define GR_STUDIO_H

/* The production Greedy is running (scene/gr_scene), as a service of the interface thread: loaded at start,
   saved a moment after it changes (and on exit), advanced while transitions or tasks run, and every change
   told on one topic (a = what changed: GrObjType, b = its id), once per batch so a drag does not flood the
   views. The file is %APPDATA%\Greedy\productions\<workspace>.greedy: each position keeps its own. */

#include "scene/gr_animate.h"
#include "scene/gr_scene.h"

void          gr_studio_start(void);         /* after the settings are open */
void          gr_studio_stop(void);           /* saves */
GrProduction* gr_studio(void);
uint32_t      gr_studio_topic(void);
/* Call often (a timer): advances transitions and tasks to now, saves when it has been quiet for a second.
   Returns true while something is moving and wants the next call soon. */
bool          gr_studio_tick(void);
bool          gr_studio_busy(void);
const wchar_t* gr_studio_path(void);

/* The scene being edited (a draft, in Preparation), as whoever edits it says, and whether it is in Live:
   signals only set tasks off then */
void          gr_studio_edit(GrObjId scene, bool live);
GrObjId       gr_studio_edited(void);        /* 0: none said: the scene in preview, or on air */
bool          gr_studio_live(void);
/* Animating by doing (scene/gr_animate): one at a time; it ticks with the rest, and stops when another scene is edited */
GrAnimator*   gr_studio_animator(void);
/* The last change taken back, or (redo) made again: whatever the operator did to the production, in any
   panel. What is on air stays on air. False: there is nothing to, or it can't be (the production's error) */
bool          gr_studio_undo(bool redo);
bool          gr_studio_can_undo(bool redo);
/* What went wrong opening the production's file, for the operator ("": nothing) */
const wchar_t* gr_studio_notice(void);
/* A signal came (a key, a device's button, a MIDI message): the tasks it sets off run; how many */
int           gr_studio_signal(const GrSignal* s);

/* Recording a task: what the operator does (switching, showing, hiding, setting any property) becomes its
   steps, by name, so it can be run again live and given parameters afterwards */
GrObjId       gr_studio_record_start(void);  /* a new task; returns its id */
void          gr_studio_record_stop(void);
GrObjId       gr_studio_recording(void);     /* 0: not recording */
void          gr_studio_record(GrActKind act, const wchar_t* target, const char* prop, const wchar_t* value);
/* A layer's name as tasks use it: "Scene/Layer" */
void          gr_studio_layer_path(GrObjId scene, GrObjId layer, wchar_t* out, int cap);

#endif
