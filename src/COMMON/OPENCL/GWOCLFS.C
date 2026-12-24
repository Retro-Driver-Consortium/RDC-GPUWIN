/*
 * GWOCLFS.C - files for LLVM and PoCL on Windows before Vista. Both name their files in
 * Unicode, with long names, and rename them while they are open. Here:
 *   Windows 95, 98, ME  the ANSI functions in place of the Unicode ones
 *   NT 3.1              its FAT disks know names of 8 and 3 characters only: longer
 *                       parts of a path below the folder GWOCL become short ones made
 *                       from a sum over the long name, always the same
 *   before Vista        SetFileInformationByHandle's renaming: the file is copied, the
 *                       old one goes as soon as nobody has it open
 * Everywhere else the functions of Windows are called as they are.
 *
 * By ages2001, part of GPUWIN and WINVBE.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _WIN32_WINNT 0x0601
#include <windows.h>

#ifdef _WIN64
#define IMP(name, n) "__imp_" #name
#define DIR(name, n) #name
#else
#define IMP(name, n) "__imp__" #name "@" #n
#define DIR(name, n) "_" #name "@" #n
#endif

/* own <name> in place of Windows' for code that calls through the import and directly; real_<name>: Windows' */
#define FN(ret, name, n, params, args)                                                  \
	static ret WINAPI own_##name params;                                            \
	void *imp_##name __asm__(IMP(name, n)) = (void *)own_##name;                    \
	ret WINAPI dir_##name params __asm__(DIR(name, n));                             \
	ret WINAPI dir_##name params { return own_##name args; }                        \
	static ret (WINAPI *real_##name(void)) params                                   \
	{                                                                               \
		static FARPROC p;                                                       \
		if (!p)                                                                 \
			p = k32(#name);                                                 \
		return (ret (WINAPI *) params)(void (*)(void))p;                        \
	}                                                                               \
	static ret WINAPI own_##name params

static FARPROC k32(const char *n)
{
	static HMODULE (WINAPI *get)(LPCSTR) = GetModuleHandleA;

	return GetProcAddress(get("KERNEL32.DLL"), n);
}

enum { NEW, XP, NT31, W9X };                    /* Vista and later, NT before, NT 3.1, 95/98/ME */

static int kind(void)
{
	static int k = -1;
	DWORD v;

	if (k < 0) {
		v = GetVersion();
		k = v & 0x80000000 ? W9X : (v & 0xffff) == 0x0a03 ? NT31 : (v & 0xff) < 6 ? XP : NEW;
	}
	return k;
}

/* ---- names ---- */

static int plain(unsigned c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' || c == '~' || c == '$';
}

/* a part of a path, n characters: as it is where a FAT disk takes it, else 8 (and 3) from a sum; the length written */
static int part(const WCHAR *s, int n, WCHAR *d)
{
	static const char L[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";
	unsigned h1 = 2166136261u, h2 = 5381;
	int i, dot = -1, ok = 1, k = 0;
	unsigned c;

	for (i = 0; i < n; i++) {
		if (s[i] == '.') {
			if (dot >= 0 || !i)
				ok = 0;
			dot = i;
		} else if (!plain(s[i])) {
			ok = 0;
		}
	}
	if (n <= 2 && s[0] == '.')
		ok = 1, dot = -1;                               /* . and .. */
	else if ((dot < 0 ? n : dot) > 8 || (dot >= 0 && n - dot > 4))
		ok = 0;
	if (ok) {
		for (i = 0; i < n; i++)
			d[i] = s[i];
		return n;
	}
	for (i = 0; i < n; i++) {
		c = s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i];
		h1 = (h1 ^ c) * 16777619u;
		h2 = h2 * 33 + c;
	}
	for (i = 0; i < 6; i++, h1 >>= 5)
		d[k++] = L[h1 & 31];
	d[k++] = L[h2 & 31];
	d[k++] = L[h2 >> 5 & 31];
	d[k++] = '.';
	if (dot >= 0 && n - dot > 1 && n - dot <= 4 && plain(s[dot + 1]))
		for (i = dot + 1; i < n; i++)
			d[k++] = plain(s[i]) ? s[i] : '_';
	else
		for (i = 2; i < 5; i++)
			d[k++] = L[h2 >> (5 * i) & 31];
	return k;
}

/* the name for NT 3.1; b: room for MAX_PATH characters */
static LPCWSTR brief(LPCWSTR s, WCHAR *b)
{
	static const char mark[] = "GWOCL";
	int i, k, j, in = 0;

	if (!s)
		return s;
	if (s[0] == '\\' && s[1] == '\\' && s[2] == '?' && s[3] == '\\')
		s += 4;
	for (i = k = 0; s[i]; ) {
		if (k > MAX_PATH - 16)
			return s;
		if (s[i] == '\\' || s[i] == '/') {
			b[k++] = '\\';
			i++;
			continue;
		}
		for (j = i; s[j] && s[j] != '\\' && s[j] != '/'; j++)
			;
		if (in) {
			k += part(s + i, j - i, b + k);
		} else {
			for (; i < j; i++) {
				if (k > MAX_PATH - 2)
					return s;
				b[k++] = s[i];
			}
			for (j = 0; j < 5 && k >= 5 && (b[k - 5 + j] & ~32) == mark[j]; j++)
				;
			in = j == 5;
			continue;
		}
		i = j;
	}
	b[k] = 0;
	return b;
}

static LPCSTR ansi(LPCWSTR s, char *b)
{
	if (!s)
		return NULL;
	if (s[0] == '\\' && s[1] == '\\' && s[2] == '?' && s[3] == '\\')
		s += 4;
	b[0] = 0;
	WideCharToMultiByte(CP_ACP, 0, s, -1, b, MAX_PATH, NULL, NULL);
	b[MAX_PATH - 1] = 0;
	return b;
}

/* the Unicode name before Vista: without \\?\ and, on NT 3.1, short */
static LPCWSTR wide(LPCWSTR s, WCHAR *b)
{
	return kind() == NT31 ? brief(s, b) : s;
}

static LPCSTR briefa(LPCSTR s, char *b)
{
	WCHAR w[MAX_PATH], v[MAX_PATH];

	if (!s || kind() != NT31 || !MultiByteToWideChar(CP_ACP, 0, s, -1, w, MAX_PATH))
		return s;
	return ansi(brief(w, v), b);
}

/* ---- open files and their names; files to remove ---- */

#define NOPEN 64
static struct { HANDLE h; int dir; WCHAR name[MAX_PATH]; } opened[NOPEN];
static WCHAR trash[NOPEN][MAX_PATH];
static unsigned nopen;
static volatile LONG lock;

static void enter(void)
{
	while (InterlockedExchange((LONG *)&lock, 1))
		Sleep(1);
}

static void leave(void)
{
	InterlockedExchange((LONG *)&lock, 0);
}

static void copyw(WCHAR *d, LPCWSTR s)
{
	int i;

	for (i = 0; i < MAX_PATH - 1 && s[i]; i++)
		d[i] = s[i];
	d[i] = 0;
}

static BOOL deletew(LPCWSTR n);

static BOOL drop(LPCWSTR n)
{
	char b[MAX_PATH];

	return kind() == W9X ? DeleteFileA(ansi(n, b)) : deletew(n);
}

static void sweep(void)
{
	int i;

	for (i = 0; i < NOPEN; i++)
		if (trash[i][0] && (drop(trash[i]) || GetLastError() == ERROR_FILE_NOT_FOUND))
			trash[i][0] = 0;
}

/* ---- the functions ---- */

#ifdef FSLOG                            /* test builds: what failed, in C:\\FS.TXT */
static void fslog(const char *what, LPCSTR n, DWORD a, DWORD b)
{
	DWORD e = GetLastError(), w;
	char t[MAX_PATH + 100];
	HANDLE h = CreateFileA("C:\\FS.TXT", GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);

	wsprintfA(t, "%s %s %lx %lx: %lu\r\n", what, n ? n : "-", a, b, e);
	SetFilePointer(h, 0, NULL, FILE_END);
	WriteFile(h, t, lstrlenA(t), &w, NULL);
	CloseHandle(h);
	SetLastError(e);
}
#define FAILED_AT(x, what, n, a, b) do { if (!(x)) fslog(what, n, a, b); } while (0)
#else
#define FAILED_AT(x, what, n, a, b)
#endif

FN(HANDLE, CreateFileW, 28, (LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t), (n, a, s, sa, c, f, t))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];
	HANDLE h;
	int dir = 0;

	if (kind() == NEW)
		return real_CreateFileW()(n, a, s, sa, c, f, t);
	enter();
	sweep();
	leave();
	n = wide(n, w);
	if (kind() == W9X)
		h = CreateFileA(ansi(n, b), a & ~DELETE, s & ~FILE_SHARE_DELETE, sa, c, f & ~FILE_FLAG_BACKUP_SEMANTICS, NULL);
	else
		h = real_CreateFileW()(n, a & ~DELETE, s & ~FILE_SHARE_DELETE, sa, c, f, t);
	if (h == INVALID_HANDLE_VALUE && kind() == W9X && (f & FILE_FLAG_BACKUP_SEMANTICS)) {
		/* a folder, which 95, 98 and ME do not open: something to close, and its name */
		DWORD at = GetFileAttributesA(b);

		if (at != 0xffffffff && (at & FILE_ATTRIBUTE_DIRECTORY)) {
			dir = 1;
			h = CreateEventA(NULL, FALSE, FALSE, NULL);
			if (!h)
				h = INVALID_HANDLE_VALUE;
		}
	}
	FAILED_AT(h != INVALID_HANDLE_VALUE, "create", b, a, f);
	if (h != INVALID_HANDLE_VALUE && n) {
		enter();
		opened[nopen % NOPEN].h = h;            /* the newest name of a handle counts */
		opened[nopen % NOPEN].dir = dir;
		copyw(opened[nopen++ % NOPEN].name, n);
		leave();
	}
	return h;
}

