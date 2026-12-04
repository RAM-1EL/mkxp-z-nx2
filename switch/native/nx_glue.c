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
