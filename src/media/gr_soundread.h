#ifndef GR_SOUNDREAD_H
#define GR_SOUNDREAD_H

/* A sound file (or a video's sound) read in a process of its own. The codecs that decode it belong to
   Windows or to whoever installed them, and the file may come from anywhere: if one crashes, hangs or runs
   out of memory on a damaged file, it takes its own process with it, never Greedy.

   The process is greedy.exe itself (--decode-sound <file>): it decodes and writes frames to a pipe, as far
   ahead as the pipe holds; closing the reader ends it at once. Where that process can't be started (a test
   tool), the file is decoded here. One thread reads; gr_soundread_stop is for any other. */

#include "base/gr_base.h"
#include "media/gr_scope.h"

typedef struct GrSoundRead GrSoundRead;

typedef struct GrSoundInfo { int channels; double rate, seconds; wchar_t format[96]; } GrSoundInfo;

GrSoundRead* gr_soundread_open(const wchar_t* path, GrSoundInfo* info, const wchar_t** why);
/* Up to cap frames, interleaved, waiting for at least one: 0 at the end, -1 if it can't go on */
int64_t      gr_soundread_next(GrSoundRead* r, float* out, int64_t cap);
void         gr_soundread_stop(GrSoundRead* r);      /* a read waiting gives up */
void         gr_soundread_close(GrSoundRead* r);
bool         gr_soundread_apart(const GrSoundRead* r);   /* in a process of its own */
/* A history's next piece, as gr_audiofile_read */
int64_t      gr_soundread_scope(GrSoundRead* r, GrScope* s);

/* The other side: greedy.exe --decode-sound <file>; its exit code */
int          gr_soundread_main(const wchar_t* path);

#endif
