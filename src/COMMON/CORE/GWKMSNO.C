/*
 * GPUWIN GWCORE - GWKMS stand-ins for builds without the DRM core (only fbdev
 * drivers): no adapter is a DRM device there.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../LKPI/LKPI.H"
#include "GWKMS.H"
#include "GWDRM.H"

int gwkms_cursor_size(struct fb_info *info, int *w, int *h)
{
	(void)info;
	(void)w;
	(void)h;
	return 0;
}

int gwkms_cursor_shape(struct fb_info *info, int w, int h, const unsigned char *and_mask,
		       const unsigned char *xor_mask)
{
	(void)info;
	(void)w;
	(void)h;
	(void)and_mask;
	(void)xor_mask;
	return -ENODEV;
}

void gwkms_update_accel(struct fb_info *info)
{
	(void)info;
}

/* GWDRM: no DRM device without the DRM core */
int gwdrm_open(struct fb_info *info, struct gwdrm_file **f)
{
	(void)info;
	*f = NULL;
	return -ENODEV;
}

long gwdrm_ioctl(struct gwdrm_file *f, unsigned int cmd, void *arg)
{
	(void)f;
	(void)cmd;
	(void)arg;
	return -ENODEV;
}

int gwdrm_map(struct gwdrm_file *f, unsigned long long offset, unsigned long size, struct gwdrm_map **m,
	      const unsigned long **pfns, unsigned int *flags)
{
	(void)flags;
	(void)f;
	(void)offset;
	(void)size;
	(void)pfns;
	*m = NULL;
	return -ENODEV;
}

void gwdrm_unmap(struct gwdrm_file *f, struct gwdrm_map *m)
{
	(void)f;
	(void)m;
}

void gwdrm_close(struct gwdrm_file *f)
{
	(void)f;
}
