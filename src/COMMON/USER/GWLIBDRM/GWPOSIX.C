/*
 * GPUWIN GWLIBDRM - POSIX calls on DRM files (gwposix.h), over GWDRMU.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "INC/gwposix.h"
#include "INC/pthread.h"
#include <stdlib.h>
#include "../GWDRMU/GWDRMU.H"
#include "../../GWOS/GWDRMIO.H"

#undef open
#undef close
#undef ioctl
#undef mmap
#undef munmap
#undef fcntl
#undef dup

/* GWDRM's errors are Linux errno values; the C runtime numbers a few differently */
static int gw_errno(int linux_errno)
{
	switch (linux_errno) {
	case 38: return ENOSYS;
	case 62: return ETIME;
	case 95: return EOPNOTSUPP;
	case 110: return ETIMEDOUT;
	case 125: return ECANCELED;
	case 105: return ENOBUFS;
	case 11: return EAGAIN;
	default: return linux_errno;
	}
}

int gw_open(const char *path, int flags, ...)
{
	unsigned int n;
	int fd;

	if (sscanf(path, "/dev/dri/renderD%u", &n) == 1 && n >= 128)
		n -= 128;
	else if (sscanf(path, "/dev/dri/card%u", &n) != 1) {
		va_list ap;
		int mode;

		va_start(ap, flags);
		mode = va_arg(ap, int);
		va_end(ap);
		return _open(path, flags, mode);
	}
	fd = gwdrmu_open(n);
	if (fd < 0)
		errno = gw_errno(gwdrmu_errno);
	return fd;
}

int gw_close(int fd)
{
	if (!GWDRMU_IS_FD(fd))
		return _close(fd);
	if (gwdrmu_close(fd)) {
		errno = gw_errno(gwdrmu_errno);
		return -1;
	}
	return 0;
}

int gw_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	void *arg;

	va_start(ap, request);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (!GWDRMU_IS_FD(fd)) {
		errno = ENOTTY;
		return -1;
	}
	fd = gwdrmu_ioctl(fd, request, arg);
	if (fd < 0) {
		errno = gw_errno(-fd);
		return -1;
	}
	return 0;
}

static void gw_anon_add(void *p);

void *gw_mmap(void *addr, size_t len, int prot, int flags, int fd, long long offset)
{
	void *p;

	if (flags & MAP_ANONYMOUS) {    /* memory of the process's own: reserved, committed unless PROT_NONE */
		p = VirtualAlloc(addr, len, prot == PROT_NONE ? MEM_RESERVE : MEM_RESERVE | MEM_COMMIT,
				 prot == PROT_NONE ? PAGE_NOACCESS : PAGE_READWRITE);
		if (!p && addr && !(flags & MAP_FIXED))
			p = VirtualAlloc(NULL, len, prot == PROT_NONE ? MEM_RESERVE : MEM_RESERVE | MEM_COMMIT,
					 prot == PROT_NONE ? PAGE_NOACCESS : PAGE_READWRITE);
		if (!p) {
			errno = ENOMEM;
			return MAP_FAILED;
		}
		gw_anon_add(p);
		return p;
	}
	if (!GWDRMU_IS_FD(fd)) {
		errno = ENODEV;
		return MAP_FAILED;
	}
	p = gwdrmu_mmap(len, fd, (unsigned long long)offset);
	if (p == GWDRMU_MAP_FAILED) {
		errno = gw_errno(gwdrmu_errno);
		return MAP_FAILED;
	}
	return p;
}

/* anonymous mappings (VirtualAlloc), so munmap knows them from DRM mappings
 * (GWDRMU's, which are MDL views: VirtualFree must never see those) */
#define GW_ANON_MAX 256
static void *gw_anon[GW_ANON_MAX];

static int gw_anon_take(void *p)
{
	int i;

	for (i = 0; i < GW_ANON_MAX; i++)
		if (p && gw_anon[i] == p) {
			gw_anon[i] = NULL;
			return 1;
		}
	return 0;
}

