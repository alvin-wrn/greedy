#ifndef GR_FEXIST_H
#define GR_FEXIST_H

/* Is a file there? Answered at once from what was last found, never by asking the disk on the caller's
   thread: a network share or a synced drive (Google Drive, OneDrive) can take seconds to answer, or
   never. One thread asks the disk; when an answer changes, an event on gr_fexist_topic() says so. */

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

enum { GR_FEXIST_UNKNOWN = -1, GR_FEXIST_NO = 0, GR_FEXIST_YES = 1 };

bool     gr_fexist_start(void);
void     gr_fexist_stop(void);
/* What is known (asking again in the background when that is older than max_age_ms) */
int      gr_fexist(const wchar_t* path, unsigned max_age_ms);
/* The same, with its size and times when it is there (out may be NULL) */
int      gr_fexist_attr(const wchar_t* path, unsigned max_age_ms, WIN32_FILE_ATTRIBUTE_DATA* out);
uint32_t gr_fexist_topic(void);

#endif
