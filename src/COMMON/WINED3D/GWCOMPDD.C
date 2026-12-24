/*
 * GWCOMPDD.C - what Wine's ddraw and wined3d call and older Windows versions
 * do not have, beside the functions of GWCOMPDX.C and GWCOMPAT.C (included
 * here): Unicode functions of Windows 95 to ME, colour and pixel format
 * functions of NT 3.1, the display's adapter of Vista's driver model, and
 * device contexts on memory (Vista): DIB sections.
 *
 * By ages2001, part of GPUWIN.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define GWC_OWN_KMT
#include "../DXVK/GWCOMPDX.C"

/* ---- advapi32, Unicode ---- */

GWC_FN(LONG, RegOpenKeyExW, 20, (HKEY k, LPCWSTR n, DWORD o, REGSAM s, PHKEY r), (k, n, o, s, r))
{
	char b[512];

	if (gwc_is9x())
		return RegOpenKeyExA(k, gwc_a(n, b, sizeof(b)), o, s, r);
	GWC_TRY("advapi32.dll", RegOpenKeyExW, (k, n, o, s, r));
	return ERROR_CALL_NOT_IMPLEMENTED;
}

GWC_FN(LONG, RegQueryValueExW, 24, (HKEY k, LPCWSTR n, LPDWORD z, LPDWORD t, LPBYTE d, LPDWORD c), (k, n, z, t, d, c))
{
	char b[256], v[1024];
	DWORD type, len = sizeof(v), w;
	LONG r;

	if (gwc_is9x()) {
		r = RegQueryValueExA(k, gwc_a(n, b, sizeof(b)), NULL, &type, (LPBYTE)v, &len);
		if (r)
			return r;
		if (t)
			*t = type;
		if (type == REG_SZ || type == REG_EXPAND_SZ) {
			v[len < sizeof(v) ? len : sizeof(v) - 1] = 0;
			w = (DWORD)MultiByteToWideChar(CP_ACP, 0, v, -1, NULL, 0) * 2;
			if (d && c && *c >= w)
				MultiByteToWideChar(CP_ACP, 0, v, -1, (LPWSTR)d, (int)w / 2);
		} else {
			w = len;
			if (d && c && *c >= w)
				memcpy(d, v, w);
		}
		if (!c)
			return d ? ERROR_INVALID_PARAMETER : 0;
		r = d && *c < w ? ERROR_MORE_DATA : 0;
		*c = w;
		return r;
	}
	GWC_TRY("advapi32.dll", RegQueryValueExW, (k, n, z, t, d, c));
	return ERROR_CALL_NOT_IMPLEMENTED;
}

GWC_FN(BOOL, AllocateLocallyUniqueId, 4, (PLUID l), (l))
{
	static LONG next = 0x1000;

	if (!gwc_is9x())
		GWC_TRY("advapi32.dll", AllocateLocallyUniqueId, (l));
	l->LowPart = (DWORD)InterlockedIncrement(&next);
	l->HighPart = 0;
	return TRUE;
}

/* ---- kernel32 ---- */

GWC_FN(HANDLE, CreateEventW, 16, (LPSECURITY_ATTRIBUTES s, BOOL m, BOOL i, LPCWSTR n), (s, m, i, n))
{
	char b[MAX_PATH];

	if (gwc_is9x())
		return CreateEventA(s, m, i, gwc_a(n, b, sizeof(b)));
	GWC_TRY(K32, CreateEventW, (s, m, i, n));
	return NULL;
}

GWC_FN(BOOL, DisableThreadLibraryCalls, 4, (HMODULE m), (m))
{
	GWC_TRY(K32, DisableThreadLibraryCalls, (m));
	return TRUE;
}

