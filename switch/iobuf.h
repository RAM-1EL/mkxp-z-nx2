/* mkxp-z NX: read buffering for the core's read-only files (iobuf.c). */
#pragma once
#include <stdint.h>

/* Real reads done, bytes read and time spent (in iobuf_clock units), for the
 * log; the frontend resets them. iobuf_clock is set by the frontend. */
extern uint64_t iobuf_reads, iobuf_bytes, iobuf_ticks;
extern uint64_t (*iobuf_clock)(void);
/* Called with the path of each file opened for writing (NX2: drops the
 * decoded image cache when a file under Graphics/ changes), or NULL. */
extern void (*iobuf_write_open)(const char *path);
