#ifndef GR_LOG_H
#define GR_LOG_H

/* A text log next to greedy.exe (greedy.log, new on every start) and in the debugger.
   Each line starts with the milliseconds since start. Safe from any thread. */

#include "base/gr_base.h"

void gr_log_open(const wchar_t* path);
void gr_log_close(void);
/* Writes what is waiting now (lines are written by a thread of the log's own, a moment later) */
void gr_log_flush(void);
void gr_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

/* UTF-16 to UTF-8 for the log; always terminated */
const char* gr_utf8(const wchar_t* s, char* buf, int cap);

#endif
