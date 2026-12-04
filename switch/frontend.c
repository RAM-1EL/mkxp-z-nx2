/*
 * mkxp-z NX: a small libretro frontend for the Switch 2 (kaiHEN + libounce).
 *
 * It links the mkxp-z libretro core statically, lists the games in
 * sdmc:/mkxp/games/ and runs the chosen one with SDL2 (window, input, audio)
 * and OpenGL ES 3 (OunceVK). Everything it writes stays on the SD card, under
 * sdmc:/mkxp/.
 *
 *   sdmc:/mkxp/games/<game>/Game.ini   one folder per game (or a .mkxpz/.zip)
 *   sdmc:/mkxp/system/mkxp-z/RTP/      RTPs, as in the core's documentation
 *   sdmc:/mkxp/saves/                  the core's save directory
 *   sdmc:/mkxp/options.ini             core option overrides: key = value
 *   sdmc:/mkxp/mkxp.log                the core's and this frontend's log
 *   sdmc:/mkxp/mkxp-prev.log           the log of the run before
 *
 * Hold + and - together for a second and a half to quit.
 */
#include <errno.h>
#include <switch.h>

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <GLES3/gl3.h>

#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "libretro.h"
#include "iobuf.h"
#include "nx_trace_rb.h" /* nx_trace_rb, nx_trace_rb_len */
#include "nx_compat_rb.h" /* nx_compat_rb, nx_compat_rb_len */
#include "nx_profile_rb.h" /* nx_profile_rb, nx_profile_rb_len */

#define ROOT_DIR "sdmc:/mkxp"
#define GAMES_DIR ROOT_DIR "/games"
#define SYSTEM_DIR ROOT_DIR "/system"
#define SAVES_DIR ROOT_DIR "/saves"
#define OPTIONS_FILE ROOT_DIR "/options.ini"
#define LOG_FILE ROOT_DIR "/mkxp.log"

#define MAIN_STACK_SIZE (16 * 1024 * 1024)
#define QUIT_HOLD_MS 1500

/* ------------------------------------------------------------------ log -- */

static FILE *log_file;
/* The core logs every WASI call at debug level: tens of thousands of lines
 * while a game starts, which crawls on the SD card. Debug lines are only kept
 * with "frontend_log_level = debug" in options.ini. */
static enum retro_log_level log_min_level = RETRO_LOG_INFO;

static void log_vprintf(const char *prefix, bool flush, const char *fmt, va_list ap) {
    if (!log_file) return;
    fputs(prefix, log_file);
    vfprintf(log_file, fmt, ap);
    /* A crash only shows the generic error screen: what led to it must be on
     * the card, so warnings and errors are written at once. */
    if (flush) fflush(log_file);
}

static void fe_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vprintf("[frontend] ", true, fmt, ap);
    va_end(ap);
}

static void core_log(enum retro_log_level level, const char *fmt, ...) {
    static const char *const names[] = {"[debug] ", "[info] ", "[warn] ", "[error] "};
    if (level < log_min_level) return;
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(level <= RETRO_LOG_ERROR ? names[level] : "[core] ", level >= RETRO_LOG_INFO, fmt, ap);
    va_end(ap);
}

/* ---------------------------------------------------------- core options -- */

#define MAX_OPTIONS 256

static struct { char *key; char *value; } options[MAX_OPTIONS];
static int num_options;

static int option_index(const char *key) {
    for (int i = 0; i < num_options; i++)
        if (!strcmp(options[i].key, key)) return i;
    return -1;
}

