#ifndef GR_FAULT_H
#define GR_FAULT_H

/* Containing faults. Greedy is made of components (the renderer, each panel, the file scanner, each
   device backend...). Work that belongs to a component runs inside a guard: if it crashes (an access
   violation, a division by zero, an illegal instruction), the guard returns false instead of the
   process dying, and the component is quarantined: nothing more of it runs until it is restarted.

   What this is and is not. It is a second line of defence, so that a live production can be finished; it
   is not isolation, because the component shares its memory with everything else. After a contained fault
   nothing proves the process's state is valid: what crashed may have written where it shouldn't first,
   left a structure half changed, or held a lock nobody will release. So, when one happens:
   - a crash inside Windows' own core (the heap, the loader) is never contained: those are the locks and
     structures everything needs, and going on would be a guess. The process ends, with its dump;
   - a minidump is written before recovering, the same as for a crash that ends the process;
   - the production as it was last saved is copied aside before anything is saved over it
     (scene/gr_studio), and the operator is told to restart when they can (the status bar).

   Real isolation is another process, and that is where code that isn't ours goes when it can: the sound
   codecs (media/gr_soundread), the ASIO driver (asio/, inside each program, which shares only a section
   with Greedy). What still runs in this process and isn't ours: the graphics driver, the video decoders
   and camera drivers (their frames stay on the card, in our device), and the image codecs.

   A guard costs a few stores (no system call), so it can wrap every job and every panel callback. */#include "base/gr_base.h"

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
int         gr_fault_contained(void);                 /* faults contained since the start: not zero, the state is suspect */
GrCompInfo  gr_comp_info(int comp);

typedef void (*GrGuardFn)(void* arg);
/* Runs fn(arg) for the component. False: it is quarantined (fn didn't run) or it crashed now. */
bool gr_guard(int comp, GrGuardFn fn, void* arg);

#endif