FN(BOOL, SetFileInformationByHandle, 16, (HANDLE h, FILE_INFO_BY_HANDLE_CLASS c, LPVOID i, DWORD n), (h, c, i, n))
{
	FILE_RENAME_INFO *r = i;
	WCHAR w[MAX_PATH], v[MAX_PATH];
	char b[MAX_PATH], *buf;
	HANDLE o;
	DWORD got, put;
	unsigned k;
	int ok, j;
	LPCWSTR to;

	if (real_SetFileInformationByHandle())
		return real_SetFileInformationByHandle()(h, c, i, n);
	if (c != FileRenameInfo) {
		SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
		return FALSE;
	}
	for (k = 0; k < r->FileNameLength / 2 && k < MAX_PATH - 1; k++)
		v[k] = r->FileName[k];
	v[k] = 0;
	to = wide(v, w);
	if (to[0] == '\\' && to[1] == '\\' && to[2] == '?' && to[3] == '\\')
		to += 4;
	buf = HeapAlloc(GetProcessHeap(), 0, 65536);
	if (!buf)
		return FALSE;
	if (kind() == W9X)
		o = CreateFileA(ansi(to, b), GENERIC_WRITE, 0, NULL, r->ReplaceIfExists ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	else
		o = real_CreateFileW()(to, GENERIC_WRITE, 0, NULL, r->ReplaceIfExists ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	ok = o != INVALID_HANDLE_VALUE;
	if (ok) {
		SetFilePointer(h, 0, NULL, FILE_BEGIN);
		while ((ok = ReadFile(h, buf, 65536, &got, NULL)) && got)
			if (!WriteFile(o, buf, got, &put, NULL) || put != got) {
				ok = 0;
				break;
			}
		CloseHandle(o);
	}
	HeapFree(GetProcessHeap(), 0, buf);
	if (!ok) {
		SetLastError(ERROR_WRITE_FAULT);
		return FALSE;
	}
	enter();
	for (k = nopen, j = 0; k-- > 0 && j < NOPEN; j++)
		if (opened[k % NOPEN].h == h) {
			for (j = 0; j < NOPEN - 1 && trash[j][0]; j++)
				;
			copyw(trash[j], opened[k % NOPEN].name);
			break;
		}
	leave();
	return TRUE;
}

FN(BOOL, DeleteFileW, 4, (LPCWSTR n), (n))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? DeleteFileA(ansi(n, b)) : real_DeleteFileW()(wide(n, w));
}

static BOOL deletew(LPCWSTR n)
{
	return real_DeleteFileW()(n);
}

FN(BOOL, CreateDirectoryW, 8, (LPCWSTR n, LPSECURITY_ATTRIBUTES sa), (n, sa))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? CreateDirectoryA(ansi(n, b), sa) : real_CreateDirectoryW()(wide(n, w), sa);
}

