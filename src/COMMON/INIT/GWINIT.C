/*
 * GWINIT.DLL - leads programs on Windows 2000, XP and Server 2003 to the
 * DirectDraw, Direct3D 8 and Direct3D 9 of this package.
 *
 * These Windows guard their system files, so Microsoft's DDRAW.DLL, D3D8.DLL and
 * D3D9.DLL stay as they are. They draw only with a Direct3D part in the display
 * driver, though; without one, games find no Direct3D at all. This DLL is in the
 * registry's AppInit_DLLs list: Windows loads it into every program that has
 * windows. It leaves at once from the programs of Windows itself. In the others it
 * enters GWDDRAW.DLL, GWD3D8.DLL and GWD3D9.DLL where the program (not Windows' own
 * DLLs) refers to Microsoft's, both in its import tables and through LoadLibrary.
 * Nothing on the disk changes, and nothing is loaded before the program asks for it.
 *
 * HKEY_LOCAL_MACHINE\SOFTWARE\GPUWIN\Programs
 *   (default)        DWORD 1: GPUWIN's for every program (0: Microsoft's)
 *   <program>.exe    DWORD 1 or 0 for that program alone
 *
 * No C runtime; only KERNEL32 and NTDLL.
 *
 * Copyright (C) 2026 ages2001. SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <windows.h>

#ifndef GW_PREFIX
#define GW_PREFIX "GW"
#endif
#ifndef GW_KEY
#define GW_KEY L"\\Registry\\Machine\\SOFTWARE\\GPUWIN\\Programs"
#endif

#define NSTUB 64

typedef struct { USHORT len, max; WCHAR *buf; } USTR;
typedef struct { ULONG len; HANDLE root; USTR *name; ULONG attr; void *sd, *qos; } OATTR;
typedef struct { ULONG index, type, size; UCHAR data[4]; ULONG room[4]; } PARTIAL;
typedef struct _ENT { LIST_ENTRY load, mem, init; void *base, *entry; ULONG size; USTR full, name; } ENT;
typedef struct { ULONG size; UCHAR up; void *ss; LIST_ENTRY load; } LDR;

__declspec(dllimport) LONG NTAPI NtOpenKey(HANDLE *k, ULONG access, OATTR *a);
__declspec(dllimport) LONG NTAPI NtQueryValueKey(HANDLE k, USTR *name, int what, void *buf, ULONG n, ULONG *got);
__declspec(dllimport) LONG NTAPI NtClose(HANDLE h);

static const char *const dlls[3] = { "DDRAW", "D3D8", "D3D9" };

/* a function of Microsoft's that a program imports by name */
static struct { int dll; char name[36]; void *old, *now; } stub[NSTUB];
static int nstub;
extern char gw_stubs[];                 /* NSTUB pieces of code, STUBSIZE bytes each */

static HMODULE own[3], kernel;
static char windir[MAX_PATH];
static int diag;                        /* DXDIAG.EXE: its own DLL in the system folder asks, too */

typedef HMODULE (WINAPI *LLA)(LPCSTR);
typedef HMODULE (WINAPI *LLW)(LPCWSTR);
typedef HMODULE (WINAPI *LLXA)(LPCSTR, HANDLE, DWORD);
typedef HMODULE (WINAPI *LLXW)(LPCWSTR, HANDLE, DWORD);

void *memset(void *d, int c, size_t n)
{
	volatile char *p = d;

	while (n--)
		*p++ = (char)c;
	return d;
}

static int up(int c)
{
	return c >= 'a' && c <= 'z' ? c - 32 : c;
}

static int same(const char *a, const char *b)
{
	while (*a && up(*a) == up(*b))
		a++, b++;
	return up(*a) == up(*b);
}

static int starts(const char *s, const char *with)
{
	while (*with && up(*s) == up(*with))
		s++, with++;
	return !*with;
}

/* the part of a path behind the Windows folder, NULL: elsewhere */
static const char *under(const char *s)
{
	int i;

	for (i = 0; windir[i] && up(s[i]) == up(windir[i]); i++)
		;
	return !windir[i] && s[i] == '\\' ? s + i : NULL;
}

/* 0 to 2: the name is one of the three DLLs; a path counts only when it is the
 * system folder's (a DLL that a game brings along is the game's choice) */
static int which(const char *s)
{
	char b[16];
	const char *p, *n = s;
	int i;

	for (p = s; *p; p++)
		if (*p == '\\' || *p == '/' || *p == ':')
			n = p + 1;
	if (n > s) {
		p = under(s);
		if (!p || (!starts(p, "\\SYSTEM32\\") && !starts(p, "\\SYSWOW64\\")) || p + 10 != n)
			return -1;
	}
	for (i = 0; n[i] && n[i] != '.' && i < 15; i++)
		b[i] = n[i];
	b[i] = 0;
	if (n[i] && !same(n + i, ".DLL") && !same(n + i, "."))
		return -1;
	for (i = 0; i < 3; i++)
		if (same(b, dlls[i]))
			return i;
	return -1;
}