GWC_FN(BOOL, GetVersionExW, 4, (LPOSVERSIONINFOW v), (v))
{
	DWORD n = GetVersion();

	if (!gwc_is9x())
		GWC_TRY(K32, GetVersionExW, (v));
	v->dwMajorVersion = LOBYTE(LOWORD(n));
	v->dwMinorVersion = HIBYTE(LOWORD(n));
	v->dwBuildNumber = n & 0x80000000 ? 0 : HIWORD(n);
	v->dwPlatformId = n & 0x80000000 ? VER_PLATFORM_WIN32_WINDOWS : VER_PLATFORM_WIN32_NT;
	v->szCSDVersion[0] = 0;
	return TRUE;
}

GWC_FN(LPSTR, lstrcpynA, 12, (LPSTR d, LPCSTR s, int n), (d, s, n))
{
	char *p = d;

	if (n <= 0)
		return d;
	while (--n && *s)
		*p++ = *s++;
	*p = 0;
	return d;
}

GWC_FN(LPWSTR, lstrcpyW, 8, (LPWSTR d, LPCWSTR s), (d, s))
{
	LPWSTR p = d;

	while ((*p++ = *s++))
		;
	return d;
}

GWC_FN(int, lstrcmpiW, 8, (LPCWSTR a, LPCWSTR b), (a, b))
{
	WCHAR x, y;

	for (;; a++, b++) {
		x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a;
		y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
		if (x != y)
			return x < y ? -1 : 1;
		if (!x)
			return 0;
	}
}

/* ---- user32 ---- */

GWC_FN(ATOM, RegisterClassW, 4, (const WNDCLASSW *c), (c))
{
	WNDCLASSA a;
	char b[128], m[128];

	if (gwc_is9x()) {
		memcpy(&a, c, sizeof(a));
		a.lpszMenuName = (ULONG_PTR)c->lpszMenuName >> 16 ? gwc_a(c->lpszMenuName, m, sizeof(m)) : (LPCSTR)c->lpszMenuName;
		a.lpszClassName = gwc_a(c->lpszClassName, b, sizeof(b));
		return RegisterClassA(&a);
	}
	GWC_TRY("user32.dll", RegisterClassW, (c));
	return 0;
}

GWC_FN(LRESULT, CallWindowProcW, 20, (WNDPROC f, HWND w, UINT m, WPARAM a, LPARAM b), (f, w, m, a, b))
{
	if (gwc_is9x())
		return CallWindowProcA(f, w, m, a, b);
	GWC_TRY("user32.dll", CallWindowProcW, (f, w, m, a, b));
	return 0;
}

GWC_FN(BOOL, IsWindowUnicode, 4, (HWND w), (w))
{
	if (gwc_is9x())
		return FALSE;
	GWC_TRY("user32.dll", IsWindowUnicode, (w));
	return FALSE;
}

GWC_FN(HHOOK, SetWindowsHookExW, 16, (int id, HOOKPROC f, HINSTANCE i, DWORD t), (id, f, i, t))
{
	if (gwc_is9x())
		return SetWindowsHookExA(id, f, i, t);
	GWC_TRY("user32.dll", SetWindowsHookExW, (id, f, i, t));
	return NULL;
}

GWC_FN(BOOL, SystemParametersInfoW, 16, (UINT a, UINT p, PVOID v, UINT w), (a, p, v, w))
{
	if (gwc_is9x())
		return SystemParametersInfoA(a, p, v, w);
	GWC_TRY("user32.dll", SystemParametersInfoW, (a, p, v, w));
	return FALSE;
}

GWC_FN(HANDLE, LoadImageA, 24, (HINSTANCE i, LPCSTR n, UINT t, int w, int h, UINT f), (i, n, t, w, h, f))
{
	GWC_TRY("user32.dll", LoadImageA, (i, n, t, w, h, f));
	return t == IMAGE_BITMAP ? (HANDLE)LoadBitmapA(i, n) : t == IMAGE_ICON ? (HANDLE)LoadIconA(i, n) : (HANDLE)LoadCursorA(i, n);
}

