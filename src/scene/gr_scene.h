#ifndef GR_SCENE_H
#define GR_SCENE_H

/* The production: everything that is composed, switched and put on air, apart from any interface.

   - Sources are the raw signals as the hardware or the file gives them (a camera, a screen, a window, a
     microphone, a bus, an image, a video, a sound), plus what Greedy makes itself: colour mattes, titles
     (lower thirds, full-screen graphics, tickers, scores, clocks, bugs) and instant replays of another
     source. A device source is found again by its resource's key after a restart. Each source can name
     spares in order (the camera and the microphone kept ready beside the one in use): taken by hand, by a
     task, or by themselves when the source disappears.
   - Scenes are canvases (any size and rate) of layers, bottom to top. A layer shows a source (another scene
     included: scenes nest, loops refused) with its own place, size, rotation, crop, opacity, blend and key,
     its own sound (gain, pan, mute, delay) and a sync group, so picture and sound leave together.
   - Banks are switchers, as the M/E rows of a vision mixer: a preview scene being prepared, a program scene
     on air, and transitions between them (cut, mix, dip, wipe, push, stinger) run automatically or by a
     T-bar. A production may have as many banks as it has programme outputs (main, clean feed, a screen in
     the studio...).
   - Tasks are timelines of steps (switch, show, hide, set any property, fill a title's field, take a spare,
     mark or play a replay, run another task), each at its moment from the start; a number set over a
     duration moves there along an easing curve (a fade, a move, a gain ride). Named parameters ($name) are
     given when a task is run live: one "Goal" task shows the score with whatever team and minute it is
     called with. Older productions' waits become moments when they are read.

   Every property of every object has a name and a type in one table: the same names are saved to the
   production file, set by tasks ("+=10" and "-=0.5" move a number), and listed by the interface. Nothing has
   a fixed limit. Not thread-safe: the production lives on the interface thread; renderers take what
   gr_scene_flatten gives. */

#include "base/gr_mclock.h"
#include "base/gr_res.h"
#include "base/gr_vec.h"
#include "scene/gr_grade.h"
#include "dsp/gr_strip.h"
#include <windows.h>

typedef uint32_t GrObjId;                       /* every object of a production has one; 0 = none */

typedef enum GrObjType { GR_OBJ_SOURCE, GR_OBJ_SCENE, GR_OBJ_LAYER, GR_OBJ_BANK, GR_OBJ_TASK, GR_OBJ_TYPES } GrObjType;

typedef enum GrSrcKind {
    GR_SRC_DEVICE,                              /* a resource: camera, screen, window, audio endpoint, bus */
    GR_SRC_FILE,                                /* an image, a video, a sound */
    GR_SRC_SCENE,                               /* another scene */
    GR_SRC_COLOR,                               /* a matte */
    GR_SRC_TITLE,                               /* a graphic made from a template and its fields */
    GR_SRC_REPLAY,                              /* another source, recorded and played back */
    GR_SRC_KINDS
} GrSrcKind;

typedef enum GrTitleKind { GR_TITLE_LOWER_THIRD, GR_TITLE_FULL, GR_TITLE_TICKER, GR_TITLE_SCORE, GR_TITLE_CLOCK, GR_TITLE_BUG, GR_TITLE_KINDS } GrTitleKind;
/* Saved by name: new modes go anywhere in the list */
typedef enum GrBlend {
    GR_BLEND_NORMAL, GR_BLEND_ADD, GR_BLEND_MULTIPLY, GR_BLEND_SCREEN, GR_BLEND_OVERLAY, GR_BLEND_SOFT_LIGHT, GR_BLEND_HARD_LIGHT,
    GR_BLEND_DARKEN, GR_BLEND_LIGHTEN, GR_BLEND_DODGE, GR_BLEND_BURN, GR_BLEND_DIFFERENCE, GR_BLEND_EXCLUSION,
    GR_BLEND_HUE, GR_BLEND_SATURATION, GR_BLEND_COLOR, GR_BLEND_LUMINOSITY, GR_BLEND_LUMA_KEY, GR_BLEND_CHROMA_KEY, GR_BLEND_KINDS
} GrBlend;
typedef enum GrTransKind { GR_TRANS_CUT, GR_TRANS_MIX, GR_TRANS_DIP, GR_TRANS_WIPE, GR_TRANS_PUSH, GR_TRANS_STINGER, GR_TRANS_KINDS } GrTransKind;

typedef struct GrField { char key[24]; wchar_t value[128]; } GrField;      /* a title's text, by name */