static HMODULE load_own(int i)
{
	char p[MAX_PATH + 16];

	if (!own[i]) {
		GetSystemDirectoryA(p, MAX_PATH);
		lstrcatA(p, "\\" GW_PREFIX);
		lstrcatA(p, dlls[i]);
		lstrcatA(p, ".DLL");
		own[i] = LoadLibraryA(p);
	}
	return own[i];
}

/* a stub's first call: the function's place in GPUWIN's DLL, else Microsoft's */
void *gw_resolve(int i)
{
	HMODULE m;
	void *f = stub[i].now;

	if (!f) {
		m = load_own(stub[i].dll);
		f = m ? (void *)GetProcAddress(m, stub[i].name) : NULL;
		stub[i].now = f = f ? f : stub[i].old;
	}
	return f;
}

#ifdef _WIN64
#define STUBSIZE 16
__asm__(".text\n.p2align 4\n.globl gw_stubs\ngw_stubs:\n"
	".set n, 0\n.rept 64\n.p2align 4\n mov $n, %eax\n jmp gw_common\n.set n, n+1\n.endr\n"
	"gw_common:\n push %rcx\n push %rdx\n push %r8\n push %r9\n sub $0x68, %rsp\n"
	" movups %xmm0, 0x20(%rsp)\n movups %xmm1, 0x30(%rsp)\n movups %xmm2, 0x40(%rsp)\n movups %xmm3, 0x50(%rsp)\n"
	" mov %eax, %ecx\n call gw_resolve\n"
	" movups 0x20(%rsp), %xmm0\n movups 0x30(%rsp), %xmm1\n movups 0x40(%rsp), %xmm2\n movups 0x50(%rsp), %xmm3\n"
	" add $0x68, %rsp\n pop %r9\n pop %r8\n pop %rdx\n pop %rcx\n jmp *%rax\n");
#else
#define STUBSIZE 16
__asm__(".text\n.p2align 4\n.globl _gw_stubs\n_gw_stubs:\n"
	".set n, 0\n.rept 64\n.p2align 4\n mov $n, %eax\n jmp gw_common\n.set n, n+1\n.endr\n"
	"gw_common:\n push %ecx\n push %edx\n push %eax\n call _gw_resolve\n add $4, %esp\n pop %edx\n pop %ecx\n jmp *%eax\n");
#endif

static void put(void **at, void *v)
{
	DWORD old;

	if (*at == v || !VirtualProtect(at, sizeof(void *), PAGE_READWRITE, &old))
		return;
	*at = v;
	VirtualProtect(at, sizeof(void *), old, &old);
}

static void look(void);

static HMODULE WINAPI my_lla(LPCSTR n)
{
	int i = n ? which(n) : -1;
	HMODULE m = i >= 0 ? load_own(i) : NULL;

	if (!m)
		m = LoadLibraryA(n);
	look();
	return m;
}

static int narrow(LPCWSTR n, char *b)
{
	int i;

	for (i = 0; n && n[i] && i < MAX_PATH - 1; i++)
		b[i] = n[i] < 128 ? (char)n[i] : '?';
	b[i] = 0;
	return which(b);
}

static HMODULE WINAPI my_llw(LPCWSTR n)
{
	char b[MAX_PATH];
	int i = narrow(n, b);
	HMODULE m = i >= 0 ? load_own(i) : NULL;

	if (!m)
		m = LoadLibraryW(n);
	look();
	return m;
}

#define AS_DATA 0x62                    /* LOAD_LIBRARY_AS_DATAFILE, _EXCLUSIVE, AS_IMAGE_RESOURCE */

static HMODULE WINAPI my_llxa(LPCSTR n, HANDLE f, DWORD how)
{
	int i = n && !(how & AS_DATA) ? which(n) : -1;
	HMODULE m = i >= 0 ? load_own(i) : NULL;

	if (!m)
		m = LoadLibraryExA(n, f, how);
	if (!(how & AS_DATA))
		look();
	return m;
}

static HMODULE WINAPI my_llxw(LPCWSTR n, HANDLE f, DWORD how)
{
	char b[MAX_PATH];
	int i = how & AS_DATA ? -1 : narrow(n, b);
	HMODULE m = i >= 0 ? load_own(i) : NULL;

	if (!m)
		m = LoadLibraryExW(n, f, how);
	if (!(how & AS_DATA))
		look();
	return m;
}

