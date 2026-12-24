/*
 * GWSAL.H - what Microsoft's WDDM headers expect and mingw-w64 lacks.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWSAL_H
#define GPUWIN_GWSAL_H
#define _Pre_opt_bytecap_(x)
#ifndef __cplusplus
#undef static_assert
#define static_assert _Static_assert
#endif
#endif
