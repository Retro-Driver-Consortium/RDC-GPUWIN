/*
 * GWSETUP.EXE - installs the GPUWIN display driver on the running Windows:
 *
 *   Windows NT 3.1 to 4.0    the miniport and display driver are copied to
 *                            SYSTEM32, the gpuwin service and its Device0
 *                            settings are written (these systems have no
 *                            Plug and Play for the display), the display
 *                            service that ran before is switched off (VGA's
 *                            stays, for the VGA boot option)
 *   Windows 2000, XP, 2003   (x86 and x64 builds) every display adapter
 *                            the INF lists is updated through Plug and Play
 *                            (newdev.dll UpdateDriverForPlugAndPlayDevices)
 *   Windows 95, 98, ME       the INF goes to INF, the drivers to SYSTEM, and
 *                            each display adapter the INF lists is set to be
 *                            found again at the next start, when Windows
 *                            installs it from the INF
 *
 * and then, from the folder GL, the 3D interfaces for programs: OpenGL
 * (GWGL32.DLL, GWSW3D.DLL), Vulkan (VULKAN-1.DLL), every DirectDraw and
 * Direct3D this Windows does not have, OPENGL32.DLL where Windows has none or
 * only OpenGL 1.0, the 3D test, and WINSIMD (1.3 or later) where Windows does
 * not keep the SSE2 registers by itself: NT 3.1 to 4.0, 95 and the first 98.
 * The control panel goes to the Windows folder, with icons in the Start menu
 * or Program Manager.
 *
 * The files are taken from the folder GWSETUP.EXE is in, or from its
 * family's folder below it (the release layout: NT\NT3X, NT\NT4,
 * 2KXP\I386, 2KXP\AMD64, WIN9X); GPUWIN.FW from that folder or FIRMWARE.
 *
 * Usage: GWSETUP [/S] [/R] [/U] [/N] [/G] [/K]
 *   A window with these choices; what was done is in GWSETUP.LOG next to it.
 *   /S  silent: no window, starts at once
 *   /R  restart Windows when done
 *   /U  unsigned drivers without asking (2000/XP: driver signing policy
 *       set to Ignore for the install, then put back)
 *   /N  no 3D interfaces: the display driver alone
 *   /G  the 3D interfaces alone (the driver is there already)
 *   /K  Microsoft's DDRAW.DLL, D3D8.DLL and D3D9.DLL stay, or come back: else
 *       programs get GPUWIN's: on Windows 95 to ME by the list KnownDLLs of the registry,
 *       on 2000, XP and Server 2003 through GWINIT.DLL (AppInit_DLLs),
 *       on NT 4.0 in their place (they are kept as DDRAW.OLD, D3D8.OLD and D3D9.OLD)
 *
 * Only APIs of Windows NT 3.1 and Windows 95 are linked (no C runtime:
 * NT 3.1 has no MSVCRT.DLL); the Plug and Play ones are looked up at run
 * time.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddeml.h>
#include <setupapi.h>
#include "../MESA/GWSIMD.H"
#include "GWSETUP.H"

/* the package: GPUWIN, or a vendor package (GW_BASE GWAMD, GW_SVC gwamd; the
 * build sets them for each vendor folder of bin/) */
#ifndef GW_BASE
#define GW_BASE "GPUWIN"
#endif
#ifndef GW_SVC
#define GW_SVC "gpuwin"
#endif

/* SETUP3D.EXE of WINVBE: the same 3D files for the driver that is there (GW_WINVBE; no
 * display driver, no GPUWIN control panel) */
#ifdef GW_WINVBE
#define GW_NAME "WINVBE"
#define GW_VERSION "1.4"
#define GW_FOLDER "3D"
#define GW_TEST "WVB3D.EXE"
#define GW_SETTINGS "WINVBECF.EXE"
#define GW_SETTINGS_NAME "WINVBE Settings"
#define GW_SETUP_NAME "WINVBE 3D Setup"
#define GW_LOG "SETUP3D.LOG"
#define GW_ONLY_3D 1
#define GW_X64 "3D\\AMD64\\SETUP3D.EXE"
#else
#define GW_NAME "GPUWIN"
#define GW_VERSION "0.1.0"
#define GW_FOLDER "GL"
#define GW_TEST "GW3D.EXE"
#define GW_SETTINGS "GWPANEL.EXE"
#define GW_SETTINGS_NAME "GPUWIN Control Panel"
#define GW_SETUP_NAME "GPUWIN Setup"
#define GW_LOG "GWSETUP.LOG"
#define GW_ONLY_3D 0
#define GW_X64 "2KXP\\AMD64\\GWSETUP.EXE"
#endif

/* ---- what the C runtime would give (NT 3.1 has no MSVCRT.DLL) ---------------- */

static size_t gw_strlen(const char *s)
{
	return (size_t)lstrlenA(s);
}

/* lstrcpynA came with NT 3.5 */
static void gw_copyn(char *d, const char *s, int n)
{
	while (--n > 0 && *s)
		*d++ = *s++;
	*d = 0;
}

static char *gw_strstr(const char *h, const char *n)
{
	size_t k = gw_strlen(n);

	for (; *h; h++)
		if (!memcmp(h, n, k))
			return (char *)h;
	return k ? NULL : (char *)h;
}

static char *gw_strchr(const char *s, int c)
{
	for (; *s; s++)
		if (*s == (char)c)
			return (char *)s;
	return NULL;
}

static char *gw_strrchr(const char *s, int c)
{
	const char *r = NULL;

	for (; *s; s++)
		if (*s == (char)c)
			r = s;
	return (char *)r;
}

static void gw_upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s -= 32;
}

/* memcpy, memset and memcmp: GCC may call them for structure copies */
void *memcpy(void *d, const void *s, size_t n)
{
	char *a = d;
	const char *b = s;

	while (n--)
		*a++ = *b++;
	return d;
}

void *memset(void *d, int c, size_t n)
{
	char *a = d;

	while (n--)
		*a++ = (char)c;
	return d;
}

int memcmp(const void *x, const void *y, size_t n)
{
	const unsigned char *a = x, *b = y;

	for (; n; n--, a++, b++)
		if (*a != *b)
			return *a - *b;
	return 0;
}

#define strlen gw_strlen
#define strstr gw_strstr
#define strchr gw_strchr
#define strrchr gw_strrchr
#define _strupr gw_upper
#define _stricmp lstrcmpiA
#define strcpy lstrcpyA
#define strcat lstrcatA
#define sprintf wsprintfA
#define lstrcpynA gw_copyn
#define vsprintf wvsprintfA

static HANDLE logf = INVALID_HANDLE_VALUE;

static void log_write(const char *s)
{
	DWORD n;

	if (logf != INVALID_HANDLE_VALUE)
		WriteFile(logf, s, (DWORD)gw_strlen(s), &n, NULL);
}

static void log_flush(void)
{
	if (logf != INVALID_HANDLE_VALUE)
		FlushFileBuffers(logf);
}

static HWND dlg;                /* the window, NULL when silent */
static char l_state[256], l_result[1024];

/* for the window's thread: the installation runs beside it */
#define WM_LINE (WM_APP + 1)    /* lParam: a line for the details */
#define WM_ENDED (WM_APP + 2)   /* wParam: it went well */

static int silent, restart, unsigned_ok, no_3d, only_3d = GW_ONLY_3D, new_dx = 1, need_restart = 1;
static char here[MAX_PATH], logpath[MAX_PATH];

static void say(const char *f, ...)
{
	char b[1024];
	va_list ap;

	va_start(ap, f);
	vsprintf(b, f, ap);
	va_end(ap);
	log_write(b);
	log_write("\r\n");
	if (dlg)
		SendMessageA(dlg, WM_LINE, 0, (LPARAM)b);
	OutputDebugStringA(b);
	OutputDebugStringA("\n");
}

static void tell(const char *f, ...)
{
	char b[1024];
	va_list ap;

	va_start(ap, f);
	vsprintf(b, f, ap);
	va_end(ap);
	say("%s", b);
	gw_copyn(l_result, b, sizeof(l_result));        /* the window shows it at the end */
}

static int exists(const char *p)
{
	return GetFileAttributesA(p) != 0xffffffffu;
}

/* path = dir\name */
static void join(char *out, const char *dir, const char *name)
{
	size_t n = strlen(dir);

	strcpy(out, dir);
	if (n && out[n - 1] != '\\')
		strcat(out, "\\");
	strcat(out, name);
}

/* the folder holding the family's files: here, or here\sub */
static int find_files(const char *sub, const char *probe, char *dir)
{
	char p[MAX_PATH];

	join(p, here, probe);
	if (exists(p)) {
		strcpy(dir, here);
		return 1;
	}
	join(dir, here, sub);
	join(p, dir, probe);
	return exists(p);
}

/* how far the copying is, in KB; whole is 0 before the 3D files */
static volatile LONG copied, whole;

