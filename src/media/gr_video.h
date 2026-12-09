#ifndef GR_VIDEO_H
#define GR_VIDEO_H

/* Video read with Media Foundation, from one thread: a camera (its largest mode, the fastest of those) or
   a file (its picture only, played again from the start when it ends). Given a device, decoding and
   colour conversion happen on the card and frames stay there; otherwise they arrive in memory. */

#include "base/gr_base.h"
#include <d3d11.h>

typedef struct GrVideo GrVideo;

typedef struct GrVideoFrame {
    ID3D11Texture2D* tex;          /* on the card: BGRA, this subresource; or NULL... */
    UINT             sub;
    const uint8_t*   pixels;       /* ...in memory: BGRX rows, this far apart (may be negative) */
    LONG             pitch;
    int              w, h;
    int64_t          time;         /* when it is shown, in 100 ns units from the start (files) */
    bool             restart;      /* the first of a run: times start again */
} GrVideoFrame;

/* dev may be NULL (frames in memory). Returns NULL with a reason. */
GrVideo* gr_video_open(ID3D11Device* dev, const wchar_t* link, const wchar_t** why);
GrVideo* gr_video_open_file(ID3D11Device* dev, const wchar_t* path, const wchar_t** why);
/* The next frame: a camera's when it comes (a frame's time at most), a file's as soon as it is decoded.
   false: none this time; *gone: it stopped (unplugged, a damaged file). */
bool      gr_video_read(GrVideo* c, GrVideoFrame* out, bool* gone);
void      gr_video_done(GrVideo* c);         /* lets go of the frame read */
void      gr_video_close(GrVideo* c);
const wchar_t* gr_video_mode(const GrVideo* c);
/* A file's length (100 ns units, 0 if unknown) and frames a second (0 if unknown) */
int64_t   gr_video_duration(const GrVideo* c);
double    gr_video_fps(const GrVideo* c);
/* A file read from the key frame at or before t next; the frames up to t are the caller's to drop */
bool      gr_video_seek(GrVideo* c, int64_t t);   /* "1920 x 1080 · MJPG": what is read, for the stats */

#endif
