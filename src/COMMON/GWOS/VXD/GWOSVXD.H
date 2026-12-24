/*
 * GPUWIN GWOS - VxD backend: the VMM services the VxD's assembly gives the
 * C blob (cdecl wrappers), and the blob's own setup.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWOSVXD_H
#define GPUWIN_GWOSVXD_H

struct gwvxd_svc {
	void *(*alloc)(gw_u32 size);                    /* _HeapAllocate, zeroed */
	void (*free)(void *p);                          /* _HeapFree */
	void *(*map)(gw_u32 phys, gw_u32 size);         /* _MapPhysToLinear (permanent) */
	void (*dbg)(const char *s);                     /* debug output, or NULL */
	void *(*alloc_contig)(gw_u32 size, gw_u32 *phys); /* _PageAllocate contiguous, or NULL */
	gw_u64 (*lin_to_phys)(const void *lin);         /* _CopyPageTable / _LinPageLock, or NULL */
	/* files in the Windows system directory (GPUWIN.FW): IFSMgr (95 and later),
	 * MS-DOS through Exec_VxD_Int (3.1); open gives -1 when not there */
	gw_u32 (*file_open)(const char *name);
	int (*file_read)(gw_u32 h, gw_u32 off, void *buf, gw_u32 len);
	void (*file_close)(gw_u32 h);
	/* gwv_tick once, about ms milliseconds from now, outside of gwv_api */
	void (*later)(gw_u32 ms);
};

void gwvxd_init(const struct gwvxd_svc *s, int debug);
void gwvxd_own_add(unsigned bus, unsigned dev, unsigned fn);

#endif /* GPUWIN_GWOSVXD_H */
