/*
 * GPUWIN glue for rivafb (NVIDIA Riva TNT, TNT2, Vanta, TNT2 M64 and the
 * GeForce generations rivafb drives). Built in place of upstream
 * riva/fbdev.c, which it includes unchanged.
 *
 * rivafb saves the firmware state in fb_open and puts it back on the last
 * fb_release, which GWCORE does for every driver. The glue adds:
 *   - fb_cursor with the hot spot (rivafb positions the cursor by its
 *     corner only, so a pointer could not go past the left or top edge)
 *     and without rivafb's reload of the whole image after a mode set,
 *     which needs image data that a move does not carry;
 *   - the Windows AND/XOR pointer as 32x32 A1R5G5B5, inverted pixels with
 *     the alpha bit clear;
 *   - the choice of driver: rivafb takes the Riva 128 and the TNT family,
 *     nvidiafb GeForce and later;
 *   - the pixel clock limit of CalcVClock, which rivafb_check_var does
 *     not apply;
 *   - on the Riva 128 (NV3), the visual its RAMDAC has: rivafb leaves
 *     direct colour out of the palette on NV3 (riva_hw.c sets PIXMIX only
 *     for later chips) and gives its 2D engine true-colour values from
 *     par->palette, yet declares the visual DirectColor with pseudo-palette
 *     indices. The glue declares 15 and 32 bpp true colour, keeps the
 *     pseudo palette and par->palette the same RGB values and hands the
 *     colours GWCORE puts in the pseudo palette to the engine.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "fbdev.c"
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_RIVA_BLACK   0x8000
#define GW_RIVA_WHITE   0xffff
#define GW_RIVA_INVERT  0x7fff
#define GW_RIVA_CLEAR   0x0000

static int gw_riva_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct riva_par *par = info->par;
	int x, y, bpr = (w + 7) / 8;

	if (w > MAX_CURS || h > MAX_CURS)
		return -EINVAL;
	par->riva.LockUnlock(&par->riva, 0);
	for (y = 0; y < MAX_CURS; y++) {
		for (x = 0; x < MAX_CURS; x += 2) {
			u32 two = 0;
			int k;

			for (k = 0; k < 2; k++) {
				int px = x + k;
				u16 c = GW_RIVA_CLEAR;

				if (px < w && y < h) {
					int a = (and_mask[y * bpr + px / 8] >> (7 - px % 8)) & 1;
					int v = (xor_mask[y * bpr + px / 8] >> (7 - px % 8)) & 1;

					c = a ? (v ? GW_RIVA_INVERT : GW_RIVA_CLEAR) : (v ? GW_RIVA_WHITE : GW_RIVA_BLACK);
				}
				two |= (u32)c << (k * 16);
			}
			writel(two, &par->riva.CURSOR[(y * MAX_CURS + x) / 2]);
		}
	}
	return 0;
}

static int gw_riva_cursor(struct fb_info *info, struct fb_cursor *cursor)
{
	struct riva_par *par = info->par;
	int set = cursor->set;

	if (cursor->image.width > MAX_CURS || cursor->image.height > MAX_CURS)
		return -ENXIO;
	par->riva.ShowHideCursor(&par->riva, 0);
	par->cursor_reset = 0;

	if (set & FB_CUR_SETPOS) {
		int x = (int)cursor->image.dx - cursor->hot.x - (int)info->var.xoffset;
		int y = (int)cursor->image.dy - cursor->hot.y - (int)info->var.yoffset;

		NV_WR32(par->riva.PRAMDAC, 0x0000300, ((u32)x & 0xffff) | ((u32)y << 16));
	}
	if ((set & (FB_CUR_SETSHAPE | FB_CUR_SETCMAP | FB_CUR_SETIMAGE)) && cursor->image.data &&
	    cursor->mask) {
		/* rivafb_cursor's own path, position and enable left out */
		struct fb_cursor c = *cursor;

		c.set &= ~FB_CUR_SETPOS;
		c.enable = 0;
		rivafb_cursor(info, &c);
	}
	if (cursor->enable)
		par->riva.ShowHideCursor(&par->riva, 1);
	return 0;
}

static unsigned int gw_riva_max_pixclock(struct fb_info *info)
{
	struct riva_par *par = info->par;

	return par->riva.MaxVClockFreqKHz;
}

/* ---- Riva 128 colours ------------------------------------------------------------ */

static int gw_riva_nv3_true(struct fb_info *info)
{
	struct riva_par *par = info->par;

	return par->riva.Architecture == NV_ARCH_03 && info->var.bits_per_pixel > 8;
}

static int gw_riva_set_par(struct fb_info *info)
{
	int r = rivafb_set_par(info);

	if (!r && gw_riva_nv3_true(info))
		info->fix.visual = FB_VISUAL_TRUECOLOR;
	return r;
}

/* the RGB value of rivafb_setcolreg's NV3 branch, in both tables */
static int gw_riva_setcolreg(unsigned regno, unsigned red, unsigned green, unsigned blue,
			     unsigned transp, struct fb_info *info)
{
	struct riva_par *par = info->par;
	int r = rivafb_setcolreg(regno, red, green, blue, transp, info);
	u32 v;

	if (r || regno >= 16 || !gw_riva_nv3_true(info))
		return r;
	if (info->var.bits_per_pixel == 16)
		v = ((red & 0xf800) >> 1) | ((green & 0xf800) >> 6) | ((blue & 0xf800) >> 11);
	else
		v = ((red & 0xff00) << 8) | (green & 0xff00) | ((blue & 0xff00) >> 8);
	par->palette[regno] = v;
	((u32 *)info->pseudo_palette)[regno] = v;
	return 0;
}

