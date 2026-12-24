/*
 * GWOCL.C - what OPENCL.DLL (PoCL and LLVM) needs around it:
 *   gw_ocl_folder  the folder GWOCL among the temporary files, with the library
 *                  of OpenCL C's functions, the headers and two objects that are
 *                  inside this DLL (BUILD.PY's data.s); names of 8 and 3
 *                  characters, for the disks of NT 3.1
 *   Winsock        LLVM's server for remarks is never asked for: no import of
 *                  WS2_32.DLL, which NT 3.x and the first 95 do not have
 *   the environment in Unicode and SetHandleInformation, for NT 3.1 and 9x
 *
 * By ages2001, part of GPUWIN and WINVBE.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include "GWSIMD.H"

struct item { DWORD size, zero; };
extern const char gw_ocl_id[];                 /* this build, 8 characters: the folder of compiled kernels */
extern const unsigned char gw_ocl_data[];       /* name, size, bytes; each at a multiple of 16; no name: the end */

#define UP(p) ((const unsigned char *)(((ULONG_PTR)(p) + 15) & ~(ULONG_PTR)15))

static int put(const char *path, const void *b, DWORD n)
{
	char tmp[MAX_PATH * 2];
	HANDLE h;
	DWORD w = 0;
	int ok;

	wsprintfA(tmp, "%s.%03X", path, (UINT)GetCurrentProcessId() & 0xfff);
	*strrchr(tmp, '.') = 0;
	*strrchr(tmp, '.') = 0;
	wsprintfA(tmp + lstrlenA(tmp), ".%03X", (UINT)GetCurrentProcessId() & 0xfff);
	h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	ok = WriteFile(h, b, n, &w, NULL) && w == n;
	CloseHandle(h);
	if (ok) {
		DeleteFileA(path);
		ok = MoveFileA(tmp, path) || GetFileAttributesA(path) != 0xffffffff;    /* another program was quicker */
	}
	DeleteFileA(tmp);
	return ok;
}

static DWORD have(const char *path)
{
	WIN32_FIND_DATAA f;
	HANDLE h = FindFirstFileA(path, &f);

	if (h == INVALID_HANDLE_VALUE)
		return 0;
	FindClose(h);
	return f.nFileSizeLow;
}

/* the kernels compiled by another build of this DLL: everything below <dir>, which lies in our own folder */
static void wipe(const char *dir, int deep)
{
	WIN32_FIND_DATAA f;
	char p[MAX_PATH * 2];
	HANDLE h;

	if (deep > 6 || lstrlenA(dir) > MAX_PATH - 16)
		return;
	wsprintfA(p, "%s\\*.*", dir);
	h = FindFirstFileA(p, &f);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (f.cFileName[0] == '.' || lstrlenA(dir) + lstrlenA(f.cFileName) > MAX_PATH - 2)
			continue;
		wsprintfA(p, "%s\\%s", dir, f.cFileName);
		if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			wipe(p, deep + 1);
		else if (deep)
			DeleteFileA(p);
	} while (FindNextFileA(h, &f));
	FindClose(h);
	if (deep)
		RemoveDirectoryA(dir);
}

