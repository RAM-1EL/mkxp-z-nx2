/* mkxp-z NX2: SD card layout, migration from sdmc:/mkxp/native/, config.ini
 * and the button-to-key mapping. See nx2_sd.h. Writes only to the SD card. */
#include "nx2_sd.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>

#define OLD_ROOT NX2_ROOT "/native"

static int exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

void nx2_prepare(void)
{
	mkdir(NX2_ROOT, 0777);
	mkdir(NX2_GAMES, 0777);
	mkdir(NX2_FONTS, 0777);
	mkdir(NX2_SAVES, 0777);
	mkdir(NX2_LOGS, 0777);
	mkdir(NX2_ROOT "/system", 0777);
	mkdir(NX2_SYSTEM, 0777);
}

/* Old options carried into the first config.ini */
static char old_scaling[16];
static int old_noyjit, old_trace;

static void first_word(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return;
	char buf[64] = {0};
	if (fscanf(f, "%63s", buf) == 1)
		snprintf(out, n, "%s", buf);
	fclose(f);
}

void nx2_migrate(void)
{
	if (!exists(OLD_ROOT))
		return;
	fprintf(stderr, "[nx2] moving %s to the NX2 layout\n", OLD_ROOT);

	/* Saves: native/saves/<game> -> saves/<game>. (The libretro build keeps
	 * its saves elsewhere, in saves/mkxp-z/Saves/.) When saves/<game> exists
	 * already, it holds NX2's own, newer saves: they stay in place, and the
	 * old folder (an older "native" build run again) is moved next to them as
	 * <game>.native-old. Nothing is deleted. */
	DIR *d = opendir(OLD_ROOT "/saves");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.')
				continue;
			char from[512], to[700];
			snprintf(from, sizeof(from), OLD_ROOT "/saves/%s", e->d_name);
			snprintf(to, sizeof(to), NX2_SAVES "/%s", e->d_name);
			for (int i = 1; exists(to) && i < 100; i++) {
				if (i == 1)
					snprintf(to, sizeof(to), NX2_SAVES "/%s.native-old", e->d_name);
				else
					snprintf(to, sizeof(to), NX2_SAVES "/%s.native-old%d", e->d_name, i);
			}
			if (exists(to))
				fprintf(stderr, "[nx2] %s stays in place: no free name\n", from);
			else if (rename(from, to) == 0)
				fprintf(stderr, "[nx2] saves: %s -> %s\n", from, to);
			else
				fprintf(stderr, "[nx2] could not move %s (%d)\n", from, errno);
		}
		closedir(d);
	}
	rmdir(OLD_ROOT "/saves");

	if (!exists(NX2_SYSTEM "/last.txt"))
		rename(OLD_ROOT "/last.txt", NX2_SYSTEM "/last.txt");
	first_word(OLD_ROOT "/scaling.txt", old_scaling, sizeof(old_scaling));
	old_noyjit = exists(OLD_ROOT "/noyjit");
	old_trace = exists(OLD_ROOT "/trace");

	/* The native builds' own files */
	static const char *const own[] = {
		"mkxp.log", "mkxp-prev.log", "mkxp-err.log", "mkxp-err-prev.log", "nx_compat.rb", "nx_trace.rb",
		"win32_wrap.rb", "kgl2_wrap.rb", "scaling.txt", "noyjit", "gcoff", "trace", "last.txt",
	};
	for (size_t i = 0; i < sizeof(own) / sizeof(*own); i++) {
		char p[256];
		snprintf(p, sizeof(p), OLD_ROOT "/%s", own[i]);
		remove(p);
	}
	if (rmdir(OLD_ROOT) == 0)
		fprintf(stderr, "[nx2] %s removed\n", OLD_ROOT);
	else
		fprintf(stderr, "[nx2] %s kept: it still holds other files\n", OLD_ROOT);
}

/* ---------------------------------------------------------------- ini -- */

static void trim(char *s)
{
	char *p = s;
	while (*p == ' ' || *p == '\t')
		p++;
	memmove(s, p, strlen(p) + 1);
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
		s[--n] = 0;
}

/* One line of f without its line break, malloc'd (any length), or NULL at
 * the end of the file. */
static char *read_line(FILE *f)
{
	size_t n = 0, cap = 128;
	char *s = malloc(cap);
	int c;
	if (!s)
		return NULL;
	while ((c = fgetc(f)) != EOF && c != '\n') {
		if (n + 1 >= cap) {
			char *t = realloc(s, cap *= 2);
			if (!t) {
				free(s);
				return NULL;
			}
			s = t;
		}
		s[n++] = (char)c;
	}
	if (c == EOF && n == 0) {
		free(s);
		return NULL;
	}
	while (n && s[n - 1] == '\r')
		n--;
	s[n] = 0;
	return s;
}

