#ifndef GR_MENU_H
#define GR_MENU_H

/* The menu bar in the title bar (File, View, Window, Help) and its drop-down menus, drawn by Greedy
   like the rest of the interface. Mouse: click a title to open it, slide to the next one while open.
   Keyboard: Alt or Alt+letter opens a menu; arrows, Enter and Esc move, choose and close. */

#include "ui/gr_ui.h"

typedef struct GrMenuItem {
    const wchar_t* label;           /* NULL: a separator */
    const wchar_t* shortcut;        /* shown on the right, may be NULL */
    int            cmd;
} GrMenuItem;

typedef struct GrMenu {
    const wchar_t*    label;
    wchar_t           mnemonic;     /* Alt+this opens it, lower case */
    const GrMenuItem* items;
    int               count;
} GrMenu;

/* Whether a command can run now, and whether it shows a check mark */
typedef bool (*GrMenuStateFn)(void* ctx, int cmd, bool* checked);

typedef struct GrMenuBar {
    const GrMenu* menus;
    int           count;
    float*        x;                /* each title's area, from the last layout */
    float*        w;
    float         y, h, end;        /* end: right edge of the last title */
    int           hover;            /* title under the mouse, -1 */
    int           open;             /* open menu, -1 */
    int           hot;              /* highlighted item of the open menu, -1 */
    bool          keyboard;         /* opened from the keyboard: the first item is highlighted */
    GrRectF       drop;             /* the open menu's rectangle */
    float         item_h, sep_h, pad;
} GrMenuBar;

bool    gr_menubar_init(GrMenuBar* b, const GrMenu* menus, int count);
void    gr_menubar_free(GrMenuBar* b);
void    gr_menubar_layout(GrMenuBar* b, const GrUi* ui, float x, float y, float h);
int     gr_menubar_hit(const GrMenuBar* b, float x, float y);          /* title index, -1 */
GrRectF gr_menubar_rect(const GrMenuBar* b);                            /* all the titles */
void    gr_menubar_draw(const GrMenuBar* b, GrUi* ui);

void    gr_menu_open(GrMenuBar* b, const GrUi* ui, int index, bool keyboard, GrMenuStateFn st, void* ctx);
void    gr_menu_close(GrMenuBar* b);
int     gr_menu_hit(const GrMenuBar* b, float x, float y);             /* item index, -1 (separators too) */
void    gr_menu_draw(const GrMenuBar* b, GrUi* ui, GrMenuStateFn st, void* ctx);
GrRectF gr_menu_damage(const GrMenuBar* b, const GrUi* ui);            /* the open menu with its shadow */
/* Keys while a menu is open: returns the command chosen (Enter), 0 otherwise */
int     gr_menu_key(GrMenuBar* b, const GrUi* ui, UINT vk, GrMenuStateFn st, void* ctx);
int     gr_menu_find(const GrMenuBar* b, wchar_t mnemonic);            /* -1: none */

#endif
