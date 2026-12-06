/* mkxp-z NX native: the game's archive (.mkxpz / .zip) as a "game:" device.
 *
 * Desktop mkxp-z reads mkxp.json, Game.ini and preload scripts with plain
 * file I/O, and games read their own files with Ruby's File and Dir (old
 * Essentials games load Data/Scripts/NNN_*.rb that way), so the archive has to be
 * a filesystem for the whole program, not only for PhysFS. This registers a
 * newlib device that reads through PhysFS (the archive, with an overlay
 * folder on the SD card mounted above it) and sends every write to that
 * overlay folder: saves and other files a game writes land in
 * sdmc:/mkxp/native/saves/<game>/, the archive itself is never changed.
 * mkxp-z's own FileSystem then uses the same PhysFS search path. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <unistd.h>
#include <physfs.h>
#include <strings.h>

#include "nx_gamefs.h"

static char overlay_root[PATH_MAX]; /* real folder, no trailing slash */
static char game_cwd[PATH_MAX] = "/";

typedef struct {
	PHYSFS_File *pf; /* read from the archive or overlay */
	int fd;          /* or written in the overlay */
} gfile;

typedef struct {
	char **list;
	size_t idx;
	char path[PATH_MAX];
} gdir;

/* "game:/a/./b\\..\\c", or relative to the current folder -> "/a/c". */
static int norm(const char *in, char *out, size_t n)
{
	const char *colon = strchr(in, ':');
	if (colon)
		in = colon + 1;
	char tmp[PATH_MAX * 2];
	if (in[0] == '/' || in[0] == '\\')
		snprintf(tmp, sizeof(tmp), "%s", in);
	else
		snprintf(tmp, sizeof(tmp), "%s/%s", game_cwd, in);

	size_t len = 0;
	out[len++] = '/';
	const char *p = tmp;
	while (*p) {
		while (*p == '/' || *p == '\\')
			p++;
		if (!*p)
			break;
		const char *s = p;
		while (*p && *p != '/' && *p != '\\')
			p++;
		size_t l = p - s;
		if (l == 1 && s[0] == '.')
			continue;
		if (l == 2 && s[0] == '.' && s[1] == '.') {
			while (len > 1 && out[len - 1] != '/')
				len--;
			if (len > 1)
				len--;
			continue;
		}
		if (len > 1) {
			if (len + 1 >= n)
				return -1;
			out[len++] = '/';
		}
		if (len + l >= n)
			return -1;
		memcpy(out + len, s, l);
		len += l;
	}
	out[len] = 0;
	return 0;
}

/* PhysFS's name for a normalized path ("/" -> "/", "/a/b" -> "a/b"). */
static const char *pfs(const char *p)
{
	return p[1] ? p + 1 : "/";
}

static void overlay_path(const char *p, char *out, size_t n)
{
	snprintf(out, n, "%s%s", overlay_root, p[1] ? p : "");
}

static void mkdir_parents(const char *real)
{
	char tmp[PATH_MAX];
	snprintf(tmp, sizeof(tmp), "%s", real);
	/* Skip "sdmc:/". */
	char *s = strchr(tmp, ':');
	s = s ? s + 2 : tmp + 1;
	for (; *s; s++) {
		if (*s == '/') {
			*s = 0;
			mkdir(tmp, 0777);
			*s = '/';
		}
	}
}

static unsigned long path_hash(const char *p)
{
	unsigned long h = 5381;
	while (*p)
		h = h * 33 + (unsigned char)*p++;
	return h ? h : 1;
}

static int fill_stat(const char *p, struct stat *st)
{
	memset(st, 0, sizeof(*st));
	st->st_dev = 0x6761; /* "ga" */
	st->st_ino = path_hash(p);
	st->st_nlink = 1;
	st->st_blksize = 4096;
	if (!p[1]) {
		st->st_mode = S_IFDIR | 0777;
		return 0;
	}
	PHYSFS_Stat s;
	if (!PHYSFS_stat(pfs(p), &s))
		return -1;
	st->st_mode = (s.filetype == PHYSFS_FILETYPE_DIRECTORY ? S_IFDIR : S_IFREG) | 0666;
	st->st_size = s.filesize > 0 ? s.filesize : 0;
	st->st_mtime = s.modtime > 0 ? s.modtime : 0;
	st->st_atime = s.accesstime > 0 ? s.accesstime : st->st_mtime;
	st->st_ctime = s.createtime > 0 ? s.createtime : st->st_mtime;
	st->st_blocks = (st->st_size + 511) / 512;
	return 0;
}