/* one display by its name where Windows does not number them */
GWC_FN(BOOL, EnumDisplayDevicesW, 16, (LPCWSTR n, DWORD i, PDISPLAY_DEVICEW d, DWORD f), (n, i, d, f))
{
	typedef BOOL(WINAPI *eda_fn)(LPCSTR, DWORD, PDISPLAY_DEVICEA, DWORD);
	static eda_fn eda;
	DISPLAY_DEVICEA a;
	char b[64];
	int k;

	/* NT 3.51's takes three parameters, and NT 4.0 has nothing to tell */
	if (!gwc_is9x() && gwc_multimon())
		GWC_TRY("user32.dll", EnumDisplayDevicesW, (n, i, d, f));
	if (gwc_is9x()) {
		GWC_REAL(eda, "user32.dll", "EnumDisplayDevicesA");
		if (GWC_HAVE(eda)) {
			gwc_nomem(&a, sizeof(a));
			a.cb = sizeof(a);
			if (!eda(gwc_a(n, b, sizeof(b)), i, &a, f))
				return FALSE;
			gwc_w(a.DeviceName, d->DeviceName, 32);
			gwc_w(a.DeviceString, d->DeviceString, 128);
			d->StateFlags = a.StateFlags;
			if (d->cb >= sizeof(*d)) {
				gwc_w(a.DeviceID, d->DeviceID, 128);
				gwc_w(a.DeviceKey, d->DeviceKey, 128);
			}
			return TRUE;
		}
	}
	if (i)
		return FALSE;
	for (k = 0; k < (int)(sizeof(gwc_monname) / sizeof(WCHAR)); k++)
		d->DeviceName[k] = gwc_monname[k];
	gwc_w(n ? "Monitor" : "Display", d->DeviceString, 128);
	d->StateFlags = DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE;
	if (d->cb >= sizeof(*d))
		d->DeviceID[0] = d->DeviceKey[0] = 0;
	return TRUE;
}

GWC_FN(BOOL, EnumDisplaySettingsExW, 16, (LPCWSTR d, DWORD i, DEVMODEW *m, DWORD f), (d, i, m, f))
{
	if (!gwc_is9x() && gwc_multimon())
		GWC_TRY("user32.dll", EnumDisplaySettingsExW, (d, i, m, f));
	return gw_EnumDisplaySettingsW(d, i, m);
}

/* ---- gdi32 ---- */

GWC_FN(HDC, CreateDCW, 16, (LPCWSTR d, LPCWSTR n, LPCWSTR o, const DEVMODEW *m), (d, n, o, m))
{
	char a[64], b[64];
	HDC dc;

	if (!gwc_is9x() && gwc_multimon())
		GWC_TRY("gdi32.dll", CreateDCW, (d, n, o, m));
	dc = d && gwc_multimon() ? CreateDCA(gwc_a(d, a, sizeof(a)), gwc_a(n, b, sizeof(b)), NULL, NULL) : NULL;
	return dc ? dc : CreateDCA("DISPLAY", NULL, NULL, NULL);
}

GWC_FN(int, ChoosePixelFormat, 8, (HDC dc, const PIXELFORMATDESCRIPTOR *p), (dc, p))
{
	typedef int(WINAPI *wcpf_fn)(HDC, const PIXELFORMATDESCRIPTOR *);
	static wcpf_fn wcpf;

	GWC_TRY("gdi32.dll", ChoosePixelFormat, (dc, p));
	GWC_REAL(wcpf, "opengl32.dll", "wglChoosePixelFormat");
	return GWC_HAVE(wcpf) ? wcpf(dc, p) : 0;
}

GWC_FN(BOOL, GetDeviceGammaRamp, 8, (HDC dc, LPVOID r), (dc, r))
{
	GWC_TRY("gdi32.dll", GetDeviceGammaRamp, (dc, r));
	return FALSE;
}

GWC_FN(BOOL, SetDeviceGammaRamp, 8, (HDC dc, LPVOID r), (dc, r))
{
	GWC_TRY("gdi32.dll", SetDeviceGammaRamp, (dc, r));
	return FALSE;
}

