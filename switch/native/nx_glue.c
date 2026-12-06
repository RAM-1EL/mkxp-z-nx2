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

/* Memory for nx_trace.rb's perf lines (leaks over a long session): bytes
 * malloc has handed out (mallinfo), and the process's total. The system's
 * own "used" counts the whole heap newlib reserves at startup, so it read
 * 9116 of 9120 MB from the first frame. Read-only queries. */
#include <malloc.h>
int nx2_mem_info(unsigned long long *used, unsigned long long *total)
{
	u64 t = 0;
	if (R_FAILED(svcGetInfo(&t, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)))
		return -1;
	struct mallinfo mi = mallinfo();
	*used = (unsigned long long)mi.uordblks;
	*total = t;
	return 0;
}
