#ifndef GR_MIXER_H
#define GR_MIXER_H

/* The sound mixer, apart from any device or interface: channels in, a programme mix and a monitor out, on
   the clock of whoever calls gr_mix_process (the output card, or a timer when there is none).

   A channel is a live input (a microphone, a line, what a program plays: pushed by its capture thread at
   its own rate and on its own clock) or a clip (a sound file held in memory, played on cue). Each one:
   - live inputs land in a queue; a variable-ratio converter (dsp/gr_asrc) takes them out at the mixer's
     rate, its ratio steered so the queue stays at its target: two cards never drift apart, whatever their
     nominal rates (44.1, 48, 96 kHz...), with no click while it steers. A queue that runs dry is primed
     again; the count of both kinds of fault is kept;
   - its channel strip (dsp/gr_strip: noise reduction, gate, EQ, compressor, limiter), then a delay so every
     channel comes out with the same latency, whatever its compressor looks ahead;
   - fader, pan (mono: constant power, -3 dB in the middle; stereo: balance; more channels: an ITU downmix),
     mute, and how much of it is on air (audio follows video: 0..1 from the scene, moved by transitions);
     gains glide over each block, so nothing zips;
   - solo: pre-fader listen on the monitor (the programme goes on untouched).
   The programme bus: master gain and a true-peak safety limiter, EBU R128 loudness. The monitor: the
   programme, or the soloed channels; its own level and dim.

   Threads: any thread but the clock thread opens, sets, closes and reads meters (under a lock); a capture
   thread pushes into a live channel it opened itself and closes it itself; the clock thread processes. No
   lock and no allocation on the last two. A channel is freed only after the clock thread has let go of it.
   A block is never held up by one of the threads that share its channels: one that isn't back by the
   block's deadline is left behind, the block goes out without its share (counted in GrMixMeters.late),
   and the channel it holds stays silent until it lets go.
   Up to GR_MIX_MAX channels: a budget, not the design's end (see docs/limits.md). */

#include "dsp/gr_strip.h"
#include "dsp/gr_loudness.h"
#include "base/gr_mclock.h"

#define GR_MIX_MAX   1024
#define GR_MIX_BLOCK 512            /* processed in pieces of at most this */

typedef struct GrMixer GrMixer;

typedef struct GrMixChParams {
    float fader_db;                 /* <= -90: closed; up to +12 */
    float pan;                      /* -1 left .. +1 right */
    bool  mute, solo;
    float air;                      /* how much of it the programme takes: 0..1, up to 4 (+12 dB) from a layer's gain (1 when it doesn't follow a scene) */
} GrMixChParams;

typedef struct GrMixMaster {
    float gain_db;                  /* the programme's fader */
    float ceiling_dbtp;             /* the safety limiter */
    float mon_db;                   /* the monitor's level */
    bool  mon_dim;                  /* -20 dB */
} GrMixMaster;

enum { GR_MIX_IDLE, GR_MIX_PRIMING, GR_MIX_RUNNING, GR_MIX_ENDED };   /* a channel's state */

typedef struct GrMixChMeters {
    int           state;
    float         pre_db;           /* after the strip, before the fader: the loudest since the last read */
    float         post_db[2];       /* into the programme, left and right */
    GrStripMeters strip;
    uint32_t      underruns, overruns;
    float         queue_ms;         /* a live input: what waits in its queue */
    float         ppm;              /* how far its clock is from the mixer's, as measured */
    double        clip_pos, clip_len;   /* a clip: seconds */
} GrMixChMeters;

typedef struct GrMixMeters {
    float       prog_db[2], mon_db[2];  /* the loudest since the last read */
    float       lim_db;                 /* what the safety limiter takes away now */
    bool        pfl;                    /* something is soloed */
    GrMeterRead loud;                   /* the programme, EBU R128 */
    int         latency;                /* frames, input to output (a live input's queue not counted) */
    uint64_t    frames;                 /* processed so far */
    double      load;                   /* the clock thread's time per block / the block's length, last second */
    uint32_t    late;                   /* blocks sent without a late thread's share, since the start */
    int         hands;                  /* threads the channels are shared among, the clock thread's included */
} GrMixMeters;

GrMixer* gr_mix_create(double rate);
void     gr_mix_free(GrMixer* m);
double   gr_mix_rate(const GrMixer* m);

/* ---- Any thread but the clock thread ---- */
int      gr_mix_open_live(GrMixer* m, int channels, double rate);               /* a slot, -1: full or bad */
/* A clip: frames interleaved, taken over (freed with free() when the channel goes) */
int      gr_mix_open_clip(GrMixer* m, float* frames, int64_t count, int channels, double rate, bool loop);
/* A clip too long to hold whole: its first frames (interleaved, taken over) stay in memory, so it starts at
   once whenever it is cued; the rest goes through a ring its reader keeps full. The reader asks what is wanted
   (the run: a new one each time it is cued again; from which frame on; how many fit), reads the file, puts. */
int      gr_mix_open_stream(GrMixer* m, float* head, int64_t head_n, int channels, double rate, bool loop);
bool     gr_mix_stream_want(GrMixer* m, int slot, int* run, int64_t* at, int64_t* room);
void     gr_mix_stream_put(GrMixer* m, int slot, int run, const float* frames, int64_t n);
void     gr_mix_stream_end(GrMixer* m, int slot, int64_t total);             /* the file has this many frames */
/* Where a clip is (seconds; len 0: not known yet) and whether it plays; the meters are left alone */
bool     gr_mix_clip_at(GrMixer* m, int slot, double* pos, double* len);
void     gr_mix_close(GrMixer* m, int slot);        /* a live input's pushing must have stopped */
void     gr_mix_set(GrMixer* m, int slot, const GrMixChParams* p);
void     gr_mix_set_fx(GrMixer* m, int slot, const GrStripParams* p);
void     gr_mix_clip_play(GrMixer* m, int slot, bool play, bool from_start);
void     gr_mix_set_master(GrMixer* m, const GrMixMaster* p);
void     gr_mix_learn(GrMixer* m, int slot, float seconds);                      /* its noise reduction learns */
GrStrip* gr_mix_strip(GrMixer* m, int slot);        /* to look at (the noise floor); NULL if none */

/* ---- A live input's capture thread ----
   Interleaved (NULL: silence); t: when the last of them was caught, on the master clock. The steering
   measures the queue between pushes from these times, so the bursts a card delivers in don't look like
   drift. */
void     gr_mix_push(GrMixer* m, int slot, const float* frames, int count, GrTime t);

/* ---- The clock thread: n frames of the programme and the monitor, stereo, planar; t: when the first of
   them is due, on the master clock ---- */
void     gr_mix_process(GrMixer* m, float* const* prog, float* const* mon, int n, GrTime t);

/* ---- Any thread: meters (peaks since the last read) ---- */
void     gr_mix_ch_meters(GrMixer* m, int slot, GrMixChMeters* out);
void     gr_mix_meters(GrMixer* m, GrMixMeters* out);
void     gr_mix_reset_loudness(GrMixer* m);
uint32_t gr_mix_late(const GrMixer* m);
void     gr_mix_test_stall(GrMixer* m, int ms);     /* tests: the next worker to take a channel stops this long */

#endif