static FARPROC WINAPI my_gpa(HMODULE m, LPCSTR n);

static void *swap(const char *n)
{
	return same(n, "LoadLibraryA") ? (void *)my_lla : same(n, "LoadLibraryW") ? (void *)my_llw :
	       same(n, "LoadLibraryExA") ? (void *)my_llxa : same(n, "LoadLibraryExW") ? (void *)my_llxw :
	       same(n, "GetProcAddress") ? (void *)my_gpa : NULL;
}

static FARPROC WINAPI my_gpa(HMODULE m, LPCSTR n)
{
	void *f = m == kernel && (ULONG_PTR)n > 0xFFFF ? swap(n) : NULL;

	return f ? (FARPROC)f : GetProcAddress(m, n);
}

/* the DirectDraw objects that programs of DirectX 3 to 7 make through OLE */
typedef HRESULT (WINAPI *CCI)(const GUID *what, void *outer, DWORD where, const GUID *as, void **out);
static CCI old_cci;

static HRESULT WINAPI my_cci(const GUID *what, void *outer, DWORD where, const GUID *as, void **out)
{
	static const DWORD dd[3][2] = {         /* the first halves tell them apart */
		{ 0xD7B70EE0, 0x11CF4340 },             /* DirectDraw */
		{ 0x3C305196, 0x11D350DB },             /* DirectDraw 7 */
		{ 0x593817A0, 0x11CF7DB3 },             /* the clipper */
	};
	static const DWORD factory[4] = { 1, 0, 0xC0, 0x46000000 };
	const DWORD *w = (const DWORD *)what;
	HRESULT(WINAPI *get)(const GUID *, const GUID *, void **);
	struct FAC { struct { void *qi; ULONG(WINAPI *add)(void *); ULONG(WINAPI *rel)(void *);
			      HRESULT(WINAPI *make)(void *, void *, const GUID *, void **); } *v; } *f = NULL;
	HMODULE m;
	HRESULT hr;
	int i;

	for (i = 0; i < 3; i++)
		if (w && w[0] == dd[i][0] && w[1] == dd[i][1])
			break;
	if (i < 3 && (m = load_own(0)) != NULL) {
		get = (void *)GetProcAddress(m, "DllGetClassObject");
		if (get && get(what, (const GUID *)factory, (void **)&f) >= 0 && f) {
			hr = f->v->make(f, outer, as, out);
			f->v->rel(f);
			if (hr >= 0)
				return hr;
		}
	}
	return old_cci(what, outer, where, as, out);
}

/* the import table of a module of the program */
static void enter(char *base)
{
	IMAGE_NT_HEADERS *h = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
	IMAGE_DATA_DIRECTORY *d = &h->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + d->VirtualAddress);
	int dll, i, kern, ole;

	if (!d->VirtualAddress || !d->Size)
		return;
	for (; imp->Name && imp->FirstThunk; imp++) {
		IMAGE_THUNK_DATA *n, *a = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
		const char *from = base + imp->Name;

		dll = which(from);
		kern = same(from, "KERNEL32.DLL") || same(from, "KERNEL32");
		ole = same(from, "OLE32.DLL");
		if ((dll < 0 && !kern && !ole) || !imp->OriginalFirstThunk)
			continue;               /* without the names' list nobody can tell which is which */
		n = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
		for (; n->u1.AddressOfData && a->u1.Function; n++, a++) {
			const char *name;
			void *f;

			if (IMAGE_SNAP_BY_ORDINAL(n->u1.Ordinal))
				continue;
			name = (const char *)((IMAGE_IMPORT_BY_NAME *)(base + n->u1.AddressOfData))->Name;
			if (kern) {
				f = swap(name);
				if (f)
					put((void **)&a->u1.Function, f);
				continue;
			}
			f = (void *)(ULONG_PTR)a->u1.Function;
			if (ole) {
				if (same(name, "CoCreateInstance") && f != (void *)my_cci) {
					old_cci = (CCI)f;
					put((void **)&a->u1.Function, (void *)my_cci);
				}
				continue;
			}
			if ((char *)f >= gw_stubs && (char *)f < gw_stubs + NSTUB * STUBSIZE)
				continue;
			for (i = 0; i < nstub; i++)
				if (stub[i].dll == dll && same(stub[i].name, name))
					break;
			if (i == nstub) {
				if (nstub == NSTUB)
					continue;
				stub[i].dll = dll;
				lstrcpynA(stub[i].name, name, sizeof(stub[i].name));
				stub[i].old = f;
				nstub++;
			}
			put((void **)&a->u1.Function, gw_stubs + i * STUBSIZE);
		}
	}
}

