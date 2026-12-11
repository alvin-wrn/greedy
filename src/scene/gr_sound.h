#ifndef GR_SOUND_H
#define GR_SOUND_H

/* The production's sound, as a service of the interface thread: one mixer channel (engine/gr_mixer) for
   every source with sound (audio inputs, loopbacks, a program's sound, Greedy's buses, sound files, videos), opened on its devices
   (engine/gr_mixio) while the source is there, and kept in step with it on every tick:
   - its strip (fx.*) and its place in the mix (mix.fader, mix.pan, mix.mute, saved with the production);
   - audio follows video (mix.afv): how much of it is on air comes from the first bank's programme scene,
     through the layers that show it (their gain, mute and opacity, nested scenes included), crossfaded with
     equal power while a transition runs. A sound file that follows video starts when it comes on air and
     stops once it is off;
   - solo, which is the operator's and is not saved.
   The devices (programme out, monitor out) and the master are the workspace's: a position's speakers are
   its own. Nothing is heard until an output is chosen. */

#include "scene/gr_scene.h"
#include "engine/gr_mixer.h"
#include "engine/gr_mixio.h"

void      gr_sound_start(void);             /* after gr_studio_start */
void      gr_sound_stop(void);
void      gr_sound_tick(void);              /* with gr_studio_tick */
uint32_t  gr_sound_topic(void);             /* a channel came or went (a = 0) */

GrMixer*  gr_sound_mixer(void);
GrMixIo*  gr_sound_io(void);
bool      gr_sound_has(const GrSource* s);  /* a source the mixer takes */

/* A source's channel: false if it has none (no sound, or not open yet) */
typedef struct GrSoundCh {
    int          slot;                      /* -1: not open */
    float        air;                       /* how much is on air now (1 when it doesn't follow video) */
    bool         solo;
    GrMixInInfo  in;
} GrSoundCh;
bool      gr_sound_channel(GrObjId source, GrSoundCh* out);
void      gr_sound_solo(GrObjId source, bool on);
void      gr_sound_clip(GrObjId source, bool play);     /* a sound file, by hand */
/* A file's sound is playing: where it is, as heard (its picture keeps to it) */
bool      gr_sound_playing(GrObjId source, double* seconds);
void      gr_sound_learn(GrObjId source, float seconds);

void      gr_sound_master(GrMixMaster* out);
void      gr_sound_set_master(const GrMixMaster* p);
const wchar_t* gr_sound_output(void);       /* the endpoint key, "" for none */
const wchar_t* gr_sound_monitor(void);
void      gr_sound_set_output(const wchar_t* key);
void      gr_sound_set_monitor(const wchar_t* key);

#endif
