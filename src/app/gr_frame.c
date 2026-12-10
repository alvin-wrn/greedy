#include "app/gr_frame.h"
#include "ui/gr_theme.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <string.h>

/* Values of newer SDKs, written here so older headers also build */
#define ATTR_DARK            20      /* DWMWA_USE_IMMERSIVE_DARK_MODE */
#define ATTR_CORNERS         33      /* DWMWA_WINDOW_CORNER_PREFERENCE */
#define ATTR_BORDER          34      /* DWMWA_BORDER_COLOR */
#define CORNERS_ROUND        2       /* DWMWCP_ROUND */

void gr_frame_style(HWND h) {
    BOOL dark = TRUE;
    DWORD corners = CORNERS_ROUND;
    COLORREF border = GR_C_BORDER_DWM;
    DwmSetWindowAttribute(h, ATTR_DARK, &dark, sizeof dark);
    DwmSetWindowAttribute(h, ATTR_CORNERS, &corners, sizeof corners);
    DwmSetWindowAttribute(h, ATTR_BORDER, &border, sizeof border);
}

/* uxtheme's dark menus have no public name: they are reached by ordinal, as Explorer and many apps
   do. If they are missing, the menus stay light and nothing else changes. */
void gr_frame_dark_menus(void) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    typedef int (WINAPI* SetPreferredAppModeFn)(int);
    typedef void (WINAPI* FlushMenuThemesFn)(void);
    SetPreferredAppModeFn set_mode = (SetPreferredAppModeFn)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    FlushMenuThemesFn flush = (FlushMenuThemesFn)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (set_mode) set_mode(2);                      /* ForceDark */
    if (flush) flush();
}

int gr_frame_border(UINT dpi) {
    return GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

bool gr_frame_maximized(HWND h) {
    WINDOWPLACEMENT wp = { sizeof wp, 0, 0, { 0, 0 }, { 0, 0 }, { 0, 0, 0, 0 } };
    return GetWindowPlacement(h, &wp) && wp.showCmd == SW_SHOWMAXIMIZED;
}

static bool autohide_on(UINT edge, RECT mon) {
    APPBARDATA ab;
    memset(&ab, 0, sizeof ab);
    ab.cbSize = sizeof ab;
    ab.uEdge = edge;
    ab.rc = mon;
    return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &ab) != 0;
}

LRESULT gr_frame_calcsize(HWND h, WPARAM wp, LPARAM lp) {
    /* wp FALSE (at creation): lp is the rectangle itself; TRUE: the first of three */
    RECT* rc = wp ? &((NCCALCSIZE_PARAMS*)lp)->rgrc[0] : (RECT*)lp;
    const LONG top = rc->top;
    LRESULT r = DefWindowProcW(h, WM_NCCALCSIZE, wp, lp);   /* takes the borders and the caption off */
    if (r != 0) return r;
    rc->top = top;                                    /* give the caption back to the client */
    if (gr_frame_maximized(h)) {
        /* Maximised, the window hangs out of the screen by its border thickness on every side */
        rc->top += gr_frame_border(GetDpiForWindow(h));
        /* An auto-hidden taskbar must keep a pixel of screen to appear when the mouse touches it. Asking
           is a message to Explorer (which may be busy): the answer is kept a few seconds per screen. */
        HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
        static HMONITOR   cached_mon;
        static ULONGLONG  cached_at;
        static int        cached_edge = -1;                   /* -1: none auto-hidden there */
        const ULONGLONG now = GetTickCount64();
        if (m != cached_mon || now - cached_at > 5000) {
            MONITORINFO mi = { sizeof mi, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0 };
            APPBARDATA ab;
            memset(&ab, 0, sizeof ab);
            ab.cbSize = sizeof ab;
            cached_edge = -1;
            if (GetMonitorInfoW(m, &mi) && (SHAppBarMessage(ABM_GETSTATE, &ab) & ABS_AUTOHIDE)) {
                static const UINT kEdges[] = { ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT };
                for (int i = 0; i < 4 && cached_edge < 0; ++i) if (autohide_on(kEdges[i], mi.rcMonitor)) cached_edge = (int)kEdges[i];
            }
            cached_mon = m;
            cached_at = now;
        }
        if (cached_edge == (int)ABE_BOTTOM) rc->bottom -= 1;
        else if (cached_edge == (int)ABE_TOP) rc->top += 1;
        else if (cached_edge == (int)ABE_LEFT) rc->left += 1;
        else if (cached_edge == (int)ABE_RIGHT) rc->right -= 1;
    }
    return 0;
}

LRESULT gr_frame_edge(HWND h, POINT pt, UINT dpi) {
    if (gr_frame_maximized(h)) return HTNOWHERE;
    RECT rc;
    GetClientRect(h, &rc);
    const int band = GR_MAX(4, MulDiv(5, (int)dpi, 96));     /* inside the window: thin, the buttons need the rest */
    const int corner = MulDiv(16, (int)dpi, 96);
    if (pt.y >= band) return HTNOWHERE;
    if (pt.x < corner) return HTTOPLEFT;
    if (pt.x >= rc.right - corner) return HTTOPRIGHT;
    return HTTOP;
}

void gr_frame_menu(HWND h, int x, int y) {
    HMENU m = GetSystemMenu(h, FALSE);
    if (!m) return;
    const bool max = gr_frame_maximized(h), min = IsIconic(h) != 0;
    const UINT on = MF_BYCOMMAND | MF_ENABLED, off = MF_BYCOMMAND | MF_GRAYED;
    EnableMenuItem(m, SC_RESTORE, (max || min) ? on : off);
    EnableMenuItem(m, SC_MOVE, (max || min) ? off : on);
    EnableMenuItem(m, SC_SIZE, (max || min) ? off : on);
    EnableMenuItem(m, SC_MINIMIZE, min ? off : on);
    EnableMenuItem(m, SC_MAXIMIZE, max ? off : on);
    EnableMenuItem(m, SC_CLOSE, on);
    SetMenuDefaultItem(m, SC_CLOSE, FALSE);
    UINT flags = TPM_RETURNCMD | TPM_LEFTBUTTON | TPM_RIGHTBUTTON | (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
    int cmd = (int)TrackPopupMenu(m, flags, x, y, 0, h, NULL);
    if (cmd) PostMessageW(h, WM_SYSCOMMAND, (WPARAM)cmd, 0);
}

void gr_frame_outer(UINT dpi, int* x, int* y, int* w, int* h) {
    const int b = gr_frame_border(dpi);
    (void)y;
    *x -= b;
    *w += 2 * b;
    *h += b;
}

bool gr_frame_set_cloaked(HWND h, bool cloaked) {
    BOOL v = cloaked ? TRUE : FALSE;
    return SUCCEEDED(DwmSetWindowAttribute(h, DWMWA_CLOAK, &v, sizeof v));
}