FN(BOOL, RemoveDirectoryW, 4, (LPCWSTR n), (n))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? RemoveDirectoryA(ansi(n, b)) : real_RemoveDirectoryW()(wide(n, w));
}

FN(DWORD, GetFileAttributesW, 4, (LPCWSTR n), (n))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? GetFileAttributesA(ansi(n, b)) : real_GetFileAttributesW()(wide(n, w));
}

FN(BOOL, SetFileAttributesW, 8, (LPCWSTR n, DWORD a), (n, a))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? SetFileAttributesA(ansi(n, b), a) : real_SetFileAttributesW()(wide(n, w), a);
}

static void finda2w(const WIN32_FIND_DATAA *a, WIN32_FIND_DATAW *d)
{
	d->dwFileAttributes = a->dwFileAttributes;
	d->ftCreationTime = a->ftCreationTime;
	d->ftLastAccessTime = a->ftLastAccessTime;
	d->ftLastWriteTime = a->ftLastWriteTime;
	d->nFileSizeHigh = a->nFileSizeHigh;
	d->nFileSizeLow = a->nFileSizeLow;
	MultiByteToWideChar(CP_ACP, 0, a->cFileName, -1, d->cFileName, MAX_PATH);
	MultiByteToWideChar(CP_ACP, 0, a->cAlternateFileName, -1, d->cAlternateFileName, 14);
}