static int unpack(char *dir, int room)
{
	char p[MAX_PATH * 2];
	const unsigned char *d = gw_ocl_data, *b;
	DWORD sum = 0, was = 0, n, i;
	HANDLE h;
	int ok = 1, pass;

	n = GetEnvironmentVariableA("GWOCL_DIR", dir, room - 16);
	if (!n || n >= (DWORD)room - 16) {
		n = GetTempPathA(room - 16, dir);
		if (!n || n >= (DWORD)room - 16)
			return -1;
		if (dir[n - 1] != '\\')
			dir[n++] = '\\';
		lstrcpyA(dir + n, "GWOCL");
	}
	CreateDirectoryA(dir, NULL);
	if (GetFileAttributesA(dir) == 0xffffffff)
		return -1;
	for (d = (const unsigned char *)gw_ocl_id; *d; d++)
		sum = sum * 33 + *d;
	for (pass = 0; pass < 2; pass++) {              /* first a sum over everything, then the files */
		for (d = gw_ocl_data; *d; d = UP(b + n)) {
			b = UP(d + strlen((const char *)d) + 1);
			n = *(const DWORD *)b;
			b += 16;
			wsprintfA(p, "%s\\%s", dir, (const char *)d);
			if (!pass) {
				for (i = 0; i + 4 <= n; i += 64)
					sum = (sum << 5 | sum >> 27) ^ *(const DWORD *)(b + i);
				sum += n;
				if (have(p) != n)
					ok = 0;
			} else if (!put(p, b, n)) {
				return -1;
			}
		}
		wsprintfA(p, "%s\\STAMP", dir);
		if (!pass) {
			h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
			if (h != INVALID_HANDLE_VALUE) {
				ReadFile(h, &was, sizeof(was), &n, NULL);
				CloseHandle(h);
			}
			if (ok && was == sum)
				return 0;
			if (was != sum)
				wipe(dir, 0);
		} else {
			h = CreateFileA(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
			if (h != INVALID_HANDLE_VALUE) {
				WriteFile(h, &sum, sizeof(sum), &n, NULL);
				CloseHandle(h);
			}
		}
	}
	return 0;
}

static HINSTANCE self;

int gw_ocl_folder(char *out, int room)
{
	static char dir[MAX_PATH];
	static volatile LONG state;             /* 0 not yet, 1 at work, 2 there, 3 failed */

	while (state < 2) {
		if (!InterlockedExchange((LONG *)&state, 1)) {
			char me[MAX_PATH];

			/* its threads run until the process ends: a program that lets go of the DLL keeps it */
			if (GetModuleFileNameA(self, me, sizeof(me)))
				LoadLibraryA(me);
			state = unpack(dir, sizeof(dir)) ? 3 : 2;
		}
		else
			Sleep(5);
	}
	if (state == 3 || lstrlenA(dir) >= room)
		return -1;
	lstrcpyA(out, dir);
	return 0;
}

/* where the DLL starts: without SSE2 (GWSIMD.H) it does not load, before any code that needs it */
BOOL WINAPI DllMainCRTStartup(HINSTANCE h, DWORD why, LPVOID p);
BOOL WINAPI gw_entry(HINSTANCE h, DWORD why, LPVOID p)
{
	if (why == DLL_PROCESS_ATTACH && !(gw_simd() & GW_SIMD_SSE2))
		return FALSE;
	if (why == DLL_PROCESS_ATTACH)
		self = h;
	if (why == DLL_PROCESS_DETACH && p)     /* the end of the process: see gw_dll_entry in GWCOMPAT.C */
		return TRUE;
	return DllMainCRTStartup(h, why, p);
}

/* ---- Winsock ---- */

#ifdef _WIN64
#define IMP(name, n) "__imp_" #name
#else
#define IMP(name, n) "__imp__" #name "@" #n
#endif
#define NOSOCK(name, n, params)                                 \
	static int WINAPI no_##name params { return -1; }       \
	void *imp_##name __asm__(IMP(name, n)) = (void *)no_##name;
NOSOCK(WSAStartup, 8, (WORD a, void *b))
NOSOCK(WSACleanup, 0, (void))
NOSOCK(WSAGetLastError, 0, (void))
NOSOCK(accept, 12, (UINT_PTR a, void *b, void *c))
NOSOCK(bind, 12, (UINT_PTR a, void *b, int c))
NOSOCK(connect, 12, (UINT_PTR a, void *b, int c))
NOSOCK(listen, 8, (UINT_PTR a, int b))
NOSOCK(socket, 12, (int a, int b, int c))
NOSOCK(closesocket, 4, (UINT_PTR a))
NOSOCK(recv, 16, (UINT_PTR a, void *b, int c, int d))
NOSOCK(send, 16, (UINT_PTR a, void *b, int c, int d))

/* ---- kernel32 ---- */

static FARPROC k32(const char *n)
{
	return GetProcAddress(GetModuleHandleA("KERNEL32.DLL"), n);
}

static BOOL WINAPI own_SetHandleInformation(HANDLE h, DWORD m, DWORD f)
{
	BOOL (WINAPI *p)(HANDLE, DWORD, DWORD) = (void *)k32("SetHandleInformation");

	return p ? p(h, m, f) : TRUE;
}
void *imp_SetHandleInformation __asm__(IMP(SetHandleInformation, 12)) = (void *)own_SetHandleInformation;

static WCHAR *env_copy;

static LPWCH WINAPI own_GetEnvironmentStringsW(void)
{
	LPWCH (WINAPI *p)(void) = (void *)k32("GetEnvironmentStringsW");
	WCHAR *w = p ? p() : NULL;
	char *(WINAPI *a)(void), *s;
	int n;

	if (w)
		return w;
	a = (void *)k32("GetEnvironmentStringsA");
	if (!a)
		a = (void *)k32("GetEnvironmentStrings");
	s = a ? a() : NULL;
	if (!s)
		return NULL;
	for (n = 0; s[n] || s[n + 1]; n++)
		;
	n += 2;
	w = HeapAlloc(GetProcessHeap(), 0, n * sizeof(WCHAR));
	if (w)
		MultiByteToWideChar(CP_ACP, 0, s, n, w, n);
	env_copy = w;
	return w;
}
void *imp_GetEnvironmentStringsW __asm__(IMP(GetEnvironmentStringsW, 0)) = (void *)own_GetEnvironmentStringsW;

static BOOL WINAPI own_FreeEnvironmentStringsW(LPWCH w)
{
	BOOL (WINAPI *p)(LPWCH) = (void *)k32("FreeEnvironmentStringsW");

	if (w == env_copy) {
		env_copy = NULL;
		return HeapFree(GetProcessHeap(), 0, w);
	}
	return p ? p(w) : TRUE;
}
void *imp_FreeEnvironmentStringsW __asm__(IMP(FreeEnvironmentStringsW, 4)) = (void *)own_FreeEnvironmentStringsW;
