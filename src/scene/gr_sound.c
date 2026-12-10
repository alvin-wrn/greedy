#include "scene/gr_sound.h"
#include "scene/gr_studio.h"
#include "base/gr_events.h"
#include "base/gr_settings.h"
#include "dsp/gr_dsp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAXCH GR_MIX_MAX

typedef struct Ch {
    GrObjId       source;
    int           in;                       /* the device engine's input */
    int           kind;                     /* what it was opened as (a change reopens it) */
    wchar_t       key[MAX_PATH];
    uint32_t      pid;
    bool          file;
    bool          solo;
    float         air;
    int           off_ticks;                /* a file following video: ticks it has been off air */
    bool          playing;
    GrStripParams fx;                       /* as last given to the mixer */
    GrMixChParams p;
    int           slot;                     /* the slot those were given to */
    bool          seen;
} Ch;

static struct {
    bool       on;
    GrMixer*   mix;
    GrMixIo*   io;
    Ch         ch[MAXCH];
    int        n;
    uint32_t   topic;
    int        sub;
    uint32_t   later_topic;                 /* "tick once the events queued now are through" */
    int        later_sub;
    bool       later;                       /* such a tick is on its way */
    GrDrawList items;
    GrMixMaster master;
    bool       busy;                        /* in a tick: changes it makes don't call it again */
    uint64_t   sig;                         /* the channels' states, to tell the views when one changes */
} S;

/* ---- Which sources, and as what ------------------------------------------------------------------ */

static bool sound_file(const wchar_t* path) {
    const wchar_t* ext = wcsrchr(path, L'.');
    static const wchar_t* const k[] = { L".wav", L".mp3", L".flac", L".aac", L".m4a", L".wma", L".ogg", L".aiff", L".aif" };
    for (size_t i = 0; ext && i < GR_COUNT(k); ++i) if (!_wcsicmp(ext, k[i])) return true;
    return false;
}

bool gr_sound_has(const GrSource* s) {
    if (s->kind == GR_SRC_FILE) return sound_file(s->path);
    if (s->kind != GR_SRC_DEVICE) return false;
    return s->res_kind == GR_RES_AUDIO_IN || s->res_kind == GR_RES_AUDIO_OUT || s->res_kind == GR_RES_AUDIO_LOOPBACK || s->res_kind == GR_RES_APP_LOOPBACK;
}

static Ch* find(GrObjId id) {
    for (int i = 0; i < S.n; ++i) if (S.ch[i].source == id) return &S.ch[i];
    return NULL;
}

static void drop(int i) {
    gr_mixio_close_input(S.io, S.ch[i].in);
    S.ch[i] = S.ch[--S.n];
    gr_event_post(S.topic, 0, 0, NULL);
}

/* What a source opens as now: false if it can't be opened (its device isn't there) */
static bool target(const GrSource* s, int* kind, wchar_t* key, uint32_t* pid, bool* file) {
    *pid = 0;
    if (s->kind == GR_SRC_FILE) {
        if (!s->res) return false;
        *kind = -1;
        *file = true;
        wcsncpy(key, s->path, MAX_PATH - 1);
        key[MAX_PATH - 1] = 0;
        return true;
    }
    GrResInfo r;
    if (!s->res || !gr_res_get(s->res, &r) || !r.present) return false;
    *kind = (int)r.kind;
    *file = false;
    wcsncpy(key, r.key, MAX_PATH - 1);
    key[MAX_PATH - 1] = 0;
    if (r.kind == GR_RES_APP_LOOPBACK) *pid = (uint32_t)r.ext;
    return true;
}

/* ---- On air ---------------------------------------------------------------------------------------- */

/* Every layer of a scene that shows a source adds to how much of it is heard: the loudest one counts */
static void scene_air(GrProduction* P, GrObjId scene, float weight) {
    if (!scene || weight <= 0.0f) return;
    const size_t n = gr_scene_flatten(P, scene, &S.items);
    for (size_t i = 0; i < n; ++i) {
        const GrDrawItem* it = &S.items.items[i];
        Ch* c = find(it->source);
        if (!c) continue;
        GrScene* sc = gr_scene_get(P, it->scene);
        GrLayer* l = sc ? gr_layer_get(sc, it->layer, NULL) : NULL;
        if (!l || l->mute) continue;
        const float a = weight * gr_db_to_gain(GR_CLAMP(l->gain_db, -90.0f, 12.0f)) * GR_CLAMP(it->opacity, 0.0f, 1.0f);
        if (a > c->air) c->air = a;
    }
}