static void option_set(const char *key, const char *value, bool override) {
    int i = option_index(key);
    if (i >= 0) {
        if (!override) return;
        free(options[i].value);
        options[i].value = strdup(value);
        return;
    }
    if (num_options == MAX_OPTIONS) return;
    options[num_options].key = strdup(key);
    options[num_options].value = strdup(value);
    num_options++;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* The user's overrides are read first; the core's defaults never replace them. */
/* frontend_vsync = on | off | adaptive (default): adaptive waits for the
 * screen's refresh only while the game keeps up with 60 fps. */
enum { VSYNC_ADAPTIVE, VSYNC_ON, VSYNC_OFF, VSYNC_GAME };
/* game (default): no vsync wait, one frame every 1/frame_rate s of the game
 * (RPG Maker XP games run at 40 fps: 40 on a 60 Hz screen made frames
 * alternate 16 and 33 ms, and late frames dropped the game to ~27 fps). */
static int vsync_mode = VSYNC_GAME;
static bool gpu_timing;
static bool trace_on;
/* frontend_compat = on (default) | off: the Ruby 1.8 compatibility preload
 * (switch/nx_compat.rb). */
static bool compat_on = true;
/* frontend_profile = on: switch/nx_profile.rb, the time of the game's
 * per-frame Ruby methods in the log every 200 frames. */
static bool profile_on;
/* frontend_filter = sharp (default) | linear | nearest: how the game frame
 * is scaled to the screen. sharp: whole pixels, blended only on their edges. */
enum { FILTER_SHARP, FILTER_LINEAR, FILTER_NEAREST };
static int filter_mode = FILTER_SHARP;
/* frontend_cpu_boost = always (default) | loading | off: the system's
 * FastLoad mode (higher CPU clock, GPU at its minimum, which 640x480 2D
 * does not mind). The game's Ruby is CPU-bound: the boost made it 39%
 * faster on a Switch 2 (cpu bench), while its frames outdoors (30-46 ms)
 * stay under the 50 ms that turn on "loading", which then turns it off
 * after 3 s of normal frames. Runtime only: back to normal on exit. */
enum { BOOST_LOADING, BOOST_ALWAYS, BOOST_OFF };
static int boost_mode = BOOST_ALWAYS;
static bool boost_on;

static void cpu_boost(bool on) {
    if (on == boost_on) return;
    Result rc = appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
    static int logged;
    if (logged < 4) {
        fe_log("cpu boost %s: rc 0x%x (applet type %d)\n", on ? "on" : "off", rc, appletGetAppletType());
        logged++;
    }
    if (R_SUCCEEDED(rc)) boost_on = on;
    else boost_mode = BOOST_OFF;
}
/* A fixed integer loop, in ms: run with the boost off and on at game start,
 * it shows whether FastLoad raises the CPU clock on this console. */
static double cpu_bench_ms(void) {
    u64 t0 = armGetSystemTick();
    volatile uint32_t x = 1;
    for (uint32_t i = 0; i < 30000000u; i++) x = x * 1664525u + 1013904223u;
    return armTicksToNs(armGetSystemTick() - t0) / 1e6;
}

static void cpu_bench(void) {
    bool was = boost_on;
    cpu_boost(false);
    double normal = cpu_bench_ms();
    cpu_boost(true);
    svcSleepThread(50000000); /* let the clock change settle */
    double boosted = cpu_bench_ms();
    cpu_boost(was);
    fe_log("cpu bench: %.1f ms normal, %.1f ms with FastLoad boost (%.0f%% faster)\n", normal, boosted,
           boosted > 0 ? (normal / boosted - 1) * 100 : 0);
}

static char trace_after[128];

/* Files the core reads through PhysFS
 * (-Wl,--wrap=PHYSFS_openRead,PHYSFS_readBytes,PHYSFS_close): the heartbeat
 * lists the files most read since the previous one (opens, bytes, time in
 * PhysFS, which includes the zip reader's work). With frontend_trace = on,
 * each file is also logged when closed if over 256 KB were read. */
typedef struct PHYSFS_File PHYSFS_File;
PHYSFS_File *__real_PHYSFS_openRead(const char *name);
int64_t __real_PHYSFS_readBytes(PHYSFS_File *f, void *buf, uint64_t n);
int __real_PHYSFS_close(PHYSFS_File *f);

#define FS_TRACE_SLOTS 256
static struct fs_trace {
    PHYSFS_File *f;
    char name[160];
    uint64_t bytes, reads, ticks;
    int stat;
} fs_traces[FS_TRACE_SLOTS];
static Mutex fs_trace_lock;

#define FS_STATS 64
static struct fs_stat {
    char name[160];
    uint64_t opens, bytes, ticks;
} fs_stats[FS_STATS];
static int num_fs_stats;

/* The entry for name, under fs_trace_lock; the last one when the table is full. */
static int fs_stat_of(const char *name) {
    for (int i = 0; i < num_fs_stats; i++)
        if (!strcmp(fs_stats[i].name, name)) return i;
    if (num_fs_stats == FS_STATS) {
        snprintf(fs_stats[FS_STATS - 1].name, sizeof fs_stats->name, "(other files)");
        return FS_STATS - 1;
    }
    snprintf(fs_stats[num_fs_stats].name, sizeof fs_stats->name, "%s", name);
    return num_fs_stats++;
}

/* Logs the files most read since the last call, and starts again. */
static void fs_stats_report(void) {
    mutexLock(&fs_trace_lock);
    char line[1024];
    int len = 0;
    for (int k = 0; k < 5; k++) {
        int best = -1;
        for (int i = 0; i < num_fs_stats; i++)
            if (fs_stats[i].opens && (best < 0 || fs_stats[i].bytes > fs_stats[best].bytes)) best = i;
        if (best < 0) break;
        struct fs_stat *st = &fs_stats[best];
        int n = snprintf(line + len, sizeof line - len, "%s%s x%llu %llu KB %.0f ms", k ? "; " : "", st->name,
                         (unsigned long long)st->opens, (unsigned long long)(st->bytes >> 10),
                         armTicksToNs(st->ticks) / 1e6);
        if (n < 0 || n >= (int)(sizeof line - len)) break;
        len += n;
        st->opens = 0;
    }
    /* Start again with only the files still open. */
    num_fs_stats = 0;
    for (int i = 0; i < FS_TRACE_SLOTS; i++)
        if (fs_traces[i].f) fs_traces[i].stat = fs_stat_of(fs_traces[i].name);
    for (int i = 0; i < num_fs_stats; i++) fs_stats[i].opens = fs_stats[i].bytes = fs_stats[i].ticks = 0;
    mutexUnlock(&fs_trace_lock);
    if (len) fe_log("files read: %s\n", line);
}

PHYSFS_File *__wrap_PHYSFS_openRead(const char *name) {
    PHYSFS_File *f = __real_PHYSFS_openRead(name);
    if (f) {
        mutexLock(&fs_trace_lock);
        int st = fs_stat_of(name);
        fs_stats[st].opens++;
        for (int i = 0; i < FS_TRACE_SLOTS; i++)
            if (!fs_traces[i].f) {
                fs_traces[i].f = f;
                snprintf(fs_traces[i].name, sizeof fs_traces[i].name, "%s", name);
                fs_traces[i].bytes = fs_traces[i].reads = fs_traces[i].ticks = 0;
                fs_traces[i].stat = st;
                break;
            }
        mutexUnlock(&fs_trace_lock);
    }
    return f;
}

int64_t __wrap_PHYSFS_readBytes(PHYSFS_File *f, void *buf, uint64_t n) {
    u64 t0 = armGetSystemTick();
    int64_t r = __real_PHYSFS_readBytes(f, buf, n);
    u64 dt = armGetSystemTick() - t0;
    mutexLock(&fs_trace_lock);
    for (int i = 0; i < FS_TRACE_SLOTS; i++)
        if (fs_traces[i].f == f) {
            if (r > 0) fs_stats[fs_traces[i].stat].bytes += r;
            fs_stats[fs_traces[i].stat].ticks += dt;
            if (r > 0 && trace_on) {
                /* Files kept open (fonts, music) are never closed: log as they go. */
                if ((fs_traces[i].bytes >> 22) != ((fs_traces[i].bytes + r) >> 22))
                    fe_log("trace: reading %s: %llu MB so far\n", fs_traces[i].name,
                           (unsigned long long)((fs_traces[i].bytes + r) >> 20));
                fs_traces[i].bytes += r;
            }
            fs_traces[i].reads++;
            fs_traces[i].ticks += dt;
            break;
        }
    mutexUnlock(&fs_trace_lock);
    return r;
}

int __wrap_PHYSFS_close(PHYSFS_File *f) {
    {
        mutexLock(&fs_trace_lock);
        for (int i = 0; i < FS_TRACE_SLOTS; i++)
            if (fs_traces[i].f == f) {
                if (trace_on && fs_traces[i].bytes >= 256 * 1024)
                    fe_log("trace: read %s: %llu KB in %llu reads, %.0f ms\n", fs_traces[i].name,
                           (unsigned long long)(fs_traces[i].bytes >> 10), (unsigned long long)fs_traces[i].reads,
                           armTicksToNs(fs_traces[i].ticks) / 1e6);
                fs_traces[i].f = NULL;
                break;
            }
        mutexUnlock(&fs_trace_lock);
    }
    return __real_PHYSFS_close(f);
}

/* Preload scripts of ours, run by the core before the game's scripts: each is
 * written where the core looks for user preloads and enabled with its core
 * option (mkxp-z_preload-<hex of the file name>); when off, the file stays
 * but is disabled.
 * frontend_trace = on: switch/nx_trace.rb, whose lines go to the log.
 * frontend_compat = on (default): switch/nx_compat.rb, Ruby 1.8 fixes.
 * frontend_profile = on: switch/nx_profile.rb, per-frame Ruby timings. */
#define PRELOAD_DIR SYSTEM_DIR "/mkxp-z/Scripts/Preload"

static void setup_preload(const char *name, bool on, const char *prefix, const unsigned char *data, unsigned len) {
    char key[96] = "mkxp-z_preload-";
    static const char hex[] = "0123456789abcdef";
    for (const char *c = name; *c && strlen(key) + 3 < sizeof key; c++) {
        size_t n = strlen(key);
        key[n] = hex[(unsigned char)*c / 16];
        key[n + 1] = hex[(unsigned char)*c % 16];
        key[n + 2] = 0;
    }
    if (on) {
        char path[256];
        mkdir(SYSTEM_DIR "/mkxp-z", 0777);
        mkdir(SYSTEM_DIR "/mkxp-z/Scripts", 0777);
        mkdir(PRELOAD_DIR, 0777);
        snprintf(path, sizeof path, "%s/%s", PRELOAD_DIR, name);
        FILE *f = fopen(path, "wb");
        if (f) {
            if (prefix) fputs(prefix, f);
            fwrite(data, 1, len, f);
            fclose(f);
        }
        fe_log("preload %s: on (%s)\n", name, f ? "script written" : "could not write the script");
    }
    option_set(key, on ? "enabled" : "disabled", true);
}

static void setup_preloads(void) {
    /* frontend_trace_after = <part of an image name>: every engine call is
     * logged once the game loads that image. */
    char prefix[160] = "NX_TRACE_AFTER = \"";
    for (const char *c = trace_after; *c && strlen(prefix) + 4 < sizeof prefix; c++)
        if (*c != '"' && *c != '\\' && *c != '#') {
            size_t n = strlen(prefix);
            prefix[n] = *c;
            prefix[n + 1] = 0;
        }
    strcat(prefix, "\"\n");
    setup_preload("nx_trace.rb", trace_on, prefix, nx_trace_rb, nx_trace_rb_len);
    setup_preload("nx_compat.rb", compat_on, NULL, nx_compat_rb, nx_compat_rb_len);
    setup_preload("nx_profile.rb", profile_on, NULL, nx_profile_rb, nx_profile_rb_len);
}

static void load_option_overrides(void) {
    /* Our defaults, before the user's: skip drawing frames when the game
     * runs late (the core's frameskip). */
    option_set("mkxp-z_frameSkip", "enabled", true);
    FILE *f = fopen(OPTIONS_FILE, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (!*s || *s == '#' || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *value = trim(eq + 1);
        size_t n = strlen(value);
        if (n >= 2 && value[0] == '"' && value[n - 1] == '"') {
            value[n - 1] = 0;
            value++;
        }
        char *key = trim(s);
        fe_log("option override: %s = %s\n", key, value);
        if (!strcmp(key, "frontend_log_level")) {
            log_min_level = !strcmp(value, "debug") ? RETRO_LOG_DEBUG
                          : !strcmp(value, "warn")  ? RETRO_LOG_WARN
                          : !strcmp(value, "error") ? RETRO_LOG_ERROR
                                                    : RETRO_LOG_INFO;
            continue;
        }
        if (!strcmp(key, "frontend_cpu_boost")) {
            boost_mode = !strcmp(value, "loading") ? BOOST_LOADING : !strcmp(value, "off") ? BOOST_OFF : BOOST_ALWAYS;
            continue;
        }
        if (!strcmp(key, "frontend_trace_after")) {
            snprintf(trace_after, sizeof trace_after, "%s", value);
            continue;
        }
        if (!strcmp(key, "frontend_trace")) {
            trace_on = !strcmp(value, "on");
            continue;
        }
        if (!strcmp(key, "frontend_profile")) {
            profile_on = !strcmp(value, "on");
            continue;
        }
        if (!strcmp(key, "frontend_compat")) {
            compat_on = strcmp(value, "off") != 0;
            continue;
        }
        if (!strcmp(key, "frontend_filter")) {
            filter_mode = !strcmp(value, "linear") ? FILTER_LINEAR : !strcmp(value, "nearest") ? FILTER_NEAREST : FILTER_SHARP;
            continue;
        }
        if (!strcmp(key, "frontend_gpu_timing")) {
            gpu_timing = !strcmp(value, "on");
            continue;
        }
        if (!strcmp(key, "frontend_vsync")) {
            vsync_mode = !strcmp(value, "on")         ? VSYNC_ON
                       : !strcmp(value, "off")        ? VSYNC_OFF
                       : !strcmp(value, "adaptive")   ? VSYNC_ADAPTIVE
                                                      : VSYNC_GAME;
            continue;
        }
        option_set(key, value, true);
    }
    fclose(f);
}

/* ---------------------------------------------------------- crash report -- */
/* A native crash only shows kaiHEN's generic error screen. These write where
 * it happened to sdmc:/mkxp/crash.txt; "offset" is the address in
 * mkxp-z-nx.elf (aarch64-none-elf-addr2line -f -C -e mkxp-z-nx.elf <offset>). */
extern char __start__[], __rodata_start[];

static void crash_write_addr(FILE *f, const char *what, u64 addr) {
    u64 base = (u64)__start__, end = (u64)__rodata_start;
    if (addr >= base && addr < end)
        fprintf(f, "%s 0x%016llx offset 0x%llx\n", what, (unsigned long long)addr, (unsigned long long)(addr - base));
    else
        fprintf(f, "%s 0x%016llx (outside the program's code)\n", what, (unsigned long long)addr);
}

static u64 mem_used(void) {
    u64 v = 0;
    svcGetInfo(&v, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    return v;
}

static u64 mem_total(void) {
    u64 v = 0;
    svcGetInfo(&v, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    return v;
}

static void crash_report_mem(FILE *f) {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    fprintf(f, "memory used %llu MB of %llu MB\n", (unsigned long long)(used >> 20), (unsigned long long)(total >> 20));
}

u8 __nx_exception_stack[0x10000] __attribute__((aligned(16)));
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    FILE *f = fopen(ROOT_DIR "/crash.txt", "w");
    if (f) {
        fprintf(f, "mkxp-z NX crash: exception 0x%x, esr 0x%x, fault address 0x%llx, core %u\n", ctx->error_desc,
                ctx->esr, (unsigned long long)ctx->far.x, svcGetCurrentProcessorNumber());
        crash_write_addr(f, "pc", ctx->pc.x);
        crash_write_addr(f, "lr", ctx->lr.x);
        fprintf(f, "sp 0x%016llx fp 0x%016llx\n", (unsigned long long)ctx->sp.x, (unsigned long long)ctx->fp.x);
        /* Frame-pointer chain, then code addresses found on the stack. */
        u64 fp = ctx->fp.x;
        for (int i = 0; i < 24 && fp && !(fp & 7) && fp >= ctx->sp.x && fp - ctx->sp.x < 0x1000000; i++) {
            u64 *frame = (u64 *)fp;
            crash_write_addr(f, "frame", frame[1]);
            if (frame[0] <= fp) break;
            fp = frame[0];
        }
        u64 *stack = (u64 *)ctx->sp.x;
        for (int i = 0, n = 0; i < 2048 && n < 32; i++) {
            u64 v = stack[i];
            if (v >= (u64)__start__ && v < (u64)__rodata_start) {
                crash_write_addr(f, "stack", v);
                n++;
            }
        }
        for (int i = 0; i < 29; i++) fprintf(f, "x%d 0x%llx\n", i, (unsigned long long)ctx->cpu_gprs[i].x);
        crash_report_mem(f);
        fclose(f);
    }
    if (log_file) {
        fprintf(log_file, "[frontend] CRASH: exception 0x%x at pc offset 0x%llx, details in crash.txt\n",
                ctx->error_desc, (unsigned long long)(ctx->pc.x - (u64)__start__));
        fflush(log_file);
    }
}

/* abort() (failed allocation, assertion...) leaves no trace either. */
void __real_abort(void) __attribute__((noreturn));
void __wrap_abort(void) __attribute__((noreturn));
void __wrap_abort(void) {
    FILE *f = fopen(ROOT_DIR "/crash.txt", "w");
    if (f) {
        fprintf(f, "mkxp-z NX: abort() called\n");
        crash_write_addr(f, "called from", (u64)__builtin_extract_return_addr(__builtin_return_address(0)));
        crash_report_mem(f);
        fclose(f);
    }
    if (log_file) {
        fprintf(log_file, "[frontend] CRASH: abort() called, details in crash.txt\n");
        fflush(log_file);
    }
    __real_abort();
}

/* ------------------------------------------------------------ GL helpers -- */

static const char *const quad_vs =
    "#version 300 es\n"
    "layout(location = 0) in vec2 pos;\n"
    "layout(location = 1) in vec2 uv;\n"
    "out vec2 v_uv;\n"
    "void main() { v_uv = uv; gl_Position = vec4(pos, 0.0, 1.0); }\n";

static const char *const quad_fs =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D tex;\n"
    "uniform vec4 tint;\n"
    "out vec4 color;\n"
    "void main() { color = texture(tex, v_uv) * tint; }\n";

/* Sharp bilinear for the game frame: inside each source pixel the colour is
 * flat, and only a band one screen pixel wide at its edges is blended, so
 * pixels stay crisp at any non-integer scale without uneven widths. */
static const char *const sharp_fs =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D tex;\n"
    "uniform vec2 tex_size;\n" /* texture size in texels */
    "uniform vec2 scale;\n"    /* screen pixels per texel */
    "out vec4 color;\n"
    "void main() {\n"
    "    vec2 texel = v_uv * tex_size;\n"
    "    vec2 base = floor(texel);\n"
    "    vec2 d = fract(texel) - 0.5;\n"
    "    vec2 range = 0.5 - 0.5 / scale;\n"
    "    vec2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "    color = texture(tex, (base + f) / tex_size);\n"
    "}\n";

static GLuint quad_prog, quad_vbo, quad_vao, white_tex;
static GLint quad_tint_loc;
static GLuint sharp_prog;
static GLint sharp_tex_size_loc, sharp_scale_loc;

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[1024];
        glGetShaderInfoLog(s, sizeof buf, NULL, buf);
        fe_log("shader compile error: %s\n", buf);
    }
    return s;
}

static void gl_helpers_init(void) {
    quad_prog = glCreateProgram();
    GLuint vs = compile_shader(GL_VERTEX_SHADER, quad_vs);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, quad_fs);
    glAttachShader(quad_prog, vs);
    glAttachShader(quad_prog, fs);
    glLinkProgram(quad_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glUseProgram(quad_prog);
    glUniform1i(glGetUniformLocation(quad_prog, "tex"), 0);
    quad_tint_loc = glGetUniformLocation(quad_prog, "tint");

    sharp_prog = glCreateProgram();
    vs = compile_shader(GL_VERTEX_SHADER, quad_vs);
    fs = compile_shader(GL_FRAGMENT_SHADER, sharp_fs);
    glAttachShader(sharp_prog, vs);
    glAttachShader(sharp_prog, fs);
    glLinkProgram(sharp_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(sharp_prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        fe_log("sharp filter shader failed, using linear\n");
        glDeleteProgram(sharp_prog);
        sharp_prog = 0;
    } else {
        glUseProgram(sharp_prog);
        glUniform1i(glGetUniformLocation(sharp_prog, "tex"), 0);
        sharp_tex_size_loc = glGetUniformLocation(sharp_prog, "tex_size");
        sharp_scale_loc = glGetUniformLocation(sharp_prog, "scale");
    }

    glGenVertexArrays(1, &quad_vao);
    glGenBuffers(1, &quad_vbo);
    glBindVertexArray(quad_vao);
    glBindBuffer(GL_ARRAY_BUFFER, quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, 16 * sizeof(float), NULL, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
    glBindVertexArray(0);

    static const uint32_t white = 0xffffffff;
    glGenTextures(1, &white_tex);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

/* Draws a texture over a rectangle in pixels (origin top left) of a screen of
 * size sw x sh. u0..v1 are the texture coordinates of the top-left and
 * bottom-right corners. */
static void draw_quad_with(GLuint prog, GLuint tex, int sw, int sh, float x, float y, float w, float h,
                           float u0, float v0, float u1, float v1) {
    float x0 = x / sw * 2.f - 1.f, x1 = (x + w) / sw * 2.f - 1.f;
    float y0 = 1.f - y / sh * 2.f, y1 = 1.f - (y + h) / sh * 2.f;
    const float verts[16] = {
        x0, y0, u0, v0,
        x1, y0, u1, v0,
        x0, y1, u0, v1,
        x1, y1, u1, v1,
    };
    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindVertexArray(quad_vao);
    glBindBuffer(GL_ARRAY_BUFFER, quad_vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof verts, verts);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

static void draw_quad(GLuint tex, int sw, int sh, float x, float y, float w, float h,
                      float u0, float v0, float u1, float v1, float r, float g, float b, float a) {
    glUseProgram(quad_prog);
    glUniform4f(quad_tint_loc, r, g, b, a);
    draw_quad_with(quad_prog, tex, sw, sh, x, y, w, h, u0, v0, u1, v1);
}

/* State the core may have left set that would hide our quad. */
static void reset_draw_state(int sw, int sh) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, sw, sh);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindSampler(0, 0);
}

/* ---------------------------------------------------------------- window -- */

static SDL_Window *window;
static SDL_GLContext gl_context;
static int screen_w, screen_h;

static bool video_init(void) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    window = SDL_CreateWindow("mkxp-z", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1920, 1080,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN);
    if (!window) {
        fe_log("SDL_CreateWindow: %s\n", SDL_GetError());
        return false;
    }
    gl_context = SDL_GL_CreateContext(window);
    if (!gl_context) {
        /* Try ES 3.0 if 3.2 is refused. */
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        gl_context = SDL_GL_CreateContext(window);
    }
    if (!gl_context) {
        fe_log("SDL_GL_CreateContext: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window, gl_context);
    SDL_GL_SetSwapInterval(1);
    SDL_GL_GetDrawableSize(window, &screen_w, &screen_h);
    fe_log("GL: %s / %s / %s, drawable %dx%d\n", glGetString(GL_VENDOR), glGetString(GL_RENDERER),
           glGetString(GL_VERSION), screen_w, screen_h);
    gl_helpers_init();
    return true;
}

/* ----------------------------------------------------------------- input -- */

/* SDL2's Switch joystick button numbers. */
enum {
    NX_A, NX_B, NX_X, NX_Y, NX_LSTICK, NX_RSTICK, NX_L, NX_R, NX_ZL, NX_ZR,
    NX_PLUS, NX_MINUS, NX_DLEFT, NX_DUP, NX_DRIGHT, NX_DDOWN,
};

static const struct { int nx; unsigned retro; } button_map[] = {
    {NX_A, RETRO_DEVICE_ID_JOYPAD_A},          {NX_B, RETRO_DEVICE_ID_JOYPAD_B},
    {NX_X, RETRO_DEVICE_ID_JOYPAD_X},          {NX_Y, RETRO_DEVICE_ID_JOYPAD_Y},
    {NX_LSTICK, RETRO_DEVICE_ID_JOYPAD_L3},    {NX_RSTICK, RETRO_DEVICE_ID_JOYPAD_R3},
    {NX_L, RETRO_DEVICE_ID_JOYPAD_L},          {NX_R, RETRO_DEVICE_ID_JOYPAD_R},
    {NX_ZL, RETRO_DEVICE_ID_JOYPAD_L2},        {NX_ZR, RETRO_DEVICE_ID_JOYPAD_R2},
    {NX_PLUS, RETRO_DEVICE_ID_JOYPAD_START},   {NX_MINUS, RETRO_DEVICE_ID_JOYPAD_SELECT},
    {NX_DLEFT, RETRO_DEVICE_ID_JOYPAD_LEFT},   {NX_DUP, RETRO_DEVICE_ID_JOYPAD_UP},
    {NX_DRIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT}, {NX_DDOWN, RETRO_DEVICE_ID_JOYPAD_DOWN},
};

#define MAX_PADS 4
#define STICK_DEADZONE 12000

static SDL_Joystick *pads[MAX_PADS];
static uint16_t pad_state[MAX_PADS];
static int16_t pad_axes[MAX_PADS][4];

static void input_open(void) {
    SDL_JoystickEventState(SDL_ENABLE);
    for (int i = 0; i < MAX_PADS && i < SDL_NumJoysticks(); i++) pads[i] = SDL_JoystickOpen(i);
}

static void input_poll(void) {
    SDL_JoystickUpdate();
    for (int p = 0; p < MAX_PADS; p++) {
        uint16_t s = 0;
        if (pads[p]) {
            for (size_t i = 0; i < sizeof button_map / sizeof *button_map; i++)
                if (SDL_JoystickGetButton(pads[p], button_map[i].nx)) s |= 1u << button_map[i].retro;
            for (int a = 0; a < 4; a++) pad_axes[p][a] = SDL_JoystickGetAxis(pads[p], a);
            /* The left stick also works as the d-pad: RGSS games only read directions. */
            if (pad_axes[p][0] < -STICK_DEADZONE) s |= 1u << RETRO_DEVICE_ID_JOYPAD_LEFT;
            if (pad_axes[p][0] > STICK_DEADZONE) s |= 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
            if (pad_axes[p][1] < -STICK_DEADZONE) s |= 1u << RETRO_DEVICE_ID_JOYPAD_UP;
            if (pad_axes[p][1] > STICK_DEADZONE) s |= 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
        }
        pad_state[p] = s;
    }
}

static bool held(unsigned retro_id) {
    return pad_state[0] & (1u << retro_id);
}

/* --------------------------------------------------------- libretro glue -- */

static struct retro_hw_render_callback hw_render;
static bool hw_render_set;
static GLuint fbo, fbo_tex, fbo_depth;
static int fbo_w, fbo_h;
static struct retro_system_av_info av_info;
static struct retro_frame_time_callback frame_time_cb;
static bool frame_time_cb_set;
static bool core_wants_shutdown;
/* Threaded audio: the core mixes on our audio thread instead of in retro_run. */
static struct retro_audio_callback audio_cb;
static bool audio_cb_set;
static int last_frame_w, last_frame_h;
static bool have_frame;

static uintptr_t get_current_framebuffer(void) {
    return fbo;
}

/* With frontend_trace = on, large textures and pixel reads by the core are
 * logged too (a GPU fault leaves nothing else). */
typedef void (*tex_image_2d_fn)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
typedef void (*read_pixels_fn)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
static tex_image_2d_fn real_tex_image_2d;
static read_pixels_fn real_read_pixels;

static void trace_tex_image_2d(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border,
                               GLenum fmt, GLenum type, const void *data) {
    if (w > 2048 || h > 2048 || (long)w * h >= 1024 * 1024)
        fe_log("trace: glTexImage2D %dx%d level %d format 0x%x\n", w, h, level, ifmt);
    real_tex_image_2d(target, level, ifmt, w, h, border, fmt, type, data);
}

static void trace_read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *data) {
    fe_log("trace: glReadPixels %d,%d %dx%d\n", x, y, w, h);
    real_read_pixels(x, y, w, h, fmt, type, data);
}

static retro_proc_address_t get_proc_address(const char *sym) {
    retro_proc_address_t p = (retro_proc_address_t)SDL_GL_GetProcAddress(sym);
    if (trace_on && p) {
        if (!strcmp(sym, "glTexImage2D")) {
            real_tex_image_2d = (tex_image_2d_fn)p;
            return (retro_proc_address_t)trace_tex_image_2d;
        }
        if (!strcmp(sym, "glReadPixels")) {
            real_read_pixels = (read_pixels_fn)p;
            return (retro_proc_address_t)trace_read_pixels;
        }
    }
    return p;
}

static void fbo_create(int w, int h) {
    if (fbo && w <= fbo_w && h <= fbo_h) return;
    if (fbo) {
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &fbo_tex);
        if (fbo_depth) glDeleteRenderbuffers(1, &fbo_depth);
        fbo_depth = 0;
    }
    fbo_w = w;
    fbo_h = h;
    glGenTextures(1, &fbo_tex);
    glBindTexture(GL_TEXTURE_2D, fbo_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_tex, 0);
    if (hw_render.depth || hw_render.stencil) {
        glGenRenderbuffers(1, &fbo_depth);
        glBindRenderbuffer(GL_RENDERBUFFER, fbo_depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, fbo_depth);
    }
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) fe_log("FBO %dx%d incomplete: 0x%x\n", w, h, status);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    fe_log("FBO %dx%d\n", w, h);
}

static bool accept_hw_render(struct retro_hw_render_callback *cb) {
    switch (cb->context_type) {
    case RETRO_HW_CONTEXT_OPENGLES3:
    case RETRO_HW_CONTEXT_OPENGLES2:
        break;
    case RETRO_HW_CONTEXT_OPENGLES_VERSION:
        if (cb->version_major != 3 || cb->version_minor > 2) return false;
        break;
    default:
        return false;
    }
    cb->get_current_framebuffer = get_current_framebuffer;
    cb->get_proc_address = get_proc_address;
    hw_render = *cb;
    hw_render_set = true;
    fe_log("HW render: type %d, GLES %u.%u, depth %d, stencil %d\n", cb->context_type, cb->version_major,
           cb->version_minor, cb->depth, cb->stencil);
    return true;
}

static void set_option_defaults_v2(const struct retro_core_options_v2 *opts) {
    if (!opts || !opts->definitions) return;
    for (const struct retro_core_option_v2_definition *d = opts->definitions; d->key; d++) {
        const char *def = d->default_value ? d->default_value : d->values[0].value;
        if (def) option_set(d->key, def, false);
    }
}

static void set_option_defaults_v1(const struct retro_core_option_definition *d) {
    for (; d && d->key; d++) {
        const char *def = d->default_value ? d->default_value : d->values[0].value;
        if (def) option_set(d->key, def, false);
    }
}

static void set_variables(const struct retro_variable *v) {
    for (; v && v->key; v++) {
        /* "Description; first|second|..." : the first value is the default. */
        const char *semi = v->value ? strchr(v->value, ';') : NULL;
        if (!semi) continue;
        semi++;
        while (*semi == ' ') semi++;
        char buf[256];
        size_t n = strcspn(semi, "|");
        if (n >= sizeof buf) n = sizeof buf - 1;
        memcpy(buf, semi, n);
        buf[n] = 0;
        option_set(v->key, buf, false);
    }
}

/* The last message of the core. The core does not stop when a game raises
 * an error: it sends the error text here, which stays on screen. */
static char message[4096];
static bool message_is_error;
static Uint32 message_until;

static void set_message(const char *msg, enum retro_log_level level, unsigned duration_ms) {
    if (!msg) return;
    fe_log("message: %s\n", msg);
    snprintf(message, sizeof message, "%s", msg);
    message_is_error = level >= RETRO_LOG_ERROR;
    message_until = SDL_GetTicks() + (duration_ms ? duration_ms : 3000);
}

static bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = core_log;
        return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *(const char **)data = SYSTEM_DIR;
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = SAVES_DIR;
        return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        *(unsigned *)data = 2;
        return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
        set_option_defaults_v2((const struct retro_core_options_v2 *)data);
        return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        set_option_defaults_v1((const struct retro_core_option_definition *)data);
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
        set_variables((const struct retro_variable *)data);
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        int i = option_index(v->key);
        v->value = i >= 0 ? options[i].value : NULL;
        return i >= 0;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_SET_HW_RENDER:
        return accept_hw_render(data);
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true;
        return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        return true;
    case RETRO_ENVIRONMENT_SET_FRAME_TIME_CALLBACK:
        frame_time_cb = *(const struct retro_frame_time_callback *)data;
        frame_time_cb_set = frame_time_cb.callback != NULL;
        /* The core sets this again when the game changes Graphics.frame_rate. */
        if (frame_time_cb.reference > 0)
            fe_log("game frame rate: %.1f fps\n", 1000000.0 / frame_time_cb.reference);
        return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        av_info = *(const struct retro_system_av_info *)data;
        if (hw_render_set && fbo) fbo_create(av_info.geometry.max_width, av_info.geometry.max_height);
        return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        av_info.geometry = *(const struct retro_game_geometry *)data;
        return true;
    case RETRO_ENVIRONMENT_GET_TARGET_REFRESH_RATE:
        *(float *)data = 60.0f;
        return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: {
        const struct retro_message *m = data;
        set_message(m->msg, RETRO_LOG_INFO, m->frames * 1000 / 60);
        return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT: {
        const struct retro_message_ext *m = data;
        set_message(m->msg, m->level, m->duration);
        return true;
    }
    case RETRO_ENVIRONMENT_SHUTDOWN:
        core_wants_shutdown = true;
        return true;
    case RETRO_ENVIRONMENT_SET_AUDIO_CALLBACK:
        audio_cb = *(const struct retro_audio_callback *)data;
        audio_cb_set = audio_cb.callback != NULL;
        return audio_cb_set;
    default:
        /* VFS, audio callback, keyboard, language, power...: not provided,
         * the core falls back on its own. */
        return false;
    }
}