typedef struct GrSource {
    GrObjId     id;
    GrSrcKind   kind;
    wchar_t     name[64];
    int         res_kind;                       /* GR_SRC_DEVICE: its GrResKind ... */
    wchar_t     key[200];                       /* ... and key: what finds it again */
    GrResId     res;                            /* found now (0: not present; a file: 1 when it exists) */
    wchar_t     path[MAX_PATH];                 /* GR_SRC_FILE */
    GrObjId     scene;                          /* GR_SRC_SCENE */
    GrColor     color;                          /* a matte; a title's accent */
    GrTitleKind title;
    GR_VEC(GrField) fields;                     /* a title's texts */
    GrObjId     replay_of;                      /* GR_SRC_REPLAY: the source recorded ... */
    float       replay_secs;                    /* ... this far back ... */
    float       replay_speed;                   /* ... played at this speed (1 = real time) */
    GR_VEC(GrTime) marks;                       /* moments marked in the replay */
    int         play_mark;                      /* the mark playing, -1 = live */
    /* The raw signal, as delivered: nothing is converted until something asks */
    int         w, h;
    GrRate      fps;
    uint32_t    fourcc;                         /* its pixel format, as the device gives it */
    uint32_t    channels, rate;
    GrTime      latency;                        /* capture to delivery */
    /* Spares */
    GR_VEC(GrObjId) spares;                     /* in order of preference */
    bool        auto_spare;                     /* take the first present spare when this one is lost */
    GrObjId     using_spare;                    /* 0: itself */
    /* Its picture's processing, from the raw signal (scene/gr_grade) */
    GrLevels    grade;                          /* bypass, levels, saturation: properties like any other */
    GrCurve*    curves;                         /* GR_CURVES of them, made when one is first edited (NULL: all neutral) */
    /* Its sound's processing (dsp/gr_strip): properties named fx.*, saved only where they differ from the start */
    GrStripParams fx;
    /* In the mixer (engine/gr_mixer): properties named mix.*, saved only where they differ from the start */
    float       mix_fader, mix_pan;             /* dB (<= -90: closed); -1 left .. +1 right */
    bool        mix_mute;
    bool        mix_afv;                        /* audio follows video: on air as much as it shows in the programme */
    wchar_t     tag[32], classes[96];           /* what tasks find it by: scene/gr_names */
} GrSource;

/* ---- Design elements (docs/design.md) ---- */
/* What a layer is: a source, as layers always were, or an element Greedy draws itself */
typedef enum GrLayerKind { GR_LK_SOURCE, GR_LK_RECT, GR_LK_ELLIPSE, GR_LK_POLYGON, GR_LK_STAR, GR_LK_PATH, GR_LK_TEXT, GR_LK_GROUP, GR_LK_KINDS } GrLayerKind;
enum { GR_STOPS = 8 };
typedef enum GrPaintKind { GR_PAINT_NONE, GR_PAINT_SOLID, GR_PAINT_LINEAR, GR_PAINT_RADIAL, GR_PAINT_ANGULAR, GR_PAINT_DIAMOND, GR_PAINT_KINDS } GrPaintKind;
typedef struct GrStop { float at; GrColor color; } GrStop;             /* at: 0..1 along the gradient */
typedef struct GrPaint {
    int32_t kind;                               /* GrPaintKind */
    GrColor color;                              /* solid */
    float   angle;                              /* degrees: a linear gradient's direction, an angular one's start */
    float   cx, cy;                             /* the centre, 0..1 of the box (radial, angular, diamond) */
    float   scale;                              /* 1: the gradient spans the box (corner to corner for radial) */
    int32_t stops;                              /* in use, 2..GR_STOPS, in order of at */
    GrStop  stop[GR_STOPS];
} GrPaint;
typedef enum GrStrokeAlign { GR_STROKE_INSIDE, GR_STROKE_CENTER, GR_STROKE_OUTSIDE, GR_STROKE_ALIGNS } GrStrokeAlign;
typedef enum GrJoin { GR_JOIN_MITER, GR_JOIN_ROUND, GR_JOIN_BEVEL, GR_JOINS } GrJoin;
typedef enum GrCap { GR_CAP_BUTT, GR_CAP_ROUND, GR_CAP_SQUARE, GR_CAPS } GrCap;
typedef struct GrStroke { GrPaint paint; float width; int32_t align, join, cap; float miter, dash, gap; } GrStroke;
/* Layer styles, each from the layer's own coverage (the raw chain): drop shadow, inner shadow, outer and inner glow */
typedef enum GrFxKind { GR_FX_SHADOW, GR_FX_INNER_SHADOW, GR_FX_GLOW, GR_FX_INNER_GLOW, GR_FX_KINDS } GrFxKind;
typedef struct GrEffect { bool on; GrColor color; float opacity; int32_t blend; float angle, distance, size, spread; } GrEffect;
/* Processing (scene/gr_proc): a cascade of effects on what a layer shows, each on the raw output of the one
   before it. Properties proc1.kind, proc1.on, proc1.a .. proc1.h (what each is, the kind says), proc1.color,
   proc1.color2. The ones in use come first. */