static void gw_anon_add(void *p)
{
	int i;

	for (i = 0; i < GW_ANON_MAX; i++)
		if (!gw_anon[i]) {
			gw_anon[i] = p;
			return;
		}
}

int gw_munmap(void *addr, size_t len)
{
	if (gw_anon_take(addr))
		return VirtualFree(addr, 0, MEM_RELEASE) ? 0 : (errno = EINVAL, -1);
	if (gwdrmu_munmap(addr, len)) {
		errno = gw_errno(gwdrmu_errno);
		return -1;
	}
	return 0;
}

/* the device number a Linux fstat gives for a DRM descriptor: the render
 * node's (226, 128 + adapter); -1 for another descriptor. Mesa's Intel
 * buffer managers compare st_rdev to share one manager per device. */
int gw_drm_rdev(int fd)
{
	struct gwdrm_req_info info;

	if (!GWDRMU_IS_FD(fd))
		return -1;
	memset(&info, 0, sizeof(info));
	if (gwdrmu_info(fd, &info) != 0)
		return -1;
	return (226 << 8) | (128 + (int)info.adapter);
}

int gw_dup(int fd)
{
	int d;

	if (!GWDRMU_IS_FD(fd))
		return _dup(fd);
	d = gwdrmu_dup(fd);
	if (d < 0)
		errno = gw_errno(gwdrmu_errno);
	return d;
}

int gw_fcntl(int fd, int cmd, ...)
{
	switch (cmd) {
	case F_DUPFD:
	case F_DUPFD_CLOEXEC:
		return gw_dup(fd);
	case F_GETFD:
	case F_GETFL:
		return 0;
	case F_SETFD:
	case F_SETFL:
		return 0;
	default:
		errno = EINVAL;
		return -1;
	}
}

long gw_sysconf(int name)
{
	return name == _SC_PAGESIZE ? 4096 : -1;
}

int gw_asprintf(char **out, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = _vscprintf(fmt, ap);
	va_end(ap);
	*out = NULL;
	if (n < 0 || !(*out = malloc((size_t)n + 1)))
		return -1;
	va_start(ap, fmt);
	vsnprintf(*out, (size_t)n + 1, fmt, ap);
	va_end(ap);
	return n;
}

ssize_t gw_getline(char **line, size_t *n, FILE *f)
{
	size_t len = 0;
	int c;

	if (!*line || !*n) {
		*n = 128;
		*line = malloc(*n);
		if (!*line)
			return -1;
	}
	while ((c = fgetc(f)) != EOF) {
		if (len + 2 > *n) {
			char *p = realloc(*line, *n * 2);

			if (!p)
				return -1;
			*line = p;
			*n *= 2;
		}
		(*line)[len++] = (char)c;
		if (c == '\n')
			break;
	}
	if (!len)
		return -1;
	(*line)[len] = 0;
	return (ssize_t)len;
}

/* ---- pthread mutexes (INC/pthread.h) ---- */

static CRITICAL_SECTION *gw_cs(pthread_mutex_t *m)
{
	while (m->init != 2) {
		if (InterlockedCompareExchange(&m->init, 1, 0) == 0) {
			CRITICAL_SECTION *cs = HeapAlloc(GetProcessHeap(), 0, sizeof(*cs));

			InitializeCriticalSection(cs);
			m->cs = cs;
			InterlockedExchange(&m->init, 2);
		} else {
			Sleep(0);
		}
	}
	return m->cs;
}

int gw_pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a)
{
	(void)a;
	m->init = 0;
	m->cs = NULL;
	gw_cs(m);
	return 0;
}

int gw_pthread_mutex_destroy(pthread_mutex_t *m)
{
	if (m->init == 2) {
		DeleteCriticalSection(m->cs);
		HeapFree(GetProcessHeap(), 0, m->cs);
	}
	m->init = 0;
	m->cs = NULL;
	return 0;
}

