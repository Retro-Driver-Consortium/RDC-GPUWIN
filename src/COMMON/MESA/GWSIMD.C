/* GWSIMD.C - Mesa's processor detection asks here whether Windows (or
 * WINSIMD) keeps the AVX registers of every thread, see GWSIMD.H. XCR0 alone
 * does not tell: on Windows XP x64 something may have switched AVX on
 * without anybody keeping the registers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 */
#include "util/gw_simd.h"

int gw_simd_avx(void);

int gw_simd_avx(void)
{
    return (gw_simd() & GW_SIMD_AVX) != 0;
}
