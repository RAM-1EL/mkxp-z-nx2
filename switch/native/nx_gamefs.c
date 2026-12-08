/* mkxp-z NX2: the game's archive (.mkxpz / .zip) as a "game:" device.
 *
 * Desktop mkxp-z reads mkxp.json, Game.ini and preload scripts with plain
 * file I/O, and games read their own files with Ruby's File and Dir (old
 * Essentials games load Data/Scripts/NNN_*.rb that way), so the archive has to be
 * a filesystem for the whole program, not only for PhysFS. This registers a
 * newlib device that reads through PhysFS (the archive, with an overlay
 * folder on the SD card mounted above it) and sends every write to that
 * overlay folder: saves and other files a game writes land in
 * sdmc:/mkxp/saves/<game>/, the archive itself is never changed.
 * mkxp-z's own FileSystem then uses the same PhysFS search path.
 *
 * It answers as Windows would: names match whatever their case, rename
 * replaces an existing file, and a file of the archive can be deleted
 * (hidden through the overlay's .nx2-deleted list). */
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
#include <time.h>

#include "nx_gamefs.h"

static char overlay_root[PATH_MAX]; /* real folder, no trailing slash */
static void ovl_add_real(const char *real); /* overlay index, below */
static char game_cwd[PATH_MAX] = "/";

typedef struct {
	PHYSFS_File *pf; /* read from the archive or overlay */
	int fd;          /* or written in the overlay */
	char *mem;       /* or the whole file in memory, see to_mem() */
	size_t len, pos;
	char *wbuf;      /* writes to fd kept back, see wb_flush() */
	size_t wlen, wbytes, wcalls;
	double wms;
} gfile;

/* Writes to the SD card in Ruby's 8 KB pieces cost a few ms each (the file
 * grows at every piece): an Essentials save (Marshal.dump into
 * File.open("Game.rxdata", "wb")) took 450 ms. Writes are kept in a 1 MB
 * buffer per file and sent in one piece when it is full, and before any
 * read, seek, fstat or close of that file. */
#define WBUF_CAP (1u << 20)

static double now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int wb_flush(gfile *f)
{
	size_t off = 0;
	while (off < f->wlen) {
		double t = now_ms();
		ssize_t n = write(f->fd, f->wbuf + off, f->wlen - off);
		f->wms += now_ms() - t;
		f->wcalls++;
		if (n <= 0) {
			/* drop what could not be written: the caller gets the error */
			f->wlen = 0;
			return -1;
		}
		off += (size_t)n;
	}
	f->wlen = 0;
	return 0;
}

/* PhysFS seeks back in a compressed zip entry by inflating it again from
 * its start, and games seek back a lot: Essentials' readItemList and
 * pbGetSpeciesData jump between an index and its records, which turned
 * Xenoverse's 104 KB items.dat into 3.5 s of loading. On the first seek back
 * the file is read once into memory and served from there. */
#define MEM_MAX (32 << 20)

static int to_mem(gfile *f)
{
	PHYSFS_sint64 l = PHYSFS_fileLength(f->pf);
	if (l < 0 || l > MEM_MAX)
		return -1;
	char *m = malloc(l ? (size_t)l : 1);
	if (!m)
		return -1;
	PHYSFS_sint64 at = PHYSFS_tell(f->pf);
	if (!PHYSFS_seek(f->pf, 0) || PHYSFS_readBytes(f->pf, m, (PHYSFS_uint64)l) != l) {
		free(m);
		if (at >= 0)
			PHYSFS_seek(f->pf, (PHYSFS_uint64)at);
		return -1;
	}
	PHYSFS_close(f->pf);
	f->pf = NULL;
	f->mem = m;
	f->len = (size_t)l;
	f->pos = at > 0 ? (size_t)at : 0;
	return 0;
}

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

/* The overlay's real path for p; -1 if it does not fit (a cut path would
 * name another file). */