/* Frames the game really drew (the others are dupes), for the log. */
static unsigned new_frames;

static void video_refresh(const void *data, unsigned width, unsigned height, size_t pitch) {
    (void)pitch;
    if (data == RETRO_HW_FRAME_BUFFER_VALID) {
        new_frames++;
        last_frame_w = width;
        last_frame_h = height;
        have_frame = true;
    }
    /* NULL: the frame is a dupe, the last one is shown again. Software
     * frames are not supported (the core needs GL). */
}

static void present_frame(void) {
    reset_draw_state(screen_w, screen_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (have_frame && last_frame_w > 0 && last_frame_h > 0) {
        /* Keep the aspect ratio, as large as the screen allows. */
        float aspect = av_info.geometry.aspect_ratio > 0 ? av_info.geometry.aspect_ratio
                                                         : (float)last_frame_w / last_frame_h;
        float w = screen_w, h = w / aspect;
        if (h > screen_h) {
            h = screen_h;
            w = h * aspect;
        }
        float u1 = (float)last_frame_w / fbo_w, v1 = (float)last_frame_h / fbo_h;
        /* bottom_left_origin: row 0 of the texture is the bottom of the image. */
        float vt = hw_render.bottom_left_origin ? v1 : 0.f, vb = hw_render.bottom_left_origin ? 0.f : v1;
        GLint filter = filter_mode == FILTER_NEAREST ? GL_NEAREST : GL_LINEAR;
        glBindTexture(GL_TEXTURE_2D, fbo_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        if (filter_mode == FILTER_SHARP && sharp_prog) {
            glUseProgram(sharp_prog);
            glUniform2f(sharp_tex_size_loc, (float)fbo_w, (float)fbo_h);
            glUniform2f(sharp_scale_loc, w / last_frame_w, h / last_frame_h);
            draw_quad_with(sharp_prog, fbo_tex, screen_w, screen_h, (screen_w - w) / 2, (screen_h - h) / 2, w, h,
                           0.f, vt, u1, vb);
        } else {
            draw_quad(fbo_tex, screen_w, screen_h, (screen_w - w) / 2, (screen_h - h) / 2, w, h, 0.f, vt, u1, vb,
                      1, 1, 1, 1);
        }
    }
}

/* ----------------------------------------------------------------- audio -- */

static SDL_AudioDeviceID audio_dev;
static int audio_rate;

static void audio_open(int rate) {
    SDL_AudioSpec want = {0}, have;
    want.freq = rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!audio_dev) {
        fe_log("SDL_OpenAudioDevice: %s\n", SDL_GetError());
        return;
    }
    audio_rate = have.freq;
    fe_log("audio: %d Hz (core %d Hz)\n", have.freq, rate);
    SDL_PauseAudioDevice(audio_dev, 0);
}

static size_t audio_batch(const int16_t *data, size_t frames) {
    if (!audio_dev) return frames;
    /* Drop what would pile up beyond 150 ms: the video clock leads. */
    if (SDL_GetQueuedAudioSize(audio_dev) < (Uint32)(audio_rate * 4 * 150 / 1000))
        SDL_QueueAudio(audio_dev, data, frames * 4);
    return frames;
}

static void audio_sample(int16_t left, int16_t right) {
    int16_t s[2] = {left, right};
    audio_batch(s, 1);
}

/* With threaded audio, this thread asks the core for audio (10 ms per call)
 * whenever less than 60 ms is queued. It runs on another CPU core than the
 * game (SDL threads would share the game's core). */
static Thread audio_thread;
static bool audio_thread_on;
static volatile bool audio_thread_run;

static void audio_thread_main(void *unused) {
    (void)unused;
    const Uint32 low = (Uint32)(audio_rate * 4 * 60 / 1000);
    while (audio_thread_run) {
        Uint32 before = SDL_GetQueuedAudioSize(audio_dev);
        if (before < low) {
            audio_cb.callback();
            /* Nothing mixed yet (Ruby still starting): do not spin. */
            if (SDL_GetQueuedAudioSize(audio_dev) == before) svcSleepThread(2000000);
        } else {
            svcSleepThread(2000000);
        }
    }
}

static void audio_thread_start(void) {
    if (!audio_cb_set || !audio_dev) return;
    if (audio_cb.set_state) audio_cb.set_state(true);
    audio_thread_run = true;
    u64 mask = 0;
    svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    int main_core = svcGetCurrentProcessorNumber(), core = -2;
    for (int c = 0; c < 64; c++)
        if ((mask >> c & 1) && c != main_core) {
            core = c;
            break;
        }
    Result rc = threadCreate(&audio_thread, audio_thread_main, NULL, NULL, 0x20000, 0x2B, core);
    if (R_FAILED(rc) && core != -2) rc = threadCreate(&audio_thread, audio_thread_main, NULL, NULL, 0x20000, 0x2B, core = -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&audio_thread);
    audio_thread_on = R_SUCCEEDED(rc);
    fe_log("threaded audio: %s (core mask 0x%llx, game on core %d, audio on core %d, rc 0x%x)\n",
           audio_thread_on ? "on" : "FAILED", (unsigned long long)mask, main_core, core, rc);
    if (!audio_thread_on) {
        /* The core would wait for a callback that never comes: no sound. */
        audio_thread_run = false;
    }
}

static void audio_thread_stop(void) {
    if (!audio_thread_on) return;
    audio_thread_run = false;
    threadWaitForExit(&audio_thread);
    threadClose(&audio_thread);
    audio_thread_on = false;
    if (audio_cb.set_state) audio_cb.set_state(false);
}

static void input_poll_cb(void) {
}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port >= MAX_PADS) return 0;
    switch (device) {
    case RETRO_DEVICE_JOYPAD:
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return pad_state[port];
        return id < 16 ? (pad_state[port] >> id) & 1 : 0;
    case RETRO_DEVICE_ANALOG:
        if (index > RETRO_DEVICE_INDEX_ANALOG_RIGHT || id > RETRO_DEVICE_ID_ANALOG_Y) return 0;
        return pad_axes[port][index * 2 + id];
    default:
        return 0;
    }
}

