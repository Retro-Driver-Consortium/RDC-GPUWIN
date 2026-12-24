/*
 * GWHIDDEN.H - first header of the Linux side of the amd64 NT driver (built
 * as -fpie ELF, then turned into PE-COFF): every symbol is local to the one
 * driver image, so the compiler reaches functions and data directly and never
 * through a global offset table, which a PE image does not have.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma GCC visibility push(hidden)