static int overlay_path(const char *p, char *out, size_t n)
{
	return (size_t)snprintf(out, n, "%s%s", overlay_root, p[1] ? p : "") < n ? 0 : -1;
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

static void lower(const char *in, char *out, size_t n)
{
	size_t i = 0;
	for (; in[i] && i + 1 < n; i++)
		out[i] = (in[i] >= 'A' && in[i] <= 'Z') ? in[i] + 32 : in[i];
	out[i] = 0;
}

/* NX2's own files in the overlay, never shown to the game */
#define DELETED_FILE ".nx2-deleted"
#define TMP_SUFFIX ".nx2-tmp"

static int hidden(const char *name)
{
	size_t l = strlen(name), t = sizeof(TMP_SUFFIX) - 1;
	return !strcmp(name, DELETED_FILE) || (l > t && !strcmp(name + l - t, TMP_SUFFIX));
}

/* ------------------------------------------------- deleted archive files --
 * The archive cannot change, so a file of it the game deletes is listed in
 * the overlay's .nx2-deleted (lower-case paths, one per line) and hidden
 * from then on; writing the file again brings it back. As on Windows,
 * File.delete of a shipped file then succeeds. */

static char **deleted;
static size_t deleted_n;

static int is_deleted(const char *p)
{
	if (!deleted_n)
		return 0;
	char l[PATH_MAX];
	lower(p, l, sizeof(l));
	for (size_t i = 0; i < deleted_n; i++)
		if (!strcmp(deleted[i], l))
			return 1;
	return 0;
}

static void deleted_save(void)
{
	char real[PATH_MAX + 16];
	snprintf(real, sizeof(real), "%s/" DELETED_FILE, overlay_root);
	if (!deleted_n) {
		remove(real);
		return;
	}
	FILE *f = fopen(real, "wb");
	if (!f)
		return;
	for (size_t i = 0; i < deleted_n; i++)
		fprintf(f, "%s\n", deleted[i]);
	fclose(f);
}

static void deleted_load(void)
{
	char real[PATH_MAX + 16], line[PATH_MAX];
	snprintf(real, sizeof(real), "%s/" DELETED_FILE, overlay_root);
	FILE *f = fopen(real, "rb");
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] != '/')
			continue;
		char **t = realloc(deleted, (deleted_n + 1) * sizeof(*deleted));
		if (!t)
			break;
		deleted = t;
		deleted[deleted_n++] = strdup(line);
	}
	fclose(f);
}

static unsigned names_gen; /* bumped by every change: drops the name cache */

static void set_deleted(const char *p, int on)
{
	char l[PATH_MAX];
	lower(p, l, sizeof(l));
	for (size_t i = 0; i < deleted_n; i++)
		if (!strcmp(deleted[i], l)) {
			if (!on) {
				free(deleted[i]);
				deleted[i] = deleted[--deleted_n];
				deleted_save();
				names_gen++;
			}
			return;
		}
	if (!on)
		return;
	char **t = realloc(deleted, (deleted_n + 1) * sizeof(*deleted));
	if (!t)
		return;
	deleted = t;
	deleted[deleted_n++] = strdup(l);
	deleted_save();
	names_gen++;
}

/* ---------------------------------------------------------- name case --
 * Windows finds "Graphics/pictures/X.PNG" when the archive holds
 * "Graphics/Pictures/x.png"; PhysFS's zip reader does not (mkxp-z's path
 * cache only covers its own loads, not the game's File and Dir). A path
 * missing as written is looked up again ignoring ASCII case, component by
 * component; results, misses included, are cached until something changes
 * through game:. */

#define NAME_BUCKETS 1024
#define NAME_MAX_ENTRIES 16384
typedef struct name_entry {
	struct name_entry *next;
	char *key; /* lower-case path */
	char *found; /* real path, or NULL: missing */
} name_entry;
static name_entry *names[NAME_BUCKETS];
static size_t names_count;
static unsigned names_cached_gen;

static void names_clear(void)
{
	for (size_t i = 0; i < NAME_BUCKETS; i++) {
		name_entry *e = names[i];
		while (e) {
			name_entry *n = e->next;
			free(e->key);
			free(e->found);
			free(e);
			e = n;
		}
		names[i] = NULL;
	}
	names_count = 0;
}

static unsigned long path_hash(const char *p)
{
	unsigned long h = 5381;
	while (*p)
		h = h * 33 + (unsigned char)*p++;
	return h ? h : 1;
}

/* The real (archive or overlay) path of normalized path p, in out: 1 if
 * it exists, 0 if not. */
static int resolve(const char *p, char *out, size_t n)
{
	if (!p[1]) {
		snprintf(out, n, "/");
		return 1;
	}
	const char *base = strrchr(p, '/') + 1;
	if (hidden(base) || is_deleted(p))
		return 0;
	if (PHYSFS_exists(pfs(p))) {
		snprintf(out, n, "%s", p);
		return 1;
	}

	if (names_cached_gen != names_gen || names_count > NAME_MAX_ENTRIES) {
		names_clear();
		names_cached_gen = names_gen;
	}
	char key[PATH_MAX];
	lower(p, key, sizeof(key));
	unsigned long b = path_hash(key) % NAME_BUCKETS;
	for (name_entry *e = names[b]; e; e = e->next)
		if (!strcmp(e->key, key)) {
			if (!e->found)
				return 0;
			snprintf(out, n, "%s", e->found);
			return 1;
		}

	/* Walk p's components, each matched ignoring case if needed */
	char cur[PATH_MAX] = "", cand[PATH_MAX];
	int ok = 1;
	const char *s = p;
	while (ok && *s) {
		s++; /* the '/' */
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		snprintf(cand, sizeof(cand), "%s/%.*s", cur, (int)l, s);
		if (!PHYSFS_exists(pfs(cand))) {
			ok = 0;
			char **list = PHYSFS_enumerateFiles(cur[0] ? cur + 1 : "/");
			for (char **i = list; list && *i; i++)
				if (strlen(*i) == l && !strncasecmp(*i, s, l) && !hidden(*i)) {
					snprintf(cand, sizeof(cand), "%s/%s", cur, *i);
					ok = 1;
					break;
				}
			PHYSFS_freeList(list);
		}
		snprintf(cur, sizeof(cur), "%s", cand);
		s += l;
	}
	if (ok && is_deleted(cur))
		ok = 0;

	name_entry *ne = malloc(sizeof(*ne));
	if (ne) {
		ne->key = strdup(key);
		ne->found = ok ? strdup(cur) : NULL;
		ne->next = names[b];
		names[b] = ne;
		names_count++;
	}
	if (ok)
		snprintf(out, n, "%s", cur);
	return ok;
}