static void compute_air(GrProduction* P) {
    /* Flattening a large production is not free: done again only when it changed, a transition runs,
       or the channels did (cached per channel by source) */
    static uint32_t s_version;
    static uint64_t s_chans;
    uint64_t chans = (uint64_t)S.n;
    for (int i = 0; i < S.n; ++i) chans = chans * 1000003u + S.ch[i].source;
    const GrBank* b0 = P->banks.count ? &P->banks.items[0] : NULL;
    const bool moving = b0 && b0->running;
    static bool s_moved = true;                       /* the last one was during a transition (or there was none yet) */
    if (!moving && !s_moved && s_version == P->version && s_chans == chans) return;
    s_version = P->version;
    s_chans = chans;
    s_moved = moving;
    for (int i = 0; i < S.n; ++i) S.ch[i].air = 0.0f;
    if (!P->banks.count) return;
    const GrBank* b = &P->banks.items[0];
    if (b->running && b->from && b->to) {
        /* Equal power across a transition: the sum doesn't dip in the middle */
        const float x = GR_CLAMP(b->pos, 0.0f, 1.0f);
        scene_air(P, b->from, cosf(x * 1.5707963f));
        scene_air(P, b->to, sinf(x * 1.5707963f));
    } else scene_air(P, b->program, 1.0f);
}

/* ---- Keeping in step ------------------------------------------------------------------------------- */

void gr_sound_tick(void) {
    if (!S.on || S.busy) return;
    S.busy = true;
    GrProduction* P = gr_studio();
    for (int i = 0; i < S.n; ++i) S.ch[i].seen = false;
    /* Channels for the sources there are, as what they are now */
    for (size_t k = 0; k < P->sources.count; ++k) {
        const GrSource* s = &P->sources.items[k];
        if (!gr_sound_has(s)) continue;
        int kind;
        wchar_t key[MAX_PATH];
        uint32_t pid;
        bool file;
        const bool can = target(s, &kind, key, &pid, &file);
        Ch* c = find(s->id);
        if (c && (!can || c->kind != kind || wcscmp(c->key, key) || c->pid != pid)) { drop((int)(c - S.ch)); c = NULL; }
        if (!can) continue;
        if (!c && S.n < MAXCH) {
            const int in = file ? gr_mixio_open_file(S.io, key, false) : gr_mixio_open_input(S.io, (GrResKind)kind, key, pid);
            if (in < 0) continue;
            c = &S.ch[S.n++];
            memset(c, 0, sizeof *c);
            c->source = s->id;
            c->in = in;
            c->kind = kind;
            wcscpy(c->key, key);
            c->pid = pid;
            c->file = file;
            c->slot = -1;
            gr_event_post(S.topic, 0, 0, NULL);
        }
        if (c) c->seen = true;
    }
    for (int i = S.n - 1; i >= 0; --i) if (!S.ch[i].seen) drop(i);
    /* How much of each is on air, and what the mixer is told */
    compute_air(P);
    uint64_t sig = (uint64_t)S.n;
    for (int i = 0; i < S.n; ++i) {
        Ch* c = &S.ch[i];
        const GrSource* s = gr_src_get(P, c->source);
        GrMixInInfo in;
        if (!s || !gr_mixio_input(S.io, c->in, &in)) continue;
        sig = sig * 1000003u + (uint64_t)(in.state + 1) * 31u + (uint64_t)(in.slot + 1) * 7u + (c->playing ? 1u : 0u) + (c->air > 0.0f ? 2u : 0u);
        if (in.slot < 0) continue;
        if (!s->mix_afv) c->air = 1.0f;
        const bool fresh = in.slot != c->slot;
        if (fresh) { c->slot = in.slot; c->playing = false; gr_event_post(S.topic, 0, 0, NULL); }
        GrMixChParams p = { s->mix_fader, s->mix_pan, s->mix_mute, c->solo, c->air };
        if (fresh || memcmp(&p, &c->p, sizeof p)) { gr_mix_set(S.mix, in.slot, &p); c->p = p; }
        if (fresh || memcmp(&s->fx, &c->fx, sizeof s->fx)) { gr_mix_set_fx(S.mix, in.slot, &s->fx); c->fx = s->fx; }
        /* A sound file that follows video plays from the top when it comes on air, and stops once its fade is done */
        if (c->file && s->mix_afv) {
            if (c->air > 0.0f) {
                c->off_ticks = 0;
                if (!c->playing) { gr_mix_clip_play(S.mix, in.slot, true, true); c->playing = true; }
            } else if (c->playing && ++c->off_ticks >= 2) { gr_mix_clip_play(S.mix, in.slot, false, false); c->playing = false; }
        }
    }
    if (sig != S.sig) { S.sig = sig; gr_event_post(S.topic, 0, 0, NULL); }
    S.busy = false;
}

