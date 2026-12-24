/*
 * GPUWIN glue for pm3fb (3Dlabs Permedia3). Built in place of upstream
 * pm3fb.c, which it includes unchanged. pm3fb fills, copies and draws text
 * with the chip; the glue adds the RAMDAC's pointer with Windows' AND/XOR
 * shapes, inverted pixels too, a no to 24 bits a pixel, and the way back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "pm3fb.c"
#include "../COMMON/GWVGAX.H"

static struct gw_glue gw_pm3_glue;
static struct fb_ops gw_pm3_ops;

static const u16 gw_pm3_mm[] = { PM3VideoControl, PM3ScreenBase, PM3ScreenStride, PM3VClkCtl, PM3ChipConfig };
static const u16 gw_pm3_dac[] = { PM3RD_MiscControl, PM3RD_SyncControl, PM3RD_DACControl, PM3RD_PixelSize, PM3RD_ColorFormat };

static void gw_pm3_save(struct pci_dev *pdev)
{
	struct pm3_par p = { 0 };
	struct gw_vgax *x = gw_vgax_save(pdev, NULL, 0);
	int i;

	p.v_regs = x ? ioremap(pci_resource_start(pdev, 0), PM3_REGS_SIZE) : NULL;
	if (!p.v_regs)
		return;
	for (i = 0; i < ARRAY_SIZE(gw_pm3_mm); i++)
		x->dw[i] = PM3_READ_REG(&p, gw_pm3_mm[i]);
	for (i = 0; i < ARRAY_SIZE(gw_pm3_dac); i++) {
		PM3_WRITE_REG(&p, PM3RD_IndexHigh, 0);
		PM3_WRITE_REG(&p, PM3RD_IndexLow, gw_pm3_dac[i]);
		mb();
		x->dw[8 + i] = PM3_READ_REG(&p, PM3RD_IndexedData);
	}
	iounmap(p.v_regs);
}

static int gw_pm3_restore(struct fb_info *info)
{
	struct pm3_par *par = info->par;
	struct gw_vgax *x = gw_vgax_of(to_pci_dev(info->device), false);
	int i;

	if (!x)
		return -ENODEV;
	pm3fb_sync(info);
	for (i = 0; i < ARRAY_SIZE(gw_pm3_dac); i++)
		PM3_WRITE_DAC_REG(par, gw_pm3_dac[i], x->dw[8 + i]);
	PM3_WRITE_DAC_REG(par, PM3RD_CursorMode, 0);
	PM3_WAIT(par, ARRAY_SIZE(gw_pm3_mm));
	for (i = 0; i < ARRAY_SIZE(gw_pm3_mm); i++)
		PM3_WRITE_REG(par, gw_pm3_mm[i], x->dw[i]);
	return gw_vgax_restore(to_pci_dev(info->device), NULL, 0) ? 0 : -ENODEV;
}

static int gw_pm3_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct pm3_par *par = info->par;
	int x, y, k, bpr = (w + 7) / 8, pos = PM3RD_CursorPattern(0);

	if (w > 64 || h > 64)
		return -EINVAL;
	for (y = 0; y < 64; y++)                /* four pixels a byte: the AND bit above the XOR bit */
		for (x = 0; x < 8; x++) {
			bool in = y < h && x < bpr;
			u8 a = in ? and_mask[y * bpr + x] : 0xff, b = in ? xor_mask[y * bpr + x] : 0;

			for (k = 4; k >= 0; k -= 4, pos++)
				PM3_WRITE_DAC_REG(par, pos, cursor_bits_lookup[b >> k & 15] | cursor_bits_lookup[a >> k & 15] << 1);
		}
	for (x = 0; x < 3; x++) {               /* pm3fb's places of the two colours */
		PM3_WRITE_DAC_REG(par, PM3RD_CursorPalette(39 + x), 0xff);
		PM3_WRITE_DAC_REG(par, PM3RD_CursorPalette(42 + x), 0x00);
	}
	return 0;
}

static int gw_pm3_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct pm3_par *par = info->par;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], m[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			m[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_pm3_cursor_shape(info, c->image.width, c->image.height, a, m);
	}
	if (c->set & FB_CUR_SETPOS) {
		int x = (int)c->image.dx - (int)c->hot.x, y = (int)c->image.dy - (int)c->hot.y;

		PM3_WRITE_DAC_REG(par, PM3RD_CursorHotSpotX, x < 0 ? min(-x, 63) : 0);
		PM3_WRITE_DAC_REG(par, PM3RD_CursorHotSpotY, y < 0 ? min(-y, 63) : 0);
		x = max(x, 0);
		y = max(y, 0);
		PM3_WRITE_DAC_REG(par, PM3RD_CursorXLow, x & 0xff);
		PM3_WRITE_DAC_REG(par, PM3RD_CursorXHigh, x >> 8 & 0xf);
		PM3_WRITE_DAC_REG(par, PM3RD_CursorYLow, y & 0xff);
		PM3_WRITE_DAC_REG(par, PM3RD_CursorYHigh, y >> 8 & 0xf);
	}
	PM3_WRITE_DAC_REG(par, PM3RD_CursorMode, PM3RD_CursorMode_TYPE_MS | (c->enable ? PM3RD_CursorMode_CURSOR_ENABLE : 0));
	return 0;
}

/* pm3fb looks at the depth only when the colour fields do not add up to it */
static int gw_pm3_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	if (var->bits_per_pixel != 8 && var->bits_per_pixel != 16 && var->bits_per_pixel != 32)
		return -EINVAL;
	return pm3fb_check_var(var, info);
}

static void gw_pm3_attach(struct fb_info *info)
{
	gw_pm3_ops = *info->fbops;
	gw_pm3_ops.fb_cursor = gw_pm3_cursor;
	gw_pm3_ops.fb_check_var = gw_pm3_check_var;
	info->fbops = &gw_pm3_ops;
	gw_pm3_glue.cursor_shape = gw_pm3_cursor_shape;
	gw_pm3_glue.cursor_w = gw_pm3_glue.cursor_h = 64;
}

static struct gw_glue gw_pm3_glue = {
	.driver = "pm3fb",
	.restore = gw_pm3_restore,
	.save = gw_pm3_save,
	.attach = gw_pm3_attach,
};

static int gw_pm3_glue_init(void)
{
	gwcore_glue_register(&gw_pm3_glue);
	return 0;
}
gw_glue_initcall(gw_pm3_glue_init);