/* A change through game: (the name cache may be stale); a file under
 * Graphics/ also drops mkxp-z's decoded image cache (iobuf.h's hook). */
#include "iobuf.h"
static void changed(const char *p)
{
	names_gen++;
	if (iobuf_write_open)
		iobuf_write_open(p);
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
	char rp[PATH_MAX];
	PHYSFS_Stat s;
	if (!resolve(p, rp, sizeof(rp)) || !PHYSFS_stat(pfs(rp), &s))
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

/* Copies the file rp of the archive into the overlay (real) before it is
 * changed: through a temporary file, so that a full SD card or a crash
 * never leaves a cut copy hiding the archive's file. */
static int copy_up(const char *rp, const char *real)
{
	PHYSFS_File *in = PHYSFS_openRead(pfs(rp));
	if (!in)
		return -1;
	char tmp[PATH_MAX + 16];
	snprintf(tmp, sizeof(tmp), "%s" TMP_SUFFIX, real);
	FILE *out = fopen(tmp, "wb");
	if (!out) {
		PHYSFS_close(in);
		return -1;
	}
	char buf[16384];
	PHYSFS_sint64 r;
	int bad = 0;
	while (!bad && (r = PHYSFS_readBytes(in, buf, sizeof(buf))) > 0)
		bad = fwrite(buf, 1, (size_t)r, out) != (size_t)r;
	bad |= r < 0 || !PHYSFS_eof(in);
	bad |= fflush(out) != 0 || ferror(out);
	bad |= fclose(out) != 0;
	PHYSFS_close(in);
	if (bad || rename(tmp, real) != 0) {
		remove(tmp);
		return -1;
	}
	ovl_add_real(real);
	return 0;
}

static int g_open(struct _reent *r, void *fs, const char *path, int flags, int mode)
{
	gfile *f = fs;
	char p[PATH_MAX], rp[PATH_MAX];
	f->pf = NULL;
	f->fd = -1;
	f->mem = NULL;
	f->len = f->pos = 0;
	f->wbuf = NULL;
	f->wlen = f->wbytes = f->wcalls = 0;
	f->wms = 0;
	if (norm(path, p, sizeof(p))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	if (hidden(strrchr(p, '/') + 1)) {
		r->_errno = EACCES;
		return -1;
	}
	int acc = flags & O_ACCMODE;
	int write = acc != O_RDONLY || (flags & O_TRUNC);
	int found = resolve(p, rp, sizeof(rp));
	if (!write) {
		if (found && is_dir(rp)) {
			/* EACCES, as Windows answers: games written for it rescue
			 * that one (Essentials' pbGetFileChar opens
			 * "Graphics/Autotiles/" for an empty autotile name). */
			r->_errno = EACCES;
			return -1;
		}
		f->pf = found ? PHYSFS_openRead(pfs(rp)) : NULL;
		if (f->pf)
			return 0;
		if (!(flags & O_CREAT)) {
			r->_errno = ENOENT;
			return -1;
		}
	}
	/* Written in the overlay under the name found (the SD card ignores
	 * case, so an existing overlay file is reused) */
	const char *wp = found ? rp : p;
	char real[PATH_MAX];
	if (overlay_path(wp, real, sizeof(real))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	mkdir_parents(real);
	struct stat st;
	if (found && !(flags & O_TRUNC) && stat(real, &st) != 0 && copy_up(rp, real) != 0) {
		r->_errno = errno ? errno : EIO;
		return -1;
	}
	f->fd = open(real, flags, mode);
	if (f->fd < 0) {
		r->_errno = errno;
		return -1;
	}
	ovl_add_real(real);
	set_deleted(wp, 0);
	changed(wp);
	return 0;
}

static int g_close(struct _reent *r, void *fs)
{
	gfile *f = fs;
	if (f->mem) {
		free(f->mem);
		f->mem = NULL;
	} else if (f->pf)
		PHYSFS_close(f->pf);
	else if (f->fd >= 0) {
		int err = 0;
		if (f->wlen && wb_flush(f) != 0)
			err = errno ? errno : EIO;
		free(f->wbuf);
		f->wbuf = NULL;
		double t = now_ms();
		if (close(f->fd) != 0 && !err)
			err = errno;
		f->wms += now_ms() - t;
		if (f->wbytes && f->wms >= 20)
			fprintf(stderr, "[nx] game:// wrote %zu bytes in %zu SD writes, %.0f ms\n", f->wbytes, f->wcalls,
			        f->wms);
		f->fd = -1;
		if (err) {
			r->_errno = err;
			return -1;
		}
	}
	return 0;
}

static ssize_t g_read(struct _reent *r, void *fs, char *ptr, size_t len)
{
	gfile *f = fs;
	if (f->mem) {
		size_t n = f->pos < f->len ? f->len - f->pos : 0;
		if (n > len)
			n = len;
		memcpy(ptr, f->mem + f->pos, n);
		f->pos += n;
		return (ssize_t)n;
	}
	if (f->pf) {
		PHYSFS_sint64 n = PHYSFS_readBytes(f->pf, ptr, len);
		if (n < 0) {
			r->_errno = EIO;
			return -1;
		}
		return (ssize_t)n;
	}
	if (f->wlen && wb_flush(f) != 0) {
		r->_errno = errno ? errno : EIO;
		return -1;
	}
	ssize_t n = read(f->fd, ptr, len);
	if (n < 0)
		r->_errno = errno;
	return n;
}

static ssize_t g_write(struct _reent *r, void *fs, const char *ptr, size_t len)
{
	gfile *f = fs;
	if (f->pf || f->mem) {
		r->_errno = EBADF;
		return -1;
	}
	f->wbytes += len;
	if (!f->wbuf && len < WBUF_CAP)
		f->wbuf = malloc(WBUF_CAP);
	if (f->wbuf && len < WBUF_CAP) {
		if (f->wlen + len > WBUF_CAP && wb_flush(f) != 0) {
			r->_errno = errno ? errno : EIO;
			return -1;
		}
		memcpy(f->wbuf + f->wlen, ptr, len);
		f->wlen += len;
		return (ssize_t)len;
	}
	if (f->wlen && wb_flush(f) != 0) {
		r->_errno = errno ? errno : EIO;
		return -1;
	}
	double t = now_ms();
	ssize_t n = write(f->fd, ptr, len);
	f->wms += now_ms() - t;
	f->wcalls++;
	if (n < 0)
		r->_errno = errno;
	return n;
}

static off_t g_seek(struct _reent *r, void *fs, off_t pos, int dir)
{
	gfile *f = fs;
	if (f->mem) {
		off_t base = dir == SEEK_CUR ? (off_t)f->pos : dir == SEEK_END ? (off_t)f->len : 0;
		off_t to = base + pos;
		if (to < 0 || (dir != SEEK_SET && dir != SEEK_CUR && dir != SEEK_END)) {
			r->_errno = EINVAL;
			return -1;
		}
		f->pos = (size_t)to;
		return to;
	}
	if (f->pf) {
		PHYSFS_sint64 base = 0;
		PHYSFS_sint64 cur = PHYSFS_tell(f->pf);
		if (dir == SEEK_CUR)
			base = cur;
		else if (dir == SEEK_END)
			base = PHYSFS_fileLength(f->pf);
		PHYSFS_sint64 to = base + pos;
		if (to >= 0 && to < cur && to_mem(f) == 0) {
			f->pos = (size_t)to;
			return (off_t)to;
		}
		if (to < 0 || !PHYSFS_seek(f->pf, (PHYSFS_uint64)to)) {
			r->_errno = EINVAL;
			return -1;
		}
		return (off_t)to;
	}
	if (f->wlen && wb_flush(f) != 0) {
		r->_errno = errno ? errno : EIO;
		return -1;
	}
	off_t o = lseek(f->fd, pos, dir);
	if (o < 0)
		r->_errno = errno;
	return o;
}

static int g_fstat(struct _reent *r, void *fs, struct stat *st)
{
	gfile *f = fs;
	if (f->pf || f->mem) {
		memset(st, 0, sizeof(*st));
		st->st_mode = S_IFREG | 0666;
		st->st_nlink = 1;
		st->st_blksize = 4096;
		PHYSFS_sint64 l = f->mem ? (PHYSFS_sint64)f->len : PHYSFS_fileLength(f->pf);
		st->st_size = l > 0 ? l : 0;
		return 0;
	}
	if (f->wlen && wb_flush(f) != 0) {
		r->_errno = errno ? errno : EIO;
		return -1;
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

/* Deletes the overlay's copy; a file of the archive is listed as deleted. */
static int g_unlink(struct _reent *r, const char *path)
{
	char p[PATH_MAX], rp[PATH_MAX], real[PATH_MAX];
	if (norm(path, p, sizeof(p))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	if (!resolve(p, rp, sizeof(rp))) {
		r->_errno = ENOENT;
		return -1;
	}
	if (is_dir(rp)) {
		r->_errno = EACCES; /* as Windows answers for a folder */
		return -1;
	}
	if (overlay_path(rp, real, sizeof(real))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	struct stat st;
	if (stat(real, &st) == 0 && unlink(real) != 0) {
		r->_errno = errno;
		return -1;
	}
	if (PHYSFS_exists(pfs(rp)))
		set_deleted(rp, 1);
	changed(rp);
	return 0;
}

static int g_mkdir(struct _reent *r, const char *path, int mode)
{
	char p[PATH_MAX], rp[PATH_MAX], real[PATH_MAX];
	if (norm(path, p, sizeof(p))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	if (resolve(p, rp, sizeof(rp))) {
		r->_errno = EEXIST;
		return -1;
	}
	if (overlay_path(p, real, sizeof(real))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	mkdir_parents(real);
	if (mkdir(real, mode) != 0) {
		r->_errno = errno;
		return -1;
	}
	ovl_add_real(real);
	changed(p);
	return 0;
}

static int g_rmdir(struct _reent *r, const char *path)
{
	char p[PATH_MAX], rp[PATH_MAX], real[PATH_MAX];
	if (norm(path, p, sizeof(p))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	if (!resolve(p, rp, sizeof(rp)) || !is_dir(rp)) {
		r->_errno = ENOENT;
		return -1;
	}
	if (overlay_path(rp, real, sizeof(real))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	struct stat st;
	if (stat(real, &st) == 0 && rmdir(real) != 0) {
		r->_errno = errno;
		return -1;
	}
	changed(rp);
	/* A folder of the archive stays: it still holds the archive's files */
	if (PHYSFS_exists(pfs(rp))) {
		r->_errno = ENOTEMPTY;
		return -1;
	}
	return 0;
}

/* Replaces an existing destination, as Ruby's File.rename does on Windows
 * (the SD card's rename refuses to); the old destination is set aside until
 * the new one is in place. */
static int g_rename(struct _reent *r, const char *from, const char *to)
{
	char a[PATH_MAX], b[PATH_MAX], ra[PATH_MAX], rb[PATH_MAX];
	char reala[PATH_MAX], realb[PATH_MAX], aside[PATH_MAX + 16];
	if (norm(from, a, sizeof(a)) || norm(to, b, sizeof(b))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	if (!resolve(a, ra, sizeof(ra))) {
		r->_errno = ENOENT;
		return -1;
	}
	int dir = is_dir(ra);
	int dest = resolve(b, rb, sizeof(rb));
	const char *wb = dest ? rb : b;
	if (overlay_path(ra, reala, sizeof(reala)) || overlay_path(wb, realb, sizeof(realb))) {
		r->_errno = ENAMETOOLONG;
		return -1;
	}
	struct stat st;
	if (stat(reala, &st) != 0) {
		if (dir) {
			r->_errno = EXDEV; /* a folder of the archive cannot move */
			return -1;
		}
		mkdir_parents(reala);
		if (copy_up(ra, reala) != 0) {
			r->_errno = EIO;
			return -1;
		}
	}
	mkdir_parents(realb);
	aside[0] = 0;
	if (dest && !dir && strcasecmp(reala, realb) && stat(realb, &st) == 0) {
		snprintf(aside, sizeof(aside), "%s" TMP_SUFFIX, realb);
		remove(aside);
		if (rename(realb, aside) != 0) {
			r->_errno = errno;
			return -1;
		}
	}
	if (rename(reala, realb) != 0) {
		r->_errno = errno;
		if (aside[0])
			rename(aside, realb);
		return -1;
	}
	if (aside[0])
		remove(aside);
	ovl_add_real(realb); /* a folder: its contents too */
	if (PHYSFS_exists(pfs(ra)))
		set_deleted(ra, 1);
	set_deleted(wb, 0);
	changed(ra);
	changed(wb);
	return 0;
}

static int g_chdir(struct _reent *r, const char *path)
{
	char p[PATH_MAX], rp[PATH_MAX];
	if (norm(path, p, sizeof(p)) || !resolve(p, rp, sizeof(rp)) || !is_dir(rp)) {
		r->_errno = ENOENT;
		return -1;
	}
	strcpy(game_cwd, rp);
	return 0;
}

static DIR_ITER *g_diropen(struct _reent *r, DIR_ITER *ds, const char *path)
{
	gdir *d = ds->dirStruct;
	char p[PATH_MAX];
	if (norm(path, p, sizeof(p)) || !resolve(p, d->path, sizeof(d->path)) || !is_dir(d->path)) {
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
	const char *e;
	char p[PATH_MAX];
	for (;;) {
		e = d->list[d->idx];
		if (!e) {
			r->_errno = ENOENT;
			return -1;
		}
		d->idx++;
		if ((size_t)snprintf(p, sizeof(p), "%s/%s", d->path[1] ? d->path : "", e) >= sizeof(p))
			continue; /* too long to reach anyway */
		if (!hidden(e) && !is_deleted(p))
			break;
	}
	snprintf(name, NAME_MAX + 1, "%s", e);
	if (st && fill_stat(p, st))
		memset(st, 0, sizeof(*st));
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

/* ------------------------------------------------------ overlay index --
 * The overlay sits first in PhysFS's search path, so every lookup of the
 * game's files (stat, open, directory listing) asked the SD card first: one
 * miss of ~1 ms each, 30,000 of them for Infinite Fusion's path cache (33 s
 * of a 50 s start), and one per image loaded during play. The overlay is
 * now mounted through this archiver, which keeps the overlay's paths in
 * memory (read once at mount, then added to by every change made through
 * game:) and only touches the SD card for paths that are there. A path
 * listed but gone is just a slower miss. */

#include <pthread.h>

#define OVL_BUCKETS 4096
typedef struct ovl_entry {
	struct ovl_entry *next;
	char key[]; /* lower-case path relative to the overlay, "" = root */
} ovl_entry;
static ovl_entry *ovl[OVL_BUCKETS];
static pthread_mutex_t ovl_lock = PTHREAD_MUTEX_INITIALIZER;
static size_t ovl_count;

static int ovl_has_locked(const char *key)
{
	for (ovl_entry *e = ovl[path_hash(key) % OVL_BUCKETS]; e; e = e->next)
		if (!strcmp(e->key, key))
			return 1;
	return 0;
}

/* rel: relative to the overlay, no leading '/' */
static int ovl_has(const char *rel)
{
	char key[PATH_MAX];
	lower(rel, key, sizeof(key));
	pthread_mutex_lock(&ovl_lock);
	int r = !key[0] || ovl_has_locked(key);
	pthread_mutex_unlock(&ovl_lock);
	return r;
}

/* Adds rel and its parent folders. */
static void ovl_add(const char *rel)
{
	char key[PATH_MAX];
	lower(rel, key, sizeof(key));
	pthread_mutex_lock(&ovl_lock);
	for (;;) {
		if (key[0] && !ovl_has_locked(key)) {
			size_t l = strlen(key);
			ovl_entry *e = malloc(sizeof(*e) + l + 1);
			if (e) {
				memcpy(e->key, key, l + 1);
				unsigned long b = path_hash(key) % OVL_BUCKETS;
				e->next = ovl[b];
				ovl[b] = e;
				ovl_count++;
			}
		}
		char *sl = strrchr(key, '/');
		if (!sl)
			break;
		*sl = 0;
	}
	pthread_mutex_unlock(&ovl_lock);
}

static void ovl_scan(const char *rel);

/* A real path inside the overlay (sdmc:/...), after a change. */
static void ovl_add_real(const char *real)
{
	size_t l = strlen(overlay_root);
	if (strncmp(real, overlay_root, l) || real[l] != '/')
		return;
	const char *base = strrchr(real, '/') + 1;
	if (hidden(base))
		return;
	ovl_add(real + l + 1);
	struct stat st;
	if (stat(real, &st) == 0 && S_ISDIR(st.st_mode))
		ovl_scan(real + l + 1);
}

static void ovl_scan(const char *rel)
{
	char real[PATH_MAX];
	if ((size_t)snprintf(real, sizeof(real), "%s%s%s", overlay_root, rel[0] ? "/" : "", rel) >= sizeof(real))
		return;
	DIR *d = opendir(real);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || hidden(de->d_name))
			continue;
		char sub[PATH_MAX], full[PATH_MAX];
		if ((size_t)snprintf(sub, sizeof(sub), "%s%s%s", rel, rel[0] ? "/" : "", de->d_name) >= sizeof(sub))
			continue;
		ovl_add(sub);
		struct stat st;
		if ((size_t)snprintf(full, sizeof(full), "%s/%s", overlay_root, sub) < sizeof(full) &&
		    stat(full, &st) == 0 && S_ISDIR(st.st_mode))
			ovl_scan(sub);
	}
	closedir(d);
}

static void ovl_real(const char *rel, char *out, size_t n)
{
	snprintf(out, n, "%s%s%s", overlay_root, rel[0] ? "/" : "", rel);
}

typedef struct {
	FILE *f;
	char path[];
} ovl_file;

static PHYSFS_sint64 ovlio_read(PHYSFS_Io *io, void *buf, PHYSFS_uint64 len)
{
	ovl_file *o = io->opaque;
	size_t r = fread(buf, 1, (size_t)len, o->f);
	if (r < len && ferror(o->f)) {
		PHYSFS_setErrorCode(PHYSFS_ERR_IO);
		return -1;
	}
	return (PHYSFS_sint64)r;
}

static PHYSFS_sint64 ovlio_write(PHYSFS_Io *io, const void *b, PHYSFS_uint64 l)
{
	PHYSFS_setErrorCode(PHYSFS_ERR_READ_ONLY);
	return -1;
}

static int ovlio_seek(PHYSFS_Io *io, PHYSFS_uint64 off)
{
	ovl_file *o = io->opaque;
	if (fseeko(o->f, (off_t)off, SEEK_SET) != 0) {
		PHYSFS_setErrorCode(PHYSFS_ERR_IO);
		return 0;
	}
	return 1;
}

static PHYSFS_sint64 ovlio_tell(PHYSFS_Io *io)
{
	return ftello(((ovl_file *)io->opaque)->f);
}

static PHYSFS_sint64 ovlio_length(PHYSFS_Io *io)
{
	struct stat st;
	if (fstat(fileno(((ovl_file *)io->opaque)->f), &st) != 0) {
		PHYSFS_setErrorCode(PHYSFS_ERR_IO);
		return -1;
	}
	return st.st_size;
}

static PHYSFS_Io *ovlio_open(const char *real);

static PHYSFS_Io *ovlio_duplicate(PHYSFS_Io *io)
{
	ovl_file *o = io->opaque;
	PHYSFS_Io *d = ovlio_open(o->path);
	if (d && !ovlio_seek(d, (PHYSFS_uint64)ftello(o->f))) {
		d->destroy(d);
		return NULL;
	}
	return d;
}

static int ovlio_flush(PHYSFS_Io *io)
{
	return 1;
}

static void ovlio_destroy(PHYSFS_Io *io)
{
	ovl_file *o = io->opaque;
	fclose(o->f);
	free(o);
	free(io);
}

static PHYSFS_Io *ovlio_open(const char *real)
{
	FILE *f = fopen(real, "rb");
	if (!f) {
		PHYSFS_setErrorCode(PHYSFS_ERR_NOT_FOUND);
		return NULL;
	}
	size_t l = strlen(real);
	ovl_file *o = malloc(sizeof(*o) + l + 1);
	PHYSFS_Io *io = malloc(sizeof(*io));
	if (!o || !io) {
		free(o);
		free(io);
		fclose(f);
		PHYSFS_setErrorCode(PHYSFS_ERR_OUT_OF_MEMORY);
		return NULL;
	}
	o->f = f;
	memcpy(o->path, real, l + 1);
	io->version = 0;
	io->opaque = o;
	io->read = ovlio_read;
	io->write = ovlio_write;
	io->seek = ovlio_seek;
	io->tell = ovlio_tell;
	io->length = ovlio_length;
	io->duplicate = ovlio_duplicate;
	io->flush = ovlio_flush;
	io->destroy = ovlio_destroy;
	return io;
}

static void *ovl_openArchive(PHYSFS_Io *io, const char *name, int forWrite, int *claimed)
{
	*claimed = 1;
	if (forWrite) {
		PHYSFS_setErrorCode(PHYSFS_ERR_READ_ONLY);
		return NULL;
	}
	return io; /* destroyed in closeArchive */
}

static PHYSFS_EnumerateCallbackResult ovl_enumerate(void *opaque, const char *dirname, PHYSFS_EnumerateCallback cb,
                                                    const char *origdir, void *data)
{
	if (!ovl_has(dirname))
		return PHYSFS_ENUM_OK;
	char real[PATH_MAX];
	ovl_real(dirname, real, sizeof(real));
	DIR *d = opendir(real);
	if (!d)
		return PHYSFS_ENUM_OK;
	PHYSFS_EnumerateCallbackResult r = PHYSFS_ENUM_OK;
	struct dirent *de;
	while (r == PHYSFS_ENUM_OK && (de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || hidden(de->d_name))
			continue;
		r = cb(data, origdir, de->d_name);
		if (r == PHYSFS_ENUM_ERROR)
			PHYSFS_setErrorCode(PHYSFS_ERR_APP_CALLBACK);
	}
	closedir(d);
	return r;
}

static PHYSFS_Io *ovl_openRead(void *opaque, const char *name)
{
	if (!ovl_has(name)) {
		PHYSFS_setErrorCode(PHYSFS_ERR_NOT_FOUND);
		return NULL;
	}
	char real[PATH_MAX];
	ovl_real(name, real, sizeof(real));
	return ovlio_open(real);
}

static PHYSFS_Io *ovl_openWrite(void *opaque, const char *name)
{
	PHYSFS_setErrorCode(PHYSFS_ERR_READ_ONLY);
	return NULL;
}

static int ovl_remove(void *opaque, const char *name)
{
	PHYSFS_setErrorCode(PHYSFS_ERR_READ_ONLY);
	return 0;
}

static int ovl_stat(void *opaque, const char *name, PHYSFS_Stat *out)
{
	if (!ovl_has(name)) {
		PHYSFS_setErrorCode(PHYSFS_ERR_NOT_FOUND);
		return 0;
	}
	char real[PATH_MAX];
	ovl_real(name, real, sizeof(real));
	struct stat st;
	if (stat(real, &st) != 0) {
		PHYSFS_setErrorCode(PHYSFS_ERR_NOT_FOUND);
		return 0;
	}
	out->filesize = S_ISDIR(st.st_mode) ? 0 : st.st_size;
	out->modtime = st.st_mtime;
	out->createtime = st.st_ctime;
	out->accesstime = st.st_atime;
	out->filetype = S_ISDIR(st.st_mode) ? PHYSFS_FILETYPE_DIRECTORY : PHYSFS_FILETYPE_REGULAR;
	out->readonly = 0;
	return 1;
}

static void ovl_closeArchive(void *opaque)
{
	PHYSFS_Io *io = opaque;
	if (io)
		io->destroy(io);
}

static const PHYSFS_Archiver ovl_archiver = {
	0,
	{"NX2OVL", "mkxp-z NX2 save overlay (indexed folder)", "mkxp-z NX2", "", 0},
	ovl_openArchive,
	ovl_enumerate,
	ovl_openRead,
	ovl_openWrite,
	ovl_openWrite,
	ovl_remove,
	ovl_remove,
	ovl_stat,
	ovl_closeArchive,
};

static int ovl_mount(void)
{
	static const char dummy = 0;
	ovl_scan("");
	if (!PHYSFS_registerArchiver(&ovl_archiver) &&
	    PHYSFS_getLastErrorCode() != PHYSFS_ERR_DUPLICATE)
		return 0;
	if (!PHYSFS_mountMemory(&dummy, 1, NULL, "overlay.nx2ovl", "/", 0))
		return 0;
	fprintf(stderr, "gamefs: overlay indexed, %zu entries\n", ovl_count);
	return 1;
}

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
	deleted_load();

	if (!PHYSFS_mount(archive, "/", 1)) {
		fprintf(stderr, "gamefs: cannot mount %s: %s\n", archive,
		        PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
		return -1;
	}
	/* The overlay goes first in the search path, indexed; plain folder
	 * mount if that fails. */
	if (!ovl_mount() && !PHYSFS_mount(overlay_root, "/", 0))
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

/* The game's INI in dir: Game.ini, or else another .ini with a [Game]
 * section (Pokemon Uranium ships Uranium.ini and Uranium.rgssad, named after
 * its Uranium.exe). Writes its name without .ini to stem; 0 if none. */
int nx_find_game_ini(const char *dir, char *stem, size_t n)
{
	char path[PATH_MAX];
	struct stat st;
	snprintf(path, sizeof(path), "%s/Game.ini", dir);
	if (stat(path, &st) == 0) {
		snprintf(stem, n, "Game");
		return 1;
	}
	DIR *d = opendir(dir);
	if (!d)
		return 0;
	int found = 0;
	struct dirent *e;
	while (!found && (e = readdir(d))) {
		size_t len = strlen(e->d_name);
		if (len < 5 || strcasecmp(e->d_name + len - 4, ".ini") || len - 4 >= n)
			continue;
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path))
			continue;
		FILE *f = fopen(path, "rb");
		if (!f)
			continue;
		char line[256];
		while (fgets(line, sizeof(line), f)) {
			char *l = line;
			if ((unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF)
				l += 3;
			if (!strncasecmp(l, "[Game]", 6)) {
				memcpy(stem, e->d_name, len - 4);
				stem[len - 4] = 0;
				found = 1;
				break;
			}
		}
		fclose(f);
	}
	closedir(d);
	return found;
}

/* The playable entries of sdmc:/mkxp/games, sorted by name: folders with a
 * game INI (nx_find_game_ini), .mkxpz and .zip archives. Returns how many (at most max), each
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
		int ok = 0;
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", games, names[i]) < sizeof(path) &&
		    stat(path, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				char stem[256];
				ok = nx_find_game_ini(path, stem, sizeof(stem));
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
	snprintf(overlay, sizeof(overlay), "sdmc:/mkxp/saves/%s", name);
	char *dot = strrchr(overlay, '.');
	if (dot)
		*dot = 0;
	if (nx_gamefs_mount(path, overlay, argv0) != 0)
		return -1;
	snprintf(data_dir, n, "game:/");
	return 0;
}
