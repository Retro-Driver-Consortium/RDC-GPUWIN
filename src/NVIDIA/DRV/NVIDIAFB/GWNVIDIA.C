/*
 * GPUWIN glue for nvidiafb (NVIDIA GeForce 256 to GeForce 7: NV10, NV20,
 * NV30 and NV40 families, also the nForce IGPs). Built in place of
 * upstream nvidia/nvidia.c, which it includes unchanged.
 *
 * nvidiafb draws through the DMA push buffer, reads the monitor's EDID
 * over DDC and saves the firmware state in fb_open (restored on the last
 * fb_release, which GWCORE does for every driver). The glue adds:
 *   - the choice of driver: the Riva TNT family (NV4) stays with rivafb,
 *     which GPUWIN tested first; nvidiafb takes GeForce and later;
 *   - fb_cursor with the hot spot (nvidiafb positions the cursor by its
 *     corner only, so a pointer could not go past the left or top edge);
 *   - the Windows AND/XOR pointer as 32x32 A1R5G5B5, inverted pixels with
 *     the alpha bit clear (the layout of nvidiafb_load_cursor_image);
 *   - the frame buffer size the driver draws in: nvidiafb reports all of
 *     video memory but keeps the top 128 KB (560 KB on NV40) for the push
 *     buffer, the cursor and scratch space.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "nvidia.c"
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_NV_BLACK     0x8000
#define GW_NV_WHITE     0xffff
#define GW_NV_INVERT    0x7fff
#define GW_NV_CLEAR     0x0000

static int gw_nvidia_accept(struct pci_dev *pdev)
{
	void __iomem *mmio;
	u32 boot0, chipset;

	/* Riva TNT, TNT2, Vanta, TNT2 M64 (0x0020-0x002F): rivafb */
	if ((pdev->device & 0x0ff0) == 0x0020)
		return 0;
	/* GeForce 8 (NV50) and later: nouveau. The chipset from PMC_BOOT_0,
	 * as nouveau reads it; the NV4x IGPs C67/C68 (0x6x) stay here */
	mmio = pci_iomap(pdev, 0, 0x1000);
	if (!mmio)
		return 1;
	boot0 = ioread32(mmio);
	pci_iounmap(pdev, mmio);
	if (boot0 == 0xffffffff || !(boot0 & 0x1f000000))
		return 1;
	chipset = (boot0 & 0x1ff00000) >> 20;
	return chipset < 0x50 || (chipset & 0x1f0) == 0x060;
}

static int gw_nvidia_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask,
				  const u8 *xor_mask)
{
	struct nvidia_par *par = info->par;
	int x, y, bpr = (w + 7) / 8;

	if (w > MAX_CURS || h > MAX_CURS || !par->CURSOR)
		return -EINVAL;
	NVLockUnlock(par, 0);
	for (y = 0; y < MAX_CURS; y++) {
		for (x = 0; x < MAX_CURS; x += 2) {
			u32 two = 0;
			int k;

			for (k = 0; k < 2; k++) {
				int px = x + k;
				u16 c = GW_NV_CLEAR;

				if (px < w && y < h) {
					int a = (and_mask[y * bpr + px / 8] >> (7 - px % 8)) & 1;
					int v = (xor_mask[y * bpr + px / 8] >> (7 - px % 8)) & 1;

					c = a ? (v ? GW_NV_INVERT : GW_NV_CLEAR) : (v ? GW_NV_WHITE : GW_NV_BLACK);
				}
				two |= (u32)c << (k * 16);
			}
			NV_WR32(&par->CURSOR[(y * MAX_CURS + x) / 2], 0, two);
		}
	}
	return 0;
}

static int gw_nvidia_cursor(struct fb_info *info, struct fb_cursor *cursor)
{
	struct nvidia_par *par = info->par;
	int set = cursor->set;

	if (cursor->image.width > MAX_CURS || cursor->image.height > MAX_CURS)
		return -ENXIO;
	NVShowHideCursor(par, 0);
	par->cursor_reset = 0;

	if (set & FB_CUR_SETPOS) {
		int x = (int)cursor->image.dx - cursor->hot.x - (int)info->var.xoffset;
		int y = (int)cursor->image.dy - cursor->hot.y - (int)info->var.yoffset;

		NV_WR32(par->PRAMDAC, 0x0000300, ((u32)x & 0xffff) | ((u32)y << 16));
	}
	if ((set & (FB_CUR_SETSHAPE | FB_CUR_SETCMAP | FB_CUR_SETIMAGE)) && cursor->image.data &&
	    cursor->mask) {
		/* nvidiafb_cursor's own path, position and enable left out */
		struct fb_cursor c = *cursor;

		c.set &= ~FB_CUR_SETPOS;
		c.enable = 0;
		nvidiafb_cursor(info, &c);
	}
	if (cursor->enable)
		NVShowHideCursor(par, 1);
	return 0;
}

static unsigned int gw_nvidia_max_pixclock(struct fb_info *info)
{
	struct nvidia_par *par = info->par;

	return par->MaxVClockFreqKHz;
}

static struct fb_ops gw_nvidia_ops;

