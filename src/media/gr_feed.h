#ifndef GR_FEED_H
#define GR_FEED_H

/* One live picture (or sound history) of one source, on its own: a capture thread, the hand-over to the
   drawing device and the statistics. The Preview shows one (media/gr_preview); the scenes as many as they
   show (media/gr_feeds). What each kind of source does is described in gr_preview.h.
   A feed is made, shown and freed by the interface thread; freeing never waits (its thread ends by itself). */

#include "media/gr_preview.h"

typedef struct GrFeed GrFeed;

GrFeed* gr_feed_create(uint32_t topic);                   /* its events go to this topic, as the Preview's do */
void    gr_feed_free(GrFeed* f);
/* The one feed of a screen, a window or a camera, whoever shows it (a camera opens once): made the first time,
   its events sent to each topic using it (two at most). Interface thread. NULL: no room */
GrFeed* gr_feed_share(const GrPreviewSource* s, uint32_t topic);
void    gr_feed_unshare(GrFeed* f, uint32_t topic);        /* freed with its last use */
bool    gr_feed_wait_all(int ms);                         /* at the end: until every capture thread is gone */
void gr_feed_show(GrFeed* f, const GrPreviewSource* s);
void gr_feed_get(GrFeed* f, GrPreviewSource* out);
void gr_feed_watch(GrFeed* f, bool on);
ID3D11ShaderResourceView* gr_feed_picture(GrFeed* f, GrDevice* d, int* w, int* h);
void gr_feed_use_device(GrFeed* f, GrDevice* d);
void gr_feed_device_lost(GrFeed* f);
void gr_feed_stats(GrFeed* f, GrPreviewStats* out);
void gr_feed_stats_locked(GrFeed* f, GrPreviewStats* out);
void gr_feed_heard(GrFeed* f);
const GrScope* gr_feed_scope_lock(GrFeed* f);
void gr_feed_transport(GrFeed* f, GrPreviewTransport* out);
void gr_feed_play(GrFeed* f, bool on);
void gr_feed_seek(GrFeed* f, int64_t t);
/* A video file's sound plays in the mixer and is there now (told again every quarter of a second): the picture keeps to it */
void gr_feed_follow(GrFeed* f, bool on, double seconds);
void gr_feed_step(GrFeed* f, int frames);
bool gr_feed_pixel(GrFeed* f, GrDevice* d, int x, int y, uint32_t* bgra);
bool gr_feed_hdr(GrFeed* f, float* peak_nits);
bool gr_feed_pixel_nits(GrFeed* f, float nits[3]);
void gr_feed_scope_unlock(GrFeed* f);

#endif
