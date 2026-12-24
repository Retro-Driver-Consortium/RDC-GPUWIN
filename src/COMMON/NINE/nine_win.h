/* nine_win.h - what nine takes from Mesa's own Direct3D headers elsewhere: here Windows' (MinGW-w64's), before any
 * other header. Part of GPUWIN. SPDX-License-Identifier: MIT */
#ifndef NINE_WIN_H
#define NINE_WIN_H
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <d3d9.h>
#undef near
#undef far

/* values outside the documented ones that programs use: formats of driver makers, zeros that Windows' own runtime
 * takes */
#define NINE_FCC(a, b, c, d) ((D3DFORMAT)MAKEFOURCC(a, b, c, d))
#define D3DFMT_DF16 NINE_FCC('D', 'F', '1', '6')
#define D3DFMT_DF24 NINE_FCC('D', 'F', '2', '4')
#define D3DFMT_INTZ NINE_FCC('I', 'N', 'T', 'Z')
#define D3DFMT_NULL NINE_FCC('N', 'U', 'L', 'L')
#define D3DFMT_RESZ NINE_FCC('R', 'E', 'S', 'Z')
#define D3DFMT_ATOC NINE_FCC('A', 'T', 'O', 'C')
#define D3DFMT_NVDB NINE_FCC('N', 'V', 'D', 'B')
#define D3DFMT_ATI1 NINE_FCC('A', 'T', 'I', '1')
#define D3DFMT_ATI2 NINE_FCC('A', 'T', 'I', '2')
#define D3DFMT_NV11 NINE_FCC('N', 'V', '1', '1')
#define D3DFMT_NV12 NINE_FCC('N', 'V', '1', '2')
#define D3DFMT_Y210 NINE_FCC('Y', '2', '1', '0')
#define D3DFMT_Y216 NINE_FCC('Y', '2', '1', '6')
#define D3DFILL_SOLID_ZERO ((D3DFILLMODE)0)
#define D3DCMP_NEVER_ZERO ((D3DCMPFUNC)0)
#endif
