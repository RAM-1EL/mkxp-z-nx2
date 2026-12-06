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

/* Threads created without a core (SDL's, through pthread) all run on the
 * process's default core and never move: the event loop, the game thread
 * (Ruby and rendering) and SDL's audio thread (OpenAL mixes there) shared
 * one core, and sound crackled when the game was busy (battles). The game
 * thread and the audio thread now get their own cores when the process may
 * use them ("[nx] ... thread: core N" in mkxp-err.log). */
static int nx_default_core = -1;

static int nx_pick_core(int avoid1, int avoid2)
{
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
        return -1;
    for (int c = 0; c < 4; c++)
        if ((mask >> c & 1) && c != avoid1 && c != avoid2)
            return c;
    return -1;
}

static int nx_rgss_core = -1;

static void nx_move_thread(const char *what, int core)
{
    u64 mask = 0;
    svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    int was = (int)svcGetCurrentProcessorNumber();
    if (core < 0) {
        fprintf(stderr, "[nx] %s thread: stays on core %d (allowed cores 0x%llx)\n", what, was,
                (unsigned long long)mask);
        return;
    }
    Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    fprintf(stderr, "[nx] %s thread: core %d (was %d, allowed cores 0x%llx), rc 0x%x\n", what, core, was,
            (unsigned long long)mask, rc);
}

/* Called at the start of the game thread (main.cpp). */
void nx2_rgss_thread_core(void)
{
    nx_default_core = (int)svcGetCurrentProcessorNumber();
    nx_rgss_core = nx_pick_core(nx_default_core, -1);
    nx_move_thread("game", nx_rgss_core);
}

/* SDL_SetThreadPriority ends here: SDL's audio thread raises its own
 * priority when it starts, so that is where it is moved. */
Result __real_svcSetThreadPriority(Handle handle, u32 priority);
Result __wrap_svcSetThreadPriority(Handle handle, u32 priority)
{
    Result rc = __real_svcSetThreadPriority(handle, priority);
    if (handle == CUR_THREAD_HANDLE && nx_default_core >= 0) {
        char what[48];
        snprintf(what, sizeof what, "SDL priority %u", (unsigned)priority);
        int core = nx_pick_core(nx_default_core, nx_rgss_core);
        if (core < 0)
            core = nx_default_core;
        nx_move_thread(what, core);
    }
    return rc;
}
