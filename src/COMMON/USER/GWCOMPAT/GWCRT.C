/*
 * GPUWIN GWCRT - the C runtime of the 32-bit user-mode DLLs is CRTDLL.DLL:
 * every 32-bit Windows from NT 3.1 and 95 on has it, while MSVCRT.DLL came
 * with NT 4.0 and 95 OSR2. The two have the same functions under the same
 * names (and the same FILE and struct lconv), so BUILD.PY only writes
 * CRTDLL.DLL into the import table in the place of MSVCRT.DLL, after checking
 * every name. The few functions CRTDLL.DLL does not have are here:
 *
 *   _setjmp3, longjmp              the registers, no unwinding (they only
 *                                  jump inside one DLL, never over a handler)
 *   _beginthreadex, _endthreadex   CreateThread, with a place for the thread's
 *                                  identifier (NT 3.x and 9x insist on one);
 *                                  CRTDLL.DLL makes and frees its data of a
 *                                  thread by itself
 *   _lock, _unlock                 critical sections, one for each number
 *   _fstati64, _fstat64,           on the file's Windows handle
 *   _stati64, _lseeki64, _filelengthi64
 *   _wfopen, getwc, putwc          through fopen, fgetwc and fputwc
 *   __mb_cur_max                   1: the "C" locale
 *   _heapwalk, _set_error_mode, __setusermatherr   nothing to do
 *
 * and one group it has, but not well enough:
 *
 *   malloc, calloc, realloc,       a heap of the DLL's own. Windows 95's
 *   free, _msize, _strdup          free(NULL) runs into an exception that the
 *                                  system swallows, thousands of times a
 *                                  second in a compiler, and the blocks of
 *                                  95 to ME are only aligned to 4 bytes: here
 *                                  they are to 16 (8 on NT, as the ABI asks)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef _WIN64
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sys/stat.h>
#include <io.h>
#include <errno.h>
#include <stdio.h>
#include <wchar.h>
#undef getwc
#undef putwc

/* both the import pointer and the plain name, as GWCOMPAT.C has them */
#define GWR_CRT(ret, name, fn, params, args)                                    \
	void *gwr_imp_##name __asm__("__imp__" #name) = (void *)fn;             \
	ret __cdecl gwr_d_##name params __asm__("_" #name);                     \
	ret __cdecl gwr_d_##name params { return fn args; }

/* ---- setjmp and longjmp ----
 * jmp_buf as Microsoft's: ebp ebx edi esi esp eip, the exception list */
__asm__(".text\n"
	".globl __setjmp3\n"
	"__setjmp3:\n"
	"	movl	4(%esp), %eax\n"
	"	movl	%ebp, 0(%eax)\n"
	"	movl	%ebx, 4(%eax)\n"
	"	movl	%edi, 8(%eax)\n"
	"	movl	%esi, 12(%eax)\n"
	"	movl	%esp, 16(%eax)\n"
	"	movl	(%esp), %edx\n"
	"	movl	%edx, 20(%eax)\n"
	"	movl	%fs:0, %edx\n"
	"	movl	%edx, 24(%eax)\n"
	"	xorl	%eax, %eax\n"
	"	ret\n"
	".globl _longjmp\n"
	"_longjmp:\n"
	"	movl	4(%esp), %edx\n"
	"	movl	8(%esp), %eax\n"
	"	testl	%eax, %eax\n"
	"	jnz	1f\n"
	"	incl	%eax\n"
	"1:	movl	24(%edx), %ecx\n"
	"	movl	%ecx, %fs:0\n"
	"	movl	0(%edx), %ebp\n"
	"	movl	4(%edx), %ebx\n"
	"	movl	8(%edx), %edi\n"
	"	movl	12(%edx), %esi\n"
	"	movl	16(%edx), %esp\n"
	"	movl	20(%edx), %ecx\n"
	"	movl	%ecx, (%esp)\n"
	"	ret\n"
	".data\n"
	".balign 4\n"
	".globl __imp___setjmp3\n"
	"__imp___setjmp3:	.long __setjmp3\n"
	".globl __imp__longjmp\n"
	"__imp__longjmp:	.long _longjmp\n"
	".text\n");

/* ---- memory ---- */

#include "GWHEAP.H"

/* Windows 2000 and later: their own heap, which knows better lists; before: GWHEAP.H */
static HANDLE gwr_heap_h;
static int gwr_own = -1;

