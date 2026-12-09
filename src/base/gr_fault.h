#ifndef GR_FAULT_H
#define GR_FAULT_H

/* Fault isolation. Greedy is made of components (the renderer, each panel, the file scanner, each
   device backend...). Work that belongs to a component runs inside a guard: if it crashes (an access
   violation, a division by zero, an illegal instruction), the guard returns false instead of the
   process dying, the incident is recorded with the address and the code, and the component is
   quarantined: nothing more of it runs until it is restarted, because whatever it was doing may have
   left its own state half changed. The rest of the system goes on.

   Code that is not ours and may misbehave (third-party drivers and plugins) will run in helper
   processes; this guard is for our own components. A crash outside any guard writes a minidump and an
   incident before the process ends, so a long production that fails leaves evidence behind.

   A guard costs a few stores (no system call), so it can wrap every job and every panel callback. */

#include "base/gr_base.h"

#define GR_COMP_CORE 0                       /* the process itself: never quarantined */

typedef enum GrCompState { GR_COMP_OK, GR_COMP_FAULTED, GR_COMP_STOPPED } GrCompState;

typedef struct GrCompInfo {
    char        name[32];
    GrCompState state;
    uint32_t    faults;                      /* since the start */
    uint32_t    code;                        /* the last exception code */
    uintptr_t   address;                     /* where it happened (module offset in the incident) */
} GrCompInfo;

void        gr_fault_init(const wchar_t* dump_dir);    /* the process-wide handlers */
int         gr_comp_register(const char* name);       /* the same name returns the same id */
bool        gr_comp_ok(int comp);
void        gr_comp_restart(int comp);                /* a quarantined component may run again */
void        gr_comp_stop(int comp);
int         gr_comp_count(void);
GrCompInfo  gr_comp_info(int comp);

typedef void (*GrGuardFn)(void* arg);
/* Runs fn(arg) for the component. False: it is quarantined (fn didn't run) or it crashed now. */
bool gr_guard(int comp, GrGuardFn fn, void* arg);

#endif