static void gw_nvidia_attach(struct fb_info *info)
{
	struct nvidia_par *par = info->par;

	gw_nvidia_ops = *info->fbops;
	gw_nvidia_ops.fb_cursor = gw_nvidia_cursor;
	info->fbops = &gw_nvidia_ops;
	if (info->fix.smem_len > par->FbUsableSize)
		info->fix.smem_len = par->FbUsableSize;
}

/* ---- transparent colour expansion ------------------------------------------------ */

/* nvidiafb's push buffer helpers are static in nv_accel.c: the same steps
 * here (NVDmaWait, NVDmaKickoff) */
#define GW_NV_SKIPS 8

static void gw_nv_dma_wait(struct fb_info *info, int size)
{
	struct nvidia_par *par = info->par;
	int dmaGet, count = 1000000000, cnt;

	size++;
	while (par->dmaFree < size && --count && !par->lockup) {
		dmaGet = READ_GET(par);
		if (par->dmaPut >= dmaGet) {
			par->dmaFree = par->dmaMax - par->dmaCurrent;
			if (par->dmaFree < size) {
				NVDmaNext(par, 0x20000000);
				if (dmaGet <= GW_NV_SKIPS) {
					if (par->dmaPut <= GW_NV_SKIPS)
						WRITE_PUT(par, GW_NV_SKIPS + 1);
					cnt = 1000000000;
					do {
						dmaGet = READ_GET(par);
					} while (--cnt && dmaGet <= GW_NV_SKIPS);
					if (!cnt)
						par->lockup = 1;
				}
				WRITE_PUT(par, GW_NV_SKIPS);
				par->dmaCurrent = par->dmaPut = GW_NV_SKIPS;
				par->dmaFree = dmaGet - (GW_NV_SKIPS + 1);
			}
		} else {
			par->dmaFree = dmaGet - par->dmaCurrent - 1;
		}
	}
}

#define GW_NV_START(info, par, tag, size) do { \
	if ((par)->dmaFree <= (size)) \
		gw_nv_dma_wait(info, size); \
	NVDmaNext(par, ((size) << 18) | (tag)); \
	(par)->dmaFree -= (size) + 1; \
} while (0)

/* the GDI rectangle and text object's one-colour expansion (method 0x7EC
 * of class 0x4A, next to nvidiafb's two-colour one at 0xBE4): pixels whose
 * bit is clear are left alone. Its single size is rounded to 32 pixels and
 * clipped back, so that every line starts in a new word whether the GPU
 * packs the lines or not */
#define GW_NV_RECT_ONE_COLOR_CLIP 0x0000C7EC
#define GW_NV_RECT_ONE_COLOR_DATA 0x0000C800

static int gw_nvidia_mono_trans(struct fb_info *info, const struct fb_image *image)
{
	struct nvidia_par *par = info->par;
	u32 fg, mask = ~(~0 >> (32 - info->var.bits_per_pixel));
	u32 width = (image->width + 31) & ~31, dsize, *data = (u32 *)image->data, tmp;
	int j, k = 0;

	if ((info->flags & FBINFO_HWACCEL_DISABLED) || image->depth != 1 || par->lockup)
		return -EINVAL;
	dsize = (width * image->height) >> 5;
	if (info->var.bits_per_pixel == 8)
		fg = image->fg_color | mask;
	else
		fg = ((u32 *)info->pseudo_palette)[image->fg_color] | mask;
	GW_NV_START(info, par, GW_NV_RECT_ONE_COLOR_CLIP, 5);
	NVDmaNext(par, (image->dy << 16) | (image->dx & 0xffff));
	NVDmaNext(par, ((image->dy + image->height) << 16) | ((image->dx + image->width) & 0xffff));
	NVDmaNext(par, fg);
	NVDmaNext(par, (image->height << 16) | width);
	NVDmaNext(par, (image->dy << 16) | (image->dx & 0xffff));
	while (dsize) {
		u32 n = dsize > 128 ? 128 : dsize;

		GW_NV_START(info, par, GW_NV_RECT_ONE_COLOR_DATA, n);
		for (j = n; j--;) {
			tmp = data[k++];
			reverse_order(&tmp);
			NVDmaNext(par, tmp);
		}
		dsize -= n;
	}
	if (par->dmaCurrent != par->dmaPut) {
		par->dmaPut = par->dmaCurrent;
		WRITE_PUT(par, par->dmaPut);
	}
	return 0;
}

static const struct gw_glue gw_nvidia_glue = {
	.driver = "nvidiafb",
	.ramp = true,
	.cursor_w = MAX_CURS,
	.cursor_h = MAX_CURS,
	.cursor_shape = gw_nvidia_cursor_shape,
	.attach = gw_nvidia_attach,
	.accept = gw_nvidia_accept,
	.mono_trans = gw_nvidia_mono_trans,
	.max_pixclock_khz = gw_nvidia_max_pixclock,
};

static int gw_nvidia_glue_init(void)
{
	gwcore_glue_register(&gw_nvidia_glue);
	return 0;
}
gw_glue_initcall(gw_nvidia_glue_init);