/* ------------------------------------------------------------ game list -- */

#define MAX_GAMES 256

struct game {
    char title[128];
    char path[512]; /* what retro_load_game gets */
};

static struct game games[MAX_GAMES];
static int num_games;

static bool has_ext(const char *name, const char *ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n > e && !strcasecmp(name + n - e, ext);
}

/* Title= from Game.ini, as the window title of the original game. */
static void read_ini_title(const char *ini, char *out, size_t out_size) {
    FILE *f = fopen(ini, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (!strncasecmp(s, "Title", 5)) {
            char *eq = strchr(s, '=');
            if (eq && *trim(eq + 1)) {
                snprintf(out, out_size, "%s", trim(eq + 1));
                break;
            }
        }
    }
    fclose(f);
}

static int game_cmp(const void *a, const void *b) {
    return strcasecmp(((const struct game *)a)->title, ((const struct game *)b)->title);
}

/* Entries of the games folder that are not games, to tell the user why. */
#define MAX_SKIPPED 8
static char skipped[MAX_SKIPPED][160];
static int num_skipped;

static void skip(const char *name, const char *why) {
    if (num_skipped < MAX_SKIPPED) snprintf(skipped[num_skipped++], sizeof *skipped, "%s : %s", name, why);
    fe_log("skipped %s: %s\n", name, why);
}

