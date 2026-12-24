/*
 * GWOAL.H - in front of every file of OpenAL Soft: functions of Windows that
 * Windows 95 to ME have by name only (their Unicode forms), and the ones of
 * GWOAL.C.
 *
 * By ages2001, part of GPUWIN and WINVBE.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GWOAL_H
#define GWOAL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>

MMRESULT gw_wave_open(HWAVEOUT *h, UINT dev, WAVEFORMATEX *f, DWORD_PTR proc, DWORD_PTR inst);
MMRESULT gw_wave_out_caps(UINT_PTR dev, WAVEOUTCAPSW *c);
MMRESULT gw_wave_in_caps(UINT_PTR dev, WAVEINCAPSW *c);
BOOL gw_folder(WCHAR *path, int id);
FILE *gw_wfopen(const WCHAR *name, const WCHAR *mode);
WCHAR *gw_wgetenv(const WCHAR *name);
WCHAR *gw_wgetcwd(WCHAR *b, int n);
HANDLE gw_find_first(const WCHAR *path, WIN32_FIND_DATAW *d);
BOOL gw_find_next(HANDLE h, WIN32_FIND_DATAW *d);
HRESULT gw_coInit(void);
void gw_coUninit(void);

#ifndef GWOAL_C
#undef waveOutGetDevCapsW
#undef waveInGetDevCapsW
#define waveOutGetDevCapsW(d, c, n) gw_wave_out_caps(d, c)
#define waveInGetDevCapsW(d, c, n) gw_wave_in_caps(d, c)
#define SHGetSpecialFolderPathW(w, p, i, c) gw_folder(p, i)
#define _wfopen gw_wfopen
#define _wgetenv gw_wgetenv
#define _wgetcwd gw_wgetcwd
#define FindFirstFileW gw_find_first
#define FindNextFileW gw_find_next
#define CreateFileMappingW(f, s, p, h, l, n) CreateFileMappingA(f, s, p, h, l, NULL)
#endif
#endif