/* CopyFile() in pieces, for the bar in the window */
static BOOL copy_file(const char *from, const char *to)
{
	static BYTE *buf;
	enum { PIECE = 262144 };
	HANDLE in, out;
	FILETIME t;
	DWORD n, w, err = 0;

	if (!buf)
		buf = VirtualAlloc(NULL, PIECE, MEM_COMMIT, PAGE_READWRITE);
	if (!buf)
		return CopyFileA(from, to, FALSE);
	in = CreateFileA(from, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (in == INVALID_HANDLE_VALUE)
		return FALSE;
	out = CreateFileA(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (out == INVALID_HANDLE_VALUE) {
		err = GetLastError();
		CloseHandle(in);
		SetLastError(err);
		return FALSE;
	}
	for (;;) {
		if (!ReadFile(in, buf, PIECE, &n, NULL)) {
			err = GetLastError();
			break;
		}
		if (!n)
			break;
		if (!WriteFile(out, buf, n, &w, NULL) || w != n) {
			err = w != n ? ERROR_DISK_FULL : GetLastError();
			break;
		}
		if (whole)
			InterlockedExchange((LONG *)&copied, copied + (LONG)(n >> 10));
	}
	if (!err && GetFileTime(in, NULL, NULL, &t))
		SetFileTime(out, NULL, NULL, &t);
	CloseHandle(in);
	if (!CloseHandle(out) && !err)
		err = GetLastError();
	if (err) {
		DeleteFileA(to);
		SetLastError(err);
	}
	return !err;
}

/* files for which the disk was too small, and how much room they need, in KB */
static char nofit[200];
static LONG nofit_kb;

/* after a failed copy: was the disk full? */
static int no_room(const char *from, const char *name, DWORD err)
{
	WIN32_FIND_DATAA f;
	HANDLE h;

	if (err != ERROR_DISK_FULL && err != ERROR_HANDLE_DISK_FULL)
		return 0;
	h = FindFirstFileA(from, &f);
	if (h != INVALID_HANDLE_VALUE) {
		nofit_kb += (LONG)(f.nFileSizeLow >> 10) + 1;
		FindClose(h);
	}
	if (strlen(nofit) + strlen(name) + 3 < sizeof(nofit)) {
		if (nofit[0])
			strcat(nofit, ", ");
		strcat(nofit, name);
	}
	return 1;
}

/* the size of all files of a folder, in KB */
static LONG folder_kb(const char *dir)
{
	WIN32_FIND_DATAA f;
	char p[MAX_PATH];
	LONG kb = 0;
	HANDLE h;

	join(p, dir, "*.*");
	h = FindFirstFileA(p, &f);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	do
		if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			kb += (LONG)(f.nFileSizeLow >> 10);
	while (FindNextFileA(h, &f));
	FindClose(h);
	return kb;
}

static int copy_to(const char *srcdir, const char *name, const char *dstdir)
{
	char s[MAX_PATH], d[MAX_PATH];

	join(s, srcdir, name);
	join(d, dstdir, name);
	SetFileAttributesA(d, FILE_ATTRIBUTE_NORMAL);
	if (!copy_file(s, d)) {
		DWORD err = GetLastError();

		say("copy %s to %s: error %lu", s, d, err);
		return no_room(s, name, err) ? -1 : 0;
	}
	say("copied %s to %s", name, dstdir);
	return 1;
}

static int copy_later(const char *srcdir, const char *name, const char *dstdir);

/* a file that may be in use: then the old one is put aside */
static int put_file(const char *srcdir, const char *name, const char *dstdir)
{
	char d[MAX_PATH], old[MAX_PATH], *p;
	int n;

	join(d, srcdir, name);
	if (!exists(d))
		return 0;
	n = copy_to(srcdir, name, dstdir);
	if (n)
		return n > 0;           /* -1: the disk is full, nothing else helps */
	join(d, dstdir, name);
	strcpy(old, d);
	p = strrchr(old, '.');
	if (!p || p < strrchr(old, '\\'))
		return 0;
	strcpy(p, ".GWO");
	SetFileAttributesA(old, FILE_ATTRIBUTE_NORMAL);
	DeleteFileA(old);
	if (MoveFileA(d, old))
		return copy_to(srcdir, name, dstdir) > 0;
	return copy_later(srcdir, name, dstdir);
}

/* GPUWIN.FW (firmware) next to the drivers, or in FIRMWARE */
static void copy_firmware(const char *dir, const char *dst)
{
	char p[MAX_PATH], fw[MAX_PATH];

	join(p, dir, GW_BASE ".FW");
	if (exists(p)) {
		copy_to(dir, GW_BASE ".FW", dst);
		return;
	}
	join(fw, here, "FIRMWARE");
	join(p, fw, GW_BASE ".FW");
	if (exists(p))
		copy_to(fw, GW_BASE ".FW", dst);
	else
		say("no GPUWIN.FW: GPUs that need firmware (Radeon HD, amdgpu, newer Intel) stay unused");
}

/* Windows 95 to ME: a file in use is replaced at the next start (WININIT.INI) */
static int later(const char *src, const char *dst)
{
	char tmp[MAX_PATH], ini[MAX_PATH], *p, line[MAX_PATH * 2 + 4];
	HANDLE h;
	DWORD n;
	static const char sect[] = "[rename]\r\n";

	if (!(GetVersion() & 0x80000000u))
		return 0;
	strcpy(tmp, dst);
	p = strrchr(tmp, '.');
	if (!p)
		return 0;
	strcpy(p, ".GWN");
	SetFileAttributesA(tmp, FILE_ATTRIBUTE_NORMAL);
	if (!CopyFileA(src, tmp, FALSE))
		return 0;
	GetWindowsDirectoryA(ini, sizeof(ini));
	join(ini, ini, "WININIT.INI");
	/* the names are keys here, and one may stand more than once: written by
	 * hand, at the end of the section if it is the last, as it always is */
	h = CreateFileA(ini, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, 0, NULL);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	if (!SetFilePointer(h, 0, NULL, FILE_END))
		WriteFile(h, sect, sizeof(sect) - 1, &n, NULL);
	sprintf(line, "%s=%s\r\n", dst, tmp);
	WriteFile(h, line, (DWORD)strlen(line), &n, NULL);
	CloseHandle(h);
	say("%s is in use: replaced at the next start", dst);
	return 1;
}

static int copy_later(const char *srcdir, const char *name, const char *dstdir)
{
	char src[MAX_PATH], dst[MAX_PATH];

	join(src, srcdir, name);
	join(dst, dstdir, name);
	return later(src, dst);
}

static LONG set_dword(HKEY k, const char *name, DWORD v)
{
	return RegSetValueExA(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
}

static LONG set_sz(HKEY k, const char *name, const char *v, DWORD type)
{
	DWORD n = (DWORD)strlen(v) + 1;
	char list[256];

	if (type == REG_MULTI_SZ && n < sizeof(list)) {
		memset(list, 0, sizeof(list));
		memcpy(list, v, n);
		v = list;
		n++;            /* the list's closing NUL */
	}
	return RegSetValueExA(k, name, 0, type, (const BYTE *)v, n);
}

/* ---- Windows NT 3.1 to 4.0 ----------------------------------------------------- */

/* NT 3.1 shows its desktop on the first display that answers, and the drivers of a group start in
 * the order of their tags in GroupOrderList, those without one last: VGA would come first. A tag
 * of the list that no driver in use has. 0: no list, no tag needed */
static DWORD video_tag(void)
{
	HKEY list, svcs, k;
	DWORD order[65], n = sizeof(order), i, j, len, start, tag, type;
	char name[128], group[32], used[65];

	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\GroupOrderList", 0, KEY_READ, &list))
		return 0;
	memset(order, 0, sizeof(order));
	i = RegQueryValueExA(list, "Video", NULL, &type, (BYTE *)order, &n);
	RegCloseKey(list);
	if (i || n < 8 || !order[0])
		return 0;
	if (order[0] > n / 4 - 1)
		order[0] = n / 4 - 1;
	memset(used, 0, sizeof(used));
	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services", 0, KEY_READ, &svcs))
		return 0;
	for (i = 0; len = sizeof(name), !RegEnumKeyExA(svcs, i, name, &len, NULL, NULL, NULL, NULL); i++) {
		if (!lstrcmpiA(name, GW_SVC) || RegOpenKeyExA(svcs, name, 0, KEY_READ, &k))
			continue;
		start = 4;
		tag = 0;
		group[0] = 0;
		n = sizeof(group);
		RegQueryValueExA(k, "Group", NULL, &type, (BYTE *)group, &n);
		n = 4;
		RegQueryValueExA(k, "Start", NULL, &type, (BYTE *)&start, &n);
		n = 4;
		RegQueryValueExA(k, "Tag", NULL, &type, (BYTE *)&tag, &n);
		if (!lstrcmpiA(group, "Video") && start < 4)
			for (j = 1; j <= order[0]; j++)
				if (order[j] == tag)
					used[j] = 1;
		RegCloseKey(k);
	}
	RegCloseKey(svcs);
	for (j = 1; j <= order[0]; j++)
		if (!used[j])
			return order[j];
	return 0;
}

/* the service of the display that runs now (\Device\Video0 in the device
 * map: ...\Services\<name>\Device0), unless it is VGA's */
static void disable_old_display(void)
{
	HKEY k;
	char path[512], *p, *e, svc[128];
	DWORD n = sizeof(path), type;

	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\VIDEO", 0, KEY_READ, &k))
		return;
	if (RegQueryValueExA(k, "\\Device\\Video0", NULL, &type, (BYTE *)path, &n)) {
		RegCloseKey(k);
		return;
	}
	RegCloseKey(k);
	p = strstr(path, "Services\\");
	if (!p)
		p = strstr(path, "SERVICES\\");
	if (!p)
		return;
	p += 9;
	e = strchr(p, '\\');
	if (!e || e - p >= (int)sizeof(svc))
		return;
	memcpy(svc, p, e - p);
	svc[e - p] = 0;
	if (!_stricmp(svc, "gpuwin") || !_stricmp(svc, "gwamd") || !_stricmp(svc, "gwintel") ||
	    !_stricmp(svc, "gwnv") || !_stricmp(svc, "gwvirt") || !_stricmp(svc, "gwother") || !_stricmp(svc, "vga") || !_stricmp(svc, "VgaSave") ||
	    !_stricmp(svc, "VgaStart"))
		return;
	sprintf(path, "SYSTEM\\CurrentControlSet\\Services\\%s", svc);
	if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &k)) {
		set_dword(k, "Start", 4);   /* SERVICE_DISABLED */
		RegCloseKey(k);
		say("display service %s switched off", svc);
	}
}

static int install_nt_legacy(int major)
{
	char dir[MAX_PATH], sys[MAX_PATH], drv[MAX_PATH];
	HKEY k, d;
	DWORD disp;

	if (!find_files(major >= 4 ? "NT\\NT4" : "NT\\NT3X", GW_BASE ".SYS", dir)) {
		tell("The GPUWIN files for Windows NT %d.x were not found next to GWSETUP.EXE.", major);
		return 0;
	}
	GetSystemDirectoryA(sys, sizeof(sys));
	join(drv, sys, "DRIVERS");
	if (!put_file(dir, GW_BASE ".SYS", drv) || !put_file(dir, GW_BASE ".DLL", sys)) {
		tell("The driver could not be copied to %s (administrator rights are needed).", sys);
		return 0;
	}
	copy_firmware(dir, sys);
	disable_old_display();
	if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\" GW_SVC, 0, NULL, 0,
			    KEY_ALL_ACCESS, NULL, &k, &disp)) {
		tell("The " GW_SVC " service could not be written (administrator rights are needed).");
		return 0;
	}
	set_dword(k, "Type", 1);             /* kernel driver */
	set_dword(k, "Start", 1);            /* system start */
	set_dword(k, "ErrorControl", 0);
	set_sz(k, "Group", "Video", REG_SZ);
	disp = video_tag();
	if (disp)
		set_dword(k, "Tag", disp);
	set_sz(k, "ImagePath", "System32\\drivers\\" GW_SVC ".sys", REG_EXPAND_SZ);
	if (!RegCreateKeyExA(k, "Device0", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &d, &disp)) {
		set_sz(d, "InstalledDisplayDrivers", GW_SVC, REG_MULTI_SZ);
		set_dword(d, "VgaCompatible", 0);
		set_dword(d, "DefaultSettings.BitsPerPel", 16);
		set_dword(d, "DefaultSettings.XResolution", 800);
		set_dword(d, "DefaultSettings.YResolution", 600);
		set_dword(d, "DefaultSettings.VRefresh", 60);
		set_dword(d, "DefaultSettings.Flags", 0);
		set_dword(d, "DefaultSettings.XPanning", 0);
		set_dword(d, "DefaultSettings.YPanning", 0);
		set_sz(d, "Device Description", "RDC-GPUWIN", REG_SZ);
		RegCloseKey(d);
	}
	RegCloseKey(k);
	say(GW_SVC " service written");
	return 1;
}

/* ---- Windows 2000, XP, 2003 ------------------------------------------------------ */

typedef BOOL(WINAPI *update_fn)(HWND, LPCSTR, LPCSTR, DWORD, PBOOL);
typedef HANDLE(WINAPI *getclassdevs_fn)(const GUID *, LPCSTR, HWND, DWORD);
typedef BOOL(WINAPI *enumdev_fn)(HANDLE, DWORD, void *);
typedef BOOL(WINAPI *getprop_fn)(HANDLE, void *, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
typedef BOOL(WINAPI *destroy_fn)(HANDLE);

struct gw_devinfo_data {        /* SP_DEVINFO_DATA */
	DWORD cbSize;
	GUID ClassGuid;
	DWORD DevInst;
	ULONG_PTR Reserved;
};

/* the INF's text, upper case, to look adapters' IDs up in */
static char *read_upper(const char *path)
{
	HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	DWORD n, got = 0;
	char *b;

	if (f == INVALID_HANDLE_VALUE)
		return NULL;
	n = GetFileSize(f, NULL);
	b = (char *)LocalAlloc(LMEM_FIXED, n + 1);
	if (b) {
		ReadFile(f, b, n, &got, NULL);
		b[got] = 0;
		_strupr(b);
	}
	CloseHandle(f);
	return b;
}

/* the driver signing policy for the install: 0 ignore, then put back */
static int signing_policy(int set, BYTE value, BYTE *old)
{
	HKEY k;
	DWORD n = 1, type;

	if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Driver Signing", 0, NULL, 0, KEY_ALL_ACCESS,
			    NULL, &k, &n))
		return 0;
	if (!set) {
		n = 1;
		if (RegQueryValueExA(k, "Policy", NULL, &type, old, &n))
			*old = 1;
	} else {
		RegSetValueExA(k, "Policy", 0, REG_BINARY, &value, 1);
	}
	RegCloseKey(k);
	return 1;
}