enum { GR_PROCS = 8, GR_PROC_VALUES = 8 };
typedef enum GrProcKind {
    GR_PROC_NONE, GR_PROC_COLOR, GR_PROC_LEVELS, GR_PROC_BLUR, GR_PROC_MOTION, GR_PROC_SHARPEN, GR_PROC_GLOW, GR_PROC_CHROMA, GR_PROC_LUMA,
    GR_PROC_VIGNETTE, GR_PROC_DUOTONE, GR_PROC_PIXELATE, GR_PROC_GRAIN, GR_PROC_SPLIT, GR_PROC_MIRROR, GR_PROC_INVERT, GR_PROC_KINDS
} GrProcKind;
typedef struct GrProc { int32_t kind; bool on; float v[GR_PROC_VALUES]; GrColor c[2]; } GrProc;
extern const char* const gr_proc_names[GR_PROC_KINDS];      /* as saved */
/* A path's point: where it is (0..1 of the box) and its handles, relative to it */
typedef struct GrPathPt { float x, y, ix, iy, ox, oy; uint32_t flags; } GrPathPt;
enum { GR_PT_MOVE = 1, GR_PT_CLOSE = 2, GR_PT_SMOOTH = 4 };    /* starts a figure; closes it after this point; handles kept in line */
typedef enum GrTextAlign { GR_TEXT_LEFT, GR_TEXT_CENTER, GR_TEXT_RIGHT, GR_TEXT_ALIGNS } GrTextAlign;
typedef enum GrTextVAlign { GR_TEXT_TOP, GR_TEXT_MIDDLE, GR_TEXT_BOTTOM, GR_TEXT_VALIGNS } GrTextVAlign;
typedef enum GrTextFit { GR_FIT_NONE, GR_FIT_SHRINK, GR_FITS } GrTextFit;
/* A property whose value comes from an expression (scene/gr_expr) over the parameters in scope */
typedef struct GrBind { char prop[32]; wchar_t expr[120]; } GrBind;
typedef struct GrParam { wchar_t name[32]; wchar_t def[96]; } GrParam;   /* a task's; a group's or a scene's: def is its value */
typedef GR_VEC(GrParam) GrParamList;

typedef struct GrLayer {
    /* What flattening reads of every layer comes first, together: a few cache lines a layer */
    GrObjId  id, source;
    int32_t  kind;                              /* GrLayerKind */
    GrObjId  parent;                            /* the group it is in; 0: the scene */
    GrObjId  origin;                            /* a draft's layer: the live layer it prepares (0: new) */
    bool     clipped;                           /* shown only where its base (the unclipped sibling below) is */
    bool     visible, locked;
    float    x, y, w, h;                        /* on the scene's canvas (a group's content: in the group's space) */
    float    rot;                               /* degrees, about its centre */
    float    crop_l, crop_t, crop_r, crop_b;    /* of the source, 0..1 each */
    float    opacity;
    GrBlend  blend;
    /* Kept apart: a path's points, a group's (or a nested scene's given) parameters, bound properties */
    GR_VEC(GrPathPt) pts;
    GrParamList      params;
    GR_VEC(GrBind)   binds;
    wchar_t  name[64];
    GrColor  key_color;                         /* chroma key */
    float    key_tol;                           /* key tolerance 0..1 */
    float    gain_db, pan;                      /* its sound */
    bool     mute;
    float    delay_ms;                          /* held back on purpose, on top of compensation */
    uint32_t sync;                              /* layers sharing a sync group (not 0) leave together */
    float    in_ms, out_ms;                     /* how long it takes to come in and go out */
    /* Elements: paint, shape, effects */
    GrPaint  fill;
    GrStroke stroke;
    float    radius[4];                         /* a rectangle's corners: top left, top right, bottom right, bottom left */
    int32_t  sides;                             /* a polygon's sides, a star's points */
    float    inner;                             /* a star's inner radius, 0..1 of the outer */
    GrEffect fx[GR_FX_KINDS];
    float    blur;                              /* the whole layer blurred, pixels */
    /* Text */
    wchar_t* text;                              /* any length (NULL: none) */
    wchar_t  font[48];
    float    font_size, line, tracking;         /* px; line height in sizes; letter spacing in thousandths of a size */
    int32_t  weight, align, valign, fit;
    bool     italic, upper;
    /* Groups: a frame for what is in them */
    bool     clip_content;
    int32_t  repeat;                            /* the content drawn this many times ... */
    float    repeat_dx, repeat_dy;              /* ... each copy moved this much in the group's space */
    GrProc   proc[GR_PROCS];                    /* its processing, first to last */
    /* What tasks find it by (scene/gr_names): properties "id" (one thing's own) and "class" (several, spaces between) */
    wchar_t  tag[32], classes[96];
} GrLayer;

typedef struct GrGuide { bool vertical; float at; } GrGuide;   /* a guide line across a scene's canvas, in its pixels */

typedef struct GrScene {
    GrObjId  id;
    wchar_t  name[64];
    int      w, h;
    GrRate   fps;
    GrColor  bg;
    uint32_t sample_rate;
    GR_VEC(GrLayer) layers;                     /* bottom to top */
    GR_VEC(GrGuide) guides;                     /* where layers snap to, set on the rulers */
    GrParamList     params;                     /* what a layer showing it can give values for */
    GrObjId  draft_of;                          /* a draft: the scene it prepares, never on air (docs/design.md) */
    wchar_t  tag[32], classes[96];
} GrScene;

