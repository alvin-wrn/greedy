#ifndef GR_MEDIA_PANEL_H
#define GR_MEDIA_PANEL_H

/* The Media Browser: a view of the media tree (media/gr_mtree), VS Code style. A search field, filters
   by type, extension (with counts of what is loaded), size (two handles on a logarithmic scale) and
   hidden files, and a virtual tree that only lays out the rows it shows, so a folder of 40 000 files
   scrolls like one of 40. What it filters by is kept per workstation. */

#include "ui/gr_panel.h"

GrPanel* gr_media_panel_create(void);
void     gr_media_panel_destroy(GrPanel* p);

#endif
