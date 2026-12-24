/*
 * GPUWIN GWCOMPDX - what DXVK and vkd3d-proton call and older Windows
 * versions do not have, beside the functions of GWCOMPAT.C (included here):
 *
 *   Unicode functions   Windows 95 to ME only have stubs of them: the ANSI
 *                       ones with the strings converted
 *   monitors            one monitor, the desktop, before Windows 98 and 2000;
 *                       display modes of NT 3.1 from the screen
 *   D3DKMT*             the kernel side of Vista's driver model: "not
 *                       supported" elsewhere (sharing between processes)
 *   DisplayConfig,      Windows 7's description of the monitors, and the EDID
 *   SetupDi*            in the registry: nothing known
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "../USER/GWCOMPAT/GWCOMPAT.C"
#include <sys/stat.h>
#include <errno.h>
#include <stdio.h>
#include <io.h>

static int gwc_is9x(void)
{
	return (GetVersion() & 0x80000000) != 0;
}

static LPSTR gwc_a(LPCWSTR w, char *b, int n)
{
	if (!w)
		return NULL;
	if (!WideCharToMultiByte(CP_ACP, 0, w, -1, b, n, NULL, NULL))
		b[0] = 0;
	return b;
}

static DWORD gwc_w(const char *a, LPWSTR w, DWORD n)
{
	DWORD len = (DWORD)MultiByteToWideChar(CP_ACP, 0, a, -1, NULL, 0);

	if (len > n)
		return len;             /* with the end, as the functions tell */
	MultiByteToWideChar(CP_ACP, 0, a, -1, w, (int)n);
	return len - 1;
}

/* ---- kernel32, Unicode ---- */

GWC_FN(HMODULE, GetModuleHandleW, 4, (LPCWSTR n), (n))
{
	char b[MAX_PATH];

	if (gwc_is9x())
		return GetModuleHandleA(gwc_a(n, b, sizeof(b)));
	GWC_TRY(K32, GetModuleHandleW, (n));
	return NULL;
}

GWC_FN(HMODULE, LoadLibraryW, 4, (LPCWSTR n), (n))
{
	char b[MAX_PATH];

	if (gwc_is9x())
		return LoadLibraryA(gwc_a(n, b, sizeof(b)));
	GWC_TRY(K32, LoadLibraryW, (n));
	return NULL;
}

GWC_FN(DWORD, GetModuleFileNameW, 12, (HMODULE m, LPWSTR w, DWORD n), (m, w, n))
{
	char b[MAX_PATH];

	if (gwc_is9x()) {
		if (!GetModuleFileNameA(m, b, sizeof(b)))
			return 0;
		return gwc_w(b, w, n);
	}
	GWC_TRY(K32, GetModuleFileNameW, (m, w, n));
	return 0;
}

GWC_FN(DWORD, GetEnvironmentVariableW, 12, (LPCWSTR v, LPWSTR w, DWORD n), (v, w, n))
{
	char a[256], b[2048];
	DWORD r;

	if (gwc_is9x()) {
		b[0] = 0;
		r = GetEnvironmentVariableA(gwc_a(v, a, sizeof(a)), b, sizeof(b));
		if (!r || r >= sizeof(b))
			return 0;
		return gwc_w(b, w, n);
	}
	GWC_TRY(K32, GetEnvironmentVariableW, (v, w, n));
	return 0;
}

GWC_FN(DWORD, GetTempPathW, 8, (DWORD n, LPWSTR w), (n, w))
{
	char b[MAX_PATH];

	if (gwc_is9x()) {
		if (!GetTempPathA(sizeof(b), b))
			return 0;
		return gwc_w(b, w, n);
	}
	GWC_TRY(K32, GetTempPathW, (n, w));
	return 0;
}

GWC_FN(UINT, GetTempFileNameW, 16, (LPCWSTR p, LPCWSTR x, UINT u, LPWSTR w), (p, x, u, w))
{
	char a[MAX_PATH], c[32], b[MAX_PATH];
	UINT r;

	if (gwc_is9x()) {
		r = GetTempFileNameA(gwc_a(p, a, sizeof(a)), gwc_a(x, c, sizeof(c)), u, b);
		if (r)
			gwc_w(b, w, MAX_PATH);
		return r;
	}
	GWC_TRY(K32, GetTempFileNameW, (p, x, u, w));
	return 0;
}

