/*
 * GPUWIN LKPI overlay for linux/sort.h: the array sort of LKPIMM.C, declared
 * where Linux declares it (amdgpu's DML has a static sort() of its own).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LINUX_SORT_H
#define GPUWIN_LINUX_SORT_H

void sort(void *base, size_t num, size_t size, int (*cmp)(const void *, const void *),
	  void (*swapf)(void *, void *, int));
#define sort_r(b, n, s, c, sw, p) sort(b, n, s, (int (*)(const void *, const void *))(c), NULL)

#endif