static void gw_riva_fillrect(struct fb_info *info, const struct fb_fillrect *rect)
{
	struct riva_par *par = info->par;
	u32 keep;

	if (!gw_riva_nv3_true(info) || rect->color >= 16) {
		rivafb_fillrect(info, rect);
		return;
	}
	keep = par->palette[rect->color];
	par->palette[rect->color] = ((u32 *)info->pseudo_palette)[rect->color];
	rivafb_fillrect(info, rect);
	par->palette[rect->color] = keep;
}

static void gw_riva_imageblit(struct fb_info *info, const struct fb_image *image)
{
	struct riva_par *par = info->par;
	u32 keep_fg, keep_bg;

	if (!gw_riva_nv3_true(info) || image->fg_color >= 16 || image->bg_color >= 16) {
		rivafb_imageblit(info, image);
		return;
	}
	keep_fg = par->palette[image->fg_color];
	keep_bg = par->palette[image->bg_color];
	par->palette[image->fg_color] = ((u32 *)info->pseudo_palette)[image->fg_color];
	par->palette[image->bg_color] = ((u32 *)info->pseudo_palette)[image->bg_color];
	rivafb_imageblit(info, image);
	par->palette[image->bg_color] = keep_bg;
	par->palette[image->fg_color] = keep_fg;
}

/* rivafb_imageblit with the GDI object's method D (clipped, one colour):
 * pixels whose bit is clear are left alone (transparent text) */
static int gw_riva_mono_trans(struct fb_info *info, const struct fb_image *image)
{
	struct riva_par *par = info->par;
	u32 fgx, width, tmp;
	u8 *cdat = (u8 *)image->data;
	volatile u32 __iomem *d;
	int i, size;

	if ((info->flags & FBINFO_HWACCEL_DISABLED) || image->depth != 1)
		return -EINVAL;
	if (info->var.bits_per_pixel == 8)
		fgx = image->fg_color;
	else if (par->riva.Architecture != NV_ARCH_03 || gw_riva_nv3_true(info))
		fgx = ((u32 *)info->pseudo_palette)[image->fg_color];
	else
		fgx = par->palette[image->fg_color];
	RIVA_FIFO_FREE(par->riva, Bitmap, 6);
	NV_WR32(&par->riva.Bitmap->ClipD.TopLeft, 0, (image->dy << 16) | (image->dx & 0xFFFF));
	NV_WR32(&par->riva.Bitmap->ClipD.BottomRight, 0,
		((image->dy + image->height) << 16) | ((image->dx + image->width) & 0xffff));
	NV_WR32(&par->riva.Bitmap->Color1D, 0, fgx);
	NV_WR32(&par->riva.Bitmap->WidthHeightInD, 0, (image->height << 16) | ((image->width + 31) & ~31));
	NV_WR32(&par->riva.Bitmap->WidthHeightOutD, 0, (image->height << 16) | ((image->width + 31) & ~31));
	NV_WR32(&par->riva.Bitmap->PointD, 0, (image->dy << 16) | (image->dx & 0xFFFF));
	d = &par->riva.Bitmap->MonochromeData1D;
	width = (image->width + 31) / 32;
	size = width * image->height;
	while (size > 0) {
		int n = size > 16 ? 16 : size;

		RIVA_FIFO_FREE(par->riva, Bitmap, n);
		for (i = 0; i < n; i++) {
			tmp = *((u32 *)cdat);
			cdat = (u8 *)((u32 *)cdat + 1);
			reverse_order(&tmp);
			NV_WR32(d, i * 4, tmp);
		}
		size -= n;
	}
	return 0;
}

/* ---- attach --------------------------------------------------------------------- */

static struct fb_ops gw_riva_ops;

static void gw_riva_attach(struct fb_info *info)
{
	struct riva_par *par = info->par;

	gw_riva_ops = *info->fbops;
	gw_riva_ops.fb_cursor = gw_riva_cursor;
	if (par->riva.Architecture == NV_ARCH_03) {
		gw_riva_ops.fb_set_par = gw_riva_set_par;
		gw_riva_ops.fb_setcolreg = gw_riva_setcolreg;
		gw_riva_ops.fb_fillrect = gw_riva_fillrect;
		gw_riva_ops.fb_imageblit = gw_riva_imageblit;
		if (gw_riva_nv3_true(info))
			info->fix.visual = FB_VISUAL_TRUECOLOR;
	}
	info->fbops = &gw_riva_ops;
}

/* the Riva 128 and the TNT family; GeForce and later go to nvidiafb */
static int gw_riva_accept(struct pci_dev *pdev)
{
	return pdev->vendor == 0x12d2 || (pdev->device & 0x0ff0) == 0x0020;
}

static const struct gw_glue gw_riva_glue = {
	.driver = "rivafb",
	.ramp = true,
	.cursor_w = MAX_CURS,
	.cursor_h = MAX_CURS,
	.cursor_shape = gw_riva_cursor_shape,
	.attach = gw_riva_attach,
	.max_pixclock_khz = gw_riva_max_pixclock,
	.accept = gw_riva_accept,
	.mono_trans = gw_riva_mono_trans,
};

static int gw_riva_glue_init(void)
{
	gwcore_glue_register(&gw_riva_glue);
	return 0;
}
gw_glue_initcall(gw_riva_glue_init);