static int gwr_old(void)
{
	if (gwr_own < 0) {
		DWORD v = GetVersion();

		if (!(v & 0x80000000) && LOBYTE(LOWORD(v)) >= 5) {
			HANDLE h = HeapCreate(0, 0x10000, 0);

			if (InterlockedCompareExchange((volatile LONG *)&gwr_heap_h, (LONG)h, 0) != 0)
				HeapDestroy(h);
			gwr_own = 0;
		} else {
			gwr_own = 1;
		}
	}
	return gwr_own;
}

static void *__cdecl gwr_malloc(size_t n)
{
	void *p = gwr_old() ? gwh_alloc(n) : n > 0xFFFFFFE0u ? NULL : HeapAlloc(gwr_heap_h, 0, n);

	if (!p)
		errno = ENOMEM;
	return p;
}

static void *__cdecl gwr_calloc(size_t n, size_t size)
{
	void *p = NULL;

	if (!size || n <= 0xFFFFFFE0u / size) {
		n *= size;
		if (!gwr_old()) {
			p = HeapAlloc(gwr_heap_h, HEAP_ZERO_MEMORY, n);
		} else if ((p = gwh_alloc(n)) != NULL && !(((gwh_block *)((char *)p - GWH_HEAD))->size & GWH_ALONE)) {
			ZeroMemory(p, n);       /* a piece of its own is zero already */
		}
	}
	if (!p)
		errno = ENOMEM;
	return p;
}

static void __cdecl gwr_free(void *p)
{
	if (!p)
		return;
	if (gwr_old())
		gwh_free(p);
	else
		HeapFree(gwr_heap_h, 0, p);
}

static size_t __cdecl gwr_msize(void *p)
{
	return gwr_old() ? gwh_msize(p) : HeapSize(gwr_heap_h, 0, p);
}

static void *__cdecl gwr_realloc(void *p, size_t n)
{
	void *q;
	size_t old;

	if (!p)
		return gwr_malloc(n);
	if (!n) {
		gwr_free(p);
		return NULL;
	}
	if (!gwr_old()) {
		q = HeapReAlloc(gwr_heap_h, 0, p, n);
		if (!q)
			errno = ENOMEM;
		return q;
	}
	if ((q = gwh_resize(p, n)) != NULL)
		return q;
	old = gwh_msize(p);
	q = gwr_malloc(n);
	if (!q)
		return NULL;
	CopyMemory(q, p, old < n ? old : n);
	gwh_free(p);
	return q;
}

static char *__cdecl gwr_strdup(const char *s)
{
	size_t n = 0;
	char *p;

	if (!s)
		return NULL;
	while (s[n++])
		;
	p = gwr_malloc(n);
	if (p)
		CopyMemory(p, s, n);
	return p;
}

GWR_CRT(void *, malloc, gwr_malloc, (size_t n), (n))
GWR_CRT(void *, calloc, gwr_calloc, (size_t n, size_t size), (n, size))
GWR_CRT(void *, realloc, gwr_realloc, (void *p, size_t n), (p, n))
GWR_CRT(void, free, gwr_free, (void *p), (p))
GWR_CRT(size_t, _msize, gwr_msize, (void *p), (p))
GWR_CRT(char *, _strdup, gwr_strdup, (const char *s), (s))
GWR_CRT(char *, strdup, gwr_strdup, (const char *s), (s))

/* ---- threads ---- */

struct gwr_start {
	unsigned(__stdcall *fn)(void *);
	void *arg;
};

static DWORD WINAPI gwr_thread(LPVOID p)
{
	struct gwr_start s = *(struct gwr_start *)p;

	HeapFree(GetProcessHeap(), 0, p);
	return s.fn(s.arg);
}

static uintptr_t __cdecl gwr_beginthreadex(void *sec, unsigned stack, unsigned(__stdcall *fn)(void *), void *arg,
					    unsigned flags, unsigned *id)
{
	struct gwr_start *s = HeapAlloc(GetProcessHeap(), 0, sizeof(*s));
	HANDLE h = NULL;
	DWORD none;

	if (s) {
		s->fn = fn;
		s->arg = arg;
		h = CreateThread(sec, stack, gwr_thread, s, flags, id ? (DWORD *)id : &none);
		if (!h)
			HeapFree(GetProcessHeap(), 0, s);
	}
	if (!h)
		errno = EAGAIN;
	return (uintptr_t)h;
}

