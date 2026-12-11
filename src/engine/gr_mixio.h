#ifndef GR_MIXIO_H
#define GR_MIXIO_H

/* The mixer's devices: what drives its clock, where the programme and the monitor are heard, and the
   inputs that feed it (engine/gr_mixer is the mixing itself, with no device).

   - The programme out: a WASAPI endpoint, shared, event-driven; its sample clock drives the mixer. When
     none is chosen (the default: nothing is heard until someone picks where) or it fails, the mixer runs
     on its own clock from the performance counter, so meters, recording and the rest go on.
   - The monitor out: another endpoint, on its own clock: a second mixer with one live input carries the
     monitor feed across, with the same drift steering as any input.
   - Inputs: capture endpoints, what an output plays (loopback), what one program plays (process loopback),
     each with the timestamps Windows gives its packets; what someone else in Greedy pushes (the buses); and
     sound files, decoded apart (media/gr_soundread): short ones whole into memory, long ones as they play.
     Opening happens on the devices' own threads, so the caller never waits for a driver.

   The interface thread calls everything here. */

#include "engine/gr_mixer.h"
#include "base/gr_res.h"

typedef struct GrMixIo GrMixIo;

enum { GR_MIXIO_OFF, GR_MIXIO_OPENING, GR_MIXIO_RUNNING, GR_MIXIO_FAILED };

typedef struct GrMixIoStatus {
    int      out_state, mon_state;          /* GR_MIXIO_* (OFF: none chosen; the mixer runs on its own clock) */
    wchar_t  out_why[96], mon_why[96];      /* why a device failed */
    wchar_t  out_format[64], mon_format[64];
    float    out_ms, mon_ms;                /* what the device's buffer holds: output latency */
    uint32_t out_glitches, mon_glitches;    /* the device ran dry */
} GrMixIoStatus;

typedef struct GrMixInInfo {
    int      state;                         /* GR_MIXIO_OPENING, _RUNNING, _FAILED (gone or never opened) */
    int      slot;                          /* the mixer's channel, -1 until open */
    int      channels;
    double   rate;
    wchar_t  why[96];
    wchar_t  format[64];
} GrMixInInfo;

GrMixIo* gr_mixio_create(GrMixer* m);       /* starts its threads (the mixer then runs on its own clock) */
void     gr_mixio_free(GrMixIo* io);        /* stops them; the mixer stays */

/* NULL or "": none. The same endpoint for both: the monitor is left off. */
void     gr_mixio_set_output(GrMixIo* io, const wchar_t* endpoint);
void     gr_mixio_set_monitor(GrMixIo* io, const wchar_t* endpoint);
void     gr_mixio_status(GrMixIo* io, GrMixIoStatus* out);

/* An input; an id >= 0 (its slot comes once it is open), -1: no room */
int      gr_mixio_open_input(GrMixIo* io, GrResKind kind, const wchar_t* key, uint32_t pid);
int      gr_mixio_open_file(GrMixIo* io, const wchar_t* path, bool loop);
/* An input fed with gr_mixio_push, from any one thread until it is closed; frames NULL: silence. t: when the
   last frame was caught. */
int      gr_mixio_open_push(GrMixIo* io, int channels, double rate, const wchar_t* format);
void     gr_mixio_push(GrMixIo* io, int id, const float* frames, int count, GrTime t);
void     gr_mixio_close_input(GrMixIo* io, int id);
bool     gr_mixio_input(GrMixIo* io, int id, GrMixInInfo* out);

#endif