GWC_FN(UINT, SetDIBColorTable, 16, (HDC dc, UINT s, UINT n, const RGBQUAD *q), (dc, s, n, q))
{
	GWC_TRY("gdi32.dll", SetDIBColorTable, (dc, s, n, q));
	return 0;
}

/* where the window's pixels are on the screen: all of it inside its rectangle */
GWC_FN(int, GetRandomRgn, 12, (HDC dc, HRGN r, INT c), (dc, r, c))
{
	GWC_TRY("gdi32.dll", GetRandomRgn, (dc, r, c));
	return 0;
}

/* the display's adapter: before Vista there is one, and nobody owns it */
GWC_FN(LONG, D3DKMTOpenAdapterFromGdiDisplayName, 4, (void *p), (p))
{
	struct { WCHAR name[32]; UINT adapter; LUID luid; UINT source; } *o = p;

	GWC_TRY("gdi32.dll", D3DKMTOpenAdapterFromGdiDisplayName, (p));
	o->adapter = 1;
	o->luid.LowPart = 0x1000;
	o->luid.HighPart = 0;
	o->source = 0;
	return 0;
}

GWC_FN(LONG, D3DKMTOpenAdapterFromLuid, 4, (void *p), (p))
{
	struct { LUID luid; UINT adapter; } *o = p;

	GWC_TRY("gdi32.dll", D3DKMTOpenAdapterFromLuid, (p));
	o->adapter = 1;
	return 0;
}

GWC_FN(LONG, D3DKMTCreateDevice, 4, (void *p), (p))
{
	struct { PVOID adapter; UINT flags, device; } *o = p;

	GWC_TRY("gdi32.dll", D3DKMTCreateDevice, (p));
	o->device = 1;
	return 0;
}

#define GWC_KMT0(name)                                                          \
	GWC_FN(LONG, name, 4, (void *p), (p))                                   \
	{                                                                       \
		GWC_TRY("gdi32.dll", name, (p));                                \
		return 0;                                                       \
	}
GWC_KMT0(D3DKMTCloseAdapter)
GWC_KMT0(D3DKMTDestroyDevice)
GWC_KMT0(D3DKMTSetVidPnSourceOwner)
GWC_KMT(D3DKMTQueryVideoMemoryInfo)

/* ---- device contexts on a surface's memory ----
 * Vista's GDI makes them; before it, the surface's memory becomes that of a
 * DIB section when it is asked for a device context the first time
 * (gw_dib_adopt; the surface keeps it), or, where that cannot be (NT 3.1, too
 * many of them, memory of OpenGL), a bitmap with a copy that goes back when
 * the device context ends. */

struct gwc_dcmem {              /* D3DKMT_CREATEDCFROMMEMORY */
	BYTE *mem;
	UINT format, width, height, pitch;
	HDC device;
	PALETTEENTRY *colors;
	HDC dc;
	HBITMAP bitmap;
};

struct gwc_bmi {
	BITMAPINFOHEADER h;
	union { RGBQUAD q[256]; DWORD m[3]; } c;
};

#define GWC_NDIB 256            /* adopted surfaces: every one costs GDI handles */
static struct { void *bits; HBITMAP bitmap; } gwc_dibs[GWC_NDIB];
#define GWC_NCOPY 64
static struct { HDC dc; struct gwc_dcmem d; } gwc_copies[GWC_NCOPY];
static CRITICAL_SECTION gwc_dcs;
static LONG gwc_dcs_ready;

static void gwc_dclock(void)
{
	if (gwc_dcs_ready != 2) {
		if (!InterlockedExchange(&gwc_dcs_ready, 1)) {
			InitializeCriticalSection(&gwc_dcs);
			gwc_dcs_ready = 2;
		} else
			while (gwc_dcs_ready != 2)
				Sleep(1);
	}
	EnterCriticalSection(&gwc_dcs);
}

