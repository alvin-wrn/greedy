#ifndef GR_SIGNALS_H
#define GR_SIGNALS_H

/* What sets a task off from outside: keys of the keyboard, and the buttons of any other device Windows sees
   (pedals, macro pads, gamepads, media keys: raw input) or that speaks MIDI. A signal is told to whoever
   uses them; while one is being chosen, the next one goes to whoever asked instead.

   Keyboard keys count only in Greedy's own windows and never while a text is being written; devices count
   always. MIDI inputs are opened only while a task uses one or a signal is being chosen: some drivers let a
   single program at a time have them. Everything here runs on the interface's thread but MIDI, whose inputs a
   thread of its own opens (drivers can take seconds) and whose messages come posted. */

#include "scene/gr_scene.h"
#include <windows.h>

/* msg: the window message MIDI comes in by. heard: a signal came; true if it did something. used: does
   anything wait for signals of this kind */
void  gr_signals_start(HWND hwnd, UINT msg, bool (*heard)(void* ctx, const GrSignal* s), bool (*used)(void* ctx, uint32_t kind), void* ctx);
void  gr_signals_stop(void);
void  gr_signals_tick(void);                          /* now and then: MIDI inputs opened or let go */
/* The next signal goes to fn (NULL: to whoever uses them, as always). Esc gives it NULL: none wanted */
void  gr_signals_capture(void (*fn)(void* ctx, const GrSignal* s), void* ctx);
/* A key went down in one of Greedy's windows; true: it was a signal, nothing else should use it */
bool  gr_signals_key(UINT vk, bool typing);
void  gr_signals_input(HRAWINPUT in);                 /* WM_INPUT */
void  gr_signals_midi(WPARAM wp, LPARAM lp);          /* the message given to start (lp: only that how many inputs there are changed) */
void  gr_signals_devices_changed(void);
/* For people: "Listening to 2 devices and 1 MIDI input" */
const wchar_t* gr_signals_devices(void);
void  gr_signal_key_text(UINT vk, uint32_t mods, wchar_t* out, int cap);

#endif