/* Looks for Game.ini, whatever its case, in dir and, when depth > 0, in its
 * subfolders: an extracted archive often puts the game in a folder of its own. */
static bool find_game_ini(const char *dir, char *out, size_t out_size, int depth) {
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *e;
    bool found = false;
    while (!found && (e = readdir(d))) {
        if (!strcasecmp(e->d_name, "Game.ini")) {
            found = snprintf(out, out_size, "%s/%s", dir, e->d_name) < (int)out_size;
        }
    }
    if (!found && depth > 0) {
        rewinddir(d);
        while (!found && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char sub[512];
            struct stat st;
            if (snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name) >= (int)sizeof sub) continue;
            if (stat(sub, &st) || !S_ISDIR(st.st_mode)) continue;
            found = find_game_ini(sub, out, out_size, depth - 1);
        }
    }
    closedir(d);
    return found;
}

static void scan_games(void) {
    num_games = 0;
    num_skipped = 0;
    DIR *d = opendir(GAMES_DIR);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && num_games < MAX_GAMES) {
        if (e->d_name[0] == '.') continue;
        struct game *g = &games[num_games];
        char full[512];
        snprintf(full, sizeof full, GAMES_DIR "/%s", e->d_name);
        struct stat st;
        if (stat(full, &st)) {
            fe_log("games/%s: stat failed (errno %d)\n", e->d_name, errno);
            continue;
        }
        fe_log("games/%s: %s, %lld bytes\n", e->d_name, S_ISDIR(st.st_mode) ? "folder" : "file",
               (long long)st.st_size);
        if (S_ISDIR(st.st_mode)) {
            if (!find_game_ini(full, g->path, sizeof g->path, 1)) {
                skip(e->d_name, "dossier sans Game.ini (copie incomplete ?)");
                continue;
            }
            snprintf(g->title, sizeof g->title, "%s", e->d_name);
            read_ini_title(g->path, g->title, sizeof g->title);
        } else if (has_ext(e->d_name, ".mkxpz") || has_ext(e->d_name, ".zip")) {
            snprintf(g->path, sizeof g->path, "%s", full);
            snprintf(g->title, sizeof g->title, "%s", e->d_name);
        } else if (has_ext(e->d_name, ".rar") || has_ext(e->d_name, ".7z")) {
            skip(e->d_name, "format non pris en charge, refaire en .zip sans compression (.mkxpz)");
            continue;
        } else {
            continue;
        }
        num_games++;
    }
    closedir(d);
    qsort(games, num_games, sizeof *games, game_cmp);
}

