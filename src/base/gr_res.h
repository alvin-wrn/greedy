#ifndef GR_RES_H
#define GR_RES_H

/* Central resource management: one registry of everything Greedy can open or holds (audio endpoints,
   ASIO drivers and Greedy's own buses, screens, windows, cameras, cards) and of who is using it.

   - Each resource has a stable id: the same device keeps the same id while the app runs, even if it is
     unplugged and comes back, so whatever refers to it (a route, a panel row) doesn't break.
   - Opening goes through acquire: shared or exclusive. Two components can't both take a device
     exclusively, and a component learns why it can't ("in exclusive use by ...") before touching the
     driver, instead of a cryptic driver error or two streams fighting over one device.
   - Enumerators publish what they find (begin / publish... / end per kind); anything not published again
     is marked absent, not forgotten. Every change is an event (GR_EV_RESOURCE) for whoever lists them.
   - Memory is accounted per component, so the heavy users are known.

   Lists are read as snapshots (a copy under a shared lock): readers never hold the registry. */

#include "base/gr_base.h"

typedef enum GrResKind {
    GR_RES_AUDIO_IN,            /* WASAPI capture endpoints */
    GR_RES_AUDIO_OUT,           /* WASAPI render endpoints */
    GR_RES_AUDIO_LOOPBACK,      /* what a render endpoint plays (system loopback) */
    GR_RES_APP_LOOPBACK,        /* what one application plays (process loopback) */
    GR_RES_ASIO,                /* ASIO drivers installed */
    GR_RES_ASIO_BUS,            /* Greedy's own ASIO buses */
    GR_RES_DISPLAY,             /* screens */
    GR_RES_WINDOW,              /* application windows that can be captured */
    GR_RES_CAMERA,              /* video capture devices */
    GR_RES_GPU,
    GR_RES_KINDS
} GrResKind;

typedef enum GrResChange { GR_RES_ADDED, GR_RES_REMOVED, GR_RES_CHANGED, GR_RES_ACQUIRED, GR_RES_RELEASED } GrResChange;

typedef uint32_t GrResId;       /* 0 = none */

typedef struct GrResInfo {
    GrResId   id;
    GrResKind kind;
    bool      present;
    bool      is_default;       /* the system's default of its kind */
    uint16_t  users;
    int       exclusive;        /* the component holding it exclusively, -1 = none */
    uint32_t  in_ch, out_ch, rate;
    uint32_t  state;            /* kind-specific (a device state, a bus's flags) */
    uint64_t  ext;              /* kind-specific: a process id, a window handle, a monitor handle */
    wchar_t   key[200];         /* what identifies it to its API: an endpoint id, a CLSID, a path */
    wchar_t   name[96];
    wchar_t   detail[96];       /* a second line: the driver, the process, the resolution */
} GrResInfo;

void      gr_res_init(void);
void      gr_res_free(void);
/* Enumeration of one kind: everything published between begin and end is present, the rest absent */
void      gr_res_begin(GrResKind kind);
GrResId   gr_res_publish(const GrResInfo* info);       /* by kind and key; returns its stable id */
void      gr_res_end(GrResKind kind);
bool      gr_res_get(GrResId id, GrResInfo* out);
/* The present resources of a kind, in the order they were first seen; returns how many there are
   (may be more than cap). absent: include those not present now. */
int       gr_res_list(GrResKind kind, GrResInfo* out, int cap, bool absent);
uint32_t  gr_res_version(void);                        /* changes whenever anything does */

/* Using a resource. False: refused, and why (who holds it). */
bool      gr_res_acquire(GrResId id, int comp, bool exclusive, wchar_t* why, int why_cap);
void      gr_res_release(GrResId id, int comp, bool exclusive);

/* Memory a component holds (bytes; negative to give back) */
void      gr_res_mem(int comp, int64_t delta);
int64_t   gr_res_mem_of(int comp);

#endif
