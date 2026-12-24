/*
 * GPUWIN glue for pm2fb (3Dlabs Permedia2 and 2V, TI TVP4020). Built in place
 * of upstream pm2fb.c, which it includes unchanged. pm2fb fills, copies and
 * draws text with the chip; the glue adds:
 *   - the RAMDAC's pointer with Windows' AND/XOR shapes, inverted pixels too;
 *   - the processor's drawing for widths the chip has no "partial products"
 *     of (1440 for one), and a no to widths that are not a multiple of 32,
 *     where pm2fb's picture and its drawing disagree about the line;
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "pm2fb.c"
#include "../COMMON/GWVGAX.H"

static struct gw_glue gw_pm2_glue;
static struct fb_ops gw_pm2_ops;

static const u16 gw_pm2_mm[] = { PM2R_VIDEO_CONTROL, PM2R_SCREEN_BASE, PM2R_SCREEN_STRIDE, PM2R_CHIP_CONFIG };
static const u16 gw_pm2_dac[] = { PM2I_RD_COLOR_MODE, PM2I_RD_MODE_CONTROL, PM2I_RD_MISC_CONTROL, PM2I_RD_COLOR_KEY_CONTROL,
				  PM2I_RD_CURSOR_CONTROL };
static const u16 gw_pm2v_dac[] = { PM2VI_RD_MISC_CONTROL, PM2VI_RD_SYNC_CONTROL, PM2VI_RD_DAC_CONTROL, PM2VI_RD_PIXEL_SIZE,
				   PM2VI_RD_COLOR_FORMAT };

static void gw_pm2_save(struct pci_dev *pdev)
{
	struct pm2fb_par p = { .type = pdev->device == PCI_DEVICE_ID_3DLABS_PERMEDIA2V ? PM2_TYPE_PERMEDIA2V : PM2_TYPE_PERMEDIA2 };
	struct gw_vgax *x = gw_vgax_save(pdev, NULL, 0);
	int i;

	p.v_regs = x ? ioremap(pci_resource_start(pdev, 0), PM2_REGS_SIZE) : NULL;
	if (!p.v_regs)
		return;
	for (i = 0; i < ARRAY_SIZE(gw_pm2_mm); i++)
		x->dw[i] = pm2_RD(&p, gw_pm2_mm[i]);
	for (i = 0; i < 5; i++)
		if (p.type == PM2_TYPE_PERMEDIA2V) {
			pm2_WR(&p, PM2VR_RD_INDEX_HIGH, 0);
			x->dw[8 + i] = pm2v_RDAC_RD(&p, gw_pm2v_dac[i]);
		} else {
			x->dw[8 + i] = pm2_RDAC_RD(&p, gw_pm2_dac[i]);
		}
	iounmap(p.v_regs);
}

static int gw_pm2_restore(struct fb_info *info)
{
	struct pm2fb_par *par = info->par;
	struct gw_vgax *x = gw_vgax_of(to_pci_dev(info->device), false);
	int i;

	if (!x)
		return -ENODEV;
	pm2fb_sync(info);
	WAIT_FIFO(par, 16);
	for (i = 0; i < 5; i++)
		if (par->type == PM2_TYPE_PERMEDIA2V)
			pm2v_RDAC_WR(par, gw_pm2v_dac[i], x->dw[8 + i]);
		else
			pm2_RDAC_WR(par, gw_pm2_dac[i], x->dw[8 + i]);
	WAIT_FIFO(par, ARRAY_SIZE(gw_pm2_mm));
	for (i = 0; i < ARRAY_SIZE(gw_pm2_mm); i++)
		pm2_WR(par, gw_pm2_mm[i], x->dw[i]);
	return gw_vgax_restore(to_pci_dev(info->device), NULL, 0) ? 0 : -ENODEV;
}

static int gw_pm2_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	return var->xres & 31 ? -EINVAL : pm2fb_check_var(var, info);
}

static int gw_pm2_set_par(struct fb_info *info)
{
	if (partprod(info->var.xres)) {
		info->flags &= ~FBINFO_HWACCEL_DISABLED;
		info->pixmap.scan_align = 4;
	} else {
		info->flags |= FBINFO_HWACCEL_DISABLED;
		info->pixmap.scan_align = 1;
	}
	return pm2fb_set_par(info);
}

static int gw_pm2_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct pm2fb_par *par = info->par;
	int plane, x, y, k, bpr = (w + 7) / 8, pos = PM2VI_RD_CURSOR_PATTERN;

	if (w > 64 || h > 64)
		return -EINVAL;
	if (par->type == PM2_TYPE_PERMEDIA2V) {         /* four pixels a byte: the AND bit above the XOR bit */
		for (y = 0; y < 64; y++) {
			WAIT_FIFO(par, 1);
			pm2_WR(par, PM2VR_RD_INDEX_HIGH, pos >> 8);
			for (x = 0; x < 8; x++) {
				bool in = y < h && x < bpr;
				u8 a = in ? and_mask[y * bpr + x] : 0xff, b = in ? xor_mask[y * bpr + x] : 0;

				WAIT_FIFO(par, 4);
				for (k = 4; k >= 0; k -= 4)
					pm2v_RDAC_WR(par, pos++, cursor_bits_lookup[b >> k & 15] |
						     cursor_bits_lookup[a >> k & 15] << 1);
			}
		}
		for (x = 0; x < 6; x++) {
			WAIT_FIFO(par, 3);
			pm2_WR(par, PM2VR_RD_INDEX_HIGH, PM2VI_RD_CURSOR_PALETTE >> 8);
			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_PALETTE + x, x < 3 ? 0x00 : 0xff);
		}
		WAIT_FIFO(par, 1);
		pm2_WR(par, PM2VR_RD_INDEX_HIGH, 0);
		return 0;
	}
	WAIT_FIFO(par, 8);
	pm2_RDAC_WR(par, PM2I_RD_CURSOR_CONTROL, 0x40); /* 64x64, off, the first of its bytes */
	pm2_WR(par, PM2R_RD_CURSOR_COLOR_ADDRESS, 1);
	for (x = 0; x < 6; x++) {
		WAIT_FIFO(par, 1);
		pm2_WR(par, PM2R_RD_CURSOR_COLOR_DATA, x < 3 ? 0x00 : 0xff);
	}
	WAIT_FIFO(par, 1);
	pm2_WR(par, PM2R_RD_PALETTE_WRITE_ADDRESS, 0);
	for (plane = 0; plane < 2; plane++)             /* the XOR mask, then the AND mask */
		for (y = 0; y < 64; y++) {
			WAIT_FIFO(par, 8);
			for (x = 0; x < 8; x++) {
				bool in = y < h && x < bpr;

				if (plane)
					pm2_WR(par, PM2R_RD_CURSOR_DATA, in ? and_mask[y * bpr + x] : 0xff);
				else
					pm2_WR(par, PM2R_RD_CURSOR_DATA, in ? xor_mask[y * bpr + x] : 0x00);
			}
		}
	return 0;
}