typedef struct GrBank {
    GrObjId     id;
    wchar_t     name[48];
    GrObjId     program, preview;               /* scenes */
    GrTransKind trans;
    float       trans_ms;
    GrColor     dip;                            /* a dip's colour */
    GrObjId     stinger;                        /* a stinger's source */
    GrCurve     shape;                          /* the transition's key points: how far it has got (y, 0 the old scene, 1 the
                                                   new one) at each moment of its duration (x); none: evenly */
    /* A transition going on */
    bool        running, manual;                /* manual: the T-bar moves it */
    GrTime      t0;
    float       pos;                            /* 0..1 */
    GrObjId     from, to;
    GrObjId     seen;                           /* the scene coming on air when last looked at: a new one is a signal (0: not yet) */
} GrBank;

typedef enum GrActKind {
    GR_ACT_PREVIEW,                             /* target: a scene; bank: prop */
    GR_ACT_PROGRAM,                             /* straight to air, no transition */
    GR_ACT_CUT, GR_ACT_AUTO,                    /* target: a bank (empty: the first) */
    GR_ACT_TBAR,                                /* value: 0..1 */
    GR_ACT_SHOW, GR_ACT_HIDE, GR_ACT_TOGGLE,    /* target: a layer ("Scene/Layer" or "Layer") */
    GR_ACT_SET,                                 /* target: any object by name; prop, value ("+=n" / "-=n": relative) */
    GR_ACT_FIELD,                               /* target: a title; prop: the field; value */
    GR_ACT_SPARE,                               /* target: a source; value: a spare's name, empty for the next */
    GR_ACT_MARK,                                /* target: a replay */
    GR_ACT_REPLAY,                              /* target: a replay; value: the mark (-1 live, empty the last); prop "speed" */
    GR_ACT_WAIT,                                /* value: milliseconds (older tasks; read as moments) */
    GR_ACT_RUN,                                 /* target: a task; value: its arguments, separated by | */
    GR_ACT_KINDS
} GrActKind;

typedef enum GrEase { GR_EASE_LINEAR, GR_EASE_INOUT, GR_EASE_IN, GR_EASE_OUT, GR_EASE_HOLD, GR_EASE_OVER, GR_EASE_BOUNCE, GR_EASES } GrEase;
typedef struct GrStep {
    GrActKind act; wchar_t target[96]; char prop[24]; wchar_t value[160];
    float     at_ms;                            /* when, from the task's start */
    float     dur_ms;                           /* GR_ACT_SET of a number: how long it takes to get there (0: at once) */
    uint8_t   ease;                             /* GrEase */
} GrStep;
float     gr_ease(GrEase e, float t);           /* 0..1 to 0..1 (over: a little past 1 on the way) */
extern const char* const gr_ease_names[GR_EASES];

/* A property along time: a point (key) where it has a value, and between points it moves from one to the next
   along the first one's curve. Before the first point it holds that one's value, after the last, that one's. */
typedef struct GrKey { float at_ms; double v; uint8_t ease; } GrKey;
typedef struct GrTrack { wchar_t target[96]; char prop[24]; bool off; GR_VEC(GrKey) keys; } GrTrack;

/* What sets a task off by itself: a key or a combination, a button of any device (a pedal, a macro pad, a
   gamepad), a MIDI note or control, or a scene coming on air */
typedef enum GrSignalKind { GR_SIG_KEY, GR_SIG_HID, GR_SIG_MIDI, GR_SIG_AIR, GR_SIG_KINDS } GrSignalKind;
typedef struct GrSignal {
    uint32_t kind;                              /* GrSignalKind */
    uint32_t a, b, c;                           /* key: virtual key, GrSigMod bits. HID: vendor << 16 | product, byte << 8 | bit mask, usage page << 16 | usage.
                                                   MIDI: status with no channel, channel << 8 | number. On air: the scene */
    wchar_t  label[48];                         /* for people: "Ctrl+Shift+F5" */
} GrSignal;
enum { GR_MOD_CTRL = 1, GR_MOD_SHIFT = 2, GR_MOD_ALT = 4 };
extern const char* const gr_sig_names[GR_SIG_KINDS];

typedef struct GrTask {
    GrObjId id;
    wchar_t name[64];
    GrParamList      params;
    GR_VEC(GrStep)   steps;
    GR_VEC(GrTrack)  tracks;
    GR_VEC(GrSignal) signals;
    GrObjId scene;                              /* the scene it was made for (0: none in particular) */
    bool    loop;                               /* from the start again at its end, until it is stopped */
} GrTask;