GWC_FN(HANDLE, CreateFileW, 28,
       (LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t), (n, a, s, sa, c, f, t))
{
	char b[MAX_PATH];

	if (gwc_is9x())
		return CreateFileA(gwc_a(n, b, sizeof(b)), a, s & ~FILE_SHARE_DELETE, sa, c, f, NULL);
	GWC_TRY(K32, CreateFileW, (n, a, s, sa, c, f, t));
	return INVALID_HANDLE_VALUE;
}

GWC_FN(BOOL, CreateDirectoryW, 8, (LPCWSTR n, LPSECURITY_ATTRIBUTES sa), (n, sa))
{
	char b[MAX_PATH];

	if (gwc_is9x())
		return CreateDirectoryA(gwc_a(n, b, sizeof(b)), sa);
	GWC_TRY(K32, CreateDirectoryW, (n, sa));
	return FALSE;
}

GWC_FN(BOOL, DeleteFileW, 4, (LPCWSTR n), (n))
{
	char b[MAX_PATH];

	if (gwc_is9x())
		return DeleteFileA(gwc_a(n, b, sizeof(b)));
	GWC_TRY(K32, DeleteFileW, (n));
	return FALSE;
}

/* ---- kernel32, the rest ---- */

GWC_FN(BOOL, GetFileSizeEx, 8, (HANDLE h, PLARGE_INTEGER s), (h, s))
{
	DWORD hi = 0, lo;

	GWC_TRY(K32, GetFileSizeEx, (h, s));
	SetLastError(NO_ERROR);
	lo = GetFileSize(h, &hi);
	if (lo == 0xFFFFFFFF && GetLastError() != NO_ERROR)
		return FALSE;
	s->u.LowPart = lo;
	s->u.HighPart = (LONG)hi;
	return TRUE;
}

GWC_FN(BOOL, SetFilePointerEx, 20, (HANDLE h, LARGE_INTEGER d, PLARGE_INTEGER n, DWORD m), (h, d, n, m))
{
	LONG hi = d.u.HighPart;
	DWORD lo;

	GWC_TRY(K32, SetFilePointerEx, (h, d, n, m));
	SetLastError(NO_ERROR);
	lo = SetFilePointer(h, (LONG)d.u.LowPart, &hi, m);
	if (lo == 0xFFFFFFFF && GetLastError() != NO_ERROR)
		return FALSE;
	if (n) {
		n->u.LowPart = lo;
		n->u.HighPart = hi;
	}
	return TRUE;
}

GWC_FN(BOOL, ProcessIdToSessionId, 8, (DWORD p, DWORD *s), (p, s))
{
	GWC_TRY(K32, ProcessIdToSessionId, (p, s));
	*s = 0;
	return TRUE;
}

GWC_FN(BOOL, GetModuleHandleExA, 12, (DWORD f, LPCSTR n, HMODULE *o), (f, n, o))
{
	WCHAR w[MAX_PATH];

	if (f & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)
		return gw_GetModuleHandleExW(f, (LPCWSTR)n, o);
	MultiByteToWideChar(CP_ACP, 0, n, -1, w, MAX_PATH);
	return gw_GetModuleHandleExW(f, w, o);
}

GWC_FN(BOOL, QueryFullProcessImageNameW, 16, (HANDLE h, DWORD f, LPWSTR w, PDWORD n), (h, f, w, n))
{
	GWC_TRY(K32, QueryFullProcessImageNameW, (h, f, w, n));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, ReplaceFileA, 24, (LPCSTR to, LPCSTR from, LPCSTR bak, DWORD f, LPVOID a, LPVOID b), (to, from, bak, f, a, b))
{
	GWC_TRY(K32, ReplaceFileA, (to, from, bak, f, a, b));
	if (bak) {
		DeleteFileA(bak);
		MoveFileA(to, bak);
	} else
		DeleteFileA(to);
	return MoveFileA(from, to);
}

