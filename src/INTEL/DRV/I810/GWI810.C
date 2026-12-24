/*
 * GPUWIN glue for i810fb (Intel 810, 810-DC100, 810E, 815). Built in place
 * of upstream i810_main.c, which it includes unchanged; i810fb's memory
 * comes from the LKPI AGP backend (src/COMMON/LKPI/LKPIAGP.C).
 *
 * i810fb saves the firmware state in fb_open and puts it back on the last
 * fb_release, which GWCORE does. The glue adds:
 *   - i810fb's options: the 2D engine on ("accel", off by default in
 *     Linux) and 8 MB of graphics memory ("vram:8", Linux: 4 MB), enough
 *     for 1600x1200 in 24 bpp;
 *   - fb_cursor with the hot spot and positions left of or above the
 *     screen (sign and magnitude, as CURPOS takes them; i810fb writes
 *     two's complement and no hot spot) and without i810fb's reload of
 *     the image on every call, which needs image data a move does not
 *     carry;
 *   - the Windows AND/XOR pointer in the 64x64 two-plane format, black
 *     and white in extended palette entries 4 and 5;
 *   - the fixed information (memory size, aperture) filled in at once;
 *     i810fb leaves it to its first set_par.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "i810_main.c"
#include "../../../COMMON/CORE/GWGLUE.H"

static char gw_i810_options[] = "accel,vram:8";

static void gw_i810_cursor_colors(struct i810fb_par *par, u8 bg, u8 fg)
{
	u8 __iomem *mmio = par->mmio_start_virtual;
	u8 temp = i810_readb(PIXCONF1, mmio);

	i810_writeb(PIXCONF1, mmio, temp | EXTENDED_PALETTE);
	i810_write_dac(4, bg, bg, bg, mmio);
	i810_write_dac(5, fg, fg, fg, mmio);
	i810_writeb(PIXCONF1, mmio, temp);
}

static int gw_i810_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct i810fb_par *par = info->par;
	u8 __iomem *addr = par->cursor_heap.virtual;
	int x, y, bpr = (w + 7) / 8;

	if (w > 64 || h > 64)
		return -EINVAL;
	for (y = 0; y < 64; y++, addr += 16) {
		for (x = 0; x < 8; x++) {
			u8 a = 0xff, c = 0;

			if (y < h && x < bpr) {
				int keep = w - x * 8 >= 8 ? 8 : w - x * 8;
				u8 m = (u8)(0xff00 >> keep);

				a = (and_mask[y * bpr + x] & m) | (u8)~m;
				c = xor_mask[y * bpr + x] & m;
			}
			i810_writeb(x, addr, a);
			i810_writeb(x + 8, addr, c);
		}
	}
	gw_i810_cursor_colors(par, 0x00, 0xff);
	return 0;
}

static int gw_i810_cursor(struct fb_info *info, struct fb_cursor *cursor)
{
	struct i810fb_par *par = info->par;
	u8 __iomem *mmio = par->mmio_start_virtual;

	if (par->dev_flags & LOCKUP)
		return -ENXIO;
	if (cursor->image.width > 64 || cursor->image.height > 64)
		return -ENXIO;
	if ((i810_readl(CURBASE, mmio) & ~0xfffu) != (par->cursor_heap.physical & ~0xfffu))
		i810_init_cursor(par);
	i810_enable_cursor(mmio, OFF);

	/* i810fb's own colour and image loading, when there is an image */
	if (cursor->set & FB_CUR_SETCMAP)
		i810_load_cursor_colors(cursor->image.fg_color, cursor->image.bg_color, info);
	if ((cursor->set & (FB_CUR_SETSHAPE | FB_CUR_SETIMAGE)) && cursor->image.data && cursor->mask) {
		struct fb_cursor c = *cursor;

		c.set &= FB_CUR_SETSHAPE | FB_CUR_SETIMAGE | FB_CUR_SETSIZE;
		c.enable = 0;
		i810fb_cursor(info, &c);
	}
	/* after i810fb_cursor, which writes its own position */
	if (cursor->set & FB_CUR_SETPOS) {
		int x = (int)cursor->image.dx - cursor->hot.x - (int)info->var.xoffset;
		int y = (int)cursor->image.dy - cursor->hot.y - (int)info->var.yoffset;
		u32 pos = (x < 0 ? (u32)(-x) | 0x8000 : (u32)x) & 0x87ff;

		pos |= ((y < 0 ? (u32)(-y) | 0x8000 : (u32)y) & 0x87ff) << 16;
		i810_writel(CURPOS, mmio, pos);
	}
	if (cursor->enable)
		i810_enable_cursor(mmio, ON);
	return 0;
}

static struct fb_ops gw_i810_ops;

static void gw_i810_attach(struct fb_info *info)
{
	/* i810fb fills in the fixed information in set_par, which fbcon calls
	 * at once on Linux; GPUWIN needs the memory size before a mode set */
	encode_fix(&info->fix, info);
	gw_i810_ops = *info->fbops;
	gw_i810_ops.fb_cursor = gw_i810_cursor;
	info->fbops = &gw_i810_ops;
}

static const struct gw_glue gw_i810_glue = {
	.driver = "i810fb",
	.ramp = true,
	.cursor_w = 64,
	.cursor_h = 64,
	.cursor_shape = gw_i810_cursor_shape,
	.attach = gw_i810_attach,
};

static int gw_i810_glue_init(void)
{
	lkpi_fb_set_option("i810fb", gw_i810_options);
	gwcore_glue_register(&gw_i810_glue);
	return 0;
}
gw_glue_initcall(gw_i810_glue_init);
