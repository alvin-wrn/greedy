#ifndef GR_INCIDENT_H
#define GR_INCIDENT_H

/* The structured incident log: what went wrong (or worth knowing) during a session, in a form that can
   be searched after a twelve-hour broadcast. Every incident has a time on the master clock and on the
   wall clock, a level, the component, a stable code ("audio.dropout", "scan.access_denied") and a
   message. They go to incidents.jsonl (one JSON object per line, kept across sessions, each session
   with its id) and to the text log.

   Recording one never blocks: the record goes into a lock-free queue and a low-priority thread writes
   it, so real-time threads may report too. Repeats of the same code from the same component within a
   second are folded into one line with a count, so a fault that repeats can't flood the disk. */

#include "base/gr_mclock.h"

typedef enum GrIncLevel { GR_INC_INFO, GR_INC_WARN, GR_INC_ERROR, GR_INC_FAULT, GR_INC_LEVELS } GrIncLevel;

typedef struct GrIncident {
    GrTime     time;                 /* master clock */
    int64_t    wall;                 /* UTC, 100 ns since 1601 */
    uint32_t   seq;
    uint8_t    level;
    uint16_t   comp;
    uint32_t   repeats;              /* folded into this one */
    char       code[40];
    char       text[400];
} GrIncident;

bool gr_incident_open(const wchar_t* path);      /* starts the writer thread */
void gr_incident_close(void);                    /* writes what is queued, then stops */
void gr_incident(GrIncLevel level, int comp, const char* code, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
/* Totals by level since the start, and the latest incidents, newest first */
uint64_t gr_incident_total(GrIncLevel level);
int      gr_incident_recent(GrIncident* out, int n);
uint64_t gr_incident_dropped(void);              /* lost because the queue was full */

#endif
