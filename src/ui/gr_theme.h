#ifndef GR_THEME_H
#define GR_THEME_H

/* The look of Greedy: dark only. The main colour is the logo's violet. Sizes are in DIPs (1/96 inch):
   multiply them by the window's scale. */

#include "base/gr_base.h"

#define GR_C_ACCENT        GR_RGB(0x8A69F8)    /* the logo */
#define GR_C_ACCENT_HI     GR_RGB(0xA088FA)
#define GR_C_BG            GR_RGB(0x131317)    /* work area */
#define GR_C_CHROME        GR_RGB(0x0E0E11)    /* title bar and status bar */
#define GR_C_LINE          GR_RGB(0x24242B)    /* separators */
#define GR_C_TEXT          GR_RGB(0xE9E9EF)
#define GR_C_TEXT_DIM      GR_RGB(0x9A9AA6)
#define GR_C_TEXT_FAINT    GR_RGB(0x62626E)
#define GR_C_HOVER         GR_RGBA(0xFFFFFF, 0x17)
#define GR_C_PRESS         GR_RGBA(0xFFFFFF, 0x0D)
#define GR_C_CLOSE         GR_RGB(0xC42B1C)    /* Windows' own close red */
#define GR_C_CLOSE_PRESS   GR_RGB(0xA3261A)
#define GR_C_OK            GR_RGB(0x4CC38A)
#define GR_C_WARN          GR_RGB(0xE5B454)
#define GR_C_BORDER_DWM    0x002B242Bu         /* COLORREF (0x00BBGGRR) of the window border */

#define GR_FONT_UI         L"Segoe UI Variable Text;Segoe UI"

#define GR_TITLEBAR_DIP      30.0f
#define GR_CAPTION_W       42.0f
#define GR_CAPTION_ICON    10.0f
#define GR_LOGO            16.0f
#define GR_TITLE_PX        12.0f
#define GR_STATUSBAR_DIP     24.0f
#define GR_STATUS_PX       11.5f
#define GR_HOVER_IN_S      0.08f               /* hover fades in quickly and out a little slower */
#define GR_HOVER_OUT_S     0.16f

#endif
