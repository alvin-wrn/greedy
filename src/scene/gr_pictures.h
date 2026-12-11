#ifndef GR_PICTURES_H
#define GR_PICTURES_H

/* The pictures of a production's sources as scenes show them: each screen, window, camera, image or video
   captured once however many scenes and views show it, and graded from its raw signal (the source's own
   curves and levels) on the card. Interface thread.

   A view says what it shows while it draws: begin(viewer), use(source)..., end(viewer). What no view shows
   stops being captured at once and is let go a while later; what is on air or next in the program bank is kept
   ready while any view shows a scene, so a cut never starts on an empty picture. */

#include "gfx/gr_device.h"
#include "media/gr_preview.h"
#include "scene/gr_scene.h"

enum { GR_PICTURES_MAX = 48 };                              /* sources captured at once: each is a thread and a texture */
enum { GR_VIEW_COMPOSER, GR_VIEW_PREVIEW, GR_VIEW_PROCESSORS, GR_VIEWERS };

void     gr_pictures_start(void);
void     gr_pictures_stop(void);
uint32_t gr_pictures_topic(void);                           /* an event: some source has a new picture */
void     gr_pictures_tick(GrProduction* P);                 /* a few times a second */
void     gr_pictures_lost(void);                            /* the drawing device is gone */

void     gr_pictures_begin(int viewer);
void     gr_pictures_use(GrProduction* P, GrObjId source);
void     gr_pictures_skip(void);                            /* this drawing doesn't reach the scene: what was shown stays shown */
void     gr_pictures_end(void);
void     gr_pictures_hide(int viewer);                      /* it can't be seen any more */

/* Its picture now, graded (NULL: none yet, or it has none). scale: screen pixels per picture pixel where it
   shows; opaque: its alpha is not to be read. Premultiplied. */
ID3D11ShaderResourceView* gr_pictures_get(GrProduction* P, GrObjId source, GrDevice* d, float scale, int* w, int* h, bool* opaque);
/* The same before its grade, as it comes, for who edits the grade: what it is, and which picture */
typedef struct GrRawPicture { GrPreviewSource as; uint64_t frame; bool hdr; float peak; int w, h; } GrRawPicture;
ID3D11ShaderResourceView* gr_pictures_raw(GrProduction* P, GrObjId source, GrDevice* d, GrRawPicture* out);
/* Why it has none, or NULL */
const wchar_t* gr_pictures_why(GrProduction* P, GrObjId source, wchar_t* out, int cap);

/* What a source is to the capture (false: it has no picture of its own) */
bool     gr_pictures_source(const GrSource* s, GrPreviewSource* out);

#endif