FN(HANDLE, FindFirstFileW, 8, (LPCWSTR n, LPWIN32_FIND_DATAW d), (n, d))
{
	WIN32_FIND_DATAA a;
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];
	HANDLE h;
	int i;

	if (kind() == W9X) {
		h = FindFirstFileA(ansi(n, b), &a);
		if (h != INVALID_HANDLE_VALUE)
			finda2w(&a, d);
		return h;
	}
	for (i = 0; n[i] && n[i] != '*' && n[i] != '?'; i++)
		;
	return real_FindFirstFileW()(n[i] == '*' ? n : wide(n, w), d);
}

FN(BOOL, FindNextFileW, 8, (HANDLE h, LPWIN32_FIND_DATAW d), (h, d))
{
	WIN32_FIND_DATAA a;

	if (kind() != W9X)
		return real_FindNextFileW()(h, d);
	if (!FindNextFileA(h, &a))
		return FALSE;
	finda2w(&a, d);
	return TRUE;
}

FN(BOOL, MoveFileExW, 12, (LPCWSTR f, LPCWSTR t, DWORD how), (f, t, how))
{
	WCHAR w[MAX_PATH], v[MAX_PATH];
	char b[MAX_PATH], c[MAX_PATH];

	if (kind() != W9X)
		return real_MoveFileExW()(wide(f, w), wide(t, v), how);
	ansi(f, b);
	ansi(t, c);
	if (how & MOVEFILE_REPLACE_EXISTING)
		DeleteFileA(c);
	return MoveFileA(b, c);
}

/* 95, 98 and ME: a file that grows by its mapping holds what was on the disk
 * before, and the linker relies on zeros there (they are the header's empty
 * fields: a kernel's DLL crashed the loader of ME) */
static void grow(HANDLE h, DWORD size)
{
	static const char zero[4096];
	DWORD was = GetFileSize(h, NULL), at, n;

	if (was == INVALID_FILE_SIZE || was >= size)
		return;
	at = SetFilePointer(h, 0, NULL, FILE_CURRENT);
	SetFilePointer(h, 0, NULL, FILE_END);
	for (; was < size; was += n)
		if (!WriteFile(h, zero, size - was < sizeof(zero) ? size - was : sizeof(zero), &n, NULL) || !n)
			break;
	SetFilePointer(h, at, NULL, FILE_BEGIN);
}

