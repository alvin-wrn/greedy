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
#define GR_C_PANEL         GR_RGB(0x17171C)    /* docked panels */
#define GR_C_POPUP         GR_RGB(0x1D1D24)    /* menus */
#define GR_C_POPUP_LINE    GR_RGB(0x2E2E38)
#define GR_C_TRACK         GR_RGB(0x22222A)    /* empty part of meters and graphs */
#define GR_C_ACCENT_SOFT   GR_RGBA(0x8A69F8, 0x3A)  /* highlighted menu item */
/* Meters and graphs: Greedy's share is the solid accent, the rest of the system the same colour seen through */
#define GR_C_GREEDY        GR_C_ACCENT
#define GR_C_OTHERS        GR_RGBA(0x8A69F8, 0x50)
#define GR_C_OTHERS_TOP    GR_RGBA(0x8A69F8, 0xA0)  /* the top edge of a graph's total */
#define GR_C_FIELD         GR_RGB(0x1E1E25)    /* text fields, steppers, segmented controls */
#define GR_C_FIELD_LINE    GR_RGB(0x2F2F39)
#define GR_C_SELECTED      GR_RGBA(0x8A69F8, 0x2C)  /* a selected row */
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
#define GR_STATUSBAR_DIP     24.0f
#define GR_STATUS_PX       11.5f
#define GR_MENU_PX         12.0f               /* menu bar and menus */
#define GR_MENU_ITEM_H     26.0f
#define GR_MENU_MIN_W      220.0f
#define GR_PANEL_W         260.0f              /* a panel opens at its narrowest: GR_PANEL_MIN_W */
#define GR_PANEL_MIN_W     260.0f
#define GR_PANEL_HEADER_H  30.0f
#define GR_SECTION_PX      10.5f               /* section titles in panels */
#define GR_LABEL_PX        11.5f
#define GR_VALUE_PX        17.0f               /* big numbers */
#define GR_ROW_H           22.0f               /* rows of lists and trees */
#define GR_CONTROL_H       24.0f               /* buttons, fields, steppers */
#define GR_TAB_H           26.0f               /* tabs inside a panel */
#define GR_PAD             12.0f               /* a panel's side margin */
#define GR_HOVER_IN_S      0.08f               /* hover fades in quickly and out a little slower */
#define GR_HOVER_OUT_S     0.16f

#endif
