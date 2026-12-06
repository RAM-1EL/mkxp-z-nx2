/*
 * mkxp-z NX: read buffering for files opened read-only.
 *
 * PhysFS reads games (and .mkxpz zips) with plain open/read/lseek. Its zip
 * reader asks for a few bytes at a time, and on the Switch every read() is
 * a request to the filesystem service: Xenoverse did 540,000 reads of 330
 * bytes on average at startup, 20 s in all. Here the linker sends the core's
 * open, read, lseek and close calls (-Wl,--wrap=...) through a buffer per
 * read-only file descriptor. Files opened for writing are not touched.
 *
 * The buffer adapts: a read after a jump fills 4 KB, each fill that follows
 * the previous one doubles, up to 256 KB. A fixed 64 KB buffer read 1.3 GB
 * at Xenoverse's startup, as the zip reader jumps around a lot.
 *
 * It also counts the real reads for the frontend's log.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "iobuf.h"

#define IOBUF_MIN (4 * 1024)
#define IOBUF_SIZE (256 * 1024)
#define IOBUF_MAX_FD 1024

int __real_open(const char *path, int flags, ...);
ssize_t __real_read(int fd, void *buf, size_t n);
off_t __real_lseek(int fd, off_t off, int whence);
int __real_close(int fd);

struct iobuf {
    bool on;
    pthread_mutex_t lock;
    char *data;
    off_t data_off;  /* file offset of data[0] */
    size_t data_len; /* valid bytes in data */
    size_t fill;     /* size of the next fill if it follows the previous one */
    off_t pos;       /* the caller's file offset */
    off_t kpos;      /* the descriptor's real offset */
};

static struct iobuf bufs[IOBUF_MAX_FD];
static pthread_once_t bufs_once = PTHREAD_ONCE_INIT;

uint64_t iobuf_reads, iobuf_bytes, iobuf_ticks;
uint64_t (*iobuf_clock)(void);
void (*iobuf_write_open)(const char *path);

static void bufs_init(void) {
    for (int i = 0; i < IOBUF_MAX_FD; i++) pthread_mutex_init(&bufs[i].lock, NULL);
}

static ssize_t counted_read(int fd, void *buf, size_t n) {
    uint64_t t0 = iobuf_clock ? iobuf_clock() : 0;
    ssize_t r = __real_read(fd, buf, n);
    if (iobuf_clock) __atomic_fetch_add(&iobuf_ticks, iobuf_clock() - t0, __ATOMIC_RELAXED);
    __atomic_fetch_add(&iobuf_reads, 1, __ATOMIC_RELAXED);
    if (r > 0) __atomic_fetch_add(&iobuf_bytes, (uint64_t)r, __ATOMIC_RELAXED);
    return r;
}

static struct iobuf *get(int fd) {
    if (fd < 0 || fd >= IOBUF_MAX_FD) return NULL;
    pthread_once(&bufs_once, bufs_init);
    struct iobuf *b = &bufs[fd];
    pthread_mutex_lock(&b->lock);
    if (!b->on) {
        pthread_mutex_unlock(&b->lock);
        return NULL;
    }
    return b;
}

static void put(struct iobuf *b) {
    pthread_mutex_unlock(&b->lock);
}

/* Moves the descriptor's real offset to the caller's offset. */
static bool sync_kpos(int fd, struct iobuf *b) {
    if (b->kpos == b->pos) return true;
    off_t r = __real_lseek(fd, b->pos, SEEK_SET);
    if (r < 0) return false;
    b->kpos = r;
    return true;
}

int __wrap_open(const char *path, int flags, ...) {
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    int fd = __real_open(path, flags, mode);
    if (fd >= 0 && fd < IOBUF_MAX_FD) {
        pthread_once(&bufs_once, bufs_init);
        struct iobuf *b = &bufs[fd];
        pthread_mutex_lock(&b->lock);
        /* Every new descriptor starts unbuffered: a previous one of the same
         * number may have been closed without close() (fdopen + fclose,
         * dup2), and buffering a file opened for writing would swallow its
         * seeks (a save written at the wrong offset). */
        b->on = false;
        b->data_len = 0;
        if ((flags & O_ACCMODE) != O_RDONLY) {
            pthread_mutex_unlock(&b->lock);
            if (iobuf_write_open) iobuf_write_open(path);
            return fd;
        }
        if (!b->data) b->data = malloc(IOBUF_SIZE);
        b->on = b->data != NULL;
        b->data_off = 0;
        b->data_len = 0;
        b->fill = IOBUF_MIN;
        b->pos = b->kpos = 0;
        pthread_mutex_unlock(&b->lock);
    }
    return fd;
}

ssize_t __wrap_read(int fd, void *buf, size_t n) {
    struct iobuf *b = get(fd);
    if (!b) return counted_read(fd, buf, n);
    char *out = buf;
    size_t done = 0;
    ssize_t err = 0;
    while (done < n) {
        /* From the buffer. */
        if (b->pos >= b->data_off && b->pos < b->data_off + (off_t)b->data_len) {
            size_t at = (size_t)(b->pos - b->data_off), k = b->data_len - at;
            if (k > n - done) k = n - done;
            memcpy(out + done, b->data + at, k);
            done += k;
            b->pos += k;
            continue;
        }
        if (!sync_kpos(fd, b)) {
            err = -1;
            break;
        }
        /* Sequential reading doubles the fill, a jump starts again small. */
        bool follows = b->data_len > 0 && b->pos == b->data_off + (off_t)b->data_len;
        size_t fill = follows ? b->fill * 2 : IOBUF_MIN;
        if (fill > IOBUF_SIZE) fill = IOBUF_SIZE;
        if (n - done >= fill) {
            /* Large reads go straight to the caller's memory. */
            ssize_t r = counted_read(fd, out + done, n - done);
            if (r <= 0) {
                err = r;
                break;
            }
            done += r;
            b->pos += r;
            b->kpos = b->pos;
            continue;
        }
        ssize_t r = counted_read(fd, b->data, fill);
        b->fill = fill;
        if (r <= 0) {
            b->data_len = 0;
            err = r;
            break;
        }
        b->data_off = b->pos;
        b->data_len = r;
        b->kpos = b->pos + r;
    }
    put(b);
    /* Like read(): what was read, else 0 at the end of the file or -1. */
    return done > 0 ? (ssize_t)done : err;
}

off_t __wrap_lseek(int fd, off_t off, int whence) {
    struct iobuf *b = get(fd);
    if (!b) return __real_lseek(fd, off, whence);
    off_t r;
    if (whence == SEEK_SET || whence == SEEK_CUR) {
        r = whence == SEEK_SET ? off : b->pos + off;
        if (r < 0) {
            errno = EINVAL;
            r = -1;
        } else {
            /* No request: the next read moves the real offset if needed. */
            b->pos = r;
        }
    } else {
        r = __real_lseek(fd, off, whence);
        if (r >= 0) b->pos = b->kpos = r;
    }
    put(b);
    return r;
}

int __wrap_close(int fd) {
    struct iobuf *b = get(fd);
    if (b) {
        b->on = false;
        b->data_len = 0;
        put(b);
    }
    return __real_close(fd);
}