static void __cdecl gwr_endthreadex(unsigned code)
{
	ExitThread(code);
}

GWR_CRT(uintptr_t, _beginthreadex, gwr_beginthreadex,
	(void *sec, unsigned stack, unsigned(__stdcall *fn)(void *), void *arg, unsigned flags, unsigned *id),
	(sec, stack, fn, arg, flags, id))
GWR_CRT(void, _endthreadex, gwr_endthreadex, (unsigned code), (code))

/* ---- the runtime's locks ---- */

#define GWR_LOCKS 48
static CRITICAL_SECTION gwr_cs[GWR_LOCKS];
static volatile LONG gwr_cs_state[GWR_LOCKS];           /* 0 new, 1 being made, 2 ready */

static void __cdecl gwr_lock(int n)
{
	unsigned i = (unsigned)n % GWR_LOCKS;

	while (gwr_cs_state[i] != 2) {
		if (InterlockedCompareExchange(&gwr_cs_state[i], 1, 0) == 0) {
			InitializeCriticalSection(&gwr_cs[i]);
			InterlockedExchange(&gwr_cs_state[i], 2);
		} else {
			Sleep(0);
		}
	}
	EnterCriticalSection(&gwr_cs[i]);
}

static void __cdecl gwr_unlock(int n)
{
	LeaveCriticalSection(&gwr_cs[(unsigned)n % GWR_LOCKS]);
}

GWR_CRT(void, _lock, gwr_lock, (int n), (n))
GWR_CRT(void, _unlock, gwr_unlock, (int n), (n))

/* ---- files with 64-bit sizes ---- */

static long long gwr_time(FILETIME f)
{
	long long t = ((long long)f.dwHighDateTime << 32) | f.dwLowDateTime;

	return t ? (t - 116444736000000000LL) / 10000000 : 0;
}

static int __cdecl gwr_fstati64(int fd, struct _stati64 *st)
{
	HANDLE h = (HANDLE)_get_osfhandle(fd);
	BY_HANDLE_FILE_INFORMATION i;
	char *p = (char *)st;
	size_t n;

	if (h == INVALID_HANDLE_VALUE) {
		errno = EBADF;
		return -1;
	}
	for (n = sizeof(*st); n--;)
		*p++ = 0;
	st->st_nlink = 1;
	if ((GetFileType(h) & ~FILE_TYPE_REMOTE) != FILE_TYPE_DISK) {
		st->st_mode = GetFileType(h) == FILE_TYPE_PIPE ? _S_IFIFO : _S_IFCHR;
		st->st_dev = st->st_rdev = fd;
		return 0;
	}
	if (!GetFileInformationByHandle(h, &i)) {
		errno = EBADF;
		return -1;
	}
	st->st_mode = _S_IFREG | _S_IREAD | (i.dwFileAttributes & FILE_ATTRIBUTE_READONLY ? 0 : _S_IWRITE);
	st->st_size = ((long long)i.nFileSizeHigh << 32) | i.nFileSizeLow;
	st->st_mtime = (time_t)gwr_time(i.ftLastWriteTime);
	st->st_atime = i.ftLastAccessTime.dwLowDateTime ? (time_t)gwr_time(i.ftLastAccessTime) : st->st_mtime;
	st->st_ctime = i.ftCreationTime.dwLowDateTime ? (time_t)gwr_time(i.ftCreationTime) : st->st_mtime;
	return 0;
}

static long long __cdecl gwr_lseeki64(int fd, long long off, int from)
{
	HANDLE h = (HANDLE)_get_osfhandle(fd);
	LONG high = (LONG)(off >> 32);
	DWORD low;

	if (h == INVALID_HANDLE_VALUE) {
		errno = EBADF;
		return -1;
	}
	SetLastError(NO_ERROR);
	low = SetFilePointer(h, (LONG)off, &high, from);        /* SEEK_SET, CUR, END are FILE_BEGIN, ... */
	if (low == 0xFFFFFFFF && GetLastError() != NO_ERROR) {
		errno = EINVAL;
		return -1;
	}
	return ((long long)high << 32) | low;
}