/* --------------------------------------------------------------- menu UI -- */

static TTF_Font *font, *font_small;

static bool fonts_open(void) {
    if (TTF_Init() < 0) return false;
    PlFontData data = {0};
    if (R_FAILED(plInitialize(PlServiceType_User)) ||
        R_FAILED(plGetSharedFontByType(&data, PlSharedFontType_Standard)) || !data.address) {
        fe_log("system font unavailable\n");
        return false;
    }
    font = TTF_OpenFontRW(SDL_RWFromConstMem(data.address, data.size), 1, 40);
    font_small = TTF_OpenFontRW(SDL_RWFromConstMem(data.address, data.size), 1, 28);
    return font && font_small;
}

/* Renders a line of text to a texture; returns its size in w, h. */
static GLuint text_texture(TTF_Font *f, const char *text, int *w, int *h) {
    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *s = TTF_RenderUTF8_Blended(f, *text ? text : " ", white);
    if (!s) return 0;
    SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ABGR8888, 0); /* RGBA bytes */
    SDL_FreeSurface(s);
    if (!c) return 0;
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, c->pitch / 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, c->w, c->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, c->pixels);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    *w = c->w;
    *h = c->h;
    SDL_FreeSurface(c);
    return tex;
}

static void draw_text(TTF_Font *f, const char *text, float x, float y, float r, float g, float b) {
    int w, h;
    GLuint tex = text_texture(f, text, &w, &h);
    if (!tex) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    draw_quad(tex, screen_w, screen_h, x, y, w, h, 0, 0, 1, 1, r, g, b, 1);
    glDisable(GL_BLEND);
    glDeleteTextures(1, &tex);
}

