#ifndef GR_IO_PANEL_H
#define GR_IO_PANEL_H

/* The I/O Browser: a view of the resource registry (base/gr_res), kept current by io/gr_devices.
   Three tabs: ASIO (every driver installed, Greedy's buses among them, and the command that makes one; a bus
   is edited in Properties, which shows whatever is selected here), Audio (inputs, outputs, what each output plays, what each application plays)
   and Video (screens, windows, cameras). Sections fold; a search field filters every list. */

#include "ui/gr_panel.h"

GrPanel* gr_io_panel_create(void);
void     gr_io_panel_destroy(GrPanel* p);

#endif
