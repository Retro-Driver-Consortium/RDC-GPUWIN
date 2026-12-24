/*
 * GWOAL.C - what OpenAL Soft needs around it on old Windows versions: names of
 * devices, folders and files through the ANSI functions (95, 98 and ME have
 * the Unicode ones by name only), a sound format the driver does take, and the
 * question whether SSE may be used.
 *
 * By ages2001, part of GPUWIN and WINVBE.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define GWOAL_C
#include "GWOAL.H"
#include <direct.h>
#include <stdlib.h>
#include <string.h>
#include "GWSIMD.H"

static void wide(const char *s, WCHAR *d, int n)
{
	d[0] = 0;
	MultiByteToWideChar(CP_ACP, 0, s, -1, d, n);
	d[n - 1] = 0;
}

static void narrow(const WCHAR *s, char *d, int n)
{
	d[0] = 0;
	WideCharToMultiByte(CP_ACP, 0, s, -1, d, n, NULL, NULL);
	d[n - 1] = 0;
}

int gw_oal_simd(void)
{
	return (gw_simd() & GW_SIMD_SSE2) != 0;
}

/* ---- waveOut and waveIn ---- */

MMRESULT gw_wave_out_caps(UINT_PTR dev, WAVEOUTCAPSW *c)
{
	WAVEOUTCAPSA a;
	MMRESULT r;

	memset(&a, 0, sizeof(a));
	r = waveOutGetDevCapsA(dev, &a, sizeof(a));
	memset(c, 0, sizeof(*c));
	a.szPname[sizeof(a.szPname) - 1] = 0;
	wide(a.szPname, c->szPname, sizeof(c->szPname) / sizeof(WCHAR));
	c->dwFormats = a.dwFormats;
	c->wChannels = a.wChannels;
	c->dwSupport = a.dwSupport;
	return r;
}

MMRESULT gw_wave_in_caps(UINT_PTR dev, WAVEINCAPSW *c)
{
	WAVEINCAPSA a;
	MMRESULT r;

	memset(&a, 0, sizeof(a));
	r = waveInGetDevCapsA(dev, &a, sizeof(a));
	memset(c, 0, sizeof(*c));
	a.szPname[sizeof(a.szPname) - 1] = 0;
	wide(a.szPname, c->szPname, sizeof(c->szPname) / sizeof(WCHAR));
	c->dwFormats = a.dwFormats;
	c->wChannels = a.wChannels;
	return r;
}

/* the format asked for, or the best one the driver takes: 16 bit stereo at 48, 44.1, 22.05 and
   11.025 kHz, then the same with 8 bits, then all of it in mono (Sound Blaster and its like) */
MMRESULT gw_wave_open(HWAVEOUT *h, UINT dev, WAVEFORMATEX *f, DWORD_PTR proc, DWORD_PTR inst)
{
	static const DWORD rate[] = { 48000, 44100, 22050, 11025 };
	WAVEFORMATEX w = *f;
	MMRESULT r = waveOutOpen(h, dev, &w, proc, inst, CALLBACK_FUNCTION), first = r;
	int i;

	if (r == MMSYSERR_NOERROR || r == MMSYSERR_BADDEVICEID || r == MMSYSERR_NODRIVER || r == MMSYSERR_ALLOCATED ||
	    f->wFormatTag != WAVE_FORMAT_PCM)
		return r;
	for (i = 0; i < 16; i++) {
		w.nChannels = i & 8 ? 1 : 2;
		w.wBitsPerSample = i & 4 ? 8 : 16;
		w.nSamplesPerSec = rate[i & 3];
		w.nBlockAlign = (WORD)(w.nChannels * w.wBitsPerSample / 8);
		w.nAvgBytesPerSec = w.nSamplesPerSec * w.nBlockAlign;
		w.cbSize = 0;
		r = waveOutOpen(h, dev, &w, proc, inst, CALLBACK_FUNCTION);
		if (r == MMSYSERR_NOERROR) {
			*f = w;
			return r;
		}
	}
	return first;
}

/* ---- folders and files ---- */

BOOL gw_folder(WCHAR *path, int id)
{
	BOOL (WINAPI *f)(HWND, LPSTR, int, BOOL);
	HMODULE m = LoadLibraryA("SHELL32.DLL");
	char a[MAX_PATH];

	f = m ? (void *)GetProcAddress(m, "SHGetSpecialFolderPathA") : NULL;
	if (!f || !f(NULL, a, id, FALSE)) {
		/* before Internet Explorer 4 there is no such folder: the one of Windows */
		if (id != CSIDL_COMMON_APPDATA || !GetWindowsDirectoryA(a, sizeof(a)))
			return FALSE;
	}
	wide(a, path, MAX_PATH);
	return TRUE;
}

FILE *gw_wfopen(const WCHAR *name, const WCHAR *mode)
{
	char n[MAX_PATH * 2], m[8];

	narrow(name, n, sizeof(n));
	narrow(mode, m, sizeof(m));
	return n[0] ? fopen(n, m) : NULL;
}

WCHAR *gw_wgetenv(const WCHAR *name)
{
	static WCHAR v[4][512];
	static LONG k;
	char n[64], a[512];
	DWORD c;
	int i;

	narrow(name, n, sizeof(n));
	c = GetEnvironmentVariableA(n, a, sizeof(a));
	if (!c || c >= sizeof(a))
		return NULL;
	i = (int)(InterlockedIncrement(&k), k) & 3;
	wide(a, v[i], 512);
	return v[i];
}

WCHAR *gw_wgetcwd(WCHAR *b, int n)
{
	char a[MAX_PATH];

	if (!GetCurrentDirectoryA(sizeof(a), a))
		return NULL;
	if (!b) {
		n = MAX_PATH;
		b = malloc(n * sizeof(WCHAR));
	}
	if (b)
		wide(a, b, n);
	return b;
}

static HANDLE found(HANDLE h, const WIN32_FIND_DATAA *a, WIN32_FIND_DATAW *d)
{
	memset(d, 0, sizeof(*d));
	d->dwFileAttributes = a->dwFileAttributes;
	d->nFileSizeHigh = a->nFileSizeHigh;
	d->nFileSizeLow = a->nFileSizeLow;
	wide(a->cFileName, d->cFileName, MAX_PATH);
	return h;
}

HANDLE gw_find_first(const WCHAR *path, WIN32_FIND_DATAW *d)
{
	WIN32_FIND_DATAA a;
	char n[MAX_PATH * 2];
	HANDLE h;

	narrow(path, n, sizeof(n));
	h = FindFirstFileA(n, &a);
	return h == INVALID_HANDLE_VALUE ? h : found(h, &a, d);
}

BOOL gw_find_next(HANDLE h, WIN32_FIND_DATAW *d)
{
	WIN32_FIND_DATAA a;

	if (!FindNextFileA(h, &a))
		return FALSE;
	found(h, &a, d);
	return TRUE;
}

/* ---- COM, which NT 3.1 does not have: only DirectSound's part asks for it ---- */

HRESULT gw_coInit(void)
{
	HRESULT (WINAPI *f)(LPVOID);
	HMODULE m = LoadLibraryA("OLE32.DLL");

	f = m ? (void *)GetProcAddress(m, "CoInitialize") : NULL;
	return f ? f(NULL) : S_OK;
}

void gw_coUninit(void)
{
	void (WINAPI *f)(void);
	HMODULE m = GetModuleHandleA("OLE32.DLL");

	f = m ? (void *)GetProcAddress(m, "CoUninitialize") : NULL;
	if (f)
		f();
}
