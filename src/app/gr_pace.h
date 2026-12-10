#ifndef GR_PACE_H
#define GR_PACE_H

/* When a window may draw its next frame, told by a message instead of a wait.

   A swap chain's frame latency object is signalled when the screen can take one more frame. Waiting
   for it in the message loop stops working as soon as Windows runs a loop of its own on the same
   thread: moving or sizing a window, a menu, a file dialog, a drag. Those loops still dispatch
   posted messages, so the wait is done by the system thread pool instead and its end is posted to
   the window: the window draws inside any loop, at the screen's pace, and the thread never waits. */

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

#define WM_GR_FRAME (WM_APP + 40)       /* wParam: the window's own id; lParam: the pacer's generation */
#define WM_GR_DRAW  (WM_APP + 41)       /* the window holds a frame already and has something to draw */
#define WM_GR_GPU   (WM_APP + 43)       /* the card caught up (gr_device_behind): held frames can be drawn */
#define WM_GR_RETRY (WM_APP + 42)       /* the card caught up: a present it refused can be made now */

typedef struct GrPace {
    PTP_WAIT      wait;
    HANDLE        object;               /* the swap chain's waitable (not owned) */
    HWND          hwnd;
    WPARAM        id;
    volatile LONG gen;                  /* a message of an older generation is stale */
    volatile LONG took;                 /* the pool took the frame and posted it */
    bool          armed;
    PTP_WAIT      retry;                /* for the swap chain's retry event (see gr_swapchain.h) */
    bool          retry_armed;
    volatile LONG lost, retry_lost;     /* a message the full queue refused (the watchdog recovers it) */
} GrPace;

bool gr_pace_init(GrPace* p, HWND hwnd, WPARAM id);
void gr_pace_free(GrPace* p);
/* The object waited for; NULL: none (the swap chain went). Cancels a wait in progress. */
void gr_pace_bind(GrPace* p, HANDLE object);
/* Wait for the next frame; the window gets WM_GR_FRAME when it may draw. False: nothing to wait on. */
bool gr_pace_arm(GrPace* p);
/* Stops a wait. True: the frame had been taken already (its message is now stale): it is the caller's. */
bool gr_pace_cancel(GrPace* p);
/* A WM_GR_FRAME of this pacer: true if current (the frame is the window's now) */
bool gr_pace_take(GrPace* p, LPARAM lp);
/* WM_GR_RETRY is posted once event is set (a refused present: gr_swap_retry then) */
bool gr_pace_retry_on(GrPace* p, HANDLE event);
void gr_pace_retry_off(GrPace* p);

/* Messages sent from other threads are handled before any posted one, frame messages included: a flood
   of them (another program, an accessibility tool, ten things dragged at once) would hold every frame
   back. Window procedures call gr_pace_sent() on each message; inside such a flood (never more than
   every few milliseconds, never while a frame is being drawn) the starve hook draws what is overdue. */
extern void (*g_gr_starve)(int64_t now);
extern int  g_gr_drawing;                /* a frame is being drawn on this thread */
void gr_pace_sent(void);

#endif