/* Cuts a comment: ";" or "#" at the start of the line or after a space, so
 * that names holding them ("Pokemon #2") are kept. */
static void strip_comment(char *s)
{
	for (char *p = s; *p; p++)
		if ((*p == ';' || *p == '#') && (p == s || p[-1] == ' ' || p[-1] == '\t')) {
			*p = 0;
			return;
		}
}

/* "[keys.Name]" (spaces around allowed) -> "keys.Name" in name; 0 if the
 * line is not a section header. Read before comments are cut, as a game's
 * name may hold ";" or "#". */
static int line_header(const char *line, char *name, size_t n)
{
	while (*line == ' ' || *line == '\t')
		line++;
	if (line[0] != '[')
		return 0;
	const char *end = strrchr(line, ']');
	size_t len = end ? (size_t)(end - line - 1) : strlen(line + 1);
	snprintf(name, n, "%.*s", (int)len, line + 1);
	trim(name);
	return 1;
}

/* Calls fn(section, key, value) for each "key = value" line */
static void ini_each(void (*fn)(const char *, const char *, const char *, void *), void *ud)
{
	FILE *f = fopen(NX2_CONFIG, "rb");
	if (!f)
		return;
	char section[300] = "";
	char *line;
	while ((line = read_line(f))) {
		if (line_header(line, section, sizeof(section))) {
			free(line);
			continue;
		}
		strip_comment(line);
		trim(line);
		char *eq = strchr(line, '=');
		if (!eq) {
			free(line);
			continue;
		}
		*eq = 0;
		char key[128], value[256];
		snprintf(key, sizeof(key), "%s", line);
		snprintf(value, sizeof(value), "%s", eq + 1);
		free(line);
		trim(key);
		trim(value);
		fn(section, key, value, ud);
	}
	fclose(f);
}

static Nx2Options opts;
static int opts_loaded;

static int on(const char *v)
{
	return !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1");
}

static void opt_cb(const char *section, const char *key, const char *value, void *ud)
{
	(void)ud;
	if (strcasecmp(section, "nx2"))
		return;
	if (!strcasecmp(key, "scaling"))
		snprintf(opts.scaling, sizeof(opts.scaling), "%s", value);
	else if (!strcasecmp(key, "yjit"))
		opts.yjit = on(value);
	else if (!strcasecmp(key, "trace"))
		opts.trace = on(value);
	else if (!strcasecmp(key, "menu"))
		snprintf(opts.menu, sizeof(opts.menu), "%s", !strcasecmp(value, "none") ? "" : value);
}

/* nx2_keymap_save replaces config.ini in three steps (config.ini ->
 * config.ini.bak, config.ini.tmp -> config.ini, remove .bak), as the SD
 * card's rename does not replace an existing file. If the console stopped
 * in between, config.ini is missing: the complete copy left is put back. */
static void config_recover(void)
{
	if (exists(NX2_CONFIG))
		return;
	if (exists(NX2_CONFIG ".tmp") && rename(NX2_CONFIG ".tmp", NX2_CONFIG) == 0)
		fprintf(stderr, "[nx2] %s restored from .tmp\n", NX2_CONFIG);
	else if (exists(NX2_CONFIG ".bak") && rename(NX2_CONFIG ".bak", NX2_CONFIG) == 0)
		fprintf(stderr, "[nx2] %s restored from .bak\n", NX2_CONFIG);
}

static void write_default_config(void)
{
	FILE *f = fopen(NX2_CONFIG, "wb");
	if (!f)
		return;
	fprintf(f,
	        "; mkxp-z NX2 options. Lines starting with ; are comments.\n"
	        "\n"
	        "[nx2]\n"
	        "; Scaling of the game picture: sharp, linear, nearest, bicubic, lanczos or\n"
	        "; integer (whole-number upscale only: sharpest text, black borders)\n"
	        "scaling = %s\n"
	        "; Ruby JIT (faster): on or off\n"
	        "yjit = %s\n"
	        "; Logs what the game does in logs/mkxp.log (slower): on or off\n"
	        "trace = %s\n"
	        "; Button opening the keyboard key menu in game (none to disable)\n"
	        "menu = MINUS\n"
	        "\n"
	        "; Buttons sending a keyboard key, for every game ([keys]) or for one game\n"
	        "; ([keys.Name], Name = the game's file or folder name without .mkxpz/.zip).\n"
	        "; Buttons: A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK UP DOWN LEFT RIGHT\n"
	        "; Keys: F1 to F12, Escape, Return, Space, Tab, Backspace, Delete, Left Shift,\n"
	        ";       Left Ctrl, Left Alt, A to Z, 0 to 9, Page Up, Page Down, Home, End\n"
	        "; A mapped button only sends its key (no longer its usual game action).\n"
	        "[keys]\n"
	        "; ZL = F5\n"
	        "\n"
	        "; [keys.Xenoverse]\n"
	        "; ZR = F8\n",
	        old_scaling[0] ? old_scaling : "sharp", old_noyjit ? "off" : "on", old_trace ? "on" : "off");
	fclose(f);
	fprintf(stderr, "[nx2] wrote %s\n", NX2_CONFIG);
}

