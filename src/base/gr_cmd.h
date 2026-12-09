#ifndef GR_CMD_H
#define GR_CMD_H

/* Commands: every action Greedy can take, by name ("window.media_browser", "asio.bus.add"), apart from
   whatever shows it. Menus, shortcuts, panel buttons, automation and (later) remote control all run
   the same command, so the interface can change completely without touching what the actions do, and
   every action an operator takes is an event (GR_EV_COMMAND) a recorder can replay.

   A command has a handler, and may say whether it is available now and whether it is "on" (a panel
   that is open, an option that is set); views ask instead of keeping their own copy. */

#include "base/gr_base.h"

typedef struct GrCmdDef {
    const char*    name;             /* stable id: used in settings, shortcuts and automation */
    const wchar_t* label;            /* for menus and tooltips */
    const wchar_t* keys;             /* shown next to the label: "Ctrl+Shift+M" */
    unsigned       vk;               /* the shortcut, if any: virtual key ... */
    bool           ctrl, shift, alt; /* ... and modifiers */
    void (*run)(void* ctx, int64_t arg);
    bool (*enabled)(void* ctx);       /* NULL: always */
    bool (*checked)(void* ctx);       /* NULL: never */
    void*          ctx;
} GrCmdDef;

int  gr_cmd_add(const GrCmdDef* def);            /* returns its id (>0); the same name replaces it */
int  gr_cmd_find(const char* name);              /* 0: none */
const GrCmdDef* gr_cmd_get(int id);
bool gr_cmd_run(int id, int64_t arg);            /* false: unknown or unavailable */
bool gr_cmd_run_name(const char* name, int64_t arg);
bool gr_cmd_enabled(int id);
bool gr_cmd_checked(int id);
/* The command bound to a key, or 0 */
int  gr_cmd_for_key(unsigned vk, bool ctrl, bool shift, bool alt);
void gr_cmd_free(void);

#endif
