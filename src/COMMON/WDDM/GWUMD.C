/*
 * GWUMD.DLL - the DLL Windows Vista and later load for a Direct3D program (and the desktop
 * window manager) on GPUWIN's WDDM driver. It opens the part that draws: GWHW3D.DLL (the graphics
 * chip) where it has a driver for this one, else GWSW3D.DLL (the processor), both with
 * NINE/gw_umd.c inside. The registry value HKLM\SOFTWARE\GPUWIN "UmdSoftware" = 1 takes the
 * processor always.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winreg.h>

typedef HRESULT (WINAPI *OPENADAPTER)(void *arg);
static HINSTANCE me;

static OPENADAPTER load(const char *name)
{
	char path[MAX_PATH + 16];
	DWORD n = GetModuleFileNameA(me, path, MAX_PATH);
	HMODULE m;
	int i;

	while (n && path[n - 1] != '\\')
		n--;
	for (i = 0; (path[n + i] = name[i]) != 0; i++)
		;
	m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	return m ? (OPENADAPTER)(void *)GetProcAddress(m, "GwOpenAdapter") : NULL;
}

__declspec(dllexport) HRESULT WINAPI OpenAdapter(void *arg)
{
	static OPENADAPTER hw, sw;
	DWORD soft = 0, size = sizeof(soft);
	HRESULT hr = E_FAIL;
	HKEY k;

	if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\GPUWIN", 0, KEY_READ, &k)) {
		RegQueryValueExA(k, "UmdSoftware", NULL, NULL, (BYTE *)&soft, &size);
		RegCloseKey(k);
	}
	if (!soft) {
		if (!hw)
			hw = load("GWHW3D.DLL");
		if (hw)
			hr = hw(arg);
	}
	if (FAILED(hr)) {
		if (!sw)
			sw = load("GWSW3D.DLL");
		if (sw)
			hr = sw(arg);
	}
	return hr;
}

BOOL WINAPI GwUmdEntry(HINSTANCE inst, DWORD why, LPVOID r)
{
	(void)r;
	if (why == DLL_PROCESS_ATTACH) {
		me = inst;
		DisableThreadLibraryCalls(inst);
	}
	return TRUE;
}