static void draw_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    draw_quad(white_tex, screen_w, screen_h, x, y, w, h, 0, 0, 1, 1, r, g, b, a);
    glDisable(GL_BLEND);
}

static bool pump_events(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev))
        if (ev.type == SDL_QUIT) return false;
    return appletMainLoop();
}

/* Returns the index of the chosen game, or -1 to quit. */
static int menu(void) {
    int sel = 0, top = 0;
    uint16_t prev = 0xffff; /* ignore buttons held at start */
    Uint32 repeat_at = 0;
    const int rows = (screen_h - 260) / 60;
    for (;;) {
        if (!pump_events()) return -1;
        input_poll();
        uint16_t now = pad_state[0], pressed = now & ~prev;
        Uint32 t = SDL_GetTicks();
        bool up = pressed & (1u << RETRO_DEVICE_ID_JOYPAD_UP), down = pressed & (1u << RETRO_DEVICE_ID_JOYPAD_DOWN);
        if (now & ((1u << RETRO_DEVICE_ID_JOYPAD_UP) | (1u << RETRO_DEVICE_ID_JOYPAD_DOWN))) {
            if (pressed) repeat_at = t + 400;
            else if (t >= repeat_at) {
                up = held(RETRO_DEVICE_ID_JOYPAD_UP);
                down = held(RETRO_DEVICE_ID_JOYPAD_DOWN);
                repeat_at = t + 80;
            }
        }
        prev = now;
        if (num_games) {
            if (up) sel = (sel + num_games - 1) % num_games;
            if (down) sel = (sel + 1) % num_games;
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_A)) return sel;
        }
        if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_Y)) {
            scan_games();
            sel = top = 0;
        }
        if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_START)) return -1;
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;

        reset_draw_state(screen_w, screen_h);
        glClearColor(0.08f, 0.09f, 0.13f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        draw_text(font, "mkxp-z NX", 80, 50, 1, 1, 1);
        draw_rect(80, 120, screen_w - 160, 3, 0.9f, 0.3f, 0.3f, 1);
        if (!num_games) {
            draw_text(font_small, "Aucun jeu dans sdmc:/mkxp/games/", 80, 170, 1, 1, 1);
            draw_text(font_small, "Un dossier par jeu (avec Game.ini), ou une archive .mkxpz / .zip.", 80, 220,
                      0.7f, 0.7f, 0.7f);
            for (int i = 0; i < num_skipped; i++)
                draw_text(font_small, skipped[i], 80, 300 + i * 45, 1.f, 0.6f, 0.4f);
        }
        for (int i = top; i < num_games && i < top + rows; i++) {
            float y = 150 + (i - top) * 60;
            if (i == sel) draw_rect(70, y - 4, screen_w - 140, 56, 0.9f, 0.3f, 0.3f, 0.35f);
            draw_text(font, games[i].title, 90, y, 1, 1, 1);
        }
        draw_text(font_small, "A : jouer    Y : actualiser    + : quitter    (en jeu : maintenir + et - pour quitter)",
                  80, screen_h - 70, 0.7f, 0.7f, 0.7f);
        SDL_GL_SwapWindow(window);
    }
}

/* ------------------------------------------------------------------ run -- */

