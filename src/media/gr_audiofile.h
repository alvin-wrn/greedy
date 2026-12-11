#ifndef GR_AUDIOFILE_H
#define GR_AUDIOFILE_H

/* An audio file decoded with Media Foundation (any format Windows reads: WAV, MP3, AAC, FLAC, WMA...), its
   first audio stream, as 32-bit float at its own rate and channel count, into a waveform history. One
   thread uses it. */

#include "base/gr_base.h"
#include "media/gr_scope.h"

typedef struct GrAudioFile GrAudioFile;

GrAudioFile*   gr_audiofile_open(const wchar_t* path, const wchar_t** why);
void           gr_audiofile_close(GrAudioFile* f);
int            gr_audiofile_channels(const GrAudioFile* f);
double         gr_audiofile_rate(const GrAudioFile* f);
double         gr_audiofile_seconds(const GrAudioFile* f);      /* its length as the file says (0 if unknown) */
const wchar_t* gr_audiofile_format(const GrAudioFile* f);       /* "2 ch · 44.1 kHz · MP3" */
/* Decodes the next piece: *frames (interleaved, its own channels) until the next call. The frames in it, 0 at
   the end, -1 if it can't go on; a gap with nothing in it gives *frames NULL and 1. */
int64_t        gr_audiofile_next(GrAudioFile* f, const float** frames);
/* Decodes the next piece: *frames (interleaved, its own channels) until the next call. The frames in it, 0 at
   the end, -1 if it can't go on; a gap with nothing in it gives *frames NULL and 1. */
int64_t        gr_audiofile_next(GrAudioFile* f, const float** frames);
/* Decodes the next piece into s (at most GR_SCOPE_CH channels). Returns the frames added, 0 at the end, -1
   if it can't go on. */
int64_t        gr_audiofile_read(GrAudioFile* f, GrScope* s);

#endif
