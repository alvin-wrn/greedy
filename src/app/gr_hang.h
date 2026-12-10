#ifndef GR_HANG_H
#define GR_HANG_H

/* The window's thread watched from another one: if it stops answering for a second, where it is goes
   to the log and the incidents (see gr_hang.c). Call gr_hang_start on the window's thread. */

#include "base/gr_base.h"
#include <windows.h>

void gr_hang_start(HWND hwnd);
void gr_hang_stop(void);

#endif
