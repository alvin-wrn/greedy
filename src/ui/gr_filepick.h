#ifndef GR_FILEPICK_H
#define GR_FILEPICK_H

/* Windows' own Open dialog, for media: pictures, videos and sounds Greedy can play. False: cancelled. */

#include <stdbool.h>
#include <wchar.h>

bool gr_pick_media_file(wchar_t* out, int cap);

#endif
