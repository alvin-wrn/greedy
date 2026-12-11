#include "scene/gr_pictures.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "base/gr_log.h"
#include "app/gr_framestat.h"
#include "gfx/gr_gradepass.h"
#include "media/gr_feed.h"
#include "scene/gr_sound.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define WARM     (1u << 31)         /* on air, or next */
#define LET_GO_MS 15000.0           /* shown nowhere for this long: let go of */

typedef struct Pic {
    GrObjId         src;
    GrPreviewSource as;
    GrFeed*         feed;
    uint32_t        viewers, touched;
    bool            watched, following;
    double          idle;           /* since when nothing shows it */
    /* Its grade on the card */
    GrGradePass*    pass;
    float*          luts;
    GrGrade         grade;
    uint32_t        ver;
    bool            have, active, hue, hdr;
    float           peak;
    int             level, next_level;
} Pic;

static Pic      s_pic[GR_PICTURES_MAX];
static uint32_t s_topic, s_active;
static int      s_sub, s_viewer = -1;
static bool     s_skip;

/* ---- What a source is ---- */

static bool ext_in(const wchar_t* path, const wchar_t* const* list, size_t n) {
    const wchar_t* e = wcsrchr(path, L'.');
    for (size_t i = 0; e && i < n; ++i) if (!_wcsicmp(e + 1, list[i])) return true;
    return false;
}

bool gr_pictures_source(const GrSource* s, GrPreviewSource* out) {
    static const wchar_t* const kVideo[] = { L"mp4", L"mov", L"mkv", L"avi", L"mxf", L"m4v", L"wmv", L"webm", L"mpg", L"mpeg", L"m2ts", L"mts", L"ts", L"flv", L"3gp", L"vob", L"ogv", L"dv", L"f4v" };
    static const wchar_t* const kImage[] = { L"png", L"jpg", L"jpeg", L"bmp", L"gif", L"tif", L"tiff", L"webp", L"heic", L"heif", L"avif", L"jxr", L"wdp", L"hdp", L"ico", L"dds", L"jfif" };
    memset(out, 0, sizeof *out);
    wcsncpy(out->name, s->name, 63);
    if (s->kind == GR_SRC_FILE) {
        if (ext_in(s->path, kVideo, GR_COUNT(kVideo))) out->kind = GR_PREVIEW_VIDEO;
        else if (ext_in(s->path, kImage, GR_COUNT(kImage))) out->kind = GR_PREVIEW_IMAGE;
        else return false;
        wcsncpy(out->path, s->path, MAX_PATH - 1);
        return true;
    }
    GrResInfo r;
    if (s->kind != GR_SRC_DEVICE || !s->res || !gr_res_get(s->res, &r) || !r.present) return false;
    out->res = r.id;
    switch (r.kind) {
        case GR_RES_DISPLAY: out->kind = GR_PREVIEW_SCREEN; out->ext = r.ext; return true;
        case GR_RES_WINDOW:  out->kind = GR_PREVIEW_WINDOW; out->ext = r.ext; return true;
        case GR_RES_CAMERA:  out->kind = GR_PREVIEW_CAMERA; out->ext = r.ext; wcsncpy(out->path, r.key, MAX_PATH - 1); return true;
        default: return false;
    }
}

/* The source whose picture is shown: a spare standing in, what a replay plays */
static const GrSource* shown(GrProduction* P, GrObjId id) {
    const GrSource* s = gr_src_live(P, id);
    if (s && s->kind == GR_SRC_REPLAY) s = gr_src_live(P, s->replay_of);
    return s;
}

static Pic* find(GrObjId id) {
    for (int i = 0; id && i < GR_PICTURES_MAX; ++i) if (s_pic[i].src == id) return &s_pic[i];
    return NULL;
}

/* ---- Capturing ---- */

static void pic_close(Pic* x) {
    if (x->watched) gr_feed_watch(x->feed, false);
    gr_feed_unshare(x->feed, s_topic);
    gr_gradepass_destroy(x->pass);
    free(x->luts);
    memset(x, 0, sizeof *x);
}

static void pic_watch(Pic* x) {
    const bool on = x->viewers != 0;
    if (on == x->watched) return;
    x->watched = on;
    if (!on) x->idle = gr_clock_ms();
    gr_feed_watch(x->feed, on);
}