/*
 * Silent installs: Windows' own "Found New Hardware" wizard holds the device
 * installation while it waits for an answer, so the update would wait with
 * it. The update runs in a thread, and meanwhile the wizards of rundll32
 * (newdev.dll) are cancelled as they come up.
 */
struct gw_update {
	update_fn update;
	const char *id, *inf;
	BOOL reboot, ok;
	DWORD error;
	/* direct: the device itself, through SetupDi (when newdev refuses) */
	HMODULE sa;
	HDEVINFO set;
	SP_DEVINFO_DATA *dd;
};

typedef BOOL(WINAPI *getdip_fn)(HDEVINFO, PSP_DEVINFO_DATA, PSP_DEVINSTALL_PARAMS_A);
typedef BOOL(WINAPI *builddil_fn)(HDEVINFO, PSP_DEVINFO_DATA, DWORD);
typedef BOOL(WINAPI *callci_fn)(DI_FUNCTION, HDEVINFO, PSP_DEVINFO_DATA);

/*
 * The driver from GPUWIN.INF for one device, as Device Manager's "Update
 * Driver" does it: only that INF, the best compatible driver, the class
 * installer. Windows 2000's newdev answers ERROR_NO_SUCH_DEVINST for an
 * adapter that its Found New Hardware wizard is still asking about.
 */
static BOOL install_direct(struct gw_update *u)
{
	getdip_fn get = (getdip_fn)GetProcAddress(u->sa, "SetupDiGetDeviceInstallParamsA");
	getdip_fn set = (getdip_fn)GetProcAddress(u->sa, "SetupDiSetDeviceInstallParamsA");
	builddil_fn build = (builddil_fn)GetProcAddress(u->sa, "SetupDiBuildDriverInfoList");
	callci_fn call = (callci_fn)GetProcAddress(u->sa, "SetupDiCallClassInstaller");
	SP_DEVINSTALL_PARAMS_A p;
	if (!get || !set || !build || !call)
		return FALSE;
	memset(&p, 0, sizeof(p));
	p.cbSize = sizeof(p);
	if (!get(u->set, u->dd, &p))
		return FALSE;
	lstrcpynA(p.DriverPath, u->inf, sizeof(p.DriverPath));
	/* DI_DONOTCALLCONFIGMG: the device is not restarted now; the driver
	 * starts with Windows (Windows 2000 hung on its way down after a live
	 * start of the display adapter) */
	p.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL | DI_DONOTCALLCONFIGMG;
	p.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
	if (!set(u->set, u->dd, &p))
		return FALSE;
	if (!build(u->set, u->dd, SPDIT_COMPATDRIVER))
		return FALSE;
	if (!call(DIF_SELECTBESTCOMPATDRV, u->set, u->dd))
		return FALSE;
	call(DIF_ALLOW_INSTALL, u->set, u->dd);         /* ERROR_DI_DO_DEFAULT is fine */
	if (!call(DIF_INSTALLDEVICE, u->set, u->dd))
		return FALSE;
	memset(&p, 0, sizeof(p));
	p.cbSize = sizeof(p);
	if (get(u->set, u->dd, &p) && (p.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)))
		u->reboot = TRUE;
	return TRUE;
}

static DWORD WINAPI update_thread(LPVOID p)
{
	struct gw_update *u = (struct gw_update *)p;

	if (u->dd)
		u->ok = install_direct(u);
	else
		u->ok = u->update(NULL, u->id, u->inf, 1 /* INSTALLFLAG_FORCE */, &u->reboot);
	u->error = u->ok ? 0 : GetLastError();
	return 0;
}

typedef HANDLE(WINAPI *snapshot_fn)(DWORD, DWORD);
typedef BOOL(WINAPI *proc_fn)(HANDLE, void *);

struct gw_pe32 {                /* PROCESSENTRY32 */
	DWORD dwSize, cntUsage, th32ProcessID;
	ULONG_PTR th32DefaultHeapID;
	DWORD th32ModuleID, cntThreads, th32ParentProcessID;
	LONG pcPriClassBase;
	DWORD dwFlags;
	char szExeFile[MAX_PATH];
};

static DWORD wizard_pids[64];
static int wizard_npids;

/* the processes named rundll32.exe (Windows shows the wizard from one) */
static void find_rundll(void)
{
	HMODULE k32 = GetModuleHandleA("kernel32.dll");
	snapshot_fn snap = (snapshot_fn)GetProcAddress(k32, "CreateToolhelp32Snapshot");
	proc_fn first = (proc_fn)GetProcAddress(k32, "Process32First");
	proc_fn next = (proc_fn)GetProcAddress(k32, "Process32Next");
	struct gw_pe32 pe;
	HANDLE h;
	BOOL more;

	wizard_npids = 0;
	if (!snap || !first || !next)
		return;
	h = snap(2 /* TH32CS_SNAPPROCESS */, 0);
	if (h == INVALID_HANDLE_VALUE)
		return;
	pe.dwSize = sizeof(pe);
	for (more = first(h, &pe); more && wizard_npids < 64; more = next(h, &pe)) {
		const char *n = strrchr(pe.szExeFile, '\\');

		n = n ? n + 1 : pe.szExeFile;
		if (!_stricmp(n, "rundll32.exe"))
			wizard_pids[wizard_npids++] = pe.th32ProcessID;
	}
	CloseHandle(h);
}

static HWND seen[64];
static int nseen;

static int first_time(HWND w)
{
	int i;

	for (i = 0; i < nseen; i++)
		if (seen[i] == w)
			return 0;
	if (nseen < 64)
		seen[nseen++] = w;
	return 1;
}

/* the buttons of a dialog of this process: the unsigned driver question
 * ("Continue Anyway" / "STOP Installation", which is IDCANCEL) */
struct gw_buttons {
	HWND btn[8];
	int id[8], n;
};

static BOOL CALLBACK find_buttons(HWND c, LPARAM l)
{
	struct gw_buttons *b = (struct gw_buttons *)l;
	char cls[16];

	if (b->n < 8 && GetClassNameA(c, cls, sizeof(cls)) && !lstrcmpiA(cls, "Button") && IsWindowVisible(c) &&
	    (GetWindowLongA(c, GWL_STYLE) & 0x0f) <= 1 /* push buttons */) {
		b->btn[b->n] = c;
		b->id[b->n++] = GetDlgCtrlID(c);
	}
	return TRUE;
}

static BOOL CALLBACK cancel_wizard(HWND w, LPARAM l)
{
	char cls[16], title[128];
	DWORD pid = 0;
	int i;

	(void)l;
	GetWindowThreadProcessId(w, &pid);
	if (!IsWindowVisible(w) || !GetClassNameA(w, cls, sizeof(cls)) || lstrcmpA(cls, "#32770"))
		return TRUE;
	title[0] = 0;
	GetWindowTextA(w, title, sizeof(title));
	if (pid == GetCurrentProcessId()) {
		/* our own install's question about an unsigned driver: go on */
		struct gw_buttons b;

		if (!unsigned_ok)
			return TRUE;
		b.n = 0;
		EnumChildWindows(w, find_buttons, (LPARAM)&b);
		if (first_time(w))
			say("dialog \"%s\": %d buttons (%d, %d)", title, b.n, b.n > 0 ? b.id[0] : -1,
			    b.n > 1 ? b.id[1] : -1);
		/* two buttons: the default one stops (STOP Installation), the
		 * other goes on (Continue Anyway) */
		if (b.n == 2) {
			int def0 = (GetWindowLongA(b.btn[0], GWL_STYLE) & 0x0f) == BS_DEFPUSHBUTTON;
			HWND go = def0 || b.id[0] == IDCANCEL ? b.btn[1] : b.btn[0];

			PostMessageA(go, BM_CLICK, 0, 0);
		}
		return TRUE;
	}
	for (i = 0; i < wizard_npids; i++)
		if (wizard_pids[i] == pid) {
			if (first_time(w))
				say("closing Windows' window \"%s\"", title);
			/* a wizard is cancelled; a restart question answered No */
			PostMessageA(w, 0x470 /* PSM_PRESSBUTTON */, 5 /* PSBTN_CANCEL */, 0);
			PostMessageA(w, WM_COMMAND, IDCANCEL, 0);
			PostMessageA(w, WM_COMMAND, IDNO, 0);
		}
	return TRUE;
}

static BOOL run_update(update_fn update, const char *id, const char *inf, BOOL *reboot,
		       HMODULE sa, HDEVINFO set, SP_DEVINFO_DATA *dd)
{
	struct gw_update u;
	HANDLE t;
	DWORD tid, waited = 0;

	u.update = update;
	u.id = id;
	u.inf = inf;
	u.reboot = FALSE;
	u.ok = FALSE;
	u.error = 0;
	u.sa = sa;
	u.set = set;
	u.dd = dd;
	t = silent ? CreateThread(NULL, 0, update_thread, &u, 0, &tid) : NULL;
	if (!t) {
		update_thread(&u);
		*reboot = u.reboot;
		SetLastError(u.error);
		return u.ok;
	}
	while (WaitForSingleObject(t, 1000) == WAIT_TIMEOUT && waited < 600) {
		waited++;
		find_rundll();
		EnumWindows(cancel_wizard, 0);
	}
	CloseHandle(t);
	*reboot = u.reboot;
	SetLastError(u.error);
	return u.ok;
}

/*
 * Windows 2000 keeps whether a display is on the desktop per hardware
 * profile, and gives a new adapter none: its desktop stayed on VGASAVE
 * (Windows XP decides by itself). GPUWIN's adapter is attached there with
 * the INF's default mode, VGASAVE taken off the desktop.
 */
static void attach_w2k(void)
{
	static const char svc[] = "SYSTEM\\CurrentControlSet\\Hardware Profiles\\Current\\System\\"
				  "CurrentControlSet\\Services\\";
	char path[300];
	HKEY k;

	strcpy(path, svc);
	strcat(path, GW_SVC "\\Device0");
	if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
		set_dword(k, "Attach.ToDesktop", 1);
		set_dword(k, "Attach.RelativeX", 0);
		set_dword(k, "Attach.RelativeY", 0);
		set_dword(k, "DefaultSettings.BitsPerPel", 16);
		set_dword(k, "DefaultSettings.XResolution", 800);
		set_dword(k, "DefaultSettings.YResolution", 600);
		set_dword(k, "DefaultSettings.VRefresh", 60);
		set_dword(k, "DefaultSettings.Flags", 0);
		RegCloseKey(k);
		say("Windows 2000: GPUWIN attached to the desktop");
	} else {
		say("Windows 2000: the hardware profile could not be written");
	}
	strcpy(path, svc);
	strcat(path, "VgaSave\\Device0");
	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
		set_dword(k, "Attach.ToDesktop", 0);
		RegCloseKey(k);
	}
}

#ifdef _WIN64
static int run_wait(const char *cmd, const char *dir);

/* 64-bit Windows Vista and later load a driver without Microsoft's signature in the test mode
 * only (bcdedit /set testsigning on): is it on, and may it be turned on? */
