#ifndef GR_APP_H
#define GR_APP_H

/* The application: finds the hardware, opens the main window on the card that drives its screen, and
   runs the loop. The loop sleeps (no processor use) until something changes; it draws only what was
   asked for, and while something animates it is paced by the screen's own refresh. */

#include <windows.h>

/* show_bus: a bus to show at once (its driver's control panel started Greedy), or -1 */
int gr_app_run(HINSTANCE inst, int show, const wchar_t* workspace, int show_bus);

#endif