const Nx2Options *nx2_options(void)
{
	if (opts_loaded)
		return &opts;
	opts_loaded = 1;
	snprintf(opts.scaling, sizeof(opts.scaling), "sharp");
	opts.yjit = 1;
	opts.trace = 0;
	snprintf(opts.menu, sizeof(opts.menu), "MINUS");
	config_recover();
	if (!exists(NX2_CONFIG))
		write_default_config();
	ini_each(opt_cb, NULL);
	fprintf(stderr, "[nx2] options: scaling %s, yjit %s, trace %s, menu %s\n", opts.scaling, opts.yjit ? "on" : "off",
	        opts.trace ? "on" : "off", opts.menu[0] ? opts.menu : "none");
	return &opts;
}

/* ------------------------------------------------------------ key map -- */

#define MAX_MAP 32
static struct {
	char button[16];
	char key[32];
} map[MAX_MAP];
static size_t map_n;

static char game_name[256];

static void map_set(const char *button, const char *key)
{
	if (!strcasecmp(key, "none")) {
		for (size_t i = 0; i < map_n; i++)
			if (!strcasecmp(map[i].button, button)) {
				map[i] = map[--map_n];
				return;
			}
		return;
	}
	for (size_t i = 0; i < map_n; i++)
		if (!strcasecmp(map[i].button, button)) {
			snprintf(map[i].key, sizeof(map[i].key), "%s", key);
			return;
		}
	if (map_n < MAX_MAP) {
		snprintf(map[map_n].button, sizeof(map[map_n].button), "%s", button);
		snprintf(map[map_n].key, sizeof(map[map_n].key), "%s", key);
		map_n++;
	}
}

struct map_ud {
	const char *game_section;
	int pass; /* 0: [keys], 1: [keys.<game>] */
};

static void map_cb(const char *section, const char *key, const char *value, void *ud)
{
	struct map_ud *m = ud;
	if (m->pass == 0 ? strcasecmp(section, "keys") : strcasecmp(section, m->game_section))
		return;
	map_set(key, value);
}

void nx2_keymap_load(const char *game)
{
	map_n = 0;
	snprintf(game_name, sizeof(game_name), "%s", game ? game : "");
	char sec[300];
	snprintf(sec, sizeof(sec), "keys.%s", game ? game : "");
	struct map_ud m = {sec, 0};
	ini_each(map_cb, &m);
	m.pass = 1;
	ini_each(map_cb, &m);
	for (size_t i = 0; i < map_n; i++)
		fprintf(stderr, "[nx2] key map: %s -> %s\n", map[i].button, map[i].key);
}

size_t nx2_keymap_count(void)
{
	return map_n;
}

const char *nx2_keymap_button(size_t i)
{
	return i < map_n ? map[i].button : "";
}

const char *nx2_keymap_key(size_t i)
{
	return i < map_n ? map[i].key : "";
}

const char *nx2_game(void)
{
	return game_name;
}

static void global_cb(const char *section, const char *key, const char *value, void *ud)
{
	(void)value;
	struct { const char *button; int found; } *g = ud;
	if (!strcasecmp(section, "keys") && !strcasecmp(key, g->button))
		g->found = 1;
}

/* "  ZL = F8 ; comment" -> does its key name equal button? */
static int line_is(const char *line, const char *button)
{
	char *buf = strdup(line);
	if (!buf)
		return 0;
	strip_comment(buf);
	char *eq = strchr(buf, '=');
	int is = 0;
	if (eq) {
		*eq = 0;
		trim(buf);
		is = !strcasecmp(buf, button);
	}
	free(buf);
	return is;
}

static void free_lines(char **lines, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(lines[i]);
	free(lines);
}

