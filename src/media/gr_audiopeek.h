#ifndef GR_AUDIOPEEK_H
#define GR_AUDIOPEEK_H

/* An audio source's samples, for looking at, without taking it from anyone: an input opened shared (the
   way the system's own level meter does it), what a device plays through its loopback, what one program
   plays through process loopback (Windows 10 20348 and later). Everything is opened shared and only read.
   One thread (multithreaded COM). */

#include "base/gr_base.h"
#include "base/gr_res.h"
#include "media/gr_scope.h"

typedef struct GrPeek GrPeek;

/* kind: GR_RES_AUDIO_IN / _OUT / _LOOPBACK (key: the endpoint, "loopback:" first for loopbacks) or
   GR_RES_APP_LOOPBACK (pid: the program). NULL with a reason. */
GrPeek* gr_peek_open(GrResKind kind, const wchar_t* key, uint32_t pid, const wchar_t** why);
int     gr_peek_channels(const GrPeek* p);
double  gr_peek_rate(const GrPeek* p);
/* What arrived since the last call, into the history (silence where nothing plays, so time keeps going).
   Frames added, or -1 when the source is gone. */
int     gr_peek_pump(GrPeek* p, GrScope* s);
/* Or, for the mixer: what arrived since the last call, packet by packet, as it came (no silence made up),
   with when each packet's first frame was caught on the performance counter (100 ns units, as Windows
   gives it; 0 if it didn't say). frames NULL: that much silence. A packet that follows a gap says so.
   Returns the frames handed over, or -1 when the source is gone. */
typedef void (*GrPeekSink)(void* ctx, const float* frames, int count, uint64_t qpc100, bool gap);
int     gr_peek_read(GrPeek* p, GrPeekSink sink, void* ctx);
bool    gr_peek_is_loopback(const GrPeek* p);   /* it delivers nothing while nothing plays */
void    gr_peek_close(GrPeek* p);
const wchar_t* gr_peek_format(const GrPeek* p);   /* "2 ch · 48 kHz · 32-bit float", for the stats */

#endif