static int test_mode(void)
{
	typedef LONG(WINAPI *nqsi_fn)(int, void *, ULONG, ULONG *);
	nqsi_fn q = (nqsi_fn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
	struct { ULONG size, options; } ci = { sizeof(ci), 0 };

	if (q && !q(103 /* SystemCodeIntegrityInformation */, &ci, sizeof(ci), NULL) && (ci.options & 2))
		return 1;
	if (silent && !unsigned_ok) {
		say("64-bit Windows needs its test mode for this driver: run GWSETUP with /U, or bcdedit /set testsigning on");
		return 0;
	}
	if (!silent && MessageBoxA(NULL, "64-bit Windows Vista and later start a driver without Microsoft's signature only in Windows' "
				   "test mode. GPUWIN's driver has no such signature.\n\nIn the test mode Windows starts any driver that "
				   "somebody signed, not only checked ones: it protects less against harmful drivers. \"Test Mode\" "
				   "stands in the corner of the desktop. \"bcdedit /set testsigning off\" turns it off again.\n\n"
				   "Turn the test mode on and install GPUWIN?", GW_SETUP_NAME, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
		say("the test mode was not wanted");
		return 0;
	}
	{
		char sys[MAX_PATH];

		GetSystemDirectoryA(sys, sizeof(sys));
		if (run_wait("bcdedit.exe /set testsigning on", sys)) {
			tell("The test mode could not be turned on (administrator rights, or Secure Boot is on).");
			return 0;
		}
	}
	say("Windows' test mode is on after the next start");
	return 1;
}
#endif

static int install_pnp(void)
{
	char dir[MAX_PATH], inf[MAX_PATH], ids[2048], *text, *p;
	HMODULE nd = LoadLibraryA("newdev.dll"), sa = LoadLibraryA("setupapi.dll");
	update_fn update = nd ? (update_fn)GetProcAddress(nd, "UpdateDriverForPlugAndPlayDevicesA") : NULL;
	getclassdevs_fn gcd = sa ? (getclassdevs_fn)GetProcAddress(sa, "SetupDiGetClassDevsA") : NULL;
	enumdev_fn ed = sa ? (enumdev_fn)GetProcAddress(sa, "SetupDiEnumDeviceInfo") : NULL;
	getprop_fn gp = sa ? (getprop_fn)GetProcAddress(sa, "SetupDiGetDeviceRegistryPropertyA") : NULL;
	destroy_fn dl = sa ? (destroy_fn)GetProcAddress(sa, "SetupDiDestroyDeviceInfoList") : NULL;
	struct gw_devinfo_data dd;
	HANDLE set;
	DWORD i, type, n;
	BOOL reboot = FALSE;
	BYTE old_policy = 1;
	int done = 0, sound = 0;
#ifdef _WIN64
	const char *sub = "2KXP\\AMD64";
#else
	const char *sub = "2KXP\\I386";
#endif

	if ((GetVersion() & 0xff) >= 6) {       /* the WDDM driver */
#ifdef _WIN64
		sub = "VISTA7\\AMD64";
		if (!test_mode())
			return 0;
#else
		sub = "VISTA7\\I386";
#endif
	}
	if (!find_files(sub, GW_BASE ".INF", dir)) {
		tell("The GPUWIN files for this Windows (%s) were not found next to GWSETUP.EXE.", sub);
		return 0;
	}
	join(inf, dir, GW_BASE ".INF");
	{
		/* the firmware package goes to SYSTEM32 (the INF does not carry it) */
		char sys[MAX_PATH];

		GetSystemDirectoryA(sys, sizeof(sys));
		copy_firmware(dir, sys);
	}
	if (!update || !gcd || !ed || !gp || !dl) {
		tell("This Windows has no Plug and Play driver update (newdev.dll); install through Device "
		     "Manager with %s.", inf);
		return 0;
	}
	text = read_upper(inf);
	if (!text)
		return 0;
	if (unsigned_ok) {
		signing_policy(0, 0, &old_policy);
		signing_policy(1, 0, NULL);
	}
again:
	/* every device present: an adapter without a driver is not in the
	 * display class yet */
	set = gcd(NULL, NULL, NULL, 0x2 | 0x4 /* DIGCF_PRESENT | DIGCF_ALLCLASSES */);
	for (i = 0; set != INVALID_HANDLE_VALUE; i++) {
		memset(&dd, 0, sizeof(dd));
		dd.cbSize = sizeof(dd);
		if (!ed(set, i, &dd))
			break;
		memset(ids, 0, sizeof(ids));
		if (!gp(set, &dd, 1 /* SPDRP_HARDWAREID */, &type, (BYTE *)ids, sizeof(ids) - 2, &n))
			continue;
		/* the most exact ID first; the INF lists PCI\VEN_xxxx&DEV_yyyy */
		for (p = ids; *p; p += strlen(p) + 1) {
			char up[256], *amp;

			lstrcpynA(up, p, sizeof(up));
			_strupr(up);
			amp = strstr(up, "&SUBSYS");
			if (amp)
				*amp = 0;
			if (!strstr(text, up))
				continue;
			if (sound) {
				/* its sound function: only where nothing drives it */
				char svc[64];

				svc[0] = 0;
				if (gp(set, &dd, 4 /* SPDRP_SERVICE */, &type, (BYTE *)svc, sizeof(svc), &n) && svc[0])
					break;
				if (gp(set, &dd, 9 /* SPDRP_DRIVER */, &type, (BYTE *)svc, sizeof(svc), &n) && svc[0])
					break;
				say("%s: %s", up, run_update(update, up, inf, &reboot, sa, set, NULL) ? "played by GPUWIN" : "left alone");
				break;
			}
			say("updating %s", up);
			if (run_update(update, up, inf, &reboot, sa, set, NULL)) {
				done++;
				say("installed for %s%s", up, reboot ? " (restart needed)" : "");
			} else {
				say("install for %s failed: error %lu; on this device directly", up, GetLastError());
				if (run_update(update, up, inf, &reboot, sa, set, (SP_DEVINFO_DATA *)&dd)) {
					done++;
					say("installed on the device for %s%s", up, reboot ? " (restart needed)" : "");
				} else {
					say("install on the device failed: error %lx", GetLastError());
				}
			}
			break;
		}
	}
	if (set != INVALID_HANDLE_VALUE)
		dl(set);
	LocalFree(text);
	if (done && !sound) {
		join(inf, dir, "GWSND.INF");
		text = exists(inf) ? read_upper(inf) : NULL;
		if (text) {
			sound = 1;
			goto again;
		}
	}
	if (unsigned_ok)
		signing_policy(1, old_policy, NULL);
	if (!done)
		tell("No display adapter that GPUWIN supports was found.");
	else {
		if ((GetVersion() & 0xffff) == 5)	/* 5.0: Windows 2000 */
			attach_w2k();
		/* the display driver Windows runs changes only at a restart, whatever
		 * the update says */
		need_restart = 1;
	}
	return done != 0;
}

/* ---- Windows 95, 98, ME ------------------------------------------------------------- */

/* each display adapter of the INF loses its driver, so that Windows finds
 * it again at the next start and installs it from INF\GPUWIN.INF */
static int redetect_9x(const char *text)
{
	HKEY pci, dev, inst;
	char name[256], iname[256], cls[64], path[600], up[256];
	DWORD i, j, n;
	int found = 0;

	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "Enum\\PCI", 0, KEY_READ, &pci)) {
		say("no HKLM\\Enum\\PCI");
		return 0;
	}
	for (i = 0; n = sizeof(name), !RegEnumKeyExA(pci, i, name, &n, NULL, NULL, NULL, NULL); i++) {
		char *amp;

		say("Enum\\PCI\\%s", name);

		strcpy(up, "PCI\\");
		strcat(up, name);
		_strupr(up);
		amp = strstr(up, "&SUBSYS");
		if (amp)
			*amp = 0;
		if (!strstr(text, up))
			continue;
		if (RegOpenKeyExA(pci, name, 0, KEY_READ, &dev)) {
			say("%s: cannot open", up);
			continue;
		}
		say("%s: known", up);
		for (j = 0; n = sizeof(iname), !RegEnumKeyExA(dev, j, iname, &n, NULL, NULL, NULL, NULL); j++) {
			sprintf(path, "Enum\\PCI\\%s\\%s", name, iname);
			if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_ALL_ACCESS, &inst)) {
				say("%s: cannot open", path);
				continue;
			}
			/* a display adapter, or one without a driver yet (its Add New
			 * Hardware wizard was cancelled: no class, the failed-install
			 * flag set) */
			n = sizeof(cls);
			if (RegQueryValueExA(inst, "Class", NULL, NULL, (BYTE *)cls, &n) || !_stricmp(cls, "Display") ||
			    !_stricmp(cls, "Unknown")) {
				DWORD reinstall = 0x20;         /* CONFIGFLAG_REINSTALL */

				RegSetValueExA(inst, "ConfigFlags", 0, REG_BINARY, (const BYTE *)&reinstall, 4);
				RegDeleteValueA(inst, "Driver");
				RegDeleteValueA(inst, "Class");
				RegDeleteValueA(inst, "Mfg");
				RegDeleteValueA(inst, "DeviceDesc");
				say("%s: to be installed again at the next start", path);
				found++;
			}
			RegCloseKey(inst);
		}
		RegCloseKey(dev);
	}
	say("%lu PCI devices in the registry", i);
	RegCloseKey(pci);
	return found;
}

/* Windows 9x lets programs use the PCI configuration ports: an adapter of
 * the INF that has no registry entry yet (its Add New Hardware wizard never
 * finished) is found on the bus itself */
static unsigned long pci_cfg_9x(int bus, int dev, int fn, int off)
{
	unsigned long a = 0x80000000ul | (unsigned long)bus << 16 | (unsigned long)dev << 11 |
			  (unsigned long)fn << 8 | (unsigned long)off, v;

	__asm__ __volatile__("outl %0, %w1" : : "a"(a), "Nd"((unsigned short)0xcf8));
	__asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"((unsigned short)0xcfc));
	return v;
}

static int scan_pci_9x(const char *text)
{
	int bus, dev, fn, found = 0;

	for (bus = 0; bus < 8; bus++)
		for (dev = 0; dev < 32; dev++)
			for (fn = 0; fn < 8; fn++) {
				unsigned long id = pci_cfg_9x(bus, dev, fn, 0);
				char up[64];

				if ((id & 0xffff) == 0xffff || !id)
					continue;
				sprintf(up, "PCI\\VEN_%04lX&DEV_%04lX", id & 0xffff, id >> 16);
				if (strstr(text, up)) {
					say("%s on the bus (%d:%d.%d): Windows installs it at the next start", up, bus,
					    dev, fn);
					found++;
				}
			}
	return found;
}

/* the .INF for Windows' own INF folder: without its CopyFiles lines, because the files are in place
 * already and Windows would ask for the disk they came from */