static Pic* pic_open(const GrSource* s) {
    GrPreviewSource as;
    Pic* x = find(s->id);
    if (!gr_pictures_source(s, &as)) return x;
    if (x && x->as.kind == as.kind && x->as.ext == as.ext && !wcscmp(x->as.path, as.path)) return x;
    uint32_t viewers = 0;
    if (x) { viewers = x->viewers; pic_close(x); }        /* the same source, found somewhere else now */
    else
        for (int pass = 0; pass < 2 && !x; ++pass)
            for (int i = 0; i < GR_PICTURES_MAX && !x; ++i) {
                if (pass && s_pic[i].src && !s_pic[i].viewers) pic_close(&s_pic[i]);
                if (!s_pic[i].src) x = &s_pic[i];
            }
    if (!x) return NULL;
    GrFeed* f = gr_feed_share(&as, s_topic);
    if (!f) return NULL;
    x->src = s->id;
    x->as = as;
    x->feed = f;
    x->viewers = viewers;
    x->idle = gr_clock_ms();
    pic_watch(x);
    return x;
}

static void on_picture(void* ctx, const GrEvent* e) {
    (void)ctx; (void)e;
    for (int i = 0; i < GR_PICTURES_MAX; ++i) if (s_pic[i].src) gr_feed_heard(s_pic[i].feed);
}

void gr_pictures_start(void) {
    s_topic = gr_event_topic("pictures");
    s_sub = gr_event_subscribe(s_topic, on_picture, NULL);
}

void gr_pictures_stop(void) {
    gr_event_unsubscribe(s_sub);
    for (int i = 0; i < GR_PICTURES_MAX; ++i) if (s_pic[i].src) pic_close(&s_pic[i]);
}

uint32_t gr_pictures_topic(void) { return s_topic; }

void gr_pictures_lost(void) {
    for (int i = 0; i < GR_PICTURES_MAX; ++i) {
        Pic* x = &s_pic[i];
        if (!x->src) continue;
        gr_gradepass_lost(x->pass);
        gr_feed_device_lost(x->feed);
        if (x->as.kind == GR_PREVIEW_IMAGE) gr_feed_show(x->feed, &x->as);      /* read again, onto the new device */
    }
}

/* ---- Who shows what ---- */

static void mark(GrProduction* P, GrObjId id, uint32_t bit) {
    const GrSource* s = shown(P, id);
    Pic* x = s ? pic_open(s) : NULL;
    if (!x) return;
    x->viewers |= bit;
    x->touched |= bit;
    pic_watch(x);
}

void gr_pictures_begin(int viewer) {
    s_viewer = viewer;
    s_skip = false;
    s_active |= 1u << viewer;
    for (int i = 0; i < GR_PICTURES_MAX; ++i) s_pic[i].touched &= ~(1u << viewer);
}

void gr_pictures_use(GrProduction* P, GrObjId source) { if (s_viewer >= 0) mark(P, source, 1u << s_viewer); }
void gr_pictures_skip(void) { s_skip = true; }

static void drop_untouched(uint32_t bit) {
    for (int i = 0; i < GR_PICTURES_MAX; ++i) {
        Pic* x = &s_pic[i];
        if (x->src && (x->viewers & bit) && !(x->touched & bit)) { x->viewers &= ~bit; pic_watch(x); }
    }
}

void gr_pictures_end(void) {
    if (s_viewer >= 0 && !s_skip) drop_untouched(1u << s_viewer);
    s_viewer = -1;
}

void gr_pictures_hide(int viewer) {
    s_active &= ~(1u << viewer);
    for (int i = 0; i < GR_PICTURES_MAX; ++i) s_pic[i].touched &= ~(1u << viewer);
    drop_untouched(1u << viewer);
}

static void warm(GrProduction* P, GrObjId scene, int depth) {
    const GrScene* sc = gr_scene_get(P, scene);
    for (size_t i = 0; sc && depth < 16 && i < sc->layers.count; ++i) {
        const GrLayer* l = &sc->layers.items[i];
        if (l->kind != GR_LK_SOURCE || !l->visible) continue;
        const GrSource* s = gr_src_get(P, l->source);
        if (!s) continue;
        if (s->kind == GR_SRC_SCENE) { warm(P, s->scene, depth + 1); sc = gr_scene_get(P, scene); }
        else mark(P, s->id, WARM);
    }
}

/* A video whose sound plays in the mixer keeps to it */
static void follow(void) {
    for (int i = 0; i < GR_PICTURES_MAX; ++i) {
        Pic* x = &s_pic[i];
        if (!x->src || x->as.kind != GR_PREVIEW_VIDEO) continue;
        double at = 0.0;
        const bool on = gr_sound_playing(x->src, &at);
        if (on || x->following) gr_feed_follow(x->feed, on, at);
        x->following = on;
        if (on && g_framestat_on) {
            static double told;
            GrPreviewTransport tr;
            gr_feed_transport(x->feed, &tr);
            if (gr_clock_ms() - told > 1000.0) { told = gr_clock_ms(); gr_log("Stats    video: picture %.3f s, sound %.3f s", (double)tr.pos / 1e7, at); }
        }    }
}

