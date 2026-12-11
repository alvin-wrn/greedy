#include "media/gr_preview.h"
#include "media/gr_feed.h"
#include "base/gr_log.h"
#include "base/gr_events.h"
#include <string.h>

/* What the Preview shows comes from a feed: its own (files, sound), or the one shared with the scenes for what
   can only be captured once well (screens, windows, cameras) */
static GrFeed*  s_own, *s_feed;             /* s_feed: the one showing (s_own, or a shared one) */
static uint32_t s_topic;
static GrPreviewSource s_src;
static int      s_watching;

void gr_preview_start(void) {
    s_topic = gr_event_topic("preview");
    s_own = s_feed = gr_feed_create(s_topic);
}

static void watch_on(GrFeed* f, int n) {
    for (; f && n > 0; --n) gr_feed_watch(f, true);
    for (; f && n < 0; ++n) gr_feed_watch(f, false);
}

static void let_go(void) {
    watch_on(s_feed, -s_watching);
    if (s_feed != s_own) gr_feed_unshare(s_feed, s_topic);
    s_feed = NULL;
}

void gr_preview_stop(void) {
    let_go();
    gr_feed_free(s_own);
    s_own = NULL;
    if (!gr_feed_wait_all(2000)) gr_log("Preview  a capture is still closing");
}

uint32_t gr_preview_topic(void) { return s_topic; }

void gr_preview_show(const GrPreviewSource* s) {
    if (!s_own) return;
    let_go();
    s_src = *s;
    const bool once = s->kind == GR_PREVIEW_SCREEN || s->kind == GR_PREVIEW_WINDOW || s->kind == GR_PREVIEW_CAMERA;
    if (once) s_feed = gr_feed_share(s, s_topic);
    if (s_feed) {
        const GrPreviewSource none = { 0 };
        gr_feed_show(s_own, &none);                       /* stops what it was doing, and tells the views */
    } else {
        s_feed = s_own;
        gr_feed_show(s_own, s);
    }
    watch_on(s_feed, s_watching);
}

void gr_preview_get(GrPreviewSource* out) { *out = s_src; }

void gr_preview_watch(bool on) {
    s_watching += on ? 1 : -1;
    if (s_feed) gr_feed_watch(s_feed, on);
}
ID3D11ShaderResourceView* gr_preview_picture(GrDevice* d, int* w, int* h) { return s_feed ? gr_feed_picture(s_feed, d, w, h) : NULL; }
void gr_preview_use_device(GrDevice* d) { if (s_own) gr_feed_use_device(s_own, d); if (s_feed && s_feed != s_own) gr_feed_use_device(s_feed, d); }
void gr_preview_device_lost(void) { if (s_own) gr_feed_device_lost(s_own); if (s_feed && s_feed != s_own) gr_feed_device_lost(s_feed); }
void gr_preview_stats(GrPreviewStats* out) { if (s_feed) gr_feed_stats(s_feed, out); }
void gr_preview_stats_locked(GrPreviewStats* out) { if (s_feed) gr_feed_stats_locked(s_feed, out); }
void gr_preview_heard(void) { if (s_feed) gr_feed_heard(s_feed); }
const GrScope* gr_preview_scope_lock(void) { return s_feed ? gr_feed_scope_lock(s_feed) : NULL; }
void gr_preview_transport(GrPreviewTransport* out) { if (s_feed) gr_feed_transport(s_feed, out); }
void gr_preview_play(bool on) { if (s_feed) gr_feed_play(s_feed, on); }
void gr_preview_seek(int64_t t) { if (s_feed) gr_feed_seek(s_feed, t); }
void gr_preview_step(int frames) { if (s_feed) gr_feed_step(s_feed, frames); }
bool gr_preview_pixel(GrDevice* d, int x, int y, uint32_t* bgra) { return s_feed && gr_feed_pixel(s_feed, d, x, y, bgra); }
bool gr_preview_hdr(float* peak_nits) { return s_feed && gr_feed_hdr(s_feed, peak_nits); }
bool gr_preview_pixel_nits(float nits[3]) { return s_feed && gr_feed_pixel_nits(s_feed, nits); }
void gr_preview_scope_unlock(void) { if (s_feed) gr_feed_scope_unlock(s_feed); }