/* A task being run: where it is, until when it waits, and what it was called with */
typedef struct GrRun {
    GrObjId  task;
    size_t   step;
    GrTime   wake;
    GrTime   t0;                                /* its start: steps fire at t0 + at_ms */
    float    seen_ms;                           /* how far its tracks have been played (-1: not yet) */
    int      depth;                             /* tasks run by tasks */
    GrObjId  callers[9];                        /* the tasks that ran it, outermost first (depth of them) */
    wchar_t  args[8][96];
    int      nargs;
} GrRun;

/* A number moving under a running task, toward its value along an easing curve */
typedef struct GrAnim {
    GrObjType type;
    GrObjId   obj, scene;                       /* scene: a layer's */
    const struct GrProp* prop;
    double    from, to;
    GrTime    t0, dur;
    uint8_t   ease;
    GrObjId   task;
} GrAnim;

typedef struct GrProduction {
    GR_VEC(GrSource) sources;
    GR_VEC(GrScene)  scenes;
    GR_VEC(GrBank)   banks;
    GR_VEC(GrTask)   tasks;
    GR_VEC(GrRun)    runs;
    /* Numbers moving under a running task: one per object and property (a new one takes over) */
    GR_VEC(GrAnim)   anims;
    GrObjId  next_id;
    uint32_t version;                           /* changes with every change */
    bool     dirty;                             /* not saved since */
    bool     starting;                          /* devices are still being found: no spare takes over yet */
    bool     loading;                           /* being read: names are set, not changed */
    wchar_t  error[160];                        /* what the last failed call says */
    /* Lookups the production keeps: by id (a direct table: ids are dense) and by name (a hash). Adding keeps
       them; removing, moving a layer or renaming has them rebuilt at the next lookup. */
    struct GrIdx { uint8_t type; uint32_t a, b; }* idx;     /* type + 1 (0: free); the index, a layer's too */
    uint32_t  idx_cap;
    uint32_t* names;                            /* ids (top bit: a layer by its name alone) */
    uint32_t  names_cap, names_used;
    bool      indexed;
    void     (*changed)(void* ctx, GrObjType what, GrObjId id);   /* may be NULL */
    void*    ctx;
} GrProduction;

/* ---- The production ---- */
void      gr_prod_init(GrProduction* P);
void      gr_prod_free(GrProduction* P);
bool      gr_prod_save(GrProduction* P, const wchar_t* path);
/* The file's contents, malloc'd (NULL: out of memory), to be written elsewhere; the caller clears dirty */
char*     gr_prod_text(GrProduction* P, size_t* len);
bool      gr_prod_load(GrProduction* P, const wchar_t* path);   /* replaces what it holds; false: error says why */
/* How it is now, apart from what is happening (what is on air, what the devices say, preparations that hold
   nothing of their own), malloc'd; and back to it, all that kept as it is (scene/gr_undo) */
char*     gr_prod_snapshot(GrProduction* P, size_t* len);
bool      gr_prod_restore(GrProduction* P, const char* text, size_t len);
/* Opening the file a production is kept in without ever losing what is there: what can't be read, or not
   whole, is copied aside before anything is saved over it; if not even that can be done, `save` is another file */
typedef enum GrOpened {
    GR_OPENED_OK,                               /* read whole */
    GR_OPENED_NONE,                             /* there is no such file: a new production */
    GR_OPENED_CUT,                              /* read in part, the file kept aside */
    GR_OPENED_BAD,                              /* not a production: P is empty, the file kept aside */
    GR_OPENED_AWAY                              /* it couldn't be read, or kept aside: it is left alone, and changes go to another file */
} GrOpened;
GrOpened  gr_prod_open(GrProduction* P, const wchar_t* path, wchar_t save[MAX_PATH], wchar_t kept[MAX_PATH]);   /* save "": nowhere safe. kept: the copy */
/* Device sources found again (by kind and key) among the resources present, spares taken where allowed */
void      gr_prod_resolve(GrProduction* P);
/* Advances transitions and running tasks to `now`; true if anything changed */
bool      gr_prod_tick(GrProduction* P, GrTime now);
bool      gr_prod_moving(const GrProduction* P);    /* transitions, runs or moves going on */

/* ---- Objects ---- */
GrSource* gr_src_add(GrProduction* P, GrSrcKind kind, const wchar_t* name);
GrSource* gr_src_get(GrProduction* P, GrObjId id);
GrSource* gr_src_find(GrProduction* P, const wchar_t* name);
void      gr_src_remove(GrProduction* P, GrObjId id);          /* with every layer that shows it */
/* Its curves to edit, made neutral the first time (NULL: no memory); its whole grade, as the card takes it */
GrCurve*  gr_src_curves(GrSource* s);
void      gr_src_grade(const GrSource* s, GrGrade* out);
/* The source actually shown: itself, or the spare it is using */
GrSource* gr_src_live(GrProduction* P, GrObjId id);
bool      gr_src_field(GrProduction* P, GrSource* s, const char* key, const wchar_t* value);
const wchar_t* gr_src_field_get(const GrSource* s, const char* key);