/* D3DDDIFORMAT as GDI knows it; 0: it does not */
int gw_dib_format(void *info, UINT format, UINT width, UINT height, UINT pitch)
{
	static const struct { BYTE format, bits; DWORD r, g, b; } f[] = {
		{ 20, 24, 0, 0, 0 }, { 21, 32, 0, 0, 0 }, { 22, 32, 0, 0, 0 },          /* R8G8B8, A8R8G8B8, X8R8G8B8 */
		{ 23, 16, 0xF800, 0x7E0, 0x1F }, { 24, 16, 0x7C00, 0x3E0, 0x1F },       /* R5G6B5, X1R5G5B5 */
		{ 25, 16, 0x7C00, 0x3E0, 0x1F }, { 26, 16, 0xF00, 0xF0, 0xF },          /* A1R5G5B5, A4R4G4B4 */
		{ 30, 16, 0xF00, 0xF0, 0xF }, { 41, 8, 0, 0, 0 },                       /* X4R4G4B4, P8 */
		{ 32, 32, 0xFF, 0xFF00, 0xFF0000 }, { 33, 32, 0xFF, 0xFF00, 0xFF0000 }, /* A8B8G8R8, X8B8G8R8 */
	};
	struct gwc_bmi *b = info;
	UINT i, bits, w;

	for (i = 0; i < sizeof(f) / sizeof(f[0]) && f[i].format != format; i++)
		;
	if (i == sizeof(f) / sizeof(f[0]))
		return 0;
	bits = f[i].bits;
	gwc_nomem(&b->h, sizeof(b->h));
	b->h.biSize = sizeof(b->h);
	/* the rows as long as the surface's */
	w = pitch * 8 / bits;
	if ((w * bits + 31) / 32 * 4 != pitch || w < width)
		w = width;
	if ((w * bits + 31) / 32 * 4 != pitch)
		return 0;
	b->h.biWidth = (LONG)w;
	b->h.biHeight = -(LONG)height;
	b->h.biPlanes = 1;
	b->h.biBitCount = (WORD)bits;
	b->h.biCompression = f[i].r ? BI_BITFIELDS : BI_RGB;
	if (f[i].r) {
		b->c.m[0] = f[i].r;
		b->c.m[1] = f[i].g;
		b->c.m[2] = f[i].b;
	} else if (bits == 8) {
		HDC dc = GetDC(NULL);
		PALETTEENTRY p[256];

		gwc_nomem(p, sizeof(p));
		if (GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES) == 8)
			GetSystemPaletteEntries(dc, 0, 256, p);
		ReleaseDC(NULL, dc);
		for (i = 0; i < 256; i++) {
			b->c.q[i].rgbRed = p[i].peRed;
			b->c.q[i].rgbGreen = p[i].peGreen;
			b->c.q[i].rgbBlue = p[i].peBlue;
			b->c.q[i].rgbReserved = 0;
		}
	}
	return (int)bits;
}

static int gwc_vista_dc(void)
{
	typedef LONG(WINAPI *fn_t)(void *);
	static fn_t fn;

	GWC_REAL(fn, "gdi32.dll", "D3DKMTCreateDCFromMemory");
	return GWC_HAVE(fn);
}

/* the surface's memory moves into a DIB section; its new address, or NULL */
void *gw_dib_adopt(void *mem, UINT format, UINT width, UINT height, UINT pitch)
{
	struct gwc_bmi b;
	void *bits = NULL;
	HBITMAP bitmap;
	int i;

	if (!gwc_is9x() && gwc_vista_dc())
		return NULL;
	gwc_dclock();
	for (i = 0; i < GWC_NDIB && gwc_dibs[i].bits != mem; i++)
		;
	if (i < GWC_NDIB) {
		LeaveCriticalSection(&gwc_dcs);
		return NULL;            /* it is one already */
	}
	for (i = 0; i < GWC_NDIB && gwc_dibs[i].bits; i++)
		;
	if (i < GWC_NDIB && gw_dib_format(&b, format, width, height, pitch) &&
	    (bitmap = CreateDIBSection(NULL, (BITMAPINFO *)&b, DIB_RGB_COLORS, &bits, NULL, 0)) != NULL) {
		if (bits) {
			memcpy(bits, mem, (size_t)pitch * height);
			gwc_dibs[i].bits = bits;
			gwc_dibs[i].bitmap = bitmap;
		} else
			DeleteObject(bitmap);
	}
	LeaveCriticalSection(&gwc_dcs);
	return bits;
}

