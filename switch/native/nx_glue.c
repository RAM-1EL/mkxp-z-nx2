/* Switch native: symbols that mkxp-z's patched subprojects expect from the
 * libretro core (src/core.cpp). PhysFS falls back to POSIX file access when
 * mkxp_vfs.required_interface_version < 3; mpg123 logs to stderr. */
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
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
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	fprintf(stderr, "[nx] t=%.3f %s (thread stack %zu KB, %zu KB used)\n",
	        ts.tv_sec + ts.tv_nsec / 1e9, what,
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

/* Threads created without a core (cpuid -2: SDL's, through pthread) all
 * ran on the process's default core and never moved: the event loop, the
 * game thread (Ruby and rendering), SDL's audio thread (OpenAL mixes in it)
 * and the music decoders shared one core, and sound crackled when the game
 * was busy (Infinite Fusion's battles). Now the game thread keeps the
 * default core alone; the main thread and every other new thread go round
 * the other allowed cores ("[nx] thread ... core N" in mkxp-err.log). */
static int nx_default_core = -1;
static int nx_cores[8], nx_ncores, nx_next_core, nx_thread_logs;
/* The last other core is kept for the audio thread (nx2_audio_threads). */
static int nx_audio_core = -1, nx_rr_cores;
/* Threads created since startup (handles), to find the audio thread. */
static Handle nx_created[64];
static unsigned nx_created_n;

static void nx_cores_init(void)
{
    if (nx_default_core >= 0)
        return;
    nx_default_core = (int)svcGetCurrentProcessorNumber();
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
        mask = 0;
    for (int c = 0; c < 8; c++)
        if ((mask >> c & 1) && c != nx_default_core)
            nx_cores[nx_ncores++] = c;
    nx_rr_cores = nx_ncores;
    if (nx_ncores >= 2)
        nx_audio_core = nx_cores[--nx_rr_cores];
    fprintf(stderr, "[nx] cores: allowed 0x%llx, default %d, %d for helper threads, audio core %d\n",
            (unsigned long long)mask, nx_default_core, nx_rr_cores, nx_audio_core);
}

/* main(), first thing: the main thread (event loop) leaves the default core. */
void nx2_main_thread_core(void)
{
    nx_cores_init();
    if (!nx_ncores)
        return;
    int core = nx_cores[nx_next_core++ % nx_rr_cores];
    Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    fprintf(stderr, "[nx] main thread: core %d, rc 0x%x\n", core, rc);
}

/* Start of the game thread (main.cpp): back to the default core. */
void nx2_rgss_thread_core(void)
{
    nx_cores_init();
    int was = (int)svcGetCurrentProcessorNumber();
    Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, nx_default_core, 1u << nx_default_core);
    fprintf(stderr, "[nx] game thread: core %d (was %d), rc 0x%x\n", nx_default_core, was, rc);
}

Result __real_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack_mem, size_t stack_sz, int prio,
                           int cpuid);
Result __wrap_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack_mem, size_t stack_sz, int prio,
                           int cpuid)
{
    Result rc;
    /* Threads made through pthread / std::thread (theoraplay's movie decoder,
     * the movie audio thread) got the small default stack; decoding Vorbis
     * and Theora there could overflow it into other memory (Pocket Mirror:
     * random crashes right after its intro movie, a 2-argument method
     * reported as taking 0). At least 1 MB when the stack is ours to make. */
    if (!stack_mem && stack_sz < 0x100000) {
        if (nx_thread_logs < 24)
            fprintf(stderr, "[nx] thread stack %zu KB -> 1024 KB\n", stack_sz / 1024);
        stack_sz = 0x100000;
    }
    if (cpuid == -2 && nx_rr_cores) {
        int core = nx_cores[nx_next_core++ % nx_rr_cores];
        rc = __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, core);
        if (nx_thread_logs < 24) {
            nx_thread_logs++;
            fprintf(stderr, "[nx] thread (prio %d): core %d, rc 0x%x\n", prio, core, rc);
        }
        if (R_FAILED(rc))
            rc = __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
    } else
        rc = __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
    if (R_SUCCEEDED(rc) && t)
        nx_created[nx_created_n++ % 64] = t->handle;
    return rc;
}

/* Around alcOpenDevice (main.cpp): the threads it creates are SDL's audio
 * thread, where OpenAL mixes. They get the reserved core and a priority
 * above the other threads' (0x3B), so the mixing is never late. */
unsigned nx2_thread_count(void)
{
    return nx_created_n;
}

void nx2_audio_threads(unsigned since)
{
    for (unsigned i = since; i < nx_created_n && i < since + 64; i++) {
        Handle h = nx_created[i % 64];
        Result rc1 = nx_audio_core >= 0 ? svcSetThreadCoreMask(h, nx_audio_core, 1u << nx_audio_core) : 0;
        Result rc2 = svcSetThreadPriority(h, 0x2B);
        fprintf(stderr, "[nx] audio thread %u: core %d rc 0x%x, priority 0x2B rc 0x%x\n", i, nx_audio_core, rc1, rc2);
    }
    if (since == nx_created_n)
        fprintf(stderr, "[nx] audio: no thread created by alcOpenDevice\n");
}

/* Start of each music stream thread (alstream.cpp): the audio core and the
 * audio thread's priority, so the music is always decoded in time. */
void nx2_audio_thread_self(void)
{
    static int logs;
    Result rc1 = nx_audio_core >= 0 ? svcSetThreadCoreMask(CUR_THREAD_HANDLE, nx_audio_core, 1u << nx_audio_core) : 0;
    Result rc2 = svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2B);
    if (logs < 8) {
        logs++;
        fprintf(stderr, "[nx] stream thread: core %d rc 0x%x, priority rc 0x%x\n", nx_audio_core, rc1, rc2);
    }
}