GrScene*  gr_scene_add(GrProduction* P, const wchar_t* name, int w, int h, GrRate fps);
GrScene*  gr_scene_get(GrProduction* P, GrObjId id);
GrScene*  gr_scene_find(GrProduction* P, const wchar_t* name);
GrScene*  gr_scene_dup(GrProduction* P, GrObjId id);            /* right after it, with a name of its own */
void      gr_scene_place(GrProduction* P, GrObjId id, GrObjId before);    /* in the list, before another (0: last) */
bool      gr_scene_on_air(const GrProduction* P, GrObjId id);  /* seen now, or on its way in or out */
void      gr_scene_remove(GrProduction* P, GrObjId id);
/* A layer showing `source` on top, fitted inside the canvas keeping the source's shape. NULL: a loop (a scene
   into itself) or no memory; error says which. The pointer lasts until the next layer is added or removed. */
GrLayer*  gr_layer_add(GrProduction* P, GrScene* sc, GrObjId source);
GrLayer*  gr_layer_get(GrScene* sc, GrObjId id, size_t* index);
void      gr_layer_remove(GrProduction* P, GrScene* sc, GrObjId id);
void      gr_layer_move(GrProduction* P, GrScene* sc, GrObjId id, int to);     /* to a place, bottom 0 */
/* ---- Elements (docs/design.md) ---- */
/* Starting values every layer has (a source's too), so files only keep what differs */
void      gr_layer_defaults(GrLayer* l);
/* A new element (not a source) on top of a group's content (parent 0: the scene's), at x, y, w, h in the
   group's space, named after its kind ("Rectangle 2"). The pointer lasts until the next layer is added or removed. */
GrLayer*  gr_layer_add_kind(GrProduction* P, GrScene* sc, GrLayerKind kind, GrObjId parent, float x, float y, float w, float h);
/* Into a group (0: the scene), just above sibling `above` (0: on top of them); false: not a group of this
   scene, or a group into itself */
bool      gr_layer_place(GrProduction* P, GrScene* sc, GrObjId id, GrObjId parent, GrObjId above);
/* The layers given, put in a new group standing where the topmost of them was; NULL: nothing to group */
GrLayer*  gr_layer_group(GrProduction* P, GrScene* sc, const GrObjId* ids, size_t n);
/* Its content back where the group stood, the group gone */
void      gr_layer_ungroup(GrProduction* P, GrScene* sc, GrObjId group);
/* A copy above it (a group with all it holds); returns the copy */
GrLayer*  gr_layer_duplicate(GrProduction* P, GrScene* sc, GrObjId id);
/* Layers copied (groups with all they hold) and put in a scene, the same one or another: on top of `above`
   (0: of everything), a little aside in the scene they came from. Returns how many now stand there by
   themselves, their ids in roots; what can't be there (a source that is gone, a scene inside itself) is left
   out and error says so. */
typedef struct GrLayerClip { GR_VEC(GrLayer) layers; GrObjId scene; } GrLayerClip;
size_t    gr_layers_copy(GrScene* sc, const GrObjId* ids, size_t n, GrLayerClip* out);
size_t    gr_layers_paste(GrProduction* P, GrScene* sc, const GrLayerClip* c, GrObjId above, GrObjId* roots, size_t cap);
void      gr_layerclip_free(GrLayerClip* c);
bool      gr_layer_in(GrScene* sc, GrObjId id, GrObjId group);   /* is it inside the group, at any depth */
void      gr_layer_set_text(GrProduction* P, GrLayer* l, const wchar_t* text);
/* A property drawn from an expression (scene/gr_expr); NULL or empty: its own value again. False: a property
   that can't be bound (what it is, where it is, its source) */
bool      gr_layer_bind(GrProduction* P, GrLayer* l, const char* prop, const wchar_t* expr);
const wchar_t* gr_layer_bound(const GrLayer* l, const char* prop);   /* NULL: not bound */
/* Parameters of a group, a layer showing a scene, or a scene: set (added if new), removed */
const wchar_t* gr_param_get(const GrParamList* l, const wchar_t* name);   /* NULL: none */
bool      gr_param_set(GrProduction* P, GrObjType t, GrObjId id, GrParamList* l, const wchar_t* name, const wchar_t* value);
void      gr_param_remove(GrProduction* P, GrObjType t, GrObjId id, GrParamList* l, const wchar_t* name);
extern const char* const gr_layer_kind_names[GR_LK_KINDS];
extern const wchar_t* const gr_layer_kind_labels[GR_LK_KINDS];     /* "Rectangle"... */
extern const char* const gr_blend_names[GR_BLEND_KINDS];

/* ---- Live and preparation (docs/design.md) ---- */
/* The scene's draft, made as a copy of it when asked (NULL: none, or no memory) */
GrScene*  gr_scene_draft(GrProduction* P, GrObjId scene, bool make);
/* The draft's content into the scene, in one change; its layers keep their ids. False: no draft */
bool      gr_scene_send(GrProduction* P, GrObjId scene);
/* The draft made a copy of the scene again */
void      gr_scene_discard(GrProduction* P, GrObjId scene);
/* Does the draft differ from the scene? */
bool      gr_scene_pending(GrProduction* P, GrObjId scene);
static inline bool gr_scene_listed(const GrScene* sc) { return !sc->draft_of; }

