/*
 * GWWINE.H - forced into Wine's sources (ddraw, wined3d, d3d10, d3dcompiler,
 * vkd3d-shader) when BUILD.PY compiles them with MinGW for Windows: what
 * Wine's own build gives them. By ages2001, part of GPUWIN.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef GWWINE_H
#define GWWINE_H
#include <ntstatus.h>
#define WIN32_NO_STATUS
#define WINE_NO_TRACE_MSGS
#ifndef GW_WINEDEBUG                      /* set: warnings too go to GWDDRAW_LOG */
#define WINE_NO_DEBUG_MSGS
#endif
#define DECLSPEC_EXPORT
#define DECLSPEC_HIDDEN
#define __WINE_ALLOC_SIZE(...)
#define __WINE_DEALLOC(...)
#define __WINE_MALLOC
#define __WINE_CRT_PRINTF_ATTR(...)
#define DCX_USESTYLE 0x00010000
#ifndef STATUS_GRAPHICS_VIDPN_SOURCE_IN_USE
#define STATUS_GRAPHICS_VIDPN_SOURCE_IN_USE ((NTSTATUS)0xC01E0342)
#endif
#undef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define DECLSPEC_HOTPATCH
#define I64_MAX 0x7FFFFFFFFFFFFFFFLL
#define UI64_MAX 0xFFFFFFFFFFFFFFFFULL
#endif
