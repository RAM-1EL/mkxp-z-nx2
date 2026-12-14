/* ruby-nx: POSIX functions Ruby uses that libounce does not have. */
#include <errno.h>
#include <malloc.h>
#include <string.h>
#include <sys/mman.h>

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    (void)addr; (void)prot; (void)off;
    if (!(flags & MAP_ANONYMOUS) || fd != -1 || len == 0) {
        errno = ENODEV;
        return MAP_FAILED;
    }
    void *p = memalign(4096, len);
    if (!p) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    memset(p, 0, len);
    return p;
}

/* Ruby only unmaps whole mappings (cont.c's fiber stack pools). */
int munmap(void *addr, size_t len) {
    (void)len;
    free(addr);
    return 0;
}

int mprotect(void *addr, size_t len, int prot) {
    (void)addr; (void)len; (void)prot;
    return 0;
}

int madvise(void *addr, size_t len, int advice) {
    (void)addr; (void)len; (void)advice;
    return 0;
}

int posix_madvise(void *addr, size_t len, int advice) {
    return madvise(addr, len, advice);
}

/* Ruby asks for its thread's stack (top address and size) to scan it in the
 * GC and to catch stack overflows. libounce's Thread knows it: the stack is
 * used through stack_mirror. */
#include <pthread.h>
#include <switch.h>

static Thread *self_thread(void) {
    Thread *t = threadGetSelf();
    return t && t->stack_mirror && t->stack_sz ? t : NULL;
}

void *pthread_get_stackaddr_np(pthread_t th) {
    (void)th;
    Thread *t = self_thread();
    if (t) return (char *)t->stack_mirror + t->stack_sz;
    /* Unknown: from here up to the next 64 KB. */
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    return (void *)((sp + 0x10000) & ~(uintptr_t)0xffff);
}

size_t pthread_get_stacksize_np(pthread_t th) {
    (void)th;
    Thread *t = self_thread();
    return t ? t->stack_sz : 128 * 1024;
}

/* POSIX calls Ruby links but the Switch has no use for: no processes, users,
 * pipes or signals. They fail the way a system without them would. */
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }
pid_t getppid(void) { return 0; }
mode_t umask(mode_t mask) { (void)mask; return 022; }
int chown(const char *path, uid_t owner, gid_t group) { (void)path; (void)owner; (void)group; return 0; }
struct passwd *getpwnam(const char *name) { (void)name; return NULL; }
void endpwent(void) {}
int pipe(int fds[2]) { (void)fds; errno = ENOSYS; return -1; }
FILE *popen(const char *cmd, const char *mode) { (void)cmd; (void)mode; errno = ENOSYS; return NULL; }
int pclose(FILE *f) { (void)f; errno = ECHILD; return -1; }
pid_t waitpid(pid_t pid, int *status, int options) { (void)pid; (void)status; (void)options; errno = ECHILD; return -1; }
int execv(const char *path, char *const argv[]) { (void)path; (void)argv; errno = ENOSYS; return -1; }
int execl(const char *path, const char *arg, ...) { (void)path; (void)arg; errno = ENOSYS; return -1; }
int execle(const char *path, const char *arg, ...) { (void)path; (void)arg; errno = ENOSYS; return -1; }
int pthread_kill(pthread_t th, int sig) { (void)th; (void)sig; return 0; }

long sysconf(int name) {
    switch (name) {
    case _SC_PAGESIZE: return 4096;
    case _SC_NPROCESSORS_ONLN:
    case _SC_NPROCESSORS_CONF: return 3;
    case _SC_CLK_TCK: return 100;
    default: errno = EINVAL; return -1;
    }
}

/* CPU time: the time since the process started is the best there is. */
int getrusage(int who, struct rusage *usage) {
    (void)who;
    memset(usage, 0, sizeof *usage);
    uint64_t ns = armTicksToNs(armGetSystemTick());
    usage->ru_utime.tv_sec = ns / 1000000000ull;
    usage->ru_utime.tv_usec = (ns / 1000) % 1000000;
    return 0;
}

/* Not atomic: lseek around read/write, then back. */
ssize_t pread(int fd, void *buf, size_t n, off_t off) {
    off_t cur = lseek(fd, 0, SEEK_CUR);
    if (cur < 0 || lseek(fd, off, SEEK_SET) < 0) return -1;
    ssize_t r = read(fd, buf, n);
    int e = errno;
    lseek(fd, cur, SEEK_SET);
    errno = e;
    return r;
}

ssize_t pwrite(int fd, const void *buf, size_t n, off_t off) {
    off_t cur = lseek(fd, 0, SEEK_CUR);
    if (cur < 0 || lseek(fd, off, SEEK_SET) < 0) return -1;
    ssize_t r = write(fd, buf, n);
    int e = errno;
    lseek(fd, cur, SEEK_SET);
    errno = e;
    return r;
}
