#ifndef GR_SETTINGS_H
#define GR_SETTINGS_H

/* Persistent interface settings: where every panel is, its size, the window, and what each panel was
   showing, so each workstation opens the way its operator left it.

   Settings live in workspaces: %APPDATA%\Greedy\workspaces\<name>.ini, "default" unless the command
   line says -workspace <name>. A studio can keep one per position (playout, ingest, edit) and the same
   machine can open any of them. The file is UTF-8 "key = value" lines, readable and editable by hand.
   It is written whole to a temporary file and then swapped in, so a crash or power cut during a save
   leaves the previous file, never half of one. Saves are batched: a change marks the settings dirty
   and the app writes them a moment later, and on exit. */

#include "base/gr_base.h"
#include <windows.h>

bool        gr_settings_open(const wchar_t* workspace);   /* loads it if it exists */
bool        gr_settings_save(void);                        /* now; false: couldn't write */
void        gr_settings_close(void);
bool        gr_settings_dirty(void);
const wchar_t* gr_settings_path(void);
const wchar_t* gr_settings_workspace(void);

/* Keys are ASCII, dotted: "panel.media.open" */
int         gr_set_int(const char* key, int def);
double      gr_set_num(const char* key, double def);
bool        gr_set_bool(const char* key, bool def);
const wchar_t* gr_set_str(const char* key, const wchar_t* def);  /* valid until the key changes */
bool        gr_set_rect(const char* key, RECT* out);           /* "left top right bottom" */
void        gr_put_int(const char* key, int v);
void        gr_put_num(const char* key, double v);
void        gr_put_bool(const char* key, bool v);
void        gr_put_str(const char* key, const wchar_t* v);
void        gr_put_rect(const char* key, const RECT* r);

#endif
