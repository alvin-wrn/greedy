#ifndef GR_EVENTS_H
#define GR_EVENTS_H

/* The internal event system: components tell each other what happened without knowing each other.
   Any thread posts (no lock, no allocation: a lock-free queue), and events are delivered in order on
   the window's thread to whoever subscribed to that topic, or to every topic. Each event carries its
   time on the master clock and a sequence number, so a recorder subscribed to everything sees the
   session as a timeline: the base for automation, macros and replaying what an operator did.

   An event is small (two numbers and a pointer). Bigger data stays where it is and the event says
   where; a pointer must stay valid until delivered, or carry its own lifetime. */

#include "base/gr_mclock.h"
#include <windows.h>

enum {
    GR_EV_ANY = 0,              /* subscribe only: every topic */
    GR_EV_INCIDENT,             /* a = level, b = component */
    GR_EV_COMPONENT,            /* a = component, b = GrCompState */
    GR_EV_BUDGET_MISS,          /* a = budget id, b = misses in the last second */
    GR_EV_RESOURCE,             /* a = resource id, b = GrResChange */
    GR_EV_DEVICES,              /* a = kind of device list that changed */
    GR_EV_SCAN,                 /* a = scan id, b = 1 finished / 0 progress */
    GR_EV_LAYOUT,               /* the workspace layout changed (saved a little later) */
    GR_EV_COMMAND,              /* a = command id: what the operator did */
    GR_EV_PERF,                 /* the performance sampler has a new sample */
    GR_EV_TOPICS                /* more are added by components with gr_event_topic */
};

typedef struct GrEvent {
    uint32_t topic;
    uint32_t seq;
    GrTime   time;
    uint64_t a, b;
    void*    ptr;
} GrEvent;

typedef void (*GrEventFn)(void* ctx, const GrEvent* e);

/* The window that delivers: `msg` is posted to it when events wait (once per batch) */
bool     gr_events_start(HWND hwnd, UINT msg);
void     gr_events_stop(void);
uint32_t gr_event_topic(const char* name);                      /* a new topic for a component */
int      gr_event_subscribe(uint32_t topic, GrEventFn fn, void* ctx);
void     gr_event_unsubscribe(int id);
bool     gr_event_post(uint32_t topic, uint64_t a, uint64_t b, void* ptr);     /* any thread */
/* Events waiting (approximate): the window's watchdog dispatches them if their message was lost */
bool     gr_events_pending(void);
/* Worker threads, for an event that must not be lost (it carries work): with the queue full, tries again
   for up to max_ms (never on the window's thread: that is who empties the queue) */
bool     gr_event_post_retry(uint32_t topic, uint64_t a, uint64_t b, void* ptr, unsigned max_ms);
void     gr_events_dispatch(void);                              /* the window's thread, on `msg` */
uint64_t gr_events_posted(void);
uint64_t gr_events_dropped(void);

#endif