int nx2_keymap_save(const char *button, const char *key)
{
	if (!button || !button[0] || !game_name[0])
		return -1;
	int removing = !key || !key[0];
	struct { const char *button; int found; } g = {button, 0};
	ini_each(global_cb, &g);
	const char *value = removing ? (g.found ? "none" : NULL) : key;

	/* config.ini's lines (it is small) */
	FILE *f = fopen(NX2_CONFIG, "rb");
	char **lines = NULL;
	size_t n = 0, cap = 0;
	char *line;
	while (f && (line = read_line(f))) {
		if (n == cap) {
			char **t = realloc(lines, (cap = cap ? cap * 2 : 64) * sizeof(*lines));
			if (!t) {
				free(line);
				fclose(f);
				free_lines(lines, n);
				return -1;
			}
			lines = t;
		}
		lines[n++] = line;
	}
	if (f)
		fclose(f);

	char sec[300], name[300];
	snprintf(sec, sizeof(sec), "keys.%s", game_name);
	ssize_t head = -1, last = -1, hit = -1;
	for (size_t i = 0; i < n; i++) {
		if (line_header(lines[i], name, sizeof(name))) {
			if (head >= 0)
				break;
			if (!strcasecmp(name, sec))
				head = (ssize_t)i;
			continue;
		}
		if (head < 0)
			continue;
		if (lines[i][0])
			last = (ssize_t)i;
		if (hit < 0 && line_is(lines[i], button))
			hit = (ssize_t)i;
	}

	FILE *o = fopen(NX2_CONFIG ".tmp", "wb");
	if (!o) {
		free_lines(lines, n);
		return -1;
	}
	ssize_t after = hit >= 0 ? hit : (last >= 0 ? last : head);
	for (size_t i = 0; i < n; i++) {
		if ((ssize_t)i == hit) {
			if (value)
				fprintf(o, "%s = %s\n", button, value);
		} else {
			fprintf(o, "%s\n", lines[i]);
		}
		if (hit < 0 && head >= 0 && (ssize_t)i == after && value)
			fprintf(o, "%s = %s\n", button, value);
	}
	if (head < 0 && value)
		fprintf(o, "%s[%s]\n%s = %s\n", n && lines[n - 1][0] ? "\n" : "", sec, button, value);
	free_lines(lines, n);
	/* A short write (SD card full) must not replace the good file */
	int bad = fflush(o) != 0 || ferror(o);
	if (fclose(o) != 0 || bad) {
		remove(NX2_CONFIG ".tmp");
		fprintf(stderr, "[nx2] could not write %s.tmp\n", NX2_CONFIG);
		return -1;
	}
	/* The SD card's rename does not replace a file: the old config.ini is
	 * set aside first, so that a complete copy exists at every moment
	 * (config_recover puts it back after a power cut). */
	remove(NX2_CONFIG ".bak");
	if (exists(NX2_CONFIG) && rename(NX2_CONFIG, NX2_CONFIG ".bak") != 0) {
		fprintf(stderr, "[nx2] could not set %s aside (%d)\n", NX2_CONFIG, errno);
		remove(NX2_CONFIG ".tmp");
		return -1;
	}
	if (rename(NX2_CONFIG ".tmp", NX2_CONFIG) != 0) {
		fprintf(stderr, "[nx2] could not save %s (%d)\n", NX2_CONFIG, errno);
		rename(NX2_CONFIG ".bak", NX2_CONFIG);
		return -1;
	}
	remove(NX2_CONFIG ".bak");
	map_set(button, value ? value : "none");
	fprintf(stderr, "[nx2] saved [%s] %s = %s\n", sec, button, value ? value : "(removed)");
	return 0;
}

/* ------------------------------------------------------------- restart -- */

static char launch_nro[512], launch_entry[256];

void nx2_set_launch(const char *nro, const char *entry)
{
	snprintf(launch_nro, sizeof(launch_nro), "%s", nro ? nro : "");
	snprintf(launch_entry, sizeof(launch_entry), "%s", entry ? entry : "");
}

int nx2_restart(void)
{
	if (!launch_nro[0] || !launch_entry[0] || strchr(launch_entry, '"') || strchr(launch_nro, '"'))
		return -1;
	if (!envHasNextLoad()) {
		fprintf(stderr, "[nx2] restart: hbloader has no next-load\n");
		return -1;
	}
	char args[1024];
	snprintf(args, sizeof(args), "\"%s\" \"--nx2-game=%s\"", launch_nro, launch_entry);
	Result rc = envSetNextLoad(launch_nro, args);
	fprintf(stderr, "[nx2] restart: %s -> rc 0x%x\n", args, rc);
	return R_SUCCEEDED(rc) ? 0 : -1;
}

int nx2_restart_menu(void)
{
	if (!launch_nro[0] || strchr(launch_nro, '"'))
		return -1;
	if (!envHasNextLoad()) {
		fprintf(stderr, "[nx2] back to menu: hbloader has no next-load\n");
		return -1;
	}
	char args[600];
	snprintf(args, sizeof(args), "\"%s\"", launch_nro);
	Result rc = envSetNextLoad(launch_nro, args);
	fprintf(stderr, "[nx2] back to menu: %s -> rc 0x%x\n", args, rc);
	return R_SUCCEEDED(rc) ? 0 : -1;
}

const char *nx2_launch_arg(int argc, char **argv)
{
	static const char pre[] = "--nx2-game=";
	for (int i = 1; i < argc; i++)
		if (argv[i] && !strncmp(argv[i], pre, sizeof(pre) - 1) && argv[i][sizeof(pre) - 1])
			return argv[i] + sizeof(pre) - 1;
	return NULL;
}
