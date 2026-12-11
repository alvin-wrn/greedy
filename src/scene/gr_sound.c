#include "scene/gr_sound.h"
#include "scene/gr_studio.h"
#include "asio/gr_buses.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_mclock.h"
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
    bool          mute_file;                /* a video with no sound */
    int           bus;                      /* one of Greedy's buses: its number; -1 */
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
    uint32_t   late;                        /* blocks the mixer sent incomplete, as last told */
    uint64_t   sig;                         /* the channels' states, to tell the views when one changes */
} S;

/* ---- Which sources, and as what ------------------------------------------------------------------ */

static bool video_file(const wchar_t* path) {
    const wchar_t* ext = wcsrchr(path, L'.');
    static const wchar_t* const k[] = { L".mp4", L".mov", L".mkv", L".avi", L".mxf", L".m4v", L".wmv", L".webm", L".mpg", L".mpeg", L".m2ts", L".mts", L".ts", L".flv", L".3gp", L".vob", L".ogv", L".dv", L".f4v" };
    for (size_t i = 0; ext && i < GR_COUNT(k); ++i) if (!_wcsicmp(ext, k[i])) return true;
    return false;
}

static bool sound_file(const wchar_t* path) {
    const wchar_t* ext = wcsrchr(path, L'.');
    static const wchar_t* const k[] = { L".wav", L".mp3", L".flac", L".aac", L".m4a", L".wma", L".ogg", L".aiff", L".aif" };
    for (size_t i = 0; ext && i < GR_COUNT(k); ++i) if (!_wcsicmp(ext, k[i])) return true;
    return false;
}

static Ch* find(GrObjId id);

bool gr_sound_has(const GrSource* s) {
    if (s->kind == GR_SRC_FILE) {
        if (sound_file(s->path)) return true;
        if (!video_file(s->path)) return false;
        /* A video: once it turns out to hold no sound, it is a picture only */
        const Ch* c = find(s->id);
        return !c || !c->mute_file;
    }
    if (s->kind != GR_SRC_DEVICE) return false;
    return s->res_kind == GR_RES_ASIO_BUS || s->res_kind == GR_RES_AUDIO_IN || s->res_kind == GR_RES_AUDIO_OUT || s->res_kind == GR_RES_AUDIO_LOOPBACK || s->res_kind == GR_RES_APP_LOOPBACK;
}

static Ch* find(GrObjId id) {
    for (int i = 0; i < S.n; ++i) if (S.ch[i].source == id) return &S.ch[i];
    return NULL;
}

/* ---- Greedy's buses ---- What programs play on one, pushed by the buses' service thread into the bus's
   channel. The lock is held only while one push is done: closing a channel waits for that. */

static SRWLOCK s_bus_lock = SRWLOCK_INIT;
static int16_t s_bus_in[GR_BUS_MAX];         /* the input each bus feeds, plus one; 0: none */
static uint32_t s_bus_lag[GR_BUS_MAX], s_bus_rate[GR_BUS_MAX];
static int s_bus_n;

static void bus_play(void* ctx, uint32_t bus, int64_t frame, float* const* send, uint32_t send_ch, const float* const* ret, uint32_t ret_ch, uint32_t frames) {
    (void)ctx; (void)send; (void)send_ch;
    if (bus >= GR_BUS_MAX || !s_bus_in[bus] || frames > GR_BUS_BLOCK || !ret_ch) return;
    AcquireSRWLockShared(&s_bus_lock);
    const int in = s_bus_in[bus] - 1;
    if (in >= 0 && S.io) {
        float buf[GR_BUS_BLOCK * GR_DSP_MAX_CH];
        const uint32_t ch = GR_MIN(ret_ch, (uint32_t)GR_DSP_MAX_CH);
        for (uint32_t c = 0; c < ch; ++c) for (uint32_t i = 0; i < frames; ++i) buf[i * ch + c] = ret[c][i];
        gr_mixio_push(S.io, in, buf, (int)frames, gr_samples_to_time(frame - s_bus_lag[bus] + frames - 1, s_bus_rate[bus]));
    }
    ReleaseSRWLockShared(&s_bus_lock);
}