static void draw_loading(const char *title) {
    char line[200];
    snprintf(line, sizeof line, "Chargement de %s...", title);
    reset_draw_state(screen_w, screen_h);
    glClearColor(0.08f, 0.09f, 0.13f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    draw_text(font, line, 80, screen_h / 2 - 30, 1, 1, 1);
}

/* The core's message over the game: errors stay, with how to quit. */
static void draw_message(void) {
    if (!message[0] || (!message_is_error && SDL_GetTicks() > message_until)) return;
    char buf[sizeof message];
    snprintf(buf, sizeof buf, "%s", message);
    const char *lines[16];
    int n = 0;
    for (char *save = NULL, *l = strtok_r(buf, "\n", &save); l && n < 14; l = strtok_r(NULL, "\n", &save))
        if (*trim(l)) lines[n++] = l;
    if (message_is_error && n < 16) lines[n++] = "Maintenir + et - pour quitter. Detail dans sdmc:/mkxp/mkxp.log";
    float h = 40 + n * 40;
    draw_rect(40, screen_h - h - 40, screen_w - 80, h, 0, 0, 0, 0.8f);
    for (int i = 0; i < n; i++) {
        bool hint = message_is_error && i == n - 1;
        draw_text(font_small, lines[i], 60, screen_h - h - 20 + i * 40, 1, hint ? 0.8f : (message_is_error ? 0.5f : 1),
                  hint ? 0.8f : (message_is_error ? 0.4f : 1));
    }
}

static void run_game(const struct game *g) {
    draw_loading(g->title);
    SDL_GL_SwapWindow(window);
    fe_log("loading %s (%s)\n", g->title, g->path);
    struct retro_game_info info = {g->path, NULL, 0, NULL};
    if (!retro_load_game(&info)) {
        fe_log("retro_load_game failed\n");
        /* Show why until a button is pressed. */
        if (!message[0]) set_message("Le jeu n'a pas pu etre charge.", RETRO_LOG_ERROR, 0);
        message_is_error = true;
        uint16_t prev = 0xffff;
        while (pump_events()) {
            input_poll();
            if (pad_state[0] & ~prev) break;
            prev = pad_state[0];
            draw_loading(g->title);
            draw_message();
            SDL_GL_SwapWindow(window);
        }
        return;
    }
    retro_get_system_av_info(&av_info);
    fe_log("av: %ux%u (max %ux%u), %.2f fps, %.0f Hz\n", av_info.geometry.base_width, av_info.geometry.base_height,
           av_info.geometry.max_width, av_info.geometry.max_height, av_info.timing.fps, av_info.timing.sample_rate);
    if (!hw_render_set) {
        fe_log("the core did not ask for GL\n");
        retro_unload_game();
        return;
    }
    fbo_create(av_info.geometry.max_width ? av_info.geometry.max_width : 640,
               av_info.geometry.max_height ? av_info.geometry.max_height : 480);
    if (hw_render.context_reset) hw_render.context_reset();
    audio_open(av_info.timing.sample_rate > 0 ? (int)av_info.timing.sample_rate : 44100);
    audio_thread_start();
    if (boost_mode != BOOST_OFF) cpu_bench();
    if (boost_mode == BOOST_ALWAYS) cpu_boost(true);

    /* Timing stats for the log: where a frame's time goes. */
    Uint64 t_run = 0, t_draw = 0, t_swap = 0, t_max = 0, t_gpu = 0, win_start = SDL_GetPerformanceCounter();
    unsigned gpu_samples = 0, late_frames = 0;
    int swap_interval = vsync_mode == VSYNC_OFF || vsync_mode == VSYNC_GAME ? 0 : 1;
    Uint64 deadline = 0;
    SDL_GL_SetSwapInterval(swap_interval);
    Uint64 frame_start = win_start;
    Uint64 freq = SDL_GetPerformanceFrequency(), last = SDL_GetPerformanceCounter();
    Uint32 quit_since = 0;
    unsigned long frames = 0;
    while (!core_wants_shutdown && pump_events()) {
        input_poll();
        if (held(RETRO_DEVICE_ID_JOYPAD_START) && held(RETRO_DEVICE_ID_JOYPAD_SELECT)) {
            if (!quit_since) quit_since = SDL_GetTicks();
            else if (SDL_GetTicks() - quit_since >= QUIT_HOLD_MS) break;
        } else {
            quit_since = 0;
        }
        Uint64 now = SDL_GetPerformanceCounter();
        retro_usec_t delta = (retro_usec_t)((now - last) * 1000000 / freq);
        if (vsync_mode == VSYNC_GAME) {
            /* Wait for this frame's time, at the game's own rate. */
            retro_usec_t ref = frame_time_cb_set && frame_time_cb.reference > 0 ? frame_time_cb.reference : 16667;
            Uint64 period = freq * ref / 1000000;
            if (!deadline) deadline = now;
            if (now < deadline) {
                svcSleepThread((deadline - now) * 1000000000ull / freq);
                now = SDL_GetPerformanceCounter();
            } else if (now - deadline > 3 * period) {
                deadline = now; /* far behind (loading): do not try to catch up */
            }
            if (now > deadline + period / 2) late_frames++;
            deadline += period;
            /* The core draws a frame when a full reference has passed: give
             * it exactly that, unless the frame really came late. */
            delta = (retro_usec_t)((now - last) * 1000000 / freq);
            if (delta < ref + ref / 2) delta = ref;
        }
        if (frame_time_cb_set) frame_time_cb.callback(delta);
        last = now;
        retro_run();
        Uint64 t1 = SDL_GetPerformanceCounter();
        if (boost_mode == BOOST_LOADING) {
            static unsigned calm;
            if ((t1 - now) * 1000 / freq > 50) {
                calm = 0;
                cpu_boost(true);
            } else if (boost_on && ++calm > 180) {
                cpu_boost(false);
            }
        }
        if (gpu_timing && frames % 10 == 5) {
            /* Sampled: how long the GPU still needs for the core's frame.
             * glFinish waits about 66 ms on zink (4 frames in flight), so
             * this stutters: only with frontend_gpu_timing = on. */
            glFinish();
            Uint64 tf = SDL_GetPerformanceCounter();
            t_gpu += tf - t1;
            gpu_samples++;
            t1 = tf;
        }
        if (have_frame) {
            present_frame();
        } else {
            /* Until the game draws its first frame (Ruby still loading scripts). */
            draw_loading(g->title);
        }
        draw_message();
        Uint64 t2 = SDL_GetPerformanceCounter();
        if (vsync_mode == VSYNC_ADAPTIVE) {
            /* A late frame shows at once instead of waiting for the next
             * refresh (which would drop 60 to 30 or 20 fps). */
            bool late = (t2 - frame_start) * 1000 / freq > 15;
            if (late) late_frames++;
            if (late != (swap_interval == 0)) {
                swap_interval = late ? 0 : 1;
                SDL_GL_SetSwapInterval(swap_interval);
            }
        } else if (vsync_mode == VSYNC_OFF) {
            /* No vsync: keep to 60 fps at most. */
            Uint64 target = frame_start + freq / 60, tn = SDL_GetPerformanceCounter();
            if (tn < target) svcSleepThread((target - tn) * 1000000000ull / freq);
        }
        SDL_GL_SwapWindow(window);
        Uint64 t3 = SDL_GetPerformanceCounter();
        frame_start = t3;
        t_run += t1 - now;
        t_draw += t2 - t1;
        t_swap += t3 - t2;
        if (t1 - now > t_max) t_max = t1 - now;
        frames++;
        if (frames % 300 == 0) {
            /* Heartbeat: shows in the log whether the game runs or hangs, and
             * where the time goes (core = retro_run, Ruby + rendering). */
            double ms = 1000.0 / freq, secs = (double)(t3 - win_start) / freq;
            fe_log("frame %lu, %s: %.1f fps; per frame core %.1f ms (max %.1f), gpu %.1f ms, draw %.1f ms, "
                   "swap %.1f ms; %u late; audio queued %u ms; memory %llu/%llu MB; game drew %u frames; "
                   "file reads %llu (%llu KB, %.0f ms)\n",
                   frames, have_frame ? "game drawing" : "no game frame yet", 300 / secs, t_run * ms / 300,
                   t_max * ms, gpu_samples ? t_gpu * ms / gpu_samples : 0.0, t_draw * ms / 300,
                   t_swap * ms / 300, late_frames,
                   audio_dev ? SDL_GetQueuedAudioSize(audio_dev) * 1000u / (Uint32)(audio_rate * 4) : 0u,
                   (unsigned long long)(mem_used() >> 20), (unsigned long long)(mem_total() >> 20), new_frames,
                   (unsigned long long)__atomic_exchange_n(&iobuf_reads, 0, __ATOMIC_RELAXED),
                   (unsigned long long)(__atomic_exchange_n(&iobuf_bytes, 0, __ATOMIC_RELAXED) >> 10),
                   armTicksToNs(__atomic_exchange_n(&iobuf_ticks, 0, __ATOMIC_RELAXED)) / 1e6);
            fs_stats_report();
            new_frames = 0;
            t_run = t_draw = t_swap = t_max = t_gpu = 0;
            gpu_samples = late_frames = 0;
            win_start = t3;
        }
    }
    fe_log("leaving the game\n");
    audio_thread_stop();
    cpu_boost(false);
    retro_unload_game();
    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    audio_dev = 0;
}

static int real_main(void) {
    iobuf_clock = armGetSystemTick;
    mkdir(ROOT_DIR, 0777);
    mkdir(GAMES_DIR, 0777);
    mkdir(SYSTEM_DIR, 0777);
    mkdir(SAVES_DIR, 0777);
    /* The previous run's log is kept: opening the app again would erase it. */
    remove(ROOT_DIR "/mkxp-prev.log");
    rename(LOG_FILE, ROOT_DIR "/mkxp-prev.log");
    log_file = fopen(LOG_FILE, "w");
    fe_log("mkxp-z NX starting\n");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) < 0) {
        fe_log("SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    if (!video_init() || !fonts_open()) {
        SDL_Quit();
        return 1;
    }
    input_open();
    load_option_overrides();
    setup_preloads();

    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample(audio_sample);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll_cb);
    retro_set_input_state(input_state_cb);
    retro_init();
    for (unsigned p = 0; p < MAX_PADS; p++) retro_set_controller_port_device(p, RETRO_DEVICE_JOYPAD);

    scan_games();
    int choice = menu();
    /* One game per launch: the core is not made to be loaded twice in a process. */
    if (choice >= 0) run_game(&games[choice]);

    retro_deinit();
    TTF_Quit();
    plExit();
    SDL_Quit();
    fe_log("bye\n");
    if (log_file) fclose(log_file);
    return 0;
}

/* The core runs a Ruby VM translated from WebAssembly: its calls nest deeply,
 * more than the main thread's stack allows. Everything runs on a thread with
 * a large stack. */
static int main_result;

static void *main_thread(void *arg) {
    (void)arg;
    main_result = real_main();
    return NULL;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, MAIN_STACK_SIZE);
    pthread_t t;
    if (pthread_create(&t, &attr, main_thread, NULL)) return real_main();
    pthread_join(t, NULL);
    return main_result;
}