FN(HANDLE, CreateFileMappingW, 24, (HANDLE h, LPSECURITY_ATTRIBUTES sa, DWORD p, DWORD hi, DWORD lo, LPCWSTR n), (h, sa, p, hi, lo, n))
{
	char b[MAX_PATH];
#ifdef FSLOG
	HANDLE m;

	if (kind() == W9X && h != INVALID_HANDLE_VALUE && (p & PAGE_READWRITE) && !hi)
		grow(h, lo);
	m = CreateFileMappingA(h, sa, p & 0xff, hi, lo, ansi(n, b));

	FAILED_AT(m, "map", NULL, p, lo);
	return m;
#endif

	if (kind() == W9X && h != INVALID_HANDLE_VALUE && (p & PAGE_READWRITE) && !hi)
		grow(h, lo);
	/* there, the last page of a file that is only read holds what lies behind the file on
	 * the disk, and the compiler looks for its end by the zeros: it reads the file instead */
	if (kind() == W9X && h != INVALID_HANDLE_VALUE && !(p & PAGE_READWRITE)) {
		SetLastError(ERROR_NOT_SUPPORTED);
		return NULL;
	}
	return kind() == W9X ? CreateFileMappingA(h, sa, p & 0xff, hi, lo, ansi(n, b)) : real_CreateFileMappingW()(h, sa, p, hi, lo, n);
}

static DWORD answer(const char *a, DWORD got, LPWSTR w, DWORD n)
{
	DWORD k = got && got < MAX_PATH ? (DWORD)MultiByteToWideChar(CP_ACP, 0, a, -1, NULL, 0) : 0;

	if (!k || k > n)
		return k;                       /* the room needed, with the 0 */
	MultiByteToWideChar(CP_ACP, 0, a, -1, w, n);
	return k - 1;
}

FN(DWORD, GetCurrentDirectoryW, 8, (DWORD n, LPWSTR w), (n, w))
{
	char b[MAX_PATH];

	return kind() == W9X ? answer(b, GetCurrentDirectoryA(sizeof(b), b), w, n) : real_GetCurrentDirectoryW()(n, w);
}

FN(BOOL, SetCurrentDirectoryW, 4, (LPCWSTR n), (n))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? SetCurrentDirectoryA(ansi(n, b)) : real_SetCurrentDirectoryW()(wide(n, w));
}

FN(UINT, GetDriveTypeW, 4, (LPCWSTR n), (n))
{
	char b[MAX_PATH];

	return kind() == W9X ? GetDriveTypeA(ansi(n, b)) : real_GetDriveTypeW()(n);
}

FN(DWORD, ExpandEnvironmentStringsW, 12, (LPCWSTR s, LPWSTR w, DWORD n), (s, w, n))
{
	char b[MAX_PATH], c[MAX_PATH];

	return kind() == W9X ? answer(c, ExpandEnvironmentStringsA(ansi(s, b), c, sizeof(c)), w, n) + 1 : real_ExpandEnvironmentStringsW()(s, w, n);
}

FN(BOOL, LockFileEx, 24, (HANDLE h, DWORD f, DWORD r, DWORD lo, DWORD hi, LPOVERLAPPED o), (h, f, r, lo, hi, o))
{
	return kind() == W9X || !real_LockFileEx() ? LockFile(h, o ? o->Offset : 0, 0, lo, hi) : real_LockFileEx()(h, f, r, lo, hi, o);
}

FN(BOOL, UnlockFileEx, 20, (HANDLE h, DWORD r, DWORD lo, DWORD hi, LPOVERLAPPED o), (h, r, lo, hi, o))
{
	return kind() == W9X || !real_UnlockFileEx() ? UnlockFile(h, o ? o->Offset : 0, 0, lo, hi) : real_UnlockFileEx()(h, r, lo, hi, o);
}

/* PoCL loads a kernel's DLL by its ANSI name */
FN(HMODULE, LoadLibraryA, 4, (LPCSTR n), (n))
{
	char b[MAX_PATH];

	return real_LoadLibraryA()(briefa(n, b));
}

