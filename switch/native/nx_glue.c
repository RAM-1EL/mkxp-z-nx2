/* Switch native: symbols that mkxp-z's patched subprojects expect from the
 * libretro core (src/core.cpp). PhysFS falls back to POSIX file access when
 * mkxp_vfs.required_interface_version < 3; mpg123 logs to stderr. */
#include <stdarg.h>
#include <stdio.h>
#include <libretro.h>

struct retro_vfs_interface_info mkxp_vfs = {0, NULL};
int mkxp_physfs_allow_duplicates = 0;

static void nx_log_printf(enum retro_log_level level, const char *fmt, ...)
{
	if (level < RETRO_LOG_WARN)
		return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

retro_log_printf_t mkxp_retro_log_printf = nx_log_printf;

/* Progress marks in mkxp-err.log (kaiHEN shows only a generic crash screen),
 * with the calling thread's stack. */
#include <switch.h>
void nx_mark(const char *what)
{
	Thread *t = threadGetSelf();
	char here;
	fprintf(stderr, "[nx] %s (thread stack %zu KB, %zu KB used)\n", what,
	        t ? t->stack_sz / 1024 : 0,
	        t ? ((size_t)((char *)t->stack_mirror + t->stack_sz - &here)) / 1024 : 0);
}

/* FastLoad CPU boost while the game runs: Ruby code ran 39% faster with it
 * in the libretro build (ruby bench, December 2026). Only a clock setting for
 * this app: nothing is written to the system. */
void nx_cpu_boost(int on)
{
	Result rc = appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
	fprintf(stderr, "[nx] cpu boost %s: rc 0x%x\n", on ? "on" : "off", rc);
}

/* Memory for nx_trace.rb's perf lines (leaks over a long session): bytes of
 * the heap in use and its size. libounce's malloc is mimalloc, which
 * newlib's mallinfo does not see (it read 0), and the system's "used" counts
 * the whole heap from startup; libounce's heap.h reports mimalloc's heap
 * (free space is a lower bound, so "used" is slightly high). Read-only. */
#include <switch2/memory/heap.h>
int nx2_mem_info(unsigned long long *used, unsigned long long *total)
{
	u64 t = heapGetTotalSize(), f = heapGetFreeSize();
	if (!t)
		return -1;
	*used = t > f ? t - f : 0;
	*total = t;
	return 0;
}
