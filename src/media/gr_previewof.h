#ifndef GR_PREVIEWOF_H
#define GR_PREVIEWOF_H

/* What the Preview shows for a thing of Greedy's: a device, a file. One place, so a double click in a browser
   and a drop on the Preview show the same. */

#include "media/gr_preview.h"
#include "base/gr_res.h"

bool gr_preview_of_res(GrResId id, GrPreviewSource* out);
bool gr_preview_of_file(const wchar_t* path, GrPreviewSource* out);

#endif