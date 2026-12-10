#ifndef GR_PREVIEW_H
#define GR_PREVIEW_H

/* What the preview shows, apart from how it is shown: a source (a screen, a window, a camera, an image
   file, a bus...) and,
   for those that have one, its picture, kept current.

   - Screens are captured on a thread of their own with the system's desktop duplication, on a device of
     their own on the card that drives that screen. New pictures arrive only when the screen changes.
     When that card is also the one that draws Greedy, the picture goes from capture to view on the card
     (a shared texture, handed over with a keyed mutex): nothing crosses through memory. Otherwise it is
     read back once and uploaded (and the stats say so).
   - Windows are captured with Windows.Graphics.Capture (covered or partly off screen too), on the card
     that draws Greedy, handed over the same way.
   - Cameras are read with Media Foundation, decoded and converted on that card when it can; otherwise in
     memory, then uploaded by the capture thread (never by the view).
   - Image files are decoded on a worker (any format Windows reads), at most 8192 pixels a side.
   - Audio files are decoded on a worker into a waveform history sized for the whole file.
   - Everything is made only while a view watches; a source that is replaced stops at once.
   The view gets the latest picture on its own device, with mip levels, ready to be shrunk smoothly. */

#include "base/gr_res.h"
#include "gfx/gr_device.h"
#include "media/gr_scope.h"

typedef enum GrPreviewKind {
    GR_PREVIEW_NONE,
    GR_PREVIEW_SCREEN,          /* ext: its HMONITOR */
    GR_PREVIEW_IMAGE,           /* path */
    GR_PREVIEW_BUS,             /* ext: the bus number */
    GR_PREVIEW_WINDOW,          /* ext: its HWND */
    GR_PREVIEW_CAMERA,          /* path: its symbolic link */
    GR_PREVIEW_VIDEO,           /* path: a video file (picture only, looped) */
    GR_PREVIEW_AUDIO,           /* ext: its GrResKind | a program's pid << 32, path: its resource key */
    GR_PREVIEW_SOUND,           /* path: an audio file (its waveform, all of it) */
    GR_PREVIEW_OTHER,           /* known, not shown (ASIO drivers) */
    GR_PREVIEW_SCENE,           /* ext: a scene of the production (scene/gr_studio), or 0: the program bank as on air */
} GrPreviewKind;

typedef struct GrPreviewSource {
    GrPreviewKind kind;
    GrResId       res;          /* a resource, or 0 for a file */
    uint64_t      ext;
    wchar_t       name[128];
    wchar_t       detail[128];
    wchar_t       path[MAX_PATH];
} GrPreviewSource;

typedef struct GrPreviewStats {
    int      w, h;              /* the picture */
    double   fps;               /* new pictures a second, over the last second */
    uint64_t frames, skipped;   /* skipped: the view had not taken the last one yet */
    bool     on_card;           /* from capture to view without going through memory */
    wchar_t  status[96];        /* what went wrong, if anything */
    wchar_t  info[96];          /* how the source delivers: a camera's mode */
    int64_t  length;            /* an audio file: its frames (as the file says while decoding, then exact) */
    bool     loading;           /* an audio file still being decoded */
} GrPreviewStats;

enum { GR_PREVIEW_SOURCE = 1, GR_PREVIEW_PICTURE = 2 };   /* the topic's a: the source changed, a new picture */

void     gr_preview_start(void);
void     gr_preview_stop(void);
uint32_t gr_preview_topic(void);
void     gr_preview_show(const GrPreviewSource* s);
void     gr_preview_get(GrPreviewSource* out);
void     gr_preview_watch(bool on);                       /* a view shows it: pictures are made only then */
/* On the drawing thread: the latest picture on this device, or NULL */
ID3D11ShaderResourceView* gr_preview_picture(GrDevice* d, int* w, int* h);
void     gr_preview_use_device(GrDevice* d);             /* the drawing device: image files become textures on it as they load */
void     gr_preview_device_lost(void);                    /* lets go of everything on the drawing device */
void     gr_preview_stats(GrPreviewStats* out);
/* The same, only while holding gr_preview_scope_lock (never call gr_preview_stats there: it locks again) */
void     gr_preview_stats_locked(GrPreviewStats* out);
/* An audio source's history (NULL if none): valid until the unlock, which must come soon (one frame) */
/* The view got a picture event: the next one may come (call it on receipt, drawn or not, so a hidden or
   covered window doesn't stop the events for good) */
void     gr_preview_heard(void);
const GrScope* gr_preview_scope_lock(void);
/* A video file's transport. Seeks are exact (to the frame that covers the time) and the latest wins */
typedef struct GrPreviewTransport {
    bool    has;                /* a video file with a known rate */
    bool    paused;
    int64_t pos, dur;           /* 100 ns units */
    double  fps;
} GrPreviewTransport;
void     gr_preview_transport(GrPreviewTransport* out);
void     gr_preview_play(bool on);
void     gr_preview_seek(int64_t t);
void     gr_preview_step(int frames);
/* On the drawing thread: the colour (BGRA as stored, 8 bits each) of a pixel of the picture shown. Read back
   without waiting: false until it arrives, a frame or so later (an event then redraws the view) */
bool     gr_preview_pixel(GrDevice* d, int x, int y, uint32_t* bgra);
/* The picture shown is HDR (half floats, linear scRGB: 1.0 = 80 nits), mastered up to *peak_nits; and the
   last pixel read, as light (gr_preview_pixel gives its colour as an SDR screen shows it) */
bool     gr_preview_hdr(float* peak_nits);
bool     gr_preview_pixel_nits(float nits[3]);                     /* +1 / -1: a frame on or back, paused */
void     gr_preview_scope_unlock(void);

#endif