static char *peb(void)
{
	char *p;

#ifdef _WIN64
	__asm__("mov %%gs:0x60, %0" : "=r"(p));
#else
	__asm__("mov %%fs:0x30, %0" : "=r"(p));
#endif
	return p;
}

#ifdef _WIN64
#define PEB_LDR  0x18
#define PEB_LOCK 0x110                  /* the loader's lock */
#else
#define PEB_LDR  0x0C
#define PEB_LOCK 0xA0
#endif

/* every module that is not one of Windows or of this package; done again when the
 * program loads another one (its engine or its renderer, often a DLL of its own) */
static void look(void)
{
	static struct { void *base; DWORD stamp; } seen[256];
	static int nseen;
	CRITICAL_SECTION *lock = *(CRITICAL_SECTION **)(peb() + PEB_LOCK);
	LIST_ENTRY *head = &(*(LDR **)(peb() + PEB_LDR))->load, *e;
	char b[MAX_PATH];
	const char *u;
	DWORD stamp;
	int i;

	EnterCriticalSection(lock);
	for (e = head->Flink; e != head; e = e->Flink) {
		ENT *m = (ENT *)e;

		if (!m->base || !m->full.buf)
			continue;
		stamp = ((IMAGE_NT_HEADERS *)((char *)m->base + ((IMAGE_DOS_HEADER *)m->base)->e_lfanew))->FileHeader.TimeDateStamp;
		for (i = 0; i < nseen; i++)
			if (seen[i].base == m->base)
				break;
		if (i < nseen && seen[i].stamp == stamp)
			continue;
		if (i == nseen && nseen < 256)
			nseen++;
		if (i < 256) {
			seen[i].base = m->base;
			seen[i].stamp = stamp;
		}
		for (i = 0; i < m->full.len / 2 && i < MAX_PATH - 1; i++)
			b[i] = m->full.buf[i] < 128 ? (char)m->full.buf[i] : '?';
		b[i] = 0;
		u = under(b);
		if (u && e != head->Flink && !(diag && starts(u, "\\SYSTEM32\\DXDIAG")))
			continue;               /* Windows' own (the first one is the program) */
		enter(m->base);
	}
	LeaveCriticalSection(lock);
}

static int value(HANDLE k, const char *name, int def)
{
	WCHAR w[80];
	USTR u;
	PARTIAL p;
	ULONG got;
	int i;

	for (i = 0; name[i] && i < 79; i++)
		w[i] = (UCHAR)name[i];
	u.buf = w;
	u.len = u.max = (USHORT)(i * 2);
	if (NtQueryValueKey(k, &u, 2, &p, sizeof(p), &got) < 0 || p.type != REG_DWORD || p.size != 4)
		return def;
	return *(int *)p.data != 0;
}

/* does this program get GPUWIN's? 0 for Windows' own, whatever the registry says,
 * but for the ones that show or test DirectX */
static int wanted(void)
{
	static const char *const ours[] = { "DXDIAG.EXE", "GW3D.EXE", "WVB3D.EXE" };
	static WCHAR key[] = GW_KEY;
	char p[MAX_PATH], *n = p, *q;
	USTR u;
	OATTR a;
	HANDLE k;
	int i, on;

	if (!GetModuleFileNameA(NULL, p, sizeof(p)))
		return 0;
	for (q = p; *q; q++)
		if (*q == '\\')
			n = q + 1;
	for (i = 0; i < 3 && !same(n, ours[i]); i++)
		;
	diag = !i;
	if (i == 3 && under(p))
		return 0;
	u.buf = key;
	u.len = sizeof(key) - 2;
	u.max = sizeof(key);
	a.len = sizeof(a);
	a.root = NULL;
	a.name = &u;
	a.attr = 0x40;                          /* OBJ_CASE_INSENSITIVE */
	a.sd = a.qos = NULL;
	if (NtOpenKey(&k, KEY_QUERY_VALUE, &a) < 0)
		return 0;
	on = value(k, n, value(k, "", 0));
	NtClose(k);
	return on;
}

BOOL WINAPI start(HINSTANCE h, DWORD why, LPVOID r)
{
	DWORD v = GetVersion();

	(void)r;
	if (why != DLL_PROCESS_ATTACH)
		return TRUE;
	GetWindowsDirectoryA(windir, sizeof(windir));
	if ((v & 0x80000000u) || LOBYTE(LOWORD(v)) != 5 || !wanted())
		return FALSE;                   /* not needed here: Windows unloads it */
	DisableThreadLibraryCalls(h);
	kernel = GetModuleHandleA("KERNEL32.DLL");
	look();
	return TRUE;
}
