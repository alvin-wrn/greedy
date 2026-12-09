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
void    gr_peek_close(GrPeek* p);
const wchar_t* gr_peek_format(const GrPeek* p);   /* "2 ch · 48 kHz · 32-bit float", for the stats */

#endif