static int put_inf_9x(const char *dir, const char *name, const char *infdir)
{
	char s[MAX_PATH], d[MAX_PATH], *b, *p;
	HANDLE f;
	DWORD n = 0, w = 0;

	join(s, dir, name);
	join(d, infdir, name);
	f = CreateFileA(s, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return 0;
	b = (char *)LocalAlloc(LMEM_FIXED, GetFileSize(f, NULL) + 1);
	if (b)
		ReadFile(f, b, GetFileSize(f, NULL), &n, NULL);
	CloseHandle(f);
	if (!b)
		return 0;
	b[n] = 0;
	for (p = b; (p = strstr(p, "\nCopyFiles")) != NULL; p++)
		p[1] = ';';
	SetFileAttributesA(d, FILE_ATTRIBUTE_NORMAL);
	f = CreateFileA(d, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f != INVALID_HANDLE_VALUE) {
		WriteFile(f, b, n, &w, NULL);
		CloseHandle(f);
	}
	LocalFree(b);
	say("%s to %s: %s", name, infdir, w == n ? "written" : "failed");
	return n && w == n;
}

static int install_9x(void)
{
	char dir[MAX_PATH], win[MAX_PATH], sys[MAX_PATH], infdir[MAX_PATH], inf[MAX_PATH], *text;
	int i, k, n;

	if (!find_files("WIN9X", GW_BASE ".DRV", dir)) {
		tell("The GPUWIN files for Windows 95/98/ME were not found next to GWSETUP.EXE.");
		return 0;
	}
	GetWindowsDirectoryA(win, sizeof(win));
	GetSystemDirectoryA(sys, sizeof(sys));
	join(infdir, win, "INF");
	if ((copy_to(dir, GW_BASE ".DRV", sys) <= 0 && !copy_later(dir, GW_BASE ".DRV", sys)) ||
	    (copy_to(dir, GW_BASE ".386", sys) <= 0 && !copy_later(dir, GW_BASE ".386", sys))) {
		tell("The driver could not be copied to %s.", sys);
		return 0;
	}
	copy_firmware(dir, sys);
	/* the GPU drivers and their .INF: one, or one per generation */
	for (i = n = 0; i < 10; i++) {
		char name[16];

		sprintf(name, i ? GW_BASE "%d.BIN" : GW_BASE ".BIN", i);
		join(inf, dir, name);
		if (exists(inf) && copy_to(dir, name, sys) <= 0 && !copy_later(dir, name, sys))
			return 0;
		sprintf(name, i ? GW_BASE "%d.INF" : GW_BASE ".INF", i);
		join(inf, dir, name);
		if (!exists(inf))
			continue;
		if (!put_inf_9x(dir, name, infdir))
			return 0;
		text = read_upper(inf);
		if (!text)
			return 0;
		k = redetect_9x(text);
		if (!k)
			k = scan_pci_9x(text);
		n += k;
		LocalFree(text);
	}
	if (!n) {
		tell("No display adapter that GPUWIN supports was found; the files are in place for Display "
		     "Properties > Settings > Advanced > Adapter > Change.");
		return 0;
	}
	return 1;
}

/* ---- OpenGL, Vulkan, Direct3D 9 --------------------------------------------------- */

static DWORD size_of(const char *dir, const char *name)
{
	WIN32_FIND_DATAA f;
	char p[MAX_PATH];
	HANDLE h;

	join(p, dir, name);
	h = FindFirstFileA(p, &f);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	FindClose(h);
	return f.nFileSizeLow;
}

/* a file of GPUWIN or WINVBE: their DLLs have no time stamp, Microsoft's do */
static int own_file(const char *path)
{
	HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	BYTE b[1024];
	DWORD n = 0, pe;

	if (h == INVALID_HANDLE_VALUE)
		return 0;
	ReadFile(h, b, sizeof(b), &n, NULL);
	CloseHandle(h);
	pe = n >= 64 ? *(DWORD *)(b + 60) : n;
	return pe + 12 <= n && *(DWORD *)(b + pe) == 0x4550 && !*(DWORD *)(b + pe + 8);
}

/* one of the DirectX files, under the name programs know: only where Windows
 * has none of its own. 1: it is there and GPUWIN's */
static int put_dx(const char *dir, const char *sys, const char *name, const char *as)
{
	char from[MAX_PATH], to[MAX_PATH];

	join(to, sys, as);
	if (exists(to) && !own_file(to))
		return 0;
	if (lstrcmpA(name, as)) {
		join(from, dir, name);
		SetFileAttributesA(to, FILE_ATTRIBUTE_NORMAL);
		if (exists(from) && copy_file(from, to)) {
			say("copied %s as %s", name, as);
			return 1;
		}
		/* in use, or a name longer than NT 3.1's disks take: the short one */
	}
	return put_file(dir, name, sys);
}

static HKEY make_key(const char *path, REGSAM view)
{
	HKEY k = NULL;
	DWORD disp;

	return RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS | view, NULL, &k, &disp) ? NULL : k;
}

