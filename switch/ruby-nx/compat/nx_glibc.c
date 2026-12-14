/* ruby-nx: the glibc functions YJIT's Rust code (built against aarch64
 * Linux's std, see compat/rustc-nx.sh) links. YJIT uses std for memory,
 * collections and formatting; file and process calls are refused: Linux's
 * flag values and structures differ from newlib's. */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <unistd.h>
#include <switch.h>

int *__errno_location(void) { return &errno; }

int dl_iterate_phdr(int (*cb)(void *info, size_t size, void *data), void *data) {
    (void)cb; (void)data;
    return 0;
}

unsigned long getauxval(unsigned long type) { (void)type; return 0; }

int stat64(const char *path, void *st) { (void)path; (void)st; errno = ENOSYS; return -1; }
int fstat64(int fd, void *st) { (void)fd; (void)st; errno = ENOSYS; return -1; }
int open64(const char *path, int flags, ...) { (void)path; (void)flags; errno = ENOSYS; return -1; }
off_t lseek64(int fd, off_t off, int whence) { return lseek(fd, off, whence); }

void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    /* Linux's MAP_ANONYMOUS is 0x20, as in compat/sys/mman.h. */
    return mmap(addr, len, prot, flags, fd, off);
}

/* futex and the like: std only needs them when a lock is contended, and Ruby
 * runs YJIT on one thread. */
long syscall(long number, ...) { (void)number; errno = ENOSYS; return -1; }

/* HashMap's random keys. */
ssize_t getrandom(void *buf, size_t len, unsigned int flags) {
    (void)flags;
    randomGet(buf, len);
    return (ssize_t)len;
}

struct nx_iovec { void *base; size_t len; };
ssize_t writev(int fd, const struct nx_iovec *iov, int count) {
    ssize_t total = 0;
    for (int i = 0; i < count; i++) {
        ssize_t r = write(fd, iov[i].base, iov[i].len);
        if (r < 0) return total ? total : r;
        total += r;
        if ((size_t)r < iov[i].len) break;
    }
    return total;
}