/* "Scene/Layer", or "Layer" in the scenes on air and in preview first, then the rest */
GrLayer*  gr_layer_find(GrProduction* P, const wchar_t* path, GrScene** scene);

GrBank*   gr_bank_add(GrProduction* P, const wchar_t* name);
GrBank*   gr_bank_get(GrProduction* P, GrObjId id);
GrBank*   gr_bank_find(GrProduction* P, const wchar_t* name);
void      gr_bank_preview(GrProduction* P, GrBank* b, GrObjId scene);
void      gr_bank_program(GrProduction* P, GrBank* b, GrObjId scene);
void      gr_bank_cut(GrProduction* P, GrBank* b);
void      gr_bank_auto(GrProduction* P, GrBank* b, GrTime now);
void      gr_bank_tbar(GrProduction* P, GrBank* b, float pos);
/* A scene to air with the bank's transition (a cut: at once). Asked again for the one on its way, it is there
   at once. False: it isn't a scene, or it is already on air */
bool      gr_bank_go(GrProduction* P, GrBank* b, GrObjId scene, GrTime now);
/* How far the transition going on has got, 0..1: its moment through its key points (what is seen and heard) */
float     gr_bank_shown(const GrBank* b);
/* Its key points: add gives the point's index (-1: full); move, its index after; a first one brings both ends */
int       gr_bank_point_add(GrProduction* P, GrBank* b, float x, float y);
int       gr_bank_point_move(GrProduction* P, GrBank* b, int i, float x, float y);
void      gr_bank_point_remove(GrProduction* P, GrBank* b, int i);
typedef enum GrShape { GR_SHAPE_EVEN, GR_SHAPE_SMOOTH, GR_SHAPE_SLOW_START, GR_SHAPE_SLOW_END, GR_SHAPE_HOLD, GR_SHAPES } GrShape;
void      gr_bank_shape_set(GrProduction* P, GrBank* b, GrShape s);
int       gr_bank_shape_is(const GrBank* b);    /* the one its points are, or -1 */

GrTask*   gr_task_add(GrProduction* P, const wchar_t* name);
GrTask*   gr_task_get(GrProduction* P, GrObjId id);
GrTask*   gr_task_find(GrProduction* P, const wchar_t* name);
void      gr_task_remove(GrProduction* P, GrObjId id);
GrTask*   gr_task_dup(GrProduction* P, GrObjId id);             /* right after it; what sets the original off doesn't set the copy off */
void      gr_task_place(GrProduction* P, GrObjId id, GrObjId before);     /* in the list, before another (0: last) */
bool      gr_task_step(GrTask* t, GrActKind act, const wchar_t* target, const char* prop, const wchar_t* value);
bool      gr_task_param(GrTask* t, const wchar_t* name, const wchar_t* def);
/* Steps in time order (stable); older waits made into moments. Called on load and before a run. */
void      gr_task_sort(GrTask* t);
float     gr_task_length(const GrTask* t);      /* ms: the end of its last step or point */
/* A track's value at a moment (0 with no points); colours are mixed, what isn't a number or a colour jumps */
double    gr_track_at(const GrTrack* t, int prop_type, float ms);
void      gr_track_free(GrTrack* t);
/* The tasks this signal sets off, run; how many */
int       gr_prod_signal(GrProduction* P, const GrSignal* s, GrTime now);
bool      gr_signal_same(const GrSignal* a, const GrSignal* b);
void      gr_task_stop(GrProduction* P, GrObjId task);           /* its runs and moves end where they are */
bool      gr_task_running(const GrProduction* P, GrObjId task, GrTime now, float* at_ms);   /* where it is */
/* After changing an object's steps, params or fields directly: saved and told like any other change */
void      gr_prod_touch(GrProduction* P, GrObjType t, GrObjId id);
/* A step as one line, "act | target | prop | value", and back; false: an action it does not know */
void      gr_step_text(const GrStep* s, wchar_t* out, int cap);
bool      gr_step_parse(const wchar_t* text, GrStep* out);
/* Starts it live with these arguments (missing ones take their defaults); steps run at once until a wait */
bool      gr_task_run(GrProduction* P, GrObjId task, const wchar_t* const* args, int nargs, GrTime now);