static int bus_open(uint32_t bus) {
    GrBusInfo b;
    if (bus >= GR_BUS_MAX || !gr_bus_get(bus, &b)) return -1;
    wchar_t f[64];
    swprintf(f, 64, L"%u ch \x00B7 %g kHz \x00B7 ASIO bus", b.cfg.out_ch, b.cfg.rate / 1000.0);
    return gr_mixio_open_push(S.io, (int)b.cfg.out_ch, b.cfg.rate, f);
}

/* in: the input it feeds from now on; -1: none */
static void bus_feed(uint32_t bus, int in) {
    if (bus >= GR_BUS_MAX) return;
    GrBusInfo b;
    const bool got = in >= 0 && gr_bus_get(bus, &b);
    AcquireSRWLockExclusive(&s_bus_lock);
    if (!s_bus_in[bus] && got) s_bus_n++;
    if (s_bus_in[bus] && !got) s_bus_n--;
    s_bus_in[bus] = got ? (int16_t)(in + 1) : 0;
    if (got) { s_bus_lag[bus] = b.ret_margin + b.delay; s_bus_rate[bus] = b.cfg.rate; }
    const int n = s_bus_n;
    ReleaseSRWLockExclusive(&s_bus_lock);
    gr_buses_set_process(n ? bus_play : NULL, NULL);          /* unused, the buses don't even sum */
}

static void drop(int i) {
    if (S.ch[i].bus >= 0) bus_feed((uint32_t)S.ch[i].bus, -1);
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
    if (r.kind == GR_RES_ASIO_BUS) {
        /* Opened again when its channels or rate change */
        GrBusInfo b;
        if (!gr_bus_get((uint32_t)r.ext, &b)) return false;
        swprintf(key, MAX_PATH, L"bus:%u:%u:%u", b.bus, b.cfg.out_ch, b.cfg.rate);
        *pid = b.bus;
    }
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
        Ch* had = find(s->id);
        if (had && had->mute_file && !wcscmp(had->key, s->path)) { had->seen = true; continue; }      /* (kept, so it isn't opened again) */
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
            const bool bus = !file && kind == GR_RES_ASIO_BUS;
            const int in = file ? gr_mixio_open_file(S.io, key, video_file(key)) : bus ? bus_open(pid) : gr_mixio_open_input(S.io, (GrResKind)kind, key, pid);
            if (in < 0) continue;
            c = &S.ch[S.n++];
            memset(c, 0, sizeof *c);
            c->source = s->id;
            c->in = in;
            c->kind = kind;
            wcscpy(c->key, key);
            c->pid = pid;
            c->file = file;
            c->bus = bus ? (int)pid : -1;
            if (bus) bus_feed(pid, in);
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
        if (!s || c->mute_file || !gr_mixio_input(S.io, c->in, &in)) continue;
        if (c->file && in.state == GR_MIXIO_FAILED && in.slot < 0 && video_file(c->key)) {
            gr_mixio_close_input(S.io, c->in);
            c->in = -1;
            c->mute_file = true;
            gr_event_post(S.topic, 0, 0, NULL);
            continue;
        }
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
    /* Blocks that had to go out without a late thread's share: audible, so it is on record */
    const uint32_t late = gr_mix_late(S.mix);
    if (late != S.late) {
        gr_incident(GR_INC_WARN, GR_COMP_CORE, "mixer.late", "The mixer sent %u block(s) without every channel: a mixing thread was held up by the system", late - S.late);
        S.late = late;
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
    for (int i = 0; i < S.n; ++i) if (S.ch[i].bus >= 0) bus_feed((uint32_t)S.ch[i].bus, -1);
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
    if (!c || c->mute_file) return false;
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

bool gr_sound_playing(GrObjId source, double* seconds) {
    Ch* c = S.on ? find(source) : NULL;
    GrMixInInfo in;
    double len;
    if (!c || !c->file || !gr_mixio_input(S.io, c->in, &in) || in.slot < 0 || !gr_mix_clip_at(S.mix, in.slot, seconds, &len)) return false;
    GrMixIoStatus st;
    gr_mixio_status(S.io, &st);
    *seconds -= st.out_ms / 1000.0;                           /* what is heard now, not what was mixed last */
    if (*seconds < 0.0) *seconds = len > 0.0 && *seconds < -0.5 ? *seconds + len : 0.0;
    return true;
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