/* the program and its answer; -1: it did not run */
static int run_wait(const char *cmd, const char *dir)
{
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	DWORD rc = (DWORD)-1;
	char b[MAX_PATH * 2];

	strcpy(b, cmd);
	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	if (!CreateProcessA(NULL, b, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
		say("%s: error %lu", cmd, GetLastError());
		return -1;
	}
	WaitForSingleObject(pi.hProcess, 60000);
	GetExitCodeProcess(pi.hProcess, &rc);
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
	say("%s: %lu", cmd, rc);
	return (int)rc;
}

/* the folder GL: every package shares the one beside the vendor folders
 * (bin\GL; GWSETUP is in bin\<vendor> or, for x64, in 2KXP\AMD64 below) */
static void find_gl(char *gl)
{
	static const char *const at[] = { GW_FOLDER, "..\\" GW_FOLDER, "..\\..\\..\\" GW_FOLDER };
	int i;

	for (i = 0; i < 3; i++) {
		join(gl, here, at[i]);
		if (exists(gl))
			return;
	}
}

/* Windows 2000 and later watch their system files and put them back; there
 * GWINIT.DLL leads programs to GPUWIN's (put_init) */
static int guarded(void)
{
	DWORD v = GetVersion();

	return !(v & 0x80000000) && LOBYTE(LOWORD(v)) >= 5;
}

/* NT 4.0: one of Microsoft's DirectX files gives way to GPUWIN's and is kept beside it
 * under the name .OLD. Microsoft's Direct3D draws only with a Direct3D part of the
 * display driver; without one Direct3D 8 and 9 do not start at all */
static void put_aside(const char *dir, const char *sys, const char *name)
{
	char p[MAX_PATH], old[MAX_PATH], oldname[16];

	strcpy(oldname, name);
	strcpy(strchr(oldname, '.'), ".OLD");
	join(p, sys, name);
	join(old, sys, oldname);
	if (!exists(p) || own_file(p))
		return;
	SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
	if (exists(old) && DeleteFileA(p))      /* kept already: Windows had put its own back */
		say("Microsoft's %s gives way again", name);
	else if (!exists(old) && MoveFileA(p, old))
		say("Microsoft's %s kept as %s", name, oldname);
	else if ((exists(old) || CopyFileA(p, old, TRUE)) && copy_later(dir, name, sys))
		say("Microsoft's %s is in use: copied as %s, exchanged at the next start", name, oldname);
	else
		say("%s is in use and stays: error %lu", name, GetLastError());
}

/* /K: Microsoft's file comes back where one was put aside */
static void put_back(const char *sys, const char *name)
{
	char p[MAX_PATH], old[MAX_PATH], bak[MAX_PATH], oldname[16];
	int i;

	strcpy(oldname, name);
	strcpy(strchr(oldname, '.'), ".OLD");
	GetWindowsDirectoryA(bak, sizeof(bak));
	strcat(bak, "\\SYSBCKUP");
	for (i = 0; i < 2; i++) {
		join(p, i ? bak : sys, name);
		join(old, i ? bak : sys, oldname);
		if (!exists(old) || !exists(p) || !own_file(p))
			continue;
		if (CopyFileA(old, p, FALSE)) {
			DeleteFileA(old);
			if (!i)
				say("Microsoft's %s is back", name);
		} else if (!i) {
			say("%s is in use and stays: error %lu", name, GetLastError());
		}
	}
}

/* Windows 95, 98 and ME have a list of system DLLs in the registry that says from
 * which file each one comes: Microsoft's files stay as they are (ME would put
 * them back at once), and programs that ask for DDRAW, D3D8 and D3D9 get
 * GPUWIN's. The list is read at the start of Windows */
static void known_dll(const char *dir, const char *sys, const char *name)
{
	char own[20] = "GW", from[MAX_PATH], to[MAX_PATH], value[16];
	HKEY k = make_key("System\\CurrentControlSet\\Control\\SessionManager\\KnownDLLs", 0);

	strcat(own, name);
	strcpy(value, name);
	*strchr(value, '.') = 0;
	join(from, dir, name);
	join(to, sys, own);
	if (!k)
		return;
	if (!new_dx) {
		RegDeleteValueA(k, value);
	} else if (exists(from)) {
		SetFileAttributesA(to, FILE_ATTRIBUTE_NORMAL);
		if (!copy_file(from, to)) {
			DWORD err = GetLastError();

			if (no_room(from, name, err) || !later(from, to))
				say("%s cannot be written: error %lu", to, err);
		}
		if (exists(to)) {
			set_sz(k, value, own, REG_SZ);
			say("%s comes from %s", value, own);
		} else {
			RegDeleteValueA(k, value);      /* never a name without a file */
		}
	}
	RegCloseKey(k);
}

static const char *const dx_files[] = { "DDRAW.DLL", "D3D8.DLL", "D3D9.DLL" };

/* Windows 2000, XP and Server 2003: GWINIT.DLL leads programs to GWDDRAW.DLL,
 * GWD3D8.DLL and GWD3D9.DLL (src/COMMON/INIT/GWINIT.C). Windows loads it by its
 * list AppInit_DLLs, which may hold other DLLs already */
static void put_init(const char *dir, const char *sys, REGSAM view)
{
	char from[MAX_PATH], to[MAX_PATH], own[20], list[512], *q;
	DWORD n = sizeof(list) - 1, type;
	HKEY k;
	int i;

	k = make_key("SOFTWARE\\GPUWIN\\Programs", view);
	if (k) {
		set_dword(k, NULL, new_dx);
		RegCloseKey(k);
	}
	if (!new_dx) {
		say("DirectDraw, Direct3D 8 and 9 stay Microsoft's");
		return;
	}
	for (i = 0; i < 3; i++) {
		strcpy(own, "GW");
		strcat(own, dx_files[i]);
		join(from, dir, dx_files[i]);
		join(to, sys, own);
		SetFileAttributesA(to, FILE_ATTRIBUTE_NORMAL);
		if (!copy_file(from, to)) {             /* in use: the old one is put aside */
			strcpy(list, to);
			strcpy(strrchr(list, '.'), ".GWO");
			DeleteFileA(list);
			MoveFileA(to, list);
			if (!copy_file(from, to)) {
				DWORD err = GetLastError();

				say("%s cannot be written: error %lu", to, err);
				no_room(from, dx_files[i], err);
				return;
			}
		}
	}
	if (!put_file(dir, "GWINIT.DLL", sys))
		return;
	k = make_key("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Windows", view);
	if (!k)
		return;
	if (RegQueryValueExA(k, "AppInit_DLLs", NULL, &type, (BYTE *)list, &n) || type != REG_SZ)
		n = 0;
	list[n] = 0;
	for (q = list; *q; q++) {
		for (i = 0; "gwinit.dll"[i] && (q[i] | 32) == ("gwinit.dll"[i] | 32); i++)
			;
		if (i == 10)
			break;
	}
	if (!*q && strlen(list) < sizeof(list) - 14) {
		if (list[0])
			strcat(list, " ");
		strcat(list, "gwinit.dll");
		set_sz(k, "AppInit_DLLs", list, REG_SZ);
	}
	say("programs get DirectDraw, Direct3D 8 and 9 through GWINIT.DLL: AppInit_DLLs = %s", list);
	RegCloseKey(k);
}

static void old_dx(const char *dir, const char *sys, REGSAM view)
{
	const char *const *files = dx_files;
	int i, w9x = GetVersion() >> 31;

	if (guarded()) {
		if (LOBYTE(LOWORD(GetVersion())) == 5)
			put_init(dir, sys, view);
		return;
	}
	for (i = 0; i < 3; i++) {
		if (new_dx && !w9x)
			put_aside(dir, sys, files[i]);
		else
			put_back(sys, files[i]);        /* earlier versions exchanged them on 9x, too */
		if (w9x)
			known_dll(dir, sys, files[i]);
	}
}

/* the disk was full after Microsoft's file had been put aside: it is the one again */
static void put_missing_back(const char *sys)
{
	char p[MAX_PATH], old[MAX_PATH];
	int i;

	for (i = 0; i < 3; i++) {
		join(p, sys, dx_files[i]);
		strcpy(old, p);
		strcpy(strrchr(old, '.'), ".OLD");
		if (!exists(p) && exists(old) && MoveFileA(old, p))
			say("Microsoft's %s is back", dx_files[i]);
	}
}

/* DirectX: every version the Windows does not have. A later DirectX of
 * Microsoft's replaces these files as usual */
static void put_directx(const char *dir, const char *sys, REGSAM view)
{
	static const char *const com[][2] = {
		{ "{D7B70EE0-4340-11CF-B063-0020AFC2CD35}", "DirectDraw Object" },
		{ "{3C305196-50DB-11D3-9CFE-00C04FD930C5}", "DirectDraw 7 Object" },
		{ "{593817A0-7DB3-11CF-A2DE-00AA00B93356}", "DirectDraw Clipper Object" },
	};
	char p[MAX_PATH];
	HKEY k;
	DWORD type, n;
	int i, dd;

	put_file(dir, "GWINED3D.DLL", sys);
	put_file(dir, "GWD3D9W.DLL", sys);
	dd = put_dx(dir, sys, "DDRAW.DLL", "DDRAW.DLL");
	put_dx(dir, sys, "D3D8.DLL", "D3D8.DLL");
	if (gw_simd() & GW_SIMD_CPU) {          /* on Vulkan, which needs SSE2 */
		if (put_dx(dir, sys, "DXGI.DLL", "DXGI.DLL")) {
			put_dx(dir, sys, "D3D10.DLL", "D3D10.DLL");
			put_dx(dir, sys, "D3D10_1.DLL", "D3D10_1.DLL");
			put_dx(dir, sys, "D3D10COR.DLL", "D3D10CORE.DLL");
			put_dx(dir, sys, "D3D11.DLL", "D3D11.DLL");
		}
		if (put_dx(dir, sys, "D3D12.DLL", "D3D12.DLL"))
			put_file(dir, "D3D12COR.DLL", sys);
	}
	put_dx(dir, sys, "D3DCMP47.DLL", "D3DCOMPILER_47.DLL");
	if (!dd)
		return;
	for (i = 0; i < 3; i++) {
		wsprintfA(p, "SOFTWARE\\Classes\\CLSID\\%s", com[i][0]);
		k = make_key(p, view);
		if (k) {
			set_sz(k, NULL, com[i][1], REG_SZ);
			RegCloseKey(k);
		}
		strcat(p, "\\InprocServer32");
		k = make_key(p, view);
		if (k) {
			set_sz(k, NULL, "ddraw.dll", REG_SZ);
			set_sz(k, "ThreadingModel", "Both", REG_SZ);
			RegCloseKey(k);
		}
	}
	/* where programs look for the DirectX version */
	k = make_key("SOFTWARE\\Microsoft\\DirectX", view);
	if (k) {
		n = sizeof(p);
		if (RegQueryValueExA(k, "Version", NULL, &type, (BYTE *)p, &n))
			set_sz(k, "Version", "4.09.00.0904", REG_SZ);
		RegCloseKey(k);
	}
}

/* one processor architecture: files from GL\<sub> to its system folder, the
 * registry as its programs see it */
static int put_3d(const char *sub, const char *sys, int nt, int major, int minor, REGSAM view)
{
	static const char *const files[] = { "GWGL32.DLL", "GWSW3D.DLL", "GWSW3D.JSN", GW_TEST };
	char gl[MAX_PATH], dir[MAX_PATH], p[MAX_PATH];
	HKEY k, w;
	int i, have = 0;

	find_gl(gl);
	join(dir, gl, sub);
	join(p, dir, "GWGL32.DLL");
	if (!exists(p)) {
		say("no 3D files in %s", dir);
		return 0;
	}
#ifdef GW_WINVBE
	/* the driver's installation brought the same renderer as WVBGLM.DLL, with its own
	 * place in the list of the Vulkan drivers */
	have = size_of(sys, "WVBGLM.DLL") == size_of(dir, "GWSW3D.DLL");
	if (have)
		whole -= (LONG)(size_of(dir, "GWSW3D.DLL") >> 10);
	if (have)
		say("the renderer is there: WVBGLM.DLL");
#endif
	for (i = 0; i < 4; i++)
		if (!(have && (i == 1 || i == 2)) && !put_file(dir, files[i], sys))
			return 0;
#ifndef GW_WINVBE
	/* the graphics chip's own renderers, through the driver's DRM device: Windows NT
	 * alone has one. They stay unused on a chip they do not know */
	if (nt && lstrcmpiA(GW_BASE, "GWVIRT")) {
		static const char *const chip[] = { "GWHW3D.DLL", "GWRADV.DLL", "GWRADV.JSN" };

		for (i = 0; i < (lstrcmpiA(GW_BASE, "GWAMD") ? 1 : 3); i++) {
			join(p, dir, chip[i]);
			if (exists(p) && !put_file(dir, chip[i], sys))
				return 0;
		}
	}
#endif
	put_file(dir, "GWGL21.DLL", sys);       /* 32 bit: OpenGL 2.1 */
	put_file(dir, "GWGL21S.DLL", sys);
	/* the Khronos loader of a graphics chip's driver (hundreds of KB) stays,
	 * GPUWIN's own is replaced; DirectX 9 stays */
	if (size_of(sys, "VULKAN-1.DLL") < 200000)
		put_file(dir, "VULKAN-1.DLL", sys);
	old_dx(dir, sys, view);
	put_dx(dir, sys, "D3D9.DLL", "D3D9.DLL");
	put_directx(dir, sys, view);
	/* OpenGL ES and EGL, OpenAL, OpenCL: where no other maker's are */
	put_dx(dir, sys, "LIBEGL.DLL", "libEGL.dll");
	put_dx(dir, sys, "LIBGLES1.DLL", "libGLESv1_CM.dll");
	put_dx(dir, sys, "LIBGLES2.DLL", "libGLESv2.dll");
	put_dx(dir, sys, "OPENAL32.DLL", "OPENAL32.DLL");
	put_dx(dir, sys, "GLU32.DLL", "GLU32.DLL");
	if (gw_simd() & GW_SIMD_CPU)
		put_dx(dir, sys, "OPENCL.DLL", "OPENCL.DLL");
	/* OpenGL: none on NT 3.1 and the first 95, 1.0 on NT 3.5x; NT 4.0's asks the
	 * display driver in the kernel for pixel formats and never gets to GWGL32.DLL */
	join(p, sys, "OPENGL32.DLL");
	if (nt && major <= 4) {
		char old[MAX_PATH];

		join(old, sys, "OPENGL32.OLD");
		if (exists(p) && size_of(sys, "OPENGL32.DLL") > 100000 && !exists(old))
			CopyFileA(p, old, TRUE);
		put_file(dir, "OPENGL32.DLL", sys);
		if (major == 3 && minor == 10 && put_file(dir, "GL31SYS.EXE", sys)) {
			join(p, sys, "GL31SYS.EXE /Q");
			run_wait(p, sys);
		}
	} else if (!nt && (!exists(p) || size_of(sys, "OPENGL32.DLL") < 100000)) {
		put_file(dir, "OPENGL32.DLL", sys);
	}
	k = make_key(nt ? "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers" :
		     "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\OpenGLDrivers", view);
	if (k) {
		if (!nt || major < 5)
			set_sz(k, "GPUWIN", "gwgl32.dll", REG_SZ);
		RegCloseKey(k);
	}
	if (nt && major >= 4) {
		w = make_key("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers\\GPUWIN", view);
		if (w) {
			set_sz(w, "Dll", "gwgl32.dll", REG_SZ);
			set_dword(w, "Version", 2);
			set_dword(w, "DriverVersion", 1);
			set_dword(w, "Flags", 1);
			RegCloseKey(w);
		}
	}
	k = have ? NULL : make_key("SOFTWARE\\Khronos\\Vulkan\\Drivers", view);
	if (k) {
		join(p, sys, "GWSW3D.JSN");
		set_dword(k, p, 0);
#ifndef GW_WINVBE
		join(p, sys, "GWRADV.JSN");     /* VULKAN-1.DLL asks a graphics chip first */
		if (exists(p))
			set_dword(k, p, 0);
#endif
		RegCloseKey(k);
	}
	put_missing_back(sys);
	say("3D interfaces installed from %s", dir);
	return 1;
}

static int install_3d(int nt, int major, int minor)
{
	char sys[MAX_PATH], gl[MAX_PATH], dir[MAX_PATH];
	int ok;

	find_gl(gl);
	join(dir, gl, "I386");
	whole = folder_kb(dir);
#ifdef _WIN64
	join(dir, gl, "AMD64");
	whole += folder_kb(dir);
#endif
	GetSystemDirectoryA(sys, sizeof(sys));
#ifdef _WIN64
	ok = put_3d("AMD64", sys, nt, major, minor, 0);
	{
		/* 32-bit programs of 64-bit Windows */
		typedef UINT(WINAPI *wowdir_fn)(LPSTR, UINT);
		wowdir_fn wd = (wowdir_fn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetSystemWow64DirectoryA");

		if (wd && wd(sys, sizeof(sys)))
			ok &= put_3d("I386", sys, nt, major, minor, 0x0200 /* KEY_WOW64_32KEY */);
	}
#else
	ok = put_3d("I386", sys, nt, major, minor, 0);
	if (ok) {
		unsigned s = gw_simd();

		if (!(s & GW_SIMD_CPU))
			say("this processor has no SSE2: OpenGL up to 2.1, Direct3D 1 to 9");
		else if ((s & GW_SIMD_NEED) && !(s & GW_SIMD_WINSIMD)) {
			char dir[MAX_PATH], cmd[MAX_PATH + 16];

			find_gl(cmd);
			join(dir, cmd, "I386");
			join(cmd, dir, "WINSIMD.EXE");
			if (exists(cmd)) {
				strcat(cmd, " /silent");
				say(run_wait(cmd, dir) ? "WINSIMD was not installed" : "WINSIMD installed");
			}
		}
	}
#endif
	return ok;
}

/* ---- the sound of HDMI and DisplayPort monitors ------------------------------------------ */

#ifndef GW_WINVBE
/* the wave driver into the list of the installable drivers: in its place of before, else the
 * first free one ("wave", "wave1" to "wave9") */
static void put_sound(const char *sub, const char *sys, REGSAM view)
{
	char dir[MAX_PATH], name[8], v[MAX_PATH];
	HKEY k;
	int i, place = -1;

	if (sub[0] == '.') {            /* beside this program's folder, not in it */
		char p[MAX_PATH];

		join(dir, here, sub);
		join(p, dir, "GWSND.DLL");
		if (!exists(p))
			return;
	} else if (!find_files(sub, "GWSND.DLL", dir))
		return;
	if (!put_file(dir, "GWSND.DLL", sys))
		return;
	k = make_key("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Drivers32", view);
	if (!k)
		return;
	for (i = 0; i < 10; i++) {
		DWORD t, n = sizeof(v) - 1;

		v[0] = 0;
		sprintf(name, i ? "wave%d" : "wave", i);
		if (RegQueryValueExA(k, name, NULL, &t, (BYTE *)v, &n) || !v[0]) {
			if (place < 0)
				place = i;
			continue;
		}
		v[n < sizeof(v) ? n : sizeof(v) - 1] = 0;
		gw_upper(v);
		if (strstr(v, "GWSND.DLL")) {
			place = i;
			break;
		}
	}
	if (place >= 0) {
		sprintf(name, place ? "wave%d" : "wave", place);
		set_sz(k, name, "gwsnd.dll", REG_SZ);
		say("sound of HDMI and DisplayPort: %s", name);
	}
	RegCloseKey(k);
}

static void install_sound(void)
{
	char sys[MAX_PATH];

	GetSystemDirectoryA(sys, sizeof(sys));
#ifdef _WIN64
	put_sound("2KXP\\AMD64", sys, 0);
	{
		typedef UINT(WINAPI *wowdir_fn)(LPSTR, UINT);
		wowdir_fn wd = (wowdir_fn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetSystemWow64DirectoryA");

		if (wd && wd(sys, sizeof(sys)))
			put_sound("..\\I386", sys, 0x0200 /* KEY_WOW64_32KEY */);
	}
#else
	put_sound("2KXP\\I386", sys, 0);
#endif
}
#endif

/* ---- the program -------------------------------------------------------------------- */

/*
 * Windows does not restart while a Found New Hardware wizard is waiting for
 * an answer (its device installation is pending): the wizards of the other
 * devices are cancelled first, as each one comes up, for half a minute.
 */
static void drain_wizards(void)
{
	int i;

	for (i = 0; i < 30; i++) {
		find_rundll();
		if (wizard_npids)
			EnumWindows(cancel_wizard, 0);
		Sleep(1000);
	}
}

static void reboot_now(void)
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
	/*
	 * Windows may hold a restart back while it is still installing other
	 * devices (2000 and XP x64 with their Found New Hardware wizards open
	 * did not restart at all): if this process is still running after a
	 * while, the system's own shutdown, then the kernel's.
	 */
	if (ExitWindowsEx(EWX_REBOOT | EWX_FORCE, 0))
		say("restart: ExitWindowsEx started it");
	else
		say("restart: ExitWindowsEx failed: error %lu", GetLastError());
	log_flush();
	Sleep(90000);
	say("restart: still running; InitiateSystemShutdown");
	if (!InitiateSystemShutdownA(NULL, NULL, 0, TRUE, TRUE))
		say("restart: InitiateSystemShutdown failed: error %lu", GetLastError());
	log_flush();
	Sleep(60000);
	{
		typedef LONG(WINAPI *shutdown_fn)(int);
		HMODULE nt = GetModuleHandleA("ntdll.dll");
		shutdown_fn sd = nt ? (shutdown_fn)GetProcAddress(nt, "NtShutdownSystem") : NULL;

		say("restart: still running; NtShutdownSystem");
		log_flush();
		if (sd)
			sd(1 /* ShutdownReboot */);
	}
}

/* the switches from the command line: /S, /R, /U, /N, /G, /K anywhere in it */
static void parse_switches(void)
{
	const char *c = GetCommandLineA();

	for (; *c; c++) {
		if (*c != '/' && *c != '-')
			continue;
		switch (c[1] | 0x20) {
		case 's': silent = 1; break;
		case 'r': restart = 1; break;
		case 'u': unsigned_ok = 1; break;
		case 'n': no_3d = 1; break;
		case 'g': only_3d = 1; break;
		case 'x': new_dx = 1; break;
		case 'k': new_dx = 0; break;
		}
	}
}

/* ---- icons ---------------------------------------------------------------------------- */

/* the control panel in the Windows folder; icons for it and for the 3D test in
 * a group of the shell, by DDE as every shell from NT 3.1 and 95 on takes it */
static HDDEDATA CALLBACK dde_proc(UINT t, UINT f, HCONV c, HSZ a, HSZ b, HDDEDATA d, ULONG_PTR x, ULONG_PTR y)
{
	return NULL;
}

static void put_icons(void)
{
	char win[MAX_PATH], sys[MAX_PATH], from[MAX_PATH], cmd[MAX_PATH * 2 + 80];
	DWORD id = 0, r;
	HSZ prog;
	HCONV c;
	int i, no_panel = 0;

	GetWindowsDirectoryA(win, sizeof(win));
	GetSystemDirectoryA(sys, sizeof(sys));
	strcpy(from, here);
	join(cmd, from, GW_SETTINGS);
#ifdef GW_WINVBE
	join(cmd, win, GW_SETTINGS);            /* the driver's installation brought it */
	if (!exists(cmd))
		no_panel = 1;
#else
	if (!exists(cmd))
		return;
	put_file(from, GW_SETTINGS, win);
#endif
	if (DdeInitializeA(&id, dde_proc, APPCMD_CLIENTONLY, 0))
		return;
	prog = DdeCreateStringHandleA(id, "PROGMAN", CP_WINANSI);
	c = DdeConnect(id, prog, prog, NULL);
	join(from, sys, GW_TEST);
	/* one by one: replacing an item that is not there fails, and ends the line */
	for (i = 0; c && i < 7; i++) {
		if ((i == 3 || i == 4) && !exists(from))
			continue;
		if (no_panel && (i == 1 || i == 2 || i > 4))
			continue;
		switch (i) {
		case 0: strcpy(cmd, "[CreateGroup(" GW_NAME ")]"); break;
		case 1: strcpy(cmd, "[ReplaceItem(" GW_SETTINGS_NAME ")]"); break;
		case 2: sprintf(cmd, "[AddItem(%s\\" GW_SETTINGS "," GW_SETTINGS_NAME ")]", win); break;
		case 3: strcpy(cmd, "[ReplaceItem(" GW_NAME " 3D Test)]"); break;
		case 4: sprintf(cmd, "[AddItem(%s," GW_NAME " 3D Test)]", from); break;
		/* the picture on several monitors, as Windows+P of Windows 7: Ctrl+Alt+P (650h) */
		case 5: strcpy(cmd, "[ReplaceItem(" GW_NAME " Monitors)]"); break;
		case 6: sprintf(cmd, "[AddItem(%s\\" GW_SETTINGS " /SWITCH," GW_NAME " Monitors,%s\\" GW_SETTINGS ",0,,,,1616)]", win, win); break;
		}
		DdeClientTransaction((LPBYTE)cmd, (DWORD)strlen(cmd) + 1, c, NULL, 0, XTYP_EXECUTE, 5000, &r);
	}
	say(c ? "icons in the group " GW_NAME : "no shell to put icons in");
	if (c)
		DdeDisconnect(c);
	DdeFreeStringHandle(id, prog);
	DdeUninitialize(id);
}

/* ---- the installation -------------------------------------------------------------------- */

static int no_icons;

static void state(const char *t)
{
	gw_copyn(l_state, t, sizeof(l_state));
	if (dlg)
		SendMessageA(dlg, WM_LINE, 1, 0);
}

static int install(void)
{
	DWORD v = GetVersion();
	int major = (int)(v & 0xff), minor = (int)((v >> 8) & 0xff), nt = !(v & 0x80000000u), ok = 1;

	l_result[0] = 0;
	nofit[0] = 0;
	nofit_kb = 0;
	if (!only_3d) {
		state("The display driver...");
		ok = nt && major < 5 ? install_nt_legacy(major) : nt ? install_pnp() : install_9x();
		if (!ok && !l_result[0])
			tell("The display driver could not be installed; see Details.");
	}
#ifndef GW_WINVBE
	if (ok && nt && !only_3d && major < 6) {
		state("The monitor's sound...");
		install_sound();
	}
#endif
	if (ok && !no_3d) {
		state("OpenGL, Vulkan and DirectX...");
		if (!install_3d(nt, major, minor) && only_3d) {
			tell("The files of the folder " GW_FOLDER " were not found or could not be copied (administrator rights?).");
			ok = 0;
		}
	}
	if (ok && !no_icons) {
		state("The control panel...");
		put_icons();
	}
	if (nofit[0]) {
		static char b[512];

		sprintf(b, "The disk of Windows is full. These files are not installed: %s. Make at least %ld MB free there and "
			"install again.%s", nofit, (nofit_kb >> 10) + 5, ok ? " The others are installed; restart Windows to use them." : "");
		tell(b);
		ok = 0;
	}
	if (ok && need_restart)
		tell(restart ? GW_NAME " is installed. Windows restarts to use it." :
		     GW_NAME " is installed. Restart Windows to use it.");
	else if (ok)
		tell(GW_NAME " is installed.");
	say("RESULT %s", ok ? "installed" : "not installed");
	log_flush();
	return ok;
}

/* ---- the window ----------------------------------------------------------------------------- */

#define UI_THEMED
#define UI_TITLE GW_SETUP_NAME
#include "../PANEL/GWUI.H"
#include "../PANEL/GWTHEME.H"
#include "../PANEL/GWWINVER.H"

enum { PG_SETUP, PG_LOG, PG_NOTES, NPAGES };
static UIPAGE pages[NPAGES] = {
	{ "&Setup", "Install " GW_NAME, UIC_DRIVER, 0 },
	{ "&Details", "What was done", UIC_INFO, 0 },
	{ "&Notes", "Before you start", UIC_ABOUT, 0 },
};
static const UICTL ctls[] = { { IDC_DRIVER, IDC_RESTART, PG_SETUP }, { IDC_LOG, IDC_LOG, PG_LOG } };
static HINSTANCE hinst;
static int busy, ended;
static HWND edit;

static DWORD WINAPI worker(LPVOID p)
{
	int ok = install();

	PostMessageA(dlg, WM_ENDED, (WPARAM)ok, 0);
	return 0;
}

/* how much of the 3D files is on the disk */
static void bar_rect(RECT *r)
{
	SetRect(r, UX(UI_PX), UY(92), UX(UI_PX + UI_PAGEW), UY(101));
}

static void paint_bar(HDC dc)
{
	RECT r;
	LONG n = copied, all = whole;
	int w;
	char b[60];

	if (!all)
		return;
	if (n > all)
		n = all;
	bar_rect(&r);
	w = r.right - r.left - 2;
	ui_box(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, ui_mix(PB_MAIN, PB_WHITE, 1, 2));
	n = n / 64 * w / (all / 64 + 1);
	if (n)
		ui_grad(dc, r.left + 1, r.top + 1, n, r.bottom - r.top - 2, PB_MAIN, ui_mix(PB_MAIN, PB_WHITE, 1, 3), 1);
	if (n < w)
		ui_fill(dc, r.left + 1 + n, r.top + 1, w - n, r.bottom - r.top - 2, PB_WHITE);
	sprintf(b, "%ld of %ld MB", copied > all ? all >> 10 : copied >> 10, all >> 10);
	SetBkColor(dc, PB_WHITE);
	SetBkMode(dc, OPAQUE);                  /* over the old number */
	strcat(b, "    ");
	SetTextColor(dc, ui_ink(PB_GREY));
	TextOutA(dc, UX(UI_PX), UY(105), b, (int)strlen(b));
	SetBkMode(dc, TRANSPARENT);
}

static void paint_page(HDC dc)
{
	static const char *const what[5] = {
#ifdef GW_WINVBE
		"Has its own setup: INSTALL.EXE, WINVBECF or WINVBE.INF.",
#else
		"For the graphics chips of this package, and smooth with fast mice and monitors.",
#endif
		"OpenGL 4.6 and ES 3.2, Vulkan 1.4, Direct3D 1 to 12, OpenCL 3.0, OpenAL 1.1.",
		"They need no Direct3D driver. Microsoft's files stay on the disk.",
		"In the Start menu or in Program Manager, group " GW_NAME ".",
#ifdef GW_WINVBE
		"Otherwise some of the files are used after the next restart.",
#else
		"Otherwise the driver starts with the next restart.",
#endif
	};
	char b[300], win[100];
	HFONT f;
	int i, y;

	ui_frame(dlg, dc);
	f = UI_FONT(dlg);
	if (f)
		f = SelectObject(dc, f);
	if (ui_page == PG_SETUP) {
		gw_winver(win);
		sprintf(b, "%s %s on %s", (LPSTR)theme_package[GW_PANEL_VENDOR], (LPSTR)GW_VERSION, (LPSTR)win);
		ui_textfit(dc, UX(UI_PX), UY(52), UX(UI_PAGEW), b, PB_TEXT);
		if (busy || ended) {
			/* the state in place of the choices */
			ui_text(dc, UX(UI_PX), UY(78), ended ? "" : l_state, PB_TEXT);
			if (busy)
				paint_bar(dc);
			if (ended)
				ui_para(dc, UX(UI_PX), UY(78), UX(UI_PAGEW), l_result, ended > 0 ? PB_MAIN : RGB(176, 20, 20));
			if (ended > 0)
				ui_para(dc, UX(UI_PX), UY(110), UX(UI_PAGEW), "Then: " GW_SETTINGS_NAME " sets the screen, the colours and "
					"the monitors; " GW_NAME " 3D Test shows what OpenGL, Vulkan and every Direct3D do here.", PB_GREY);
		} else {
			ui_text(dc, UX(UI_PX), UY(65), "This will be installed:", PB_GREY);
			for (i = 0, y = 85; i < 5; i++, y += 22)
				ui_textfit(dc, UX(UI_PX + 12), UY(y), UX(UI_PAGEW - 12), what[i], PB_GREY);
		}
	} else if (ui_page == PG_NOTES) {
		y = UY(52);
		y += ui_para(dc, UX(UI_PX), y, UX(UI_PAGEW), "WINSIMD 1.3 or later: OpenGL 4.6, Vulkan and Direct3D 9 to 12 calculate with "
			"the SSE2 registers of the processor. Windows NT 3.1 to 4.0, 95 and the first 98 do not keep them for each program; "
			"WINSIMD does, and is installed here with them. An older WINSIMD must be updated to 1.3.", PB_TEXT);
		y += UY(6) + ui_para(dc, UX(UI_PX), y + UY(6), UX(UI_PAGEW), "A processor without SSE2 (before the Pentium 4 and Athlon 64) has OpenGL up "
			"to 2.1 and Direct3D 1 to 9.", PB_TEXT);
		y += UY(6) + ui_para(dc, UX(UI_PX), y + UY(6), UX(UI_PAGEW), "DirectX files of Microsoft's stay on the disk (NT 4.0: as DDRAW.OLD, D3D8.OLD, D3D9.OLD). Its later versions "
			"can be installed as usual.", PB_TEXT);
		ui_para(dc, UX(UI_PX), y + UY(6), UX(UI_PAGEW), "If the screen stays dark after the restart: start Windows in VGA mode (NT, 2000, XP) "
			"or in safe mode (95 to ME) and choose another display adapter.", PB_TEXT);
	}
	if (f)
		SelectObject(dc, f);
}

static void refresh(void)
{
	int i, show = ui_page == PG_SETUP && !busy && !ended;

	for (i = IDC_DRIVER; i <= IDC_RESTART; i++)
		ShowWindow(GetDlgItem(dlg, i), show ? SW_SHOWNA : SW_HIDE);
	SetWindowTextA(GetDlgItem(dlg, IDC_GO), ended > 0 && need_restart ? "&Restart" : "&Install");
	EnableWindow(GetDlgItem(dlg, IDC_GO), !busy && !(ended > 0 && !need_restart));
	EnableWindow(GetDlgItem(dlg, IDCANCEL), !busy);
	InvalidateRect(dlg, NULL, TRUE);
}

static void add_line(const char *t)
{
	char b[1030];
	int n = GetWindowTextLengthA(edit);

	if (n > 28000)
		return;
	SendMessageA(edit, EM_SETSEL, (WPARAM)n, n);
	strcpy(b, t);
	strcat(b, "\r\n");
	SendMessageA(edit, EM_REPLACESEL, 0, (LPARAM)b);
}

static void start_install(void)
{
	DWORD id;
	HANDLE h;

	only_3d = IsDlgButtonChecked(dlg, IDC_DRIVER) != BST_CHECKED;
	no_3d = IsDlgButtonChecked(dlg, IDC_3D) != BST_CHECKED;
	new_dx = IsDlgButtonChecked(dlg, IDC_NEWDX) == BST_CHECKED;
	no_icons = IsDlgButtonChecked(dlg, IDC_MENU) != BST_CHECKED;
	restart = IsDlgButtonChecked(dlg, IDC_RESTART) == BST_CHECKED;
	if (only_3d && no_3d && no_icons)
		return;
	busy = 1;
	ended = 0;
	strcpy(l_state, "Starting...");
	copied = whole = 0;
	SetTimer(dlg, 1, 500, NULL);
	refresh();
	h = CreateThread(NULL, 0, worker, NULL, 0, &id);
	if (h)
		CloseHandle(h);
}

static void draw_item(DRAWITEMSTRUCT *di)
{
	HFONT f = UI_FONT(dlg);
	char b[40];

	if (f)
		f = SelectObject(di->hDC, f);
	b[0] = 0;
	GetWindowTextA(di->hwndItem, b, sizeof(b));
	ui_button(di->hDC, &di->rcItem, (int)di->CtlID, b, di->CtlID == IDC_GO, di->itemState & ODS_SELECTED,
		  di->itemState & ODS_FOCUS, di->itemState & ODS_DISABLED);
	if (f)
		SelectObject(di->hDC, f);
}

static INT_PTR CALLBACK main_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
	char gl[MAX_PATH];
	int id;

	switch (msg) {
	case WM_INITDIALOG:
		dlg = d;
		edit = GetDlgItem(d, IDC_LOG);
		SendMessageA(d, WM_SETICON, 1, (LPARAM)LoadIconA(hinst, MAKEINTRESOURCEA(IDI_APP)));
		strcpy(ui_sub, GW_ONLY_3D ? "OpenGL, Vulkan, DirectX, OpenCL and OpenAL for every Windows" : "Graphics drivers from Linux for every Windows");
		ui_init(d, pages, NPAGES, ctls, sizeof(ctls) / sizeof(ctls[0]));
		ui_arrange(d);
		find_gl(gl);
#ifdef GW_WINVBE
		EnableWindow(GetDlgItem(d, IDC_DRIVER), FALSE);         /* is there already */
		SetWindowTextA(d, GW_SETUP_NAME);
		SetWindowTextA(GetDlgItem(d, IDC_NEWDX), "Use WINVBE's DirectDraw and Direct3D 8/&9 in place of Microsoft's");
		SetWindowTextA(GetDlgItem(d, IDC_MENU), "I&cons of the settings and of the 3D test");
#endif
		if (!exists(gl)) {
			no_3d = 1;
			EnableWindow(GetDlgItem(d, IDC_3D), FALSE);
		}
		CheckDlgButton(d, IDC_DRIVER, !only_3d);
		CheckDlgButton(d, IDC_3D, !no_3d);
		CheckDlgButton(d, IDC_NEWDX, new_dx);
		CheckDlgButton(d, IDC_MENU, 1);
		CheckDlgButton(d, IDC_RESTART, restart);
		ui_show(d, PG_SETUP);
		refresh();
		SetFocus(GetDlgItem(d, IDC_GO));
		return FALSE;
	case WM_ERASEBKGND:
		paint_page((HDC)wp);
		return TRUE;
	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLORBTN:
	case WM_CTLCOLOREDIT:
		SetBkColor((HDC)wp, PB_WHITE);
		SetTextColor((HDC)wp, ui_ink(PB_TEXT));
		return (INT_PTR)GetStockObject(WHITE_BRUSH);
	case WM_DRAWITEM:
		draw_item((DRAWITEMSTRUCT *)lp);
		return TRUE;
	case WM_LINE:
		if (!wp)
			add_line((const char *)lp);
		else if (ui_page == PG_SETUP)
			refresh();
		return TRUE;
	case WM_TIMER:
		if (busy && whole && ui_page == PG_SETUP) {
			HDC dc = GetDC(d);
			HFONT f = UI_FONT(d);

			if (f)
				f = SelectObject(dc, f);
			paint_bar(dc);
			if (f)
				SelectObject(dc, f);
			ReleaseDC(d, dc);
		}
		return TRUE;
	case WM_ENDED:
		KillTimer(d, 1);
		busy = 0;
		ended = wp ? 1 : -1;
		SetForegroundWindow(d);
		refresh();
		if (wp && restart && need_restart)
			reboot_now();
		return TRUE;
	case DM_GETDEFID:               /* Enter: "Close" when it has the focus, else "Install" */
		SetWindowLongPtrA(d, DWLP_MSGRESULT, MAKELONG(GetFocus() == GetDlgItem(d, IDCANCEL) ? IDCANCEL : IDC_GO, DC_HASDEFID));
		return TRUE;
	case WM_COMMAND:
		id = LOWORD(wp);
		if (id >= UI_NAVID && id < UI_NAVID + NPAGES) {
			ui_show(d, id - UI_NAVID);
			refresh();
			return TRUE;
		}
		if (id == IDC_GO && ended > 0) {
			reboot_now();
			return TRUE;
		}
		if (id == IDC_GO && !busy) {
			start_install();
			return TRUE;
		}
		if (id != IDCANCEL)
			break;
		/* fall through */
	case WM_CLOSE:
		if (!busy)
			EndDialog(d, ended > 0);
		return TRUE;
	}
	return FALSE;
}

/* ---- the start -------------------------------------------------------------------------------- */

void __stdcall gwsetup_start(void)
{
	DWORD v = GetVersion();
	int ok;
	char *slash;

	hinst = GetModuleHandleA(NULL);
	parse_switches();
	GetModuleFileNameA(NULL, here, sizeof(here));
	slash = strrchr(here, '\\');
	if (slash)
		*slash = 0;
	join(logpath, here, GW_LOG);
	logf = CreateFileA(logpath, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
	if (logf == INVALID_HANDLE_VALUE) {
		/* a read-only medium: the log goes to the Windows folder */
		GetWindowsDirectoryA(logpath, sizeof(logpath));
		strcat(logpath, "\\" GW_LOG);
		logf = CreateFileA(logpath, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
	}
	if (logf != INVALID_HANDLE_VALUE)
		SetFilePointer(logf, 0, NULL, FILE_END);
	say(GW_SETUP_NAME " " GW_VERSION ": Windows %s %d.%d", v & 0x80000000u ? "9x" : "NT", (int)(v & 0xff), (int)((v >> 8) & 0xff));
#ifndef _WIN64
	{
		/* 64-bit Windows: the 64-bit GWSETUP (2KXP\AMD64) installs there */
		typedef BOOL(WINAPI *wow_fn)(HANDLE, PBOOL);
		HMODULE k32 = GetModuleHandleA("kernel32.dll");
		wow_fn wow = k32 ? (wow_fn)GetProcAddress(k32, "IsWow64Process") : NULL;
		BOOL is64 = FALSE;

		if (wow && wow(GetCurrentProcess(), &is64) && is64) {
			char cmd[MAX_PATH + 300];
			STARTUPINFOA si;
			PROCESS_INFORMATION pi;

			sprintf(cmd, "\"%s\\" GW_X64 "\"%s%s%s%s%s%s", here, silent ? " /S" : "", restart ? " /R" : "",
				unsigned_ok ? " /U" : "", no_3d ? " /N" : "", only_3d ? " /G" : "", new_dx ? "" : " /K");
			memset(&si, 0, sizeof(si));
			si.cb = sizeof(si);
			if (logf != INVALID_HANDLE_VALUE)
				CloseHandle(logf);
			if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
				if (!silent)
					MessageBoxA(NULL, "This is 64-bit Windows: run " GW_X64 " of the package.", GW_SETUP_NAME,
						    MB_OK | MB_ICONINFORMATION);
				ExitProcess(1);
			}
			WaitForSingleObject(pi.hProcess, INFINITE);
			ExitProcess(0);
		}
	}
#endif
	if (silent) {
		ok = install();
		if (ok && restart && need_restart) {
			drain_wizards();
			reboot_now();
		}
	} else {
		ui_th = &themes[GW_PANEL_VENDOR];
		ok = DialogBoxParamA(hinst, MAKEINTRESOURCEA(IDD_MAIN), NULL, main_proc, 0) > 0;
		ui_done();
	}
	if (logf != INVALID_HANDLE_VALUE)
		CloseHandle(logf);
	ExitProcess(ok ? 0 : 1);
}