/* a surface lets its memory go; 1: it was a DIB section's */
int gw_dib_free(void *mem)
{
	int i;

	if (!mem || !gwc_dcs_ready)
		return 0;
	gwc_dclock();
	for (i = 0; i < GWC_NDIB && gwc_dibs[i].bits != mem; i++)
		;
	if (i < GWC_NDIB) {
		DeleteObject(gwc_dibs[i].bitmap);
		gwc_dibs[i].bits = NULL;
	}
	LeaveCriticalSection(&gwc_dcs);
	return i < GWC_NDIB;
}

GWC_FN(LONG, D3DKMTCreateDCFromMemory, 4, (void *p), (p))
{
	struct gwc_dcmem *d = p;
	struct gwc_bmi b;
	HDC screen;
	int i, k, bits;

	if (!gwc_is9x())
		GWC_TRY("gdi32.dll", D3DKMTCreateDCFromMemory, (p));
	bits = gw_dib_format(&b, d->format, d->width, d->height, d->pitch);
	if (!bits || !d->mem)
		return (LONG)0xC000000D;        /* STATUS_INVALID_PARAMETER */
	gwc_dclock();
	d->dc = NULL;
	for (i = 0; i < GWC_NDIB && gwc_dibs[i].bits != d->mem; i++)
		;
	if (i < GWC_NDIB) {
		d->bitmap = gwc_dibs[i].bitmap;
		d->dc = CreateCompatibleDC(NULL);
		SelectObject(d->dc, d->bitmap);
	} else {
		for (k = 0; k < GWC_NCOPY && gwc_copies[k].dc; k++)
			;
		if (k < GWC_NCOPY) {
			screen = GetDC(NULL);
			d->dc = CreateCompatibleDC(screen);
			d->bitmap = CreateCompatibleBitmap(screen, (int)d->width, (int)d->height);
			if (d->dc && d->bitmap) {
				SetDIBits(screen, d->bitmap, 0, d->height, d->mem, (BITMAPINFO *)&b, DIB_RGB_COLORS);
				SelectObject(d->dc, d->bitmap);
				gwc_copies[k].dc = d->dc;
				gwc_copies[k].d = *d;
			} else {
				if (d->dc)
					DeleteDC(d->dc);
				d->dc = NULL;
			}
			ReleaseDC(NULL, screen);
		}
	}
	if (d->dc) {
		SetBkColor(d->dc, RGB(255, 255, 255));
		if (d->colors && i < GWC_NDIB) {
			for (k = 0; k < 256; k++) {
				b.c.q[k].rgbRed = d->colors[k].peRed;
				b.c.q[k].rgbGreen = d->colors[k].peGreen;
				b.c.q[k].rgbBlue = d->colors[k].peBlue;
				b.c.q[k].rgbReserved = 0;
			}
			SetDIBColorTable(d->dc, 0, 256, b.c.q);
		}
	}
	LeaveCriticalSection(&gwc_dcs);
	return d->dc ? 0 : (LONG)0xC0000017;    /* STATUS_NO_MEMORY */
}

GWC_FN(LONG, D3DKMTDestroyDCFromMemory, 4, (void *p), (p))
{
	struct { HDC dc; HBITMAP bitmap; } *o = p;
	struct gwc_dcmem *d;
	struct gwc_bmi b;
	int k;

	if (!gwc_is9x())
		GWC_TRY("gdi32.dll", D3DKMTDestroyDCFromMemory, (p));
	gwc_dclock();
	for (k = 0; k < GWC_NCOPY && gwc_copies[k].dc != o->dc; k++)
		;
	if (k < GWC_NCOPY) {
		d = &gwc_copies[k].d;
		SelectObject(o->dc, GetStockObject(BLACK_BRUSH));
		DeleteDC(o->dc);
		if (gw_dib_format(&b, d->format, d->width, d->height, d->pitch)) {
			HDC screen = GetDC(NULL);

			GetDIBits(screen, d->bitmap, 0, d->height, d->mem, (BITMAPINFO *)&b, DIB_RGB_COLORS);
			ReleaseDC(NULL, screen);
		}
		DeleteObject(d->bitmap);
		gwc_copies[k].dc = NULL;
	} else
		DeleteDC(o->dc);
	LeaveCriticalSection(&gwc_dcs);
	return 0;
}