static int gw_pm2_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct pm2fb_par *par = info->par;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], m[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			m[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_pm2_cursor_shape(info, c->image.width, c->image.height, a, m);
	}
	WAIT_FIFO(par, 12);
	if (par->type == PM2_TYPE_PERMEDIA2V) {
		pm2_WR(par, PM2VR_RD_INDEX_HIGH, 0);
		if (c->set & FB_CUR_SETPOS) {
			int x = (int)c->image.dx - (int)c->hot.x, y = (int)c->image.dy - (int)c->hot.y;

			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_X_HOT, x < 0 ? min(-x, 63) : 0);
			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_Y_HOT, y < 0 ? min(-y, 63) : 0);
			x = max(x, 0);
			y = max(y, 0);
			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_X_LOW, x & 0xff);
			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_X_HIGH, x >> 8 & 0xf);
			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_Y_LOW, y & 0xff);
			WAIT_FIFO(par, 4);
			pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_Y_HIGH, y >> 8 & 0xf);
		}
		pm2v_RDAC_WR(par, PM2VI_RD_CURSOR_MODE, c->enable ? PM2F_CURSORMODE_CURSOR_ENABLE : 0);
		return 0;
	}
	if (c->set & FB_CUR_SETPOS) {
		int x = max((int)c->image.dx - (int)c->hot.x + 63, 0), y = max((int)c->image.dy - (int)c->hot.y + 63, 0);

		pm2_WR(par, PM2R_RD_CURSOR_X_LSB, x & 0xff);
		pm2_WR(par, PM2R_RD_CURSOR_X_MSB, x >> 8 & 0x7);
		pm2_WR(par, PM2R_RD_CURSOR_Y_LSB, y & 0xff);
		pm2_WR(par, PM2R_RD_CURSOR_Y_MSB, y >> 8 & 0x7);
	}
	pm2_RDAC_WR(par, PM2I_RD_CURSOR_CONTROL, c->enable ? 0x42 : 0x40);      /* 2: Windows' meaning of the masks */
	return 0;
}

static void gw_pm2_attach(struct fb_info *info)
{
	gw_pm2_ops = *info->fbops;
	gw_pm2_ops.fb_check_var = gw_pm2_check_var;
	gw_pm2_ops.fb_set_par = gw_pm2_set_par;
	gw_pm2_ops.fb_cursor = gw_pm2_cursor;
	info->fbops = &gw_pm2_ops;
	gw_pm2_glue.cursor_shape = gw_pm2_cursor_shape;
	gw_pm2_glue.cursor_w = gw_pm2_glue.cursor_h = 64;
}

static struct gw_glue gw_pm2_glue = {
	.driver = "pm2fb",
	.restore = gw_pm2_restore,
	.save = gw_pm2_save,
	.attach = gw_pm2_attach,
};

static int gw_pm2_glue_init(void)
{
	gwcore_glue_register(&gw_pm2_glue);
	return 0;
}
gw_glue_initcall(gw_pm2_glue_init);