int gw_pthread_mutex_lock(pthread_mutex_t *m)
{
	EnterCriticalSection(gw_cs(m));
	return 0;
}

int gw_pthread_mutex_unlock(pthread_mutex_t *m)
{
	LeaveCriticalSection(gw_cs(m));
	return 0;
}

/* CLOCK_MONOTONIC from the performance counter, CLOCK_REALTIME from the system time */
int gw_clock_gettime(int clock, struct timespec *ts)
{
	if (clock == CLOCK_MONOTONIC) {
		LARGE_INTEGER f, c;

		QueryPerformanceFrequency(&f);
		QueryPerformanceCounter(&c);
		ts->tv_sec = (time_t)(c.QuadPart / f.QuadPart);
		ts->tv_nsec = (long)((c.QuadPart % f.QuadPart) * 1000000000LL / f.QuadPart);
	} else {
		FILETIME ft;
		unsigned long long t;

		GetSystemTimeAsFileTime(&ft);
		t = ((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL;
		ts->tv_sec = (time_t)(t / 10000000);
		ts->tv_nsec = (long)(t % 10000000) * 100;
	}
	return 0;
}

int gw_usleep(unsigned int us)
{
	Sleep((us + 999) / 1000);
	return 0;
}

/* the rest of the time slice to other threads (SwitchToThread is NT 4.0 and later) */
int gw_sched_yield(void)
{
	Sleep(0);
	return 0;
}

/* weak: Mesa brings its own strndup on Windows (src/util/strndup.c) */
__attribute__((weak)) char *gw_strndup(const char *s, size_t n)
{
	size_t l = 0;
	char *d;

	while (l < n && s[l])
		l++;
	d = malloc(l + 1);
	if (d) {
		memcpy(d, s, l);
		d[l] = 0;
	}
	return d;
}

struct gw_thread_start {
	void *(*fn)(void *);
	void *arg;
	void *ret;
	HANDLE h;
};

static DWORD WINAPI gw_thread(LPVOID p)
{
	struct gw_thread_start *t = p;

	t->ret = t->fn(t->arg);
	return 0;
}

int gw_pthread_create(pthread_t *out, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
	struct gw_thread_start *t = calloc(1, sizeof(*t));
	DWORD id;

	(void)a;
	if (!t)
		return ENOMEM;
	t->fn = fn;
	t->arg = arg;
	t->h = CreateThread(NULL, 0, gw_thread, t, 0, &id);
	if (!t->h) {
		free(t);
		return EAGAIN;
	}
	*out = t;
	return 0;
}

int gw_pthread_join(pthread_t p, void **ret)
{
	struct gw_thread_start *t = p;

	WaitForSingleObject(t->h, INFINITE);
	CloseHandle(t->h);
	if (ret)
		*ret = t->ret;
	free(t);
	return 0;
}

int gw_posix_memalign(void **p, size_t align, size_t size)
{
	void *m;

	*p = NULL;
	if (align > 8)                  /* free() must release it: malloc's alignment only */
		return ENOMEM;
	m = malloc(size ? size : 1);
	if (!m)
		return ENOMEM;
	*p = m;
	return 0;
}

void *gw_memmem(const void *h, size_t hl, const void *n, size_t nl)
{
	const char *a = h;
	size_t i;

	if (!nl)
		return (void *)h;
	for (i = 0; i + nl <= hl; i++)
		if (!memcmp(a + i, n, nl))
			return (void *)(a + i);
	return NULL;
}

/* ---- <dlfcn.h> ---- */

void *gw_dlopen(const char *name, int flags)
{
	(void)flags;
	return name ? (void *)LoadLibraryA(name) : (void *)GetModuleHandleA(NULL);
}

void *gw_dlsym(void *h, const char *name)
{
	return (void *)GetProcAddress((HMODULE)h, name);
}

int gw_dlclose(void *h)
{
	return FreeLibrary((HMODULE)h) ? 0 : -1;
}

const char *gw_dlerror(void)
{
	return "dlopen failed";
}
