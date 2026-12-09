#ifndef GR_CLOCK_H
#define GR_CLOCK_H

/* Time from the performance counter: the base for timing and for animations. */

#include "base/gr_base.h"

void    gr_clock_init(void);
int64_t gr_clock_ticks(void);
double  gr_clock_ticks_ms(int64_t ticks);   /* a span of ticks in milliseconds */
double  gr_clock_ms(void);                  /* since gr_clock_init */
double  gr_clock_process_ms(void);          /* since Windows created the process */

#endif