/* NT 3.1: the DLL stays */
typedef VOID(WINAPI *gwc_flet_fn)(HMODULE, DWORD);
static gwc_flet_fn gwc_flet;
static VOID WINAPI gw_FreeLibraryAndExitThread(HMODULE m, DWORD code)
{
	GWC_REAL(gwc_flet, K32, "FreeLibraryAndExitThread");
	if (GWC_HAVE(gwc_flet))
		gwc_flet(m, code);
	ExitThread(code);
}
GWC_IMP(FreeLibraryAndExitThread, 8)

/* ---- paths, Windows 8: vkd3d-proton looks for a game's engine with them ---- */

GWC_FN(HRESULT, PathCchRemoveFileSpec, 8, (PWSTR p, size_t n), (p, n))
{
	size_t i, cut = 0;

	for (i = 0; i < n && p[i]; i++)
		if (p[i] == '\\')
			cut = i;
	if (i == n)
		return E_INVALIDARG;
	p[cut] = 0;
	return cut ? S_OK : S_FALSE;
}

GWC_FN(HRESULT, PathCchCombineEx, 20, (PWSTR o, size_t n, PCWSTR a, PCWSTR b, ULONG f), (o, n, a, b, f))
{
	size_t i = 0;

	for (; a && *a && i + 1 < n; a++)
		o[i++] = *a;
	if (i && o[i - 1] == '\\')
		i--;
	/* ..\ : one folder up */
	while (b && b[0] == '.' && b[1] == '.' && b[2] == '\\') {
		while (i && o[i - 1] != '\\')
			i--;
		if (i)
			i--;
		b += 3;
	}
	if (i + 1 < n)
		o[i++] = '\\';
	for (; b && *b && i + 1 < n; b++)
		o[i++] = *b;
	o[i] = 0;
	return (b && *b) ? E_INVALIDARG : S_OK;
}

/* ---- user32: windows ---- */

GWC_FN(LRESULT, DefWindowProcW, 16, (HWND w, UINT m, WPARAM a, LPARAM b), (w, m, a, b))
{
	if (gwc_is9x())
		return DefWindowProcA(w, m, a, b);
	GWC_TRY("user32.dll", DefWindowProcW, (w, m, a, b));
	return 0;
}

GWC_FN(ATOM, RegisterClassExW, 4, (const WNDCLASSEXW *c), (c))
{
	WNDCLASSW n;

	if (gwc_is9x()) {
		WNDCLASSA a;
		char b[128], m[128];

		memcpy(&a, &c->style, sizeof(a));
		a.lpszMenuName = (ULONG_PTR)c->lpszMenuName >> 16 ? gwc_a(c->lpszMenuName, m, sizeof(m)) : (LPCSTR)c->lpszMenuName;
		a.lpszClassName = gwc_a(c->lpszClassName, b, sizeof(b));
		return RegisterClassA(&a);
	}
	GWC_TRY("user32.dll", RegisterClassExW, (c));
	memcpy(&n, &c->style, sizeof(n));               /* NT 3.1 */
	return RegisterClassW(&n);
}

GWC_FN(HWND, CreateWindowExW, 48,
       (DWORD x, LPCWSTR c, LPCWSTR t, DWORD s, int l, int o, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID d),
       (x, c, t, s, l, o, w, h, p, m, i, d))
{
	char a[128], b[256];

	if (gwc_is9x())
		return CreateWindowExA(x, (ULONG_PTR)c >> 16 ? gwc_a(c, a, sizeof(a)) : (LPCSTR)c, gwc_a(t, b, sizeof(b)), s, l, o,
				       w, h, p, m, i, d);
	GWC_TRY("user32.dll", CreateWindowExW, (x, c, t, s, l, o, w, h, p, m, i, d));
	return NULL;
}

#ifndef _WIN64
GWC_FN(LONG, GetWindowLongW, 8, (HWND w, int i), (w, i))
{
	if (gwc_is9x())
		return GetWindowLongA(w, i);
	GWC_TRY("user32.dll", GetWindowLongW, (w, i));
	return 0;
}

GWC_FN(LONG, SetWindowLongW, 12, (HWND w, int i, LONG v), (w, i, v))
{
	if (gwc_is9x())
		return SetWindowLongA(w, i, v);
	GWC_TRY("user32.dll", SetWindowLongW, (w, i, v));
	return 0;
}
#endif

