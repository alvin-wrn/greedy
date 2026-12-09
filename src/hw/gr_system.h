#ifndef GR_SYSTEM_H
#define GR_SYSTEM_H

/* Memory, the version of Windows, and the power source (mains, battery, battery saver). */

#include "base/gr_base.h"

typedef struct GrSystem {
    uint64_t ram_total, ram_free;
    uint64_t large_page;            /* bytes; 0 = not available */
    uint32_t page;
    uint32_t os_major, os_minor, os_build;
    bool     battery;               /* there is one */
    bool     on_ac;
    bool     saver;                 /* battery saver is on */
    int      battery_pct;           /* -1 = unknown */
} GrSystem;

void gr_system_detect(GrSystem* s);
void gr_system_power(GrSystem* s);  /* power only: call it when Windows says it changed */

#endif