/* The production changes in bursts (a drag of a fader, a pasted scene, a script): one tick after the
   burst instead of one per change. The event comes after everything queued now. */
static void on_studio(void* ctx, const GrEvent* e) {
    (void)ctx; (void)e;
    if (!S.later) S.later = gr_event_post(S.later_topic, 0, 0, NULL);
    if (!S.later) gr_sound_tick();                    /* the queue is full: now, then */
}
static void on_later(void* ctx, const GrEvent* e) { (void)ctx; (void)e; S.later = false; gr_sound_tick(); }

/* ---- Service ---------------------------------------------------------------------------------------- */

static void load_master(void) {
    S.master.gain_db = (float)gr_set_num("mixer.gain", 0.0);
    S.master.ceiling_dbtp = (float)gr_set_num("mixer.ceiling", -1.0);
    S.master.mon_db = (float)gr_set_num("mixer.monitor_level", 0.0);
    S.master.mon_dim = false;
}

void gr_sound_start(void) {
    if (S.on) return;
    S.mix = gr_mix_create(48000);
    S.io = S.mix ? gr_mixio_create(S.mix) : NULL;
    if (!S.io) { gr_mix_free(S.mix); S.mix = NULL; return; }
    S.on = true;
    S.topic = gr_event_topic("sound");
    load_master();
    gr_mix_set_master(S.mix, &S.master);
    gr_mixio_set_output(S.io, gr_set_str("mixer.out", L""));
    gr_mixio_set_monitor(S.io, gr_set_str("mixer.monitor", L""));
    S.later_topic = gr_event_topic("sound.later");
    S.sub = gr_event_subscribe(gr_studio_topic(), on_studio, NULL);
    S.later_sub = gr_event_subscribe(S.later_topic, on_later, NULL);
    gr_sound_tick();
}

void gr_sound_stop(void) {
    if (!S.on) return;
    gr_event_unsubscribe(S.sub);
    gr_event_unsubscribe(S.later_sub);
    gr_mixio_free(S.io);
    gr_mix_free(S.mix);
    gr_drawlist_free(&S.items);
    memset(&S, 0, sizeof S);
}

uint32_t gr_sound_topic(void) { return S.topic; }
GrMixer* gr_sound_mixer(void) { return S.mix; }
GrMixIo* gr_sound_io(void) { return S.io; }

bool gr_sound_channel(GrObjId source, GrSoundCh* out) {
    memset(out, 0, sizeof *out);
    out->slot = -1;
    Ch* c = S.on ? find(source) : NULL;
    if (!c) return false;
    out->air = c->air;
    out->solo = c->solo;
    if (gr_mixio_input(S.io, c->in, &out->in)) out->slot = out->in.slot;
    return true;
}

void gr_sound_solo(GrObjId source, bool on) {
    Ch* c = S.on ? find(source) : NULL;
    if (!c || c->solo == on) return;
    c->solo = on;
    gr_sound_tick();
}

void gr_sound_clip(GrObjId source, bool play) {
    Ch* c = S.on ? find(source) : NULL;
    GrMixInInfo in;
    if (!c || !c->file || !gr_mixio_input(S.io, c->in, &in) || in.slot < 0) return;
    gr_mix_clip_play(S.mix, in.slot, play, play);
    c->playing = play;
}

void gr_sound_learn(GrObjId source, float seconds) {
    Ch* c = S.on ? find(source) : NULL;
    GrMixInInfo in;
    if (c && gr_mixio_input(S.io, c->in, &in) && in.slot >= 0) gr_mix_learn(S.mix, in.slot, seconds);
}

void gr_sound_master(GrMixMaster* out) { *out = S.master; }

void gr_sound_set_master(const GrMixMaster* p) {
    if (!S.on) return;
    S.master = *p;
    gr_mix_set_master(S.mix, p);
    gr_put_num("mixer.gain", p->gain_db);
    gr_put_num("mixer.ceiling", p->ceiling_dbtp);
    gr_put_num("mixer.monitor_level", p->mon_db);
}

const wchar_t* gr_sound_output(void) { return gr_set_str("mixer.out", L""); }
const wchar_t* gr_sound_monitor(void) { return gr_set_str("mixer.monitor", L""); }

void gr_sound_set_output(const wchar_t* key) {
    if (!S.on) return;
    gr_put_str("mixer.out", key ? key : L"");
    gr_mixio_set_output(S.io, key);
}

void gr_sound_set_monitor(const wchar_t* key) {
    if (!S.on) return;
    gr_put_str("mixer.monitor", key ? key : L"");
    gr_mixio_set_monitor(S.io, key);
}
