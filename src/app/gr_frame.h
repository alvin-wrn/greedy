#ifndef GR_FRAME_H
#define GR_FRAME_H

/* A window without the Windows frame that still behaves like a Windows window: resized from every edge,
   with snap, Aero Shake, the window menu and snap layouts on the maximise button. Windows keeps its
   invisible resize borders on the left, right and bottom; the client area takes the place of the
   caption, and the top edge is resized from a thin band inside it. */

#include "base/gr_base.h"
#include <windows.h>

void    gr_frame_style(HWND h);                          /* dark, rounded corners, border colour */
void    gr_frame_dark_menus(void);                       /* the window menu in dark too */
int     gr_frame_border(UINT dpi);                       /* thickness of the invisible borders */
bool    gr_frame_maximized(HWND h);
LRESULT gr_frame_calcsize(HWND h, WPARAM wp, LPARAM lp); /* WM_NCCALCSIZE */
/* The edges and corners for WM_NCHITTEST, from a point in the client area; HTNOWHERE when inside */
LRESULT gr_frame_edge(HWND h, POINT client, UINT dpi);
/* The window menu under a point of the screen, with its items for the window's state */
void    gr_frame_menu(HWND h, int x, int y);
/* The size of the whole window (borders included) for a visible area of w × h pixels */
void    gr_frame_outer(UINT dpi, int* x, int* y, int* w, int* h);
bool    gr_frame_set_cloaked(HWND h, bool cloaked);

#endif
