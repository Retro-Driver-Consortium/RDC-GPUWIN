/*
 * GPUWIN glue for savagefb (S3 Savage3D, Savage/MX and /IX, Savage4,
 * ProSavage, Twister, SuperSavage, Savage2000). Built in place of upstream
 * savagefb_driver.c, which it includes unchanged. savagefb fills, copies and
 * draws text with the chip's command stream; the glue adds:
 *   - the chip's pointer with Windows' AND/XOR shapes, inverted pixels too;
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "savagefb_driver.c"
#include "../COMMON/GWVGAX.H"

static const u32 gw_sav_regs[] = {
	GW_SR(0x0e), GW_SR(0x0f), GW_SR(0x10), GW_SR(0x11), GW_SR(0x12), GW_SR(0x13), GW_SR(0x29), GW_SR(0x15), GW_SR(0x30),
	GW_SR(0x18), GW_SR(0x0d),
	GW_CR(0x31), GW_CR(0x32), GW_CR(0x33), GW_CR(0x34), GW_CR(0x3a), GW_CR(0x3b), GW_CR(0x3c), GW_CR(0x40), GW_CR(0x42),
	GW_CR(0x43), GW_CR(0x45), GW_CR(0x50), GW_CR(0x51), GW_CR(0x53), GW_CR(0x55), GW_CR(0x58), GW_CR(0x5d), GW_CR(0x5e),
	GW_CR(0x60), GW_CR(0x65), GW_CR(0x66), GW_CR(0x67), GW_CR(0x68), GW_CR(0x69), GW_CR(0x6f), GW_CR(0x86), GW_CR(0x88),
	GW_CR(0x90), GW_CR(0x91), GW_CR(0xb0),
};

static struct gw_glue gw_sav_glue;
static struct fb_ops gw_sav_ops;
static u32 gw_sav_cur;                  /* the pointer's shape in the video memory */

static void gw_sav_unlock(void)
{
	gw_xr_out(GW_CR(0x38), 0x48);
	gw_xr_out(GW_CR(0x39), 0xa5);
	gw_xr_out(GW_SR(0x08), 0x06);
}

static void gw_sav_save(struct pci_dev *pdev)
{
	gw_sav_unlock();
	gw_vgax_save(pdev, gw_sav_regs, ARRAY_SIZE(gw_sav_regs));
}

static int gw_sav_restore(struct fb_info *info)
{
	savagefb_sync(info);
	gw_sav_unlock();
	return gw_vgax_restore(to_pci_dev(info->device), gw_sav_regs, ARRAY_SIZE(gw_sav_regs)) ? 0 : -ENODEV;
}

static int gw_sav_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	u8 __iomem *p = (u8 __iomem *)info->screen_base + gw_sav_cur;
	int x, y, bpr = (w + 7) / 8;

	if (w > 64 || h > 64)
		return -EINVAL;
	savagefb_sync(info);
	for (y = 0; y < 64; y++, p += 16)       /* 16 bits of the AND mask, 16 of the XOR mask, in turn */
		for (x = 0; x < 8; x++) {
			bool in = y < h && x < bpr;
			u8 __iomem *d = p + (x & ~1) * 2 + (x & 1);

			writeb(in ? and_mask[y * bpr + x] : 0xff, d);
			writeb(in ? xor_mask[y * bpr + x] : 0x00, d + 2);
		}
	return 0;
}

static int gw_sav_cursor(struct fb_info *info, struct fb_cursor *c)
{
	int x, y, xo = 0, yo = 0, i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], m[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			m[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_sav_cursor_shape(info, c->image.width, c->image.height, a, m);
	}
	gw_xr_mask(GW_CR(0x55), 0, 0x10);       /* Windows' meaning of the two masks */
	gw_xr_in(GW_CR(0x45));                  /* the colours' byte counters start again */
	for (i = 0; i < 4; i++)
		gw_xr_out(GW_CR(0x4a), 0xff);
	gw_xr_in(GW_CR(0x45));
	for (i = 0; i < 4; i++)
		gw_xr_out(GW_CR(0x4b), 0x00);
	gw_xr_out(GW_CR(0x4c), gw_sav_cur >> 18);
	gw_xr_out(GW_CR(0x4d), gw_sav_cur >> 10);
	if (c->set & FB_CUR_SETPOS) {
		x = (int)c->image.dx - (int)c->hot.x;
		y = (int)c->image.dy - (int)c->hot.y;
		if (x < 0) {
			xo = min(-x, 63);
			x = 0;
		}
		if (y < 0) {
			yo = min(-y, 63);
			y = 0;
		}
		gw_xr_out(GW_CR(0x46), x >> 8);
		gw_xr_out(GW_CR(0x47), x);
		gw_xr_out(GW_CR(0x49), y);
		gw_xr_out(GW_CR(0x4e), xo);
		gw_xr_out(GW_CR(0x4f), yo);
		gw_xr_out(GW_CR(0x48), y >> 8);         /* the place is taken over with this one */
	}
	gw_xr_mask(GW_CR(0x45), !!c->enable, 1);
	return 0;
}

static void gw_sav_attach(struct fb_info *info)
{
	gw_sav_ops = *info->fbops;
	gw_sav_ops.fb_cursor = gw_sav_cursor;
	info->fbops = &gw_sav_ops;
	/* the last KB before the command buffer is the pointer's */
	info->fix.smem_len -= 4096;
	gw_sav_cur = info->fix.smem_len;
	gw_sav_glue.cursor_shape = gw_sav_cursor_shape;
	gw_sav_glue.cursor_w = gw_sav_glue.cursor_h = 64;
}

static struct gw_glue gw_sav_glue = {
	.driver = "savagefb",
	.restore = gw_sav_restore,
	.save = gw_sav_save,
	.attach = gw_sav_attach,
};

static int gw_sav_glue_init(void)
{
	gwcore_glue_register(&gw_sav_glue);
	return 0;
}
gw_glue_initcall(gw_sav_glue_init);
