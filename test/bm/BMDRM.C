/*
 * GPUWIN bare-metal test kernel: GWDRM, the path of user-mode drivers,
 * through GWCORE (test/common/DRMTEST.H does what Mesa's winsys does).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include <drm/drm.h>
#if __has_include(<drm/amdgpu_drm.h>)
#include <drm/amdgpu_drm.h>
#endif
#include "../../src/COMMON/CORE/GWCORE.H"
#include "../common/DRMTEST.H"

typedef void (*bm_check_fn)(int ok, const char *what);

static unsigned long long bm_phys[64];

static int bm_ioctl(void *ctx, unsigned int cmd, void *arg)
{
	return gwcore_drm_ioctl(ctx, cmd, arg);
}

/* flat memory: the first page's physical address is its address */
static void *bm_map(void *ctx, unsigned long long offset, unsigned long long size)
{
	struct gwdrm_map *m;
	unsigned int flags;

	if (size > sizeof(bm_phys) / sizeof(bm_phys[0]) * 4096 ||
	    gwcore_drm_map(ctx, offset, (__SIZE_TYPE__)size, &m, bm_phys, 64, &flags))
		return NULL;
	if (flags & GW_DRM_MAP_IO)
		printk("GWDRM: mapping in video memory at %llx\n", bm_phys[0]);
	return (void *)(unsigned long)bm_phys[0];
}

static void bm_print(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vprintk(fmt, ap);
	va_end(ap);
}

void bm_drm_test(bm_check_fn check)
{
	struct drmtest_ops o = { .ioctl = bm_ioctl, .map = bm_map, .check = check, .print = bm_print };
	struct gwdrm_file *f;
	int r;

	r = gwcore_drm_open(0, &f);
	if (r == -ENODEV) {
		printk("GWDRM: not a DRM adapter\n");
		return;
	}
	check(r == 0, "GWDRM open");
	if (r)
		return;
	o.ctx = f;
	drmtest_run(&o);
	gwcore_drm_close(f);
	check(1, "GWDRM close");
}