/* ---- user32: monitors ----
 * before Windows 98 and 2000 there is one, the desktop. Its handle is this: */
#define GWC_MON ((HMONITOR)(ULONG_PTR)0x10001)
static const WCHAR gwc_monname[] = L"\\\\.\\DISPLAY1";

typedef BOOL(WINAPI *gwc_edm_fn)(HDC, LPCRECT, MONITORENUMPROC, LPARAM);
static gwc_edm_fn gwc_edm;

static int gwc_multimon(void)
{
	GWC_REAL(gwc_edm, "user32.dll", "EnumDisplayMonitors");
	return GWC_HAVE(gwc_edm);
}

GWC_FN(BOOL, EnumDisplayMonitors, 16, (HDC dc, LPCRECT c, MONITORENUMPROC f, LPARAM p), (dc, c, f, p))
{
	RECT r;

	GWC_TRY("user32.dll", EnumDisplayMonitors, (dc, c, f, p));
	SetRect(&r, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
	f(GWC_MON, dc, &r, p);
	return TRUE;
}

/* MonitorFromPoint takes the point by value: 8 bytes */
#ifdef _WIN64
GWC_FN(HMONITOR, MonitorFromPoint, 12, (POINT pt, DWORD f), (pt, f))
#else
GWC_FN(HMONITOR, MonitorFromPoint, 12, (POINT pt, DWORD f), (pt, f))
#endif
{
	GWC_TRY("user32.dll", MonitorFromPoint, (pt, f));
	if (!f && (pt.x < 0 || pt.y < 0 || pt.x >= GetSystemMetrics(SM_CXSCREEN) || pt.y >= GetSystemMetrics(SM_CYSCREEN)))
		return NULL;
	return GWC_MON;
}

GWC_FN(HMONITOR, MonitorFromWindow, 8, (HWND w, DWORD f), (w, f))
{
	GWC_TRY("user32.dll", MonitorFromWindow, (w, f));
	return GWC_MON;
}

typedef BOOL(WINAPI *gwc_gmia_fn)(HMONITOR, LPMONITORINFO);
static gwc_gmia_fn gwc_gmia;

GWC_FN(BOOL, GetMonitorInfoW, 8, (HMONITOR m, LPMONITORINFO i), (m, i))
{
	MONITORINFOEXW *x = (MONITORINFOEXW *)i;
	int k;

	if (gwc_is9x() && gwc_multimon()) {
		MONITORINFOEXA a;

		GWC_REAL(gwc_gmia, "user32.dll", "GetMonitorInfoA");
		a.cbSize = sizeof(a);
		if (!GWC_HAVE(gwc_gmia) || !gwc_gmia(m, (LPMONITORINFO)&a))
			return FALSE;
		i->rcMonitor = a.rcMonitor;
		i->rcWork = a.rcWork;
		i->dwFlags = a.dwFlags;
		if (i->cbSize >= sizeof(*x))
			gwc_w(a.szDevice, x->szDevice, CCHDEVICENAME);
		return TRUE;
	}
	if (gwc_multimon())
		GWC_TRY("user32.dll", GetMonitorInfoW, (m, i));
	SetRect(&i->rcMonitor, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
	i->rcWork = i->rcMonitor;
	i->dwFlags = MONITORINFOF_PRIMARY;
	if (i->cbSize >= sizeof(*x))
		for (k = 0; k < (int)(sizeof(gwc_monname) / sizeof(WCHAR)); k++)
			x->szDevice[k] = gwc_monname[k];
	return TRUE;
}

/* ---- user32: display modes ----
 * by name only where Windows knows several displays; rates of 0 and 1 mean
 * "the hardware's": 60 */
typedef BOOL(WINAPI *gwc_edsa_fn)(LPCSTR, DWORD, DEVMODEA *);
typedef LONG(WINAPI *gwc_cdsxa_fn)(LPCSTR, DEVMODEA *, HWND, DWORD, LPVOID);
typedef LONG(WINAPI *gwc_cdsa_fn)(DEVMODEA *, DWORD);
static gwc_edsa_fn gwc_edsa;
static gwc_cdsxa_fn gwc_cdsxa;
static gwc_cdsa_fn gwc_cdsa;

static void gwc_nomem(void *p, size_t n)
{
	char *c = p;

	while (n--)
		*c++ = 0;
}

static BOOL gwc_screen_mode(DWORD i, DEVMODEW *m)       /* what the screen shows now */
{
	HDC dc;

	if (i != ENUM_CURRENT_SETTINGS && i != ENUM_REGISTRY_SETTINGS && i != 0)
		return FALSE;
	dc = GetDC(NULL);
	m->dmPelsWidth = GetDeviceCaps(dc, HORZRES);
	m->dmPelsHeight = GetDeviceCaps(dc, VERTRES);
	m->dmBitsPerPel = GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES);
	m->dmDisplayFrequency = GetDeviceCaps(dc, VREFRESH);
	m->dmDisplayFlags = 0;
	m->dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
	ReleaseDC(NULL, dc);
	if (m->dmDisplayFrequency < 2)
		m->dmDisplayFrequency = 60;
	return TRUE;
}

GWC_FN(BOOL, EnumDisplaySettingsW, 12, (LPCWSTR d, DWORD i, DEVMODEW *m), (d, i, m))
{
	DEVMODEA a;
	char b[64];

	if (!gwc_is9x()) {
		GWC_REAL(gwc_p_EnumDisplaySettingsW, "user32.dll", "EnumDisplaySettingsW");
		if (GWC_HAVE(gwc_p_EnumDisplaySettingsW)) {
			if (!gwc_p_EnumDisplaySettingsW(gwc_multimon() ? d : NULL, i, m))
				return i == ENUM_CURRENT_SETTINGS && !gwc_multimon() && gwc_screen_mode(i, m);
			if (m->dmDisplayFrequency < 2)
				m->dmDisplayFrequency = 60;
			return TRUE;
		}
		return gwc_screen_mode(i, m);
	}
	if (i >= ENUM_REGISTRY_SETTINGS && !gwc_multimon())     /* 95 does not know these two */
		return gwc_screen_mode(i, m);
	GWC_REAL(gwc_edsa, "user32.dll", "EnumDisplaySettingsA");
	gwc_nomem(&a, sizeof(a));
	a.dmSize = sizeof(a);
	if (!GWC_HAVE(gwc_edsa) || !gwc_edsa(gwc_multimon() ? gwc_a(d, b, sizeof(b)) : NULL, i, &a))
		return i >= ENUM_REGISTRY_SETTINGS && gwc_screen_mode(i, m);
	m->dmPelsWidth = a.dmPelsWidth;
	m->dmPelsHeight = a.dmPelsHeight;
	m->dmBitsPerPel = a.dmBitsPerPel;
	m->dmDisplayFlags = a.dmDisplayFlags;
	m->dmDisplayFrequency = a.dmDisplayFrequency < 2 ? 60 : a.dmDisplayFrequency;
	m->dmPosition = a.dmPosition;
	m->dmFields = a.dmFields | DM_DISPLAYFREQUENCY;
	return TRUE;
}

GWC_FN(LONG, ChangeDisplaySettingsExW, 20, (LPCWSTR d, DEVMODEW *m, HWND w, DWORD f, LPVOID p), (d, m, w, f, p))
{
	DEVMODEA a;
	char b[64];
	LONG r;

	if (!gwc_is9x())
		GWC_TRY("user32.dll", ChangeDisplaySettingsExW, (d, m, w, f, p));
	if (m) {
		gwc_nomem(&a, sizeof(a));
		a.dmSize = sizeof(a);
		a.dmPelsWidth = m->dmPelsWidth;
		a.dmPelsHeight = m->dmPelsHeight;
		a.dmBitsPerPel = m->dmBitsPerPel;
		a.dmDisplayFrequency = m->dmDisplayFrequency;
		a.dmFields = m->dmFields & (DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY);
	}
	GWC_REAL(gwc_cdsxa, "user32.dll", "ChangeDisplaySettingsExA");
	GWC_REAL(gwc_cdsa, "user32.dll", "ChangeDisplaySettingsA");
	for (;;) {
		if (GWC_HAVE(gwc_cdsxa))
			r = gwc_cdsxa(gwc_multimon() ? gwc_a(d, b, sizeof(b)) : NULL, m ? &a : NULL, w, f, p);
		else if (GWC_HAVE(gwc_cdsa))
			r = gwc_cdsa(m ? &a : NULL, f);
		else
			return -1;              /* DISP_CHANGE_FAILED */
		if (r == 0 || !m || !(a.dmFields & DM_DISPLAYFREQUENCY))
			return r;
		a.dmFields &= ~DM_DISPLAYFREQUENCY;     /* the rate may not be known to it */
	}
}

GWC_FN(LONG, GetDisplayConfigBufferSizes, 12, (UINT32 f, UINT32 *p, UINT32 *m), (f, p, m))
{
	GWC_TRY("user32.dll", GetDisplayConfigBufferSizes, (f, p, m));
	return ERROR_NOT_SUPPORTED;
}

GWC_FN(LONG, QueryDisplayConfig, 24, (UINT32 f, UINT32 *np, PVOID p, UINT32 *nm, PVOID m, PVOID t), (f, np, p, nm, m, t))
{
	GWC_TRY("user32.dll", QueryDisplayConfig, (f, np, p, nm, m, t));
	return ERROR_NOT_SUPPORTED;
}

GWC_FN(LONG, DisplayConfigGetDeviceInfo, 4, (PVOID h), (h))
{
	GWC_TRY("user32.dll", DisplayConfigGetDeviceInfo, (h));
	return ERROR_NOT_SUPPORTED;
}

/* ---- setupapi: the monitors' EDID ---- */

GWC_FN(HANDLE, SetupDiGetClassDevsW, 16, (const GUID *g, LPCWSTR e, HWND w, DWORD f), (g, e, w, f))
{
	if (!gwc_is9x())
		GWC_TRY("setupapi.dll", SetupDiGetClassDevsW, (g, e, w, f));
	GWC_NONE(INVALID_HANDLE_VALUE);
}

GWC_FN(BOOL, SetupDiEnumDeviceInterfaces, 20, (HANDLE s, PVOID d, const GUID *g, DWORD i, PVOID o), (s, d, g, i, o))
{
	if (!gwc_is9x())
		GWC_TRY("setupapi.dll", SetupDiEnumDeviceInterfaces, (s, d, g, i, o));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, SetupDiGetDeviceInterfaceDetailW, 24, (HANDLE s, PVOID i, PVOID d, DWORD n, PDWORD r, PVOID o), (s, i, d, n, r, o))
{
	if (!gwc_is9x())
		GWC_TRY("setupapi.dll", SetupDiGetDeviceInterfaceDetailW, (s, i, d, n, r, o));
	GWC_NONE(FALSE);
}

GWC_FN(HKEY, SetupDiOpenDevRegKey, 24, (HANDLE s, PVOID d, DWORD c, DWORD p, DWORD t, REGSAM m), (s, d, c, p, t, m))
{
	if (!gwc_is9x())
		GWC_TRY("setupapi.dll", SetupDiOpenDevRegKey, (s, d, c, p, t, m));
	GWC_NONE((HKEY)INVALID_HANDLE_VALUE);
}

GWC_FN(BOOL, SetupDiDestroyDeviceInfoList, 4, (HANDLE s), (s))
{
	if (!gwc_is9x())
		GWC_TRY("setupapi.dll", SetupDiDestroyDeviceInfoList, (s));
	GWC_NONE(FALSE);
}

/* ---- gdi32: D3DKMT, Vista and later ---- */

#define GWC_KMT(name)                                                           \
	GWC_FN(LONG, name, 4, (void *p), (p))                                   \
	{                                                                       \
		GWC_TRY("gdi32.dll", name, (p));                                \
		return (LONG)0xC00000BB;        /* STATUS_NOT_SUPPORTED */      \
	}
#ifndef GWC_OWN_KMT                     /* wined3d wants more of these: GWCOMPDD.C */
GWC_KMT(D3DKMTCloseAdapter)
GWC_KMT(D3DKMTCreateDCFromMemory)
GWC_KMT(D3DKMTCreateDevice)
GWC_KMT(D3DKMTDestroyDCFromMemory)
GWC_KMT(D3DKMTDestroyDevice)
GWC_KMT(D3DKMTOpenAdapterFromLuid)
#endif
GWC_KMT(D3DKMTAcquireKeyedMutex)
GWC_KMT(D3DKMTCreateKeyedMutex2)
GWC_KMT(D3DKMTCreateSynchronizationObject2)
GWC_KMT(D3DKMTDestroyAllocation)
GWC_KMT(D3DKMTDestroyKeyedMutex)
GWC_KMT(D3DKMTDestroySynchronizationObject)
GWC_KMT(D3DKMTEscape)
GWC_KMT(D3DKMTOpenKeyedMutex)
GWC_KMT(D3DKMTOpenResource2)
GWC_KMT(D3DKMTOpenResourceFromNtHandle)
GWC_KMT(D3DKMTOpenSyncObjectFromNtHandle)
GWC_KMT(D3DKMTOpenSynchronizationObject)
GWC_KMT(D3DKMTQueryResourceInfo)
GWC_KMT(D3DKMTQueryResourceInfoFromNtHandle)
GWC_KMT(D3DKMTReleaseKeyedMutex)
GWC_FN(LONG, D3DKMTShareObjects, 20, (UINT n, const UINT *h, PVOID a, DWORD m, HANDLE *o), (n, h, a, m, o))
{
	GWC_TRY("gdi32.dll", D3DKMTShareObjects, (n, h, a, m, o));
	return (LONG)0xC00000BB;
}

/* ---- the C runtime ---- */

static FILE *__cdecl gwc_wfopen(const wchar_t *n, const wchar_t *m)
{
	char a[MAX_PATH], b[16];

	return fopen(gwc_a(n, a, sizeof(a)), gwc_a(m, b, sizeof(b)));
}

static int __cdecl gwc_wfopen_s(FILE **f, const wchar_t *n, const wchar_t *m)
{
	*f = gwc_wfopen(n, m);
	return *f ? 0 : ENOENT;
}

static int __cdecl gwc_fstat64(int fd, struct _stat64 *st)
{
	BY_HANDLE_FILE_INFORMATION i;
	HANDLE h = (HANDLE)_get_osfhandle(fd);
	long long t;

	if (h == INVALID_HANDLE_VALUE)
		return -1;
	gwc_nomem(st, sizeof(*st));
	st->st_nlink = 1;
	if ((GetFileType(h) & ~FILE_TYPE_REMOTE) != FILE_TYPE_DISK) {
		st->st_mode = _S_IFCHR;
		return 0;
	}
	if (!GetFileInformationByHandle(h, &i))
		return -1;
	st->st_mode = _S_IFREG | _S_IREAD | _S_IWRITE;
	st->st_size = ((long long)i.nFileSizeHigh << 32) | i.nFileSizeLow;
	t = ((long long)i.ftLastWriteTime.dwHighDateTime << 32) | i.ftLastWriteTime.dwLowDateTime;
	st->st_mtime = st->st_atime = st->st_ctime = t ? (t - 116444736000000000LL) / 10000000 : 0;
	return 0;
}

static long long __cdecl gwc_filelengthi64(int fd)
{
	LARGE_INTEGER n;

	return gw_GetFileSizeEx((HANDLE)_get_osfhandle(fd), &n) ? n.QuadPart : -1;
}

/* wide characters of streams: only libstdc++'s unused wcin and wcout */
static wint_t __cdecl gwc_getwc(FILE *f)
{
	int c = fgetc(f);

	return c == EOF ? WEOF : (wint_t)c;
}

static wint_t __cdecl gwc_putwc(wchar_t c, FILE *f)
{
	return fputc(c < 256 ? c : '?', f) == EOF ? WEOF : c;
}

GWC_CRT(long long, _filelengthi64, gwc_filelengthi64, (int fd), (fd))
GWC_CRT(wint_t, getwc, gwc_getwc, (FILE *f), (f))
GWC_CRT(wint_t, putwc, gwc_putwc, (wchar_t c, FILE *f), (c, f))
GWC_CRT(FILE *, _wfopen, gwc_wfopen, (const wchar_t *n, const wchar_t *m), (n, m))
GWC_CRT(int, _wfopen_s, gwc_wfopen_s, (FILE **f, const wchar_t *n, const wchar_t *m), (f, n, m))
GWC_CRT(int, _fstat64, gwc_fstat64, (int fd, struct _stat64 *st), (fd, st))