/* a surface's memory on the screen; pal: 256 colours for 8 bits a pixel */
int gw_dib_show(HDC dc, const RECT *to, const void *mem, UINT format, UINT width, UINT height, UINT pitch, const RECT *from,
		const RGBQUAD *pal)
{
	struct gwc_bmi b;
	int bits = gw_dib_format(&b, format, width, height, pitch);
	int w = from->right - from->left, h = from->bottom - from->top;

	if (!bits)
		return 0;
	if (bits == 8 && pal)
		memcpy(b.c.q, pal, sizeof(b.c.q));
	if (to->right - to->left == w && to->bottom - to->top == h) {
		/* only the rows that are shown: the origin is then the top */
		b.h.biHeight = -h;
		return SetDIBitsToDevice(dc, to->left, to->top, w, h, from->left, 0, 0, h, (const BYTE *)mem + from->top * pitch,
					 (BITMAPINFO *)&b, DIB_RGB_COLORS);
	}
	b.h.biHeight = -h;
	SetStretchBltMode(dc, COLORONCOLOR);
	return StretchDIBits(dc, to->left, to->top, to->right - to->left, to->bottom - to->top, from->left, 0, w, h,
			     (const BYTE *)mem + from->top * pitch, (BITMAPINFO *)&b, DIB_RGB_COLORS, SRCCOPY);
}

/* ---- the display card's name for programs ----
 * wined3d names the card whose abilities are nearest; this is the one that is
 * there. Its numbers only where programs know the maker. */
void gw_adapter(char *name, int size, UINT *vendor, UINT *device, const char *renderer)
{
	DISPLAY_DEVICEW d;
	char id[128];
	const char *p;
	UINT i, k, v[2] = { 0, 0 };

	gwc_nomem(&d, sizeof(d));
	d.cb = sizeof(d);
	for (i = 0; gw_EnumDisplayDevicesW(NULL, i, &d, 0); i++)
		if (d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
			break;
	gwc_a(d.DeviceString, name, size);
	gwc_a(d.DeviceID, id, sizeof(id));
	/* NT 3.x, 4.0 and 95 have no name for it */
	if (!name[0] || !lstrcmpA(name, "Display"))
		gw_lstrcpynA(name, renderer ? renderer : "Display", size);
	for (p = id; *p; p++)
		if ((p[0] == 'V' && p[1] == 'E' && p[2] == 'N' && p[3] == '_') || (p[0] == 'D' && p[1] == 'E' && p[2] == 'V' && p[3] == '_')) {
			k = p[0] == 'D';
			for (i = 4; i < 8 && p[i]; i++)
				v[k] = v[k] << 4 | ((p[i] <= '9' ? p[i] - '0' : (p[i] & 0xDF) - 'A' + 10) & 15);
		}
	if (v[0] == 0x8086 || v[0] == 0x1002 || v[0] == 0x10DE) {
		*vendor = v[0];
		*device = v[1];
	}
}

/* memory for textures that a program may count on when the processor draws */
UINT gw_texture_memory(void)
{
	MEMORYSTATUS m;
	DWORD mb;

	m.dwLength = sizeof(m);
	GlobalMemoryStatus(&m);
	mb = (DWORD)(m.dwTotalPhys >> 20) / 2;
	return mb < 16 ? 16 : mb > 512 ? 512 : mb;
}

/* ---- COM registration: the installer does it ---- */

HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }
HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
