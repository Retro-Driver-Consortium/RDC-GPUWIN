/*
 * GPUWIN glue for atyfb (ATI Mach64). Built in place of upstream
 * atyfb_base.c, which it includes unchanged, so that the glue can call
 * the driver's own static functions.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "atyfb_base.c"
#include "../../../COMMON/CORE/GWGLUE.H"

/* 64x64 cursor, 2 bits per pixel, 16 bytes per row, leftmost pixel in the
 * low bits: 0 = colour 0, 1 = colour 1, 2 = transparent, 3 = inverted */
static int gw_aty_cursor(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	u8 __iomem *dst = (u8 __iomem *)info->sprite.addr;
	int x, y, bpr = (w + 7) / 8;

	if (!dst || w > 64 || h > 64)
		return -EINVAL;
	for (y = 0; y < 64; y++) {
		for (x = 0; x < 64; x += 4) {
			u8 b = 0;
			int k;

			for (k = 0; k < 4; k++) {
				int px = x + k, code = 2;

				if (px < w && y < h) {
					int a = (and_mask[y * bpr + px / 8] >> (7 - px % 8)) & 1;
					int c = (xor_mask[y * bpr + px / 8] >> (7 - px % 8)) & 1;

					code = a ? (c ? 3 : 2) : (c ? 1 : 0);
				}
				b |= code << (k * 2);
			}
			fb_writeb(b, dst + y * 16 + x / 4);
		}
	}
	return 0;
}

/* what atyfb_remove does: CRTC and PLL as the BIOS left them */
static int gw_aty_restore(struct fb_info *info)
{
	struct atyfb_par *par = (struct atyfb_par *)info->par;

	wait_for_idle(par);
	aty_set_crtc(par, &par->saved_crtc);
	par->pll_ops->set_pll(info, &par->saved_pll);
	return 0;
}

/* atyfb_imageblit's 1 bpp path with the background mix "destination":
 * the engine writes only the pixels whose bit is set (transparent text).
 * Not in 24 bpp, where the engine runs in 8 bpp and atyfb triples the
 * bits by hand */
static int gw_aty_mono_trans(struct fb_info *info, const struct fb_image *image)
{
	struct atyfb_par *par = (struct atyfb_par *)info->par;
	u32 pix_width, fg, src_bytes, dwords, *pbitmap;

	if (par->asleep || !par->accel_flags || image->depth != 1 || info->var.bits_per_pixel == 24)
		return -EINVAL;
	if (!image->width || !image->height)
		return 0;
	pix_width = par->crtc.dp_pix_width;
	pix_width &= ~(BYTE_ORDER_MASK | HOST_MASK);
	pix_width |= BYTE_ORDER_MSB_TO_LSB | HOST_1BPP;
	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		fg = ((u32 *)info->pseudo_palette)[image->fg_color];
	else
		fg = image->fg_color;
	wait_for_fifo(1, par);
	aty_st_le32(DP_FRGD_CLR, fg, par);
	wait_for_fifo(5, par);
	aty_st_le32(DP_PIX_WIDTH, pix_width, par);
	aty_st_le32(DP_MIX, FRGD_MIX_S | BKGD_MIX_D, par);
	aty_st_le32(DP_SRC, MONO_SRC_HOST | FRGD_SRC_FRGD_CLR | BKGD_SRC_BKGD_CLR, par);
	aty_st_le32(HOST_CNTL, HOST_BYTE_ALIGN, par);
	aty_st_le32(DST_CNTL, DST_Y_TOP_TO_BOTTOM | DST_X_LEFT_TO_RIGHT, par);
	wait_for_fifo(2, par);
	aty_st_le32(DST_Y_X, (image->dx << 16) | image->dy, par);
	aty_st_le32(DST_HEIGHT_WIDTH, (image->width << 16) | image->height, par);
	par->blitter_may_be_busy = 1;
	src_bytes = ((image->width + 7) / 8) * image->height;
	for (pbitmap = (u32 *)image->data, dwords = (src_bytes + 3) / 4; dwords; dwords--, pbitmap++) {
		wait_for_fifo(1, par);
		aty_st_le32(HOST_DATA0, get_unaligned_le32(pbitmap), par);
	}
	/* the next fbdev draw sets its own mix again */
	return 0;
}

static const struct gw_glue gw_aty_glue = {
	.driver = "atyfb",
	.ramp = true,
	.cursor_w = 64,
	.cursor_h = 64,
	.cursor_shape = gw_aty_cursor,
	.restore = gw_aty_restore,
	.mono_trans = gw_aty_mono_trans,
};

static int gw_aty_glue_init(void)
{
	gwcore_glue_register(&gw_aty_glue);
	return 0;
}
gw_glue_initcall(gw_aty_glue_init);
