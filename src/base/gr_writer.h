#ifndef GR_WRITER_H
#define GR_WRITER_H

/* Files written whole, away from the interface: the caller hands over a buffer and goes on.

   Writing safely means a temporary file, a flush to the disk and a rename, which can take from a
   millisecond to seconds (a busy disk, an antivirus, a synced folder). One thread does it, in order.
   A file asked again before its turn is written once, with the newest contents. */

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

bool gr_writer_start(void);
/* Waits up to timeout_ms for what is queued to be written, then stops */
void gr_writer_stop(unsigned timeout_ms);
/* Takes `data` (malloc'd; freed by the writer, also on failure). False: not queued (data freed). */
bool gr_writer_put(const wchar_t* path, char* data, size_t n);
/* Waits up to timeout_ms for the queue to be empty; true if it is */
bool gr_writer_flush(unsigned timeout_ms);
/* Writes that failed since start */
unsigned gr_writer_failures(void);

#endif
