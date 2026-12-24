// GWOCLVER.CPP - LLVM asks NTDLL's RtlGetVersion for the version of Windows without looking whether
// it is there: NT 3.x, NT 4.0 and 95/98/ME have none. The same three functions with the way
// that every Windows knows.
//
// By ages2001, part of GPUWIN and WINVBE.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <windows.h>
#include "llvm/Support/VersionTuple.h"

namespace llvm {

VersionTuple GetWindowsOSVersion();
bool RunningWindows8OrGreater();
bool RunningWindows11OrGreater();

VersionTuple GetWindowsOSVersion()
{
	typedef LONG (WINAPI *rtl)(OSVERSIONINFOW *);
	HMODULE nt = GetModuleHandleA("NTDLL.DLL");
	rtl get = nt ? reinterpret_cast<rtl>(reinterpret_cast<void *>(GetProcAddress(nt, "RtlGetVersion"))) : nullptr;
	OSVERSIONINFOW v;
	DWORD d;

	ZeroMemory(&v, sizeof(v));
	v.dwOSVersionInfoSize = sizeof(v);
	if (get && get(&v) == 0)
		return VersionTuple(v.dwMajorVersion, v.dwMinorVersion, 0, v.dwBuildNumber);
	d = GetVersion();
	return VersionTuple(LOBYTE(LOWORD(d)), HIBYTE(LOWORD(d)), 0, d & 0x80000000 ? 0 : HIWORD(d));
}

bool RunningWindows8OrGreater()
{
	return GetWindowsOSVersion() >= VersionTuple(6, 2, 0, 0);
}

bool RunningWindows11OrGreater()
{
	return GetWindowsOSVersion() >= VersionTuple(10, 0, 0, 22000);
}

}