/* ---- Properties, by name ---- */
typedef enum GrPropType { GR_P_FLOAT, GR_P_INT, GR_P_BOOL, GR_P_COLOR, GR_P_TEXT, GR_P_ENUM, GR_P_ID, GR_P_RATE, GR_P_TIME, GR_P_STR /* wchar_t*, any length */ } GrPropType;
typedef struct GrProp {
    const char*        name;
    GrPropType         type;
    size_t             off, size;
    float              lo, hi;                  /* numbers: the range (lo == hi: none) */
    const char* const* names;                   /* GR_P_ENUM */
    int                count;
} GrProp;
const GrProp* gr_props(GrObjType t, int* count);
extern const char* const gr_nr_mode_names[3];
extern const char* const gr_nr_preset_names[6];
extern const char* const gr_gate_mode_names[3];
extern const char* const gr_eq_type_names[7];
const GrProp* gr_prop_find(GrObjType t, const char* name);
void      gr_prop_get(const void* obj, const GrProp* p, wchar_t* out, int cap);
bool      gr_prop_set(GrProduction* P, GrObjType t, void* obj, const GrProp* p, const wchar_t* text);   /* "+=n"/"-=n": relative */
double    gr_prop_num(const void* obj, const GrProp* p);
void      gr_prop_set_num(GrProduction* P, GrObjType t, void* obj, const GrProp* p, double v);
const char* gr_enum_name(const GrProp* p, int v);
extern const char* const gr_act_names[GR_ACT_KINDS];
extern const char* const gr_src_kind_names[GR_SRC_KINDS];
extern const char* const gr_title_names[GR_TITLE_KINDS];
extern const char* const gr_trans_names[GR_TRANS_KINDS];

/* ---- For renderers ---- */
/* One layer as it lands on the scene's canvas, nested scenes resolved */
typedef struct GrDrawItem {
    GrObjId  source;                            /* what to draw: the live one (a spare if in use) */
    GrObjId  layer, scene;                      /* the layer and the scene it is in */
    float    x, y, w, h, rot;                   /* on the top scene's canvas */
    float    crop_l, crop_t, crop_r, crop_b;
    float    opacity;                           /* with every scene above it */
    GrBlend  blend;
    float    clip_x, clip_y, clip_w, clip_h;    /* nested: the part of the top canvas it may cover (w 0: all) */
    int      depth;                             /* 0: a layer of the top scene */
    uint8_t  state;                             /* gr_scene_plan only: GR_ITEM_HIDDEN, GR_ITEM_MISSING */
    /* Elements, groups and clipping (docs/design.md) */
    uint8_t  op;                                /* GR_OP_ITEM; GR_OP_BEGIN .. GR_OP_END: drawn apart, then composed */
    uint8_t  kind;                              /* GrLayerKind */
    uint8_t  flags;                             /* GR_ITEM_SET, GR_ITEM_CLIPPED, GR_ITEM_BASE, GR_ITEM_FRAME */
    float    m[6];                              /* the layer's own space (0..lw, 0..lh) onto the top canvas:
                                                   x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5 */
    float    lw, lh;                            /* its own size */
    const GrLayer* look;                        /* the layer as drawn: itself, or a copy with its bound values
                                                   (kept with the list, until it is flattened again) */
} GrDrawItem;
enum { GR_ITEM_HIDDEN = 1, GR_ITEM_MISSING = 2 };
enum { GR_OP_ITEM, GR_OP_BEGIN, GR_OP_END };
/* BEGIN/END of a clipping set (its base's opacity and blend apply to it all); an item drawn only where
   the set already has coverage; a set's base (drawn plainly: the set takes its opacity and blend); a
   group's own frame (its fill and stroke) */
enum { GR_ITEM_SET = 1, GR_ITEM_CLIPPED = 2, GR_ITEM_BASE = 4, GR_ITEM_FRAME = 8 };
typedef struct GrDrawList {
    GrDrawItem* items;
    size_t      count, cap;
    GR_VEC(GrLayer) looks;                      /* bound or repeated layers as drawn (their memory is the layer's) */
    GR_VEC(wchar_t) texts;                      /* texts made by expressions, for those */
} GrDrawList;
void      gr_drawlist_free(GrDrawList* l);
typedef GR_VEC(GrTime) GrTimeList;
/* What a scene shows, bottom to top, into out (grown as needed); returns how many. Hidden layers and
   sources missing with no spare are left out. */
size_t    gr_scene_flatten(GrProduction* P, GrObjId scene, GrDrawList* out);
/* The same for editing: hidden layers and missing sources are kept too, marked in state */
size_t    gr_scene_plan(GrProduction* P, GrObjId scene, GrDrawList* out);
/* Either, for a picture where min_px pixels of the scene's canvas are the least that can be seen (a scene
   drawn small): what is smaller inside nested scenes is left out, and so is all they hold. max_items (0: the
   general limit): at most that many, the topmost kept; *cut (may be NULL) tells if some were left out. */
size_t    gr_scene_flatten_at(GrProduction* P, GrObjId scene, GrDrawList* out, bool plan, float min_px, size_t max_items, bool* cut);

/* Latency compensation for a scene (engine/gr_latency): each visible layer's source as a node, the scene as
   their meeting point, sync groups held together. waits[i]: how long layer i of the scene is held. */
typedef struct GrSceneLatency { bool ok; GrTime worst, induced; } GrSceneLatency;
GrSceneLatency gr_scene_latency(GrProduction* P, GrObjId scene, GrTime compose, GrTimeList* waits);

#endif
