/*
 * GWDRMTST.EXE - GWDRM on a real Windows: does through GWDRMU what Mesa's
 * winsys does (test/common/DRMTEST.H) on every GPUWIN adapter, and writes
 * the result to the console, the debugger (OutputDebugString) and
 * C:\GWDRMTST.LOG. "GWDRMTST /off", or the program copied as GWDRMOFF.EXE
 * (a Startup folder entry takes no arguments), powers the machine off
 * afterwards (unattended test runs).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include "../../src/COMMON/GWOS/GWDRMIO.H"
#include <drm/drm.h>
#include <drm/amdgpu_drm.h>
#include "../../src/COMMON/USER/GWDRMU/GWDRMU.H"
#include "../common/DRMTEST.H"

static HANDLE out, logf;
static int passed, failed;

static char *num(char *o, char *end, unsigned long v, unsigned int base, int neg)
{
	char t[12];
	int n = 0;

	if (neg && o < end)
		*o++ = '-';
	do {
		t[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	while (n && o < end)
		*o++ = t[--n];
	return o;
}

static void say(const char *f, va_list ap)
{
	char b[256], *o = b, *end = b + sizeof(b) - 2;
	DWORD w;

	for (; *f && o < end; f++) {
		if (*f != '%') {
			if (*f == '\n')
				*o++ = '\r';
			*o++ = *f;
			continue;
		}
		f++;
		if (*f == 'd') {
			int v = va_arg(ap, int);
			o = num(o, end, (unsigned long)(v < 0 ? -v : v), 10, v < 0);
		} else if (*f == 'u') {
			o = num(o, end, va_arg(ap, unsigned int), 10, 0);
		} else if (*f == 'x') {
			o = num(o, end, va_arg(ap, unsigned int), 16, 0);
		} else if (*f == 's') {
			const char *s = va_arg(ap, const char *);
			while (*s && o < end)
				*o++ = *s++;
		}
	}
	*o = 0;
	WriteFile(out, b, (DWORD)(o - b), &w, NULL);
	if (logf != INVALID_HANDLE_VALUE)
		WriteFile(logf, b, (DWORD)(o - b), &w, NULL);
	OutputDebugStringA(b);
}

static void print(const char *f, ...)
{
	va_list ap;

	va_start(ap, f);
	say(f, ap);
	va_end(ap);
}

static void check(int ok, const char *what)
{
	if (ok)
		passed++;
	else
		failed++;
	print("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static int t_ioctl(void *ctx, unsigned int cmd, void *arg)
{
	return gwdrmu_ioctl((int)(ULONG_PTR)ctx, cmd, arg);
}

static void *t_map(void *ctx, unsigned long long offset, unsigned long long size)
{
	void *p = gwdrmu_mmap((size_t)size, (int)(ULONG_PTR)ctx, offset);

	return p == GWDRMU_MAP_FAILED ? NULL : p;
}

static void poweroff(void)
{
	HANDLE tok;
	TOKEN_PRIVILEGES tp;

	if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
		LookupPrivilegeValueA(NULL, "SeShutdownPrivilege", &tp.Privileges[0].Luid);
		tp.PrivilegeCount = 1;
		tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
		AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
		CloseHandle(tok);
	}
	ExitWindowsEx(EWX_POWEROFF | EWX_FORCE, 0);
}

int main(int argc, char **argv)
{
	struct drmtest_ops o;
	unsigned int a, n = 0;
	int fd;

	out = GetStdHandle(STD_OUTPUT_HANDLE);
	logf = CreateFileA("C:\\GWDRMTST.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
			   FILE_ATTRIBUTE_NORMAL, NULL);
	print("GWDRMTST: GWDRM on Windows %u.%u\n", (unsigned int)(GetVersion() & 0xff),
	      (unsigned int)((GetVersion() >> 8) & 0xff));
	for (a = 0; a < 4; a++) {
		fd = gwdrmu_open(a);
		if (fd < 0)
			continue;
		n++;
		print("== \\\\.\\GPUWIN%u\n", a);
		o.ctx = (void *)(ULONG_PTR)fd;
		o.ioctl = t_ioctl;
		o.map = t_map;
		o.check = check;
		o.print = print;
		drmtest_run(&o);
		check(gwdrmu_close(fd) == 0, "GWDRM close");
	}
	if (!n)
		print("GWDRMTST: no GPUWIN DRM adapter (error %u)\n", (unsigned int)GetLastError());
	print("RESULT pass=%d fail=%d adapters=%u\n", passed, failed, n);
	if (logf != INVALID_HANDLE_VALUE) {
		FlushFileBuffers(logf);
		CloseHandle(logf);
	}
	{
		char me[MAX_PATH];
		DWORD k = GetModuleFileNameA(NULL, me, sizeof(me));
		int off = argc > 1 && (argv[1][1] == 'o' || argv[1][1] == 'O');

		while (k >= 8 && !off) {
			off = CompareStringA(LOCALE_SYSTEM_DEFAULT, NORM_IGNORECASE, me + k - 8, 8, "DRMOFF.E", 8) == 2;
			k--;
		}
		if (off && n)            /* none yet: the driver may be installing (next boot) */
			poweroff();
	}
	return failed || !n;
}
