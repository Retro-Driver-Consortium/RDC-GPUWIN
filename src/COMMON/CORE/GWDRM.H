/*
 * GPUWIN GWDRM - an adapter's DRM device for user-mode drivers (GWDRM.C).
 * The OS front-ends reach it through GWCORE (gwcore_drm_*).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWDRM_H
#define GPUWIN_GWDRM_H

struct fb_info;
struct gwdrm_file;
struct gwdrm_map;

/* a file on the adapter's render node (the driver's open) */
int gwdrm_open(struct fb_info *info, struct gwdrm_file **f);
/* a DRM ioctl on it: cmd and argument as libdrm passes them; pointers in
 * the argument are the calling process's own */
long gwdrm_ioctl(struct gwdrm_file *f, unsigned int cmd, void *arg);
/* the pages of an mmap of the file (offset from the driver's MMAP ioctl):
 * one frame number a page in *pfns, valid until gwdrm_unmap */
int gwdrm_map(struct gwdrm_file *f, unsigned long long offset, unsigned long size, struct gwdrm_map **m,
	      const unsigned long **pfns, unsigned int *flags);
void gwdrm_unmap(struct gwdrm_file *f, struct gwdrm_map *m);
/* the driver's release; every mapping left goes with it */
void gwdrm_close(struct gwdrm_file *f);

#endif /* GPUWIN_GWDRM_H */