static int is_dir(const char *p)
{
	struct stat st;
	return fill_stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Copies a file of the archive into the overlay before it is changed. */
static int copy_up(const char *p, const char *real)
{
	PHYSFS_File *in = PHYSFS_openRead(pfs(p));
	if (!in)
		return -1;
	FILE *out = fopen(real, "wb");
	if (!out) {
		PHYSFS_close(in);
		return -1;
	}
	char buf[16384];
	PHYSFS_sint64 r;
	while ((r = PHYSFS_readBytes(in, buf, sizeof(buf))) > 0)
		fwrite(buf, 1, (size_t)r, out);
	fclose(out);
	PHYSFS_close(in);
	return 0;
}

static int g_open(struct _reent *r, void *fs, const char *path, int flags, int mode)
{
	gfile *f = fs;
	char p[PATH_MAX];
	f->pf = NULL;
	f->fd = -1;
	if (norm(path, p, sizeof(p))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	int acc = flags & O_ACCMODE;
	int write = acc != O_RDONLY || (flags & O_TRUNC);
	if (!write) {
		if (is_dir(p)) {
			/* EACCES, as Windows answers: games written for it rescue
			 * that one (Essentials' pbGetFileChar opens
			 * "Graphics/Autotiles/" for an empty autotile name). */
			r->_errno = EACCES;
			return -1;
		}
		f->pf = PHYSFS_openRead(pfs(p));
		if (f->pf)
			return 0;
		if (!(flags & O_CREAT)) {
			r->_errno = ENOENT;
			return -1;
		}
	}
	char real[PATH_MAX];
	overlay_path(p, real, sizeof(real));
	mkdir_parents(real);
	struct stat st;
	if (!(flags & O_TRUNC) && stat(real, &st) != 0 && PHYSFS_exists(pfs(p)))
		copy_up(p, real);
	f->fd = open(real, flags, mode);
	if (f->fd < 0) {
		r->_errno = errno;
		return -1;
	}
	return 0;
}

static int g_close(struct _reent *r, void *fs)
{
	gfile *f = fs;
	if (f->pf)
		PHYSFS_close(f->pf);
	else if (f->fd >= 0 && close(f->fd) != 0) {
		r->_errno = errno;
		return -1;
	}
	return 0;
}

static ssize_t g_read(struct _reent *r, void *fs, char *ptr, size_t len)
{
	gfile *f = fs;
	if (f->pf) {
		PHYSFS_sint64 n = PHYSFS_readBytes(f->pf, ptr, len);
		if (n < 0) {
			r->_errno = EIO;
			return -1;
		}
		return (ssize_t)n;
	}
	ssize_t n = read(f->fd, ptr, len);
	if (n < 0)
		r->_errno = errno;
	return n;
}

static ssize_t g_write(struct _reent *r, void *fs, const char *ptr, size_t len)
{
	gfile *f = fs;
	if (f->pf) {
		r->_errno = EBADF;
		return -1;
	}
	ssize_t n = write(f->fd, ptr, len);
	if (n < 0)
		r->_errno = errno;
	return n;
}

static off_t g_seek(struct _reent *r, void *fs, off_t pos, int dir)
{
	gfile *f = fs;
	if (f->pf) {
		PHYSFS_sint64 base = 0;
		if (dir == SEEK_CUR)
			base = PHYSFS_tell(f->pf);
		else if (dir == SEEK_END)
			base = PHYSFS_fileLength(f->pf);
		PHYSFS_sint64 to = base + pos;
		if (to < 0 || !PHYSFS_seek(f->pf, (PHYSFS_uint64)to)) {
			r->_errno = EINVAL;
			return -1;
		}
		return (off_t)to;
	}
	off_t o = lseek(f->fd, pos, dir);
	if (o < 0)
		r->_errno = errno;
	return o;
}

static int g_fstat(struct _reent *r, void *fs, struct stat *st)
{
	gfile *f = fs;
	if (f->pf) {
		memset(st, 0, sizeof(*st));
		st->st_mode = S_IFREG | 0666;
		st->st_nlink = 1;
		st->st_blksize = 4096;
		PHYSFS_sint64 l = PHYSFS_fileLength(f->pf);
		st->st_size = l > 0 ? l : 0;
		return 0;
	}
	if (fstat(f->fd, st) != 0) {
		r->_errno = errno;
		return -1;
	}
	return 0;
}

static int g_stat(struct _reent *r, const char *path, struct stat *st)
{
	char p[PATH_MAX];
	if (norm(path, p, sizeof(p)) || fill_stat(p, st)) {
		r->_errno = ENOENT;
		return -1;
	}
	return 0;
}

/* Changes only the overlay: files of the archive cannot be removed. */
static int overlay_op(struct _reent *r, const char *path, int which, int mode)
{
	char p[PATH_MAX], real[PATH_MAX];
	if (norm(path, p, sizeof(p))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	overlay_path(p, real, sizeof(real));
	int rc;
	if (which == 0) {
		rc = unlink(real);
	} else if (which == 1) {
		mkdir_parents(real);
		rc = mkdir(real, mode);
	} else {
		rc = rmdir(real);
	}
	if (rc != 0) {
		r->_errno = (errno == ENOENT && PHYSFS_exists(pfs(p))) ? EROFS : errno;
		return -1;
	}
	return 0;
}

static int g_unlink(struct _reent *r, const char *path)
{
	return overlay_op(r, path, 0, 0);
}

static int g_mkdir(struct _reent *r, const char *path, int mode)
{
	return overlay_op(r, path, 1, mode);
}

static int g_rmdir(struct _reent *r, const char *path)
{
	return overlay_op(r, path, 2, 0);
}

static int g_rename(struct _reent *r, const char *from, const char *to)
{
	char a[PATH_MAX], b[PATH_MAX], ra[PATH_MAX], rb[PATH_MAX];
	if (norm(from, a, sizeof(a)) || norm(to, b, sizeof(b))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	overlay_path(a, ra, sizeof(ra));
	overlay_path(b, rb, sizeof(rb));
	struct stat st;
	if (stat(ra, &st) != 0 && PHYSFS_exists(pfs(a))) {
		mkdir_parents(ra);
		copy_up(a, ra);
	}
	mkdir_parents(rb);
	if (rename(ra, rb) != 0) {
		r->_errno = errno;
		return -1;
	}
	return 0;
}

static int g_chdir(struct _reent *r, const char *path)
{
	char p[PATH_MAX];
	if (norm(path, p, sizeof(p)) || !is_dir(p)) {
		r->_errno = ENOENT;
		return -1;
	}
	strcpy(game_cwd, p);
	return 0;
}

static DIR_ITER *g_diropen(struct _reent *r, DIR_ITER *ds, const char *path)
{
	gdir *d = ds->dirStruct;
	if (norm(path, d->path, sizeof(d->path)) || !is_dir(d->path)) {
		r->_errno = ENOENT;
		return NULL;
	}
	d->list = PHYSFS_enumerateFiles(pfs(d->path));
	d->idx = 0;
	if (!d->list) {
		r->_errno = EIO;
		return NULL;
	}
	return ds;
}

static int g_dirreset(struct _reent *r, DIR_ITER *ds)
{
	(void)r;
	((gdir *)ds->dirStruct)->idx = 0;
	return 0;
}

static int g_dirnext(struct _reent *r, DIR_ITER *ds, char *name, struct stat *st)
{
	gdir *d = ds->dirStruct;
	const char *e = d->list[d->idx];
	if (!e) {
		r->_errno = ENOENT;
		return -1;
	}
	d->idx++;
	snprintf(name, NAME_MAX + 1, "%s", e);
	if (st) {
		char p[PATH_MAX];
		snprintf(p, sizeof(p), "%s/%s", d->path[1] ? d->path : "", e);
		if (fill_stat(p, st))
			memset(st, 0, sizeof(*st));
	}
	return 0;
}

static int g_dirclose(struct _reent *r, DIR_ITER *ds)
{
	(void)r;
	gdir *d = ds->dirStruct;
	PHYSFS_freeList(d->list);
	d->list = NULL;
	return 0;
}

static const devoptab_t game_dev = {
	.name = "game",
	.structSize = sizeof(gfile),
	.open_r = g_open,
	.close_r = g_close,
	.write_r = g_write,
	.read_r = g_read,
	.seek_r = g_seek,
	.fstat_r = g_fstat,
	.stat_r = g_stat,
	.unlink_r = g_unlink,
	.chdir_r = g_chdir,
	.rename_r = g_rename,
	.mkdir_r = g_mkdir,
	.dirStateSize = sizeof(gdir),
	.diropen_r = g_diropen,
	.dirreset_r = g_dirreset,
	.dirnext_r = g_dirnext,
	.dirclose_r = g_dirclose,
	.rmdir_r = g_rmdir,
	.lstat_r = g_stat,
};

static int mounted;

int nx_gamefs_mounted(void)
{
	return mounted;
}

int nx_gamefs_mount(const char *archive, const char *overlay, const char *argv0)
{
	if (!PHYSFS_isInit() && !PHYSFS_init(argv0)) {
		fprintf(stderr, "gamefs: PHYSFS_init: %s\n", PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
		return -1;
	}
	snprintf(overlay_root, sizeof(overlay_root), "%s", overlay);
	size_t l = strlen(overlay_root);
	while (l > 1 && overlay_root[l - 1] == '/')
		overlay_root[--l] = 0;
	char probe[PATH_MAX];
	snprintf(probe, sizeof(probe), "%s/x", overlay_root);
	mkdir_parents(probe);

	if (!PHYSFS_mount(archive, "/", 1)) {
		fprintf(stderr, "gamefs: cannot mount %s: %s\n", archive,
		        PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
		return -1;
	}
	/* The overlay goes first in the search path. */
	if (!PHYSFS_mount(overlay_root, "/", 0))
		fprintf(stderr, "gamefs: cannot mount %s: %s\n", overlay_root,
		        PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
	if (AddDevice(&game_dev) < 0) {
		fprintf(stderr, "gamefs: AddDevice failed\n");
		return -1;
	}
	mounted = 1;
	fprintf(stderr, "gamefs: %s mounted as game:/, writes go to %s\n", archive, overlay_root);
	return 0;
}

static int name_cmp(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static int ends_with(const char *s, const char *ext)
{
	size_t a = strlen(s), b = strlen(ext);
	return a > b && !strcasecmp(s + a - b, ext);
}

/* The playable entries of sdmc:/mkxp/games, sorted by name: folders with a
 * Game.ini, .mkxpz and .zip archives. Returns how many (at most max), each
 * name malloc'd. */
size_t nx_game_list(char **out, size_t max)
{
	const char *games = "sdmc:/mkxp/games";
	DIR *dir = opendir(games);
	if (!dir) {
		fprintf(stderr, "gamefs: no %s folder\n", games);
		return 0;
	}
	char *names[256];
	size_t count = 0;
	struct dirent *e;
	while ((e = readdir(dir)) && count < 256)
		if (e->d_name[0] != '.')
			names[count++] = strdup(e->d_name);
	closedir(dir);
	qsort(names, count, sizeof(*names), name_cmp);

	size_t n = 0;
	for (size_t i = 0; i < count; i++) {
		char path[PATH_MAX];
		struct stat st;
		snprintf(path, sizeof(path), "%s/%s", games, names[i]);
		int ok = 0;
		if (stat(path, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				char ini[PATH_MAX];
				snprintf(ini, sizeof(ini), "%s/Game.ini", path);
				ok = stat(ini, &st) == 0;
				if (!ok)
					fprintf(stderr, "gamefs: skipped %s: no Game.ini\n", path);
			} else {
				ok = ends_with(names[i], ".mkxpz") || ends_with(names[i], ".zip");
			}
		}
		if (ok && n < max)
			out[n++] = names[i];
		else
			free(names[i]);
	}
	return n;
}

int nx_game_open(const char *argv0, const char *name, char *data_dir, size_t n)
{
	char path[PATH_MAX];
	struct stat st;
	snprintf(path, sizeof(path), "sdmc:/mkxp/games/%s", name);
	if (stat(path, &st) != 0)
		return -1;
	if (S_ISDIR(st.st_mode)) {
		snprintf(data_dir, n, "%s/", path);
		fprintf(stderr, "gamefs: game folder %s\n", path);
		return 0;
	}
	char overlay[PATH_MAX];
	snprintf(overlay, sizeof(overlay), "sdmc:/mkxp/native/saves/%s", name);
	char *dot = strrchr(overlay, '.');
	if (dot)
		*dot = 0;
	if (nx_gamefs_mount(path, overlay, argv0) != 0)
		return -1;
	snprintf(data_dir, n, "game:/");
	return 0;
}

int nx_game_select(const char *argv0, char *data_dir, size_t n)
{
	char *names[256];
	size_t count = nx_game_list(names, 256);
	int rc = -1;
	for (size_t i = 0; i < count; i++) {
		if (rc != 0)
			rc = nx_game_open(argv0, names[i], data_dir, n);
		free(names[i]);
	}
	return rc;
}