FN(HMODULE, LoadLibraryExA, 12, (LPCSTR n, HANDLE h, DWORD f), (n, h, f))
{
	char b[MAX_PATH];

	return real_LoadLibraryExA()(briefa(n, b), h, f);
}

FN(HMODULE, LoadLibraryW, 4, (LPCWSTR n), (n))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? LoadLibraryExA(ansi(n, b), NULL, 0) : real_LoadLibraryW()(wide(n, w));
}

FN(HMODULE, LoadLibraryExW, 12, (LPCWSTR n, HANDLE h, DWORD f), (n, h, f))
{
	WCHAR w[MAX_PATH];
	char b[MAX_PATH];

	return kind() == W9X ? LoadLibraryExA(ansi(n, b), h, f & 0xff) : real_LoadLibraryExW()(wide(n, w), h, f);
}

/* a place in the file by way of OVERLAPPED: Windows 95, 98 and ME refuse that for files on disks */
FN(BOOL, ReadFile, 20, (HANDLE h, LPVOID b, DWORD n, LPDWORD got, LPOVERLAPPED o), (h, b, n, got, o))
{
	LONG hi;
	DWORD k;

	if (kind() != W9X || !o)
		return real_ReadFile()(h, b, n, got, o);
	hi = (LONG)o->OffsetHigh;
	if (SetFilePointer(h, (LONG)o->Offset, &hi, FILE_BEGIN) == 0xffffffff && GetLastError() != NO_ERROR)
		return FALSE;
	if (!real_ReadFile()(h, b, n, &k, NULL)) {
		FAILED_AT(0, "read", NULL, n, o->Offset);
		return FALSE;
	}
	if (got)
		*got = k;
	if (!k && n) {
		SetLastError(ERROR_HANDLE_EOF);
		return FALSE;
	}
	return TRUE;
}

/* the name of a folder "opened" on 95, 98 and ME; 0: h is no such thing */
static int folder(HANDLE h, char *b)
{
	unsigned k, j;
	int is = 0;

	if (kind() != W9X)
		return 0;
	enter();
	for (k = nopen, j = 0; k-- > 0 && j < NOPEN; j++)
		if (opened[k % NOPEN].h == h) {
			is = opened[k % NOPEN].dir;
			if (is)
				ansi(opened[k % NOPEN].name, b);
			break;
		}
	leave();
	return is;
}

FN(DWORD, GetFileType, 4, (HANDLE h), (h))
{
	char b[MAX_PATH];

	return folder(h, b) ? FILE_TYPE_DISK : real_GetFileType()(h);
}

FN(BOOL, GetFileInformationByHandle, 8, (HANDLE h, LPBY_HANDLE_FILE_INFORMATION i), (h, i))
{
	char b[MAX_PATH], full[MAX_PATH], *part, root[4];
	WIN32_FIND_DATAA d;
	HANDLE f;
	int k;

	if (!folder(h, b))
		return real_GetFileInformationByHandle()(h, i);
	ZeroMemory(i, sizeof(*i));
	i->nNumberOfLinks = 1;
	i->dwFileAttributes = GetFileAttributesA(b);
	if (!GetFullPathNameA(b, sizeof(full), full, &part))
		lstrcpynA(full, b, sizeof(full));
	f = FindFirstFileA(full, &d);                   /* not for the root of a disk */
	if (f != INVALID_HANDLE_VALUE) {
		FindClose(f);
		i->ftCreationTime = d.ftCreationTime;
		i->ftLastAccessTime = d.ftLastAccessTime;
		i->ftLastWriteTime = d.ftLastWriteTime;
	}
	lstrcpynA(root, full, 4);
	GetVolumeInformationA(root, NULL, 0, &i->dwVolumeSerialNumber, NULL, NULL, NULL, 0);
	i->nFileIndexHigh = 0x464f4c44;                 /* which one: a sum over its name */
	for (k = 0; full[k]; k++)
		i->nFileIndexLow = i->nFileIndexLow * 33 + (full[k] >= 'a' && full[k] <= 'z' ? full[k] - 32 : full[k] == '/' ? '\\' : (BYTE)full[k]);
	return i->dwFileAttributes != 0xffffffff;
}