void gr_pictures_tick(GrProduction* P) {
    follow();    static double last;
    if (gr_clock_ms() - last < 200.0) return;
    last = gr_clock_ms();
    for (int i = 0; i < GR_PICTURES_MAX; ++i) { s_pic[i].touched &= ~WARM; s_pic[i].level = s_pic[i].next_level; s_pic[i].next_level = 16; }
    if (s_active && P->banks.count) {
        const GrBank b = P->banks.items[0];
        const GrObjId sc[4] = { b.program, b.preview, b.running ? b.from : 0, b.running ? b.to : 0 };
        for (int i = 0; i < 4; ++i) if (sc[i]) warm(P, sc[i], 0);
    }
    drop_untouched(WARM);
    const double now = gr_clock_ms();
    for (int i = 0; i < GR_PICTURES_MAX; ++i)
        if (s_pic[i].src && !s_pic[i].viewers && now - s_pic[i].idle > LET_GO_MS) pic_close(&s_pic[i]);
}

/* ---- The picture ---- */

ID3D11ShaderResourceView* gr_pictures_get(GrProduction* P, GrObjId source, GrDevice* d, float scale, int* w, int* h, bool* opaque) {
    const GrSource* s = shown(P, source);
    Pic* x = s ? find(s->id) : NULL;
    if (!x) return NULL;
    ID3D11ShaderResourceView* in = gr_feed_picture(x->feed, d, w, h);
    if (!in) return NULL;
    *opaque = x->as.kind != GR_PREVIEW_IMAGE && x->as.kind != GR_PREVIEW_WINDOW;
    float peak = 0.0f;
    const bool hdr = gr_feed_hdr(x->feed, &peak);
    GrGrade g;
    memset(&g, 0, sizeof g);
    gr_src_grade(s, &g);
    if (!x->have || hdr != x->hdr || peak != x->peak || memcmp(&g, &x->grade, sizeof g)) {
        x->grade = g;
        x->have = true;
        x->hdr = hdr;
        x->peak = peak;
        x->active = !gr_grade_neutral(&g);
        x->hue = gr_grade_hue_active(&g);
        if (x->active && (x->luts || (x->luts = (float*)malloc(sizeof(float) * GR_LUT_ROWS * GR_LUT_N)))) {
            if (hdr) gr_grade_luts_pq(&g, x->luts); else gr_grade_luts(&g, x->luts);
            x->ver++;
        }
    }
    if (!hdr && (!x->active || !x->luts)) return in;
    if (!x->pass) x->pass = gr_gradepass_create();
    if (!x->pass) return hdr ? NULL : in;
    /* Graded at the finest size any view asked for in the last moments */
    int level = scale > 0.0f && scale < 1.0f ? (int)floorf(log2f(1.0f / scale) + 1e-4f) : 0;
    level = GR_MIN(level, GR_MIN(x->level, x->next_level));
    x->next_level = GR_MIN(x->next_level, level);
    GrPreviewStats st;
    gr_feed_stats(x->feed, &st);
    gr_gradepass_signal(x->pass, hdr, peak);
    ID3D11ShaderResourceView* out = x->active ? gr_gradepass_run(x->pass, d, in, *w, *h, level, st.frames, x->luts, x->ver, x->hue, g.lv.saturation)
                                              : gr_gradepass_plain(x->pass, d, in, *w, *h, level, st.frames);
    return out ? out : hdr ? NULL : in;
}

ID3D11ShaderResourceView* gr_pictures_raw(GrProduction* P, GrObjId source, GrDevice* d, GrRawPicture* out) {
    memset(out, 0, sizeof *out);
    const GrSource* s = shown(P, source);
    Pic* x = s ? find(s->id) : NULL;
    if (!x) return NULL;
    out->as = x->as;
    ID3D11ShaderResourceView* in = gr_feed_picture(x->feed, d, &out->w, &out->h);
    GrPreviewStats st;
    gr_feed_stats(x->feed, &st);
    out->frame = st.frames;
    out->hdr = gr_feed_hdr(x->feed, &out->peak);
    return in;
}

const wchar_t* gr_pictures_why(GrProduction* P, GrObjId source, wchar_t* out, int cap) {
    const GrSource* s = shown(P, source);
    Pic* x = s ? find(s->id) : NULL;
    if (!x) return NULL;
    GrPreviewStats st;
    gr_feed_stats(x->feed, &st);
    if (!st.status[0]) return NULL;
    wcsncpy(out, st.status, (size_t)cap - 1);
    out[cap - 1] = 0;
    return out;
}