/* the same with 64-bit times */
static int __cdecl gwr_fstat64(int fd, struct _stat64 *st)
{
	struct _stati64 s;
	char *p = (char *)st;
	size_t n;

	if (gwr_fstati64(fd, &s))
		return -1;
	for (n = sizeof(*st); n--;)
		*p++ = 0;
	st->st_dev = s.st_dev;
	st->st_rdev = s.st_rdev;
	st->st_mode = s.st_mode;
	st->st_nlink = 1;
	st->st_size = s.st_size;
	st->st_mtime = s.st_mtime;
	st->st_atime = s.st_atime;
	st->st_ctime = s.st_ctime;
	return 0;
}

static int __cdecl gwr_stati64(const char *name, struct _stati64 *st)
{
	WIN32_FIND_DATAA f;
	HANDLE h;
	DWORD a = GetFileAttributesA(name);
	char *p = (char *)st;
	size_t n;

	if (a == 0xFFFFFFFF) {
		errno = ENOENT;
		return -1;
	}
	for (n = sizeof(*st); n--;)
		*p++ = 0;
	st->st_nlink = 1;
	st->st_mode = (a & FILE_ATTRIBUTE_DIRECTORY ? _S_IFDIR | _S_IEXEC : _S_IFREG) | _S_IREAD |
		      (a & FILE_ATTRIBUTE_READONLY ? 0 : _S_IWRITE);
	h = FindFirstFileA(name, &f);           /* a drive's root has no entry */
	if (h != INVALID_HANDLE_VALUE) {
		FindClose(h);
		st->st_size = ((long long)f.nFileSizeHigh << 32) | f.nFileSizeLow;
		st->st_mtime = (time_t)gwr_time(f.ftLastWriteTime);
		st->st_atime = f.ftLastAccessTime.dwLowDateTime ? (time_t)gwr_time(f.ftLastAccessTime) : st->st_mtime;
		st->st_ctime = f.ftCreationTime.dwLowDateTime ? (time_t)gwr_time(f.ftCreationTime) : st->st_mtime;
	}
	return 0;
}

static long long __cdecl gwr_filelengthi64(int fd)
{
	struct _stati64 s;

	return gwr_fstati64(fd, &s) ? -1 : s.st_size;
}

static FILE *__cdecl gwr_wfopen(const wchar_t *name, const wchar_t *mode)
{
	char n[MAX_PATH], m[16];

	if (!WideCharToMultiByte(CP_ACP, 0, name, -1, n, sizeof(n), NULL, NULL) ||
	    !WideCharToMultiByte(CP_ACP, 0, mode, -1, m, sizeof(m), NULL, NULL)) {
		errno = ENOENT;
		return NULL;
	}
	return fopen(n, m);
}

GWR_CRT(int, _fstat64, gwr_fstat64, (int fd, struct _stat64 *st), (fd, st))
GWR_CRT(int, _stati64, gwr_stati64, (const char *name, struct _stati64 *st), (name, st))
GWR_CRT(long long, _filelengthi64, gwr_filelengthi64, (int fd), (fd))
GWR_CRT(FILE *, _wfopen, gwr_wfopen, (const wchar_t *name, const wchar_t *mode), (name, mode))
GWR_CRT(wint_t, getwc, fgetwc, (FILE *f), (f))
GWR_CRT(wint_t, putwc, fputwc, (wchar_t c, FILE *f), (c, f))
GWR_CRT(int, _fstati64, gwr_fstati64, (int fd, struct _stati64 *st), (fd, st))
GWR_CRT(long long, _lseeki64, gwr_lseeki64, (int fd, long long off, int from), (fd, off, from))

/* ---- the rest ---- */

static int gwr_mb_cur_max = 1;
void *gwr_imp_mb_cur_max __asm__("__imp____mb_cur_max") = &gwr_mb_cur_max;

static int __cdecl gwr_heapwalk(void *entry)
{
	(void)entry;
	return -5;                      /* _HEAPEND: nothing to list */
}

static int __cdecl gwr_set_error_mode(int mode)
{
	(void)mode;
	return 0;
}

static void __cdecl gwr_setusermatherr(void *fn)
{
	(void)fn;
}

GWR_CRT(int, _heapwalk, gwr_heapwalk, (void *entry), (entry))
GWR_CRT(int, _set_error_mode, gwr_set_error_mode, (int mode), (mode))
GWR_CRT(void, __setusermatherr, gwr_setusermatherr, (void *fn), (fn))
#endif
