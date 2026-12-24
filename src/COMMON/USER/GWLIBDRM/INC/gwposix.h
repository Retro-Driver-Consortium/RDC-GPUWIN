/*
 * GPUWIN GWLIBDRM - the POSIX calls libdrm and Mesa make on a DRM file,
 * on Windows (force-included: -include gwposix.h). Descriptors of DRM files
 * (GWDRMU, from GWDRMU_FD_BASE) go to GWDRMU; every other one to the C
 * runtime. open() takes the Linux device names: /dev/dri/renderD<128+n>
 * and /dev/dri/card<n> are adapter n.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef __ASSEMBLER__	/* force-included into assembly sources too */
#ifndef GPUWIN_GWPOSIX_H
#define GPUWIN_GWPOSIX_H

#include <stddef.h>
#include <errno.h>
#include <io.h>
#include <fcntl.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* types the C runtime lacks */
typedef unsigned int gid_t;
typedef unsigned int uid_t;

/* <sys/mman.h> */
#ifndef PROT_READ
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FAILED ((void *)-1)
#endif
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x20              /* VirtualAlloc */
#define MAP_ANON MAP_ANONYMOUS
#define MAP_FIXED 0x10
#define MAP_NORESERVE 0x4000
#endif

/* <fcntl.h> parts the C runtime lacks */
#ifndef F_DUPFD
#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif

/* Linux errno values the kernel side returns that differ in the C runtime */
#ifndef ETIME
#define ETIME 137
#endif
#ifndef ECANCELED
#define ECANCELED 105
#endif

int gw_open(const char *path, int flags, ...);
int gw_close(int fd);
int gw_ioctl(int fd, unsigned long request, ...);
void *gw_mmap(void *addr, size_t len, int prot, int flags, int fd, long long offset);
int gw_munmap(void *addr, size_t len);
int gw_fcntl(int fd, int cmd, ...);
int gw_dup(int fd);

#define open gw_open
#define close gw_close
#define ioctl gw_ioctl
#define mmap gw_mmap
#define mmap64 gw_mmap
#define munmap gw_munmap
#define fcntl gw_fcntl
#define dup gw_dup
int _mkdir(const char *path);

/* GNU and POSIX 2008 string helpers the C runtime lacks */
#include <stdio.h>
int gw_asprintf(char **out, const char *fmt, ...);
ssize_t gw_getline(char **line, size_t *n, FILE *f);
#define asprintf gw_asprintf
#ifndef __cplusplus                     /* std::getline */
#define getline gw_getline
#endif

/* clock_gettime (POSIX; winpthreads' needs Vista) */
#include <time.h>
#ifndef CLOCK_MONOTONIC
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#endif
int gw_clock_gettime(int clock, struct timespec *ts);
#define clock_gettime gw_clock_gettime

/* more POSIX calls Mesa makes */
int gw_usleep(unsigned int us);
int gw_sched_yield(void);
char *gw_strndup(const char *s, size_t n);
#define usleep gw_usleep
#define sched_yield gw_sched_yield
#define strndup gw_strndup
#define readlink(path, buf, size) ((void)(path), (void)(buf), (void)(size), -1)

/* links, directories relative to a descriptor, FIFOs: none here */
#define lstat stat
#ifndef S_ISLNK
#define S_ISLNK(m) 0
#endif
#ifndef AT_FDCWD
#define AT_FDCWD (-100)
#endif
#define openat(dirfd, path, ...) ((void)(dirfd), (void)(path), errno = ENOSYS, -1)
#define mkfifoat(dirfd, path, mode) ((void)(dirfd), (void)(path), (void)(mode), errno = ENOSYS, -1)

/* aligned allocations that free() releases: malloc's own alignment only */
int gw_posix_memalign(void **p, size_t align, size_t size);
#define posix_memalign gw_posix_memalign
void *gw_memmem(const void *h, size_t hl, const void *n, size_t nl);
#define memmem gw_memmem
#define open_memstream(buf, size) ((FILE *)NULL)       /* format names of ARM modifiers only */
#define mkdir(path, ...) _mkdir(path)

/* no device nodes or users on Windows: libdrm's /dev/dri set-up fails */
#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE _SC_PAGESIZE
long gw_sysconf(int name);
#define sysconf gw_sysconf
#define getpagesize() 4096
#define geteuid() 0
#define getuid() 0
#define chown(p, u, g) (-1)
#define mknod(p, m, d) (-1)
#ifndef S_IFCHR
#define S_IFCHR 0020000
#endif

#ifdef __cplusplus
}
#endif

#endif /* GPUWIN_GWPOSIX_H */
#endif /* !__ASSEMBLER__ */
