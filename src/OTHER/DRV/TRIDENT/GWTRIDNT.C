/*
 * GPUWIN glue for tridentfb (Trident TGUI 9440 to 9680, ProVidia, Cyber, 3D
 * Image, Blade). Built in place of upstream tridentfb.c, which it includes
 * unchanged. tridentfb fills and copies with the chip; the glue adds:
 *   - the VGA's graphics registers for packed pixels, which tridentfb expects
 *     from the BIOS;
 *   - the TGUIs' pointer with Windows' AND/XOR shapes;
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tridentfb.c"
#include "../COMMON/GWVGAX.H"

/* (the new mode definition registers, SR0B read last, are switched on below) */
static const u32 gw_tri_regs[] = {
	GW_SR(0x0d), GW_SR(0x0f), GW_SR(0x18), GW_SR(0x19), GW_CR(0x19), GW_CR(0x1e), GW_CR(0x20), GW_CR(0x21), GW_CR(0x25),
	GW_CR(0x27), GW_CR(0x29), GW_CR(0x2a), GW_CR(0x2b), GW_CR(0x2f), GW_CR(0x36), GW_CR(0x37), GW_CR(0x38), GW_CR(0x50),
	GW_GR(0x0e), GW_GR(0x0f), GW_GR(0x23), GW_GR(0x2f), GW_GR(0x30),
};

static struct gw_glue gw_tri_glue;
static struct fb_ops gw_tri_ops;
static u32 gw_tri_cur;                  /* the pointer's place in video memory */
static u8 gw_tri_cr39, gw_tri_dac;

static void gw_tri_unlock(void)
{
	gw_xr_in(GW_SR(0x0b));          /* "new mode" */
	gw_xr_out(GW_SR(NewMode1), 0x80);
	gw_xr_out(GW_SR(Protection), 0x92);
	gw_xr_mask(GW_CR(0x11), 0, 0x80);
}

/* the hidden RAMDAC register behind four reads of the pixel mask */
static u8 gw_tri_dac_in(void)
{
	int i;

	inb(VGA_PEL_IW);
	for (i = 0; i < 4; i++)
		inb(VGA_PEL_MSK);
	i = inb(VGA_PEL_MSK);
	inb(VGA_PEL_IW);
	return i;
}

static void gw_tri_dac_out(u8 v)
{
	int i;

	inb(VGA_PEL_IW);
	for (i = 0; i < 4; i++)
		inb(VGA_PEL_MSK);
	outb(v, VGA_PEL_MSK);
	inb(VGA_PEL_IW);
}

static void gw_tri_save(struct pci_dev *pdev)
{
	if (gw_vgax_of(pdev, false))
		return;
	gw_tri_unlock();
	gw_tri_cr39 = gw_xr_in(GW_CR(PCIReg));
	gw_tri_dac = gw_tri_dac_in();
	gw_vgax_save(pdev, gw_tri_regs, ARRAY_SIZE(gw_tri_regs));
}

static int gw_tri_restore(struct fb_info *info)
{
	struct tridentfb_par *par = info->par;
	struct gw_vgax *x;

	tridentfb_sync(info);
	disable_mmio(par);
	gw_tri_unlock();
	gw_tri_dac_out(gw_tri_dac);
	x = gw_vgax_restore(to_pci_dev(info->device), gw_tri_regs, ARRAY_SIZE(gw_tri_regs));
	gw_xr_out(GW_CR(PCIReg), gw_tri_cr39);
	return x ? 0 : -ENODEV;
}

static int gw_tri_set_par(struct fb_info *info)
{
	static const u8 gr[] = { 0, 0, 0, 0, 0, 0x40, 0x05, 0x0f, 0xff };
	struct tridentfb_par *par = info->par;
	int i, r = tridentfb_set_par(info);

	for (i = 0; i < ARRAY_SIZE(gr); i++)
		write3CE(par, i, gr[i]);
	return r;
}

/* tridentfb's palette has two pixels of 16 bits in one, fbdev's software
 * drawing (its text on the TGUIs) wants one */
static void gw_tri_imageblit(struct fb_info *info, const struct fb_image *image)
{
	struct tridentfb_par *par = info->par;
	u32 *pal = info->pseudo_palette, fg, bg;

	if (par->image_blit || image->depth != 1 || info->var.bits_per_pixel != 16) {
		tridentfb_imageblit(info, image);
		return;
	}
	fg = pal[image->fg_color];
	bg = pal[image->bg_color];
	pal[image->fg_color] &= 0xffff;
	pal[image->bg_color] &= 0xffff;
	tridentfb_imageblit(info, image);
	pal[image->fg_color] = fg;
	pal[image->bg_color] = bg;
}

/* ---- the pointer of the TGUIs: 32x32, 32 bits of the AND mask and 32 of the
 * XOR mask in turn; black and white ------------------------------------------------- */

static int gw_tri_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct tridentfb_par *par = info->par;
	u8 __iomem *p = (u8 __iomem *)info->screen_base + gw_tri_cur;
	int x, y, bpr = (w + 7) / 8;

	if (w > 32 || h > 32)
		return -EINVAL;
	tridentfb_sync(info);
	for (y = 0; y < 32; y++, p += 8)
		for (x = 0; x < 4; x++) {
			bool in = y < h && x < bpr;

			writeb(in ? and_mask[y * bpr + x] : 0xff, p + x);
			writeb(in ? xor_mask[y * bpr + x] : 0x00, p + x + 4);
		}
	write3X4(par, 0x44, gw_tri_cur >> 10);
	write3X4(par, 0x45, gw_tri_cur >> 18);
	return 0;
}

static int gw_tri_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct tridentfb_par *par = info->par;
	bool c8 = info->var.bits_per_pixel == 8;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 32 && c->image.height <= 32) {
		u8 a[32 * 4], x[32 * 4];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_tri_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {
		int px = (int)c->image.dx - (int)c->hot.x, py = (int)c->image.dy - (int)c->hot.y;
		int xo = px < 0 ? min(-px, 31) : 0, yo = py < 0 ? min(-py, 31) : 0;

		px = max(px, 0);
		py = max(py, 0);
		write3X4(par, 0x46, xo);
		write3X4(par, 0x47, yo);
		write3X4(par, 0x40, px);
		write3X4(par, 0x41, px >> 8);
		write3X4(par, 0x42, py);
		write3X4(par, 0x43, py >> 8);
	}
	if (c->enable)
		for (i = 0; i < 4; i++) {
			write3X4(par, 0x48 + i, c8 ? gw_pal_white : 0xff);
			write3X4(par, 0x4c + i, c8 ? gw_pal_black : 0x00);
		}
	write3X4(par, 0x50, c->enable ? 0x80 : 0);
	return 0;
}

static void gw_tri_attach(struct fb_info *info)
{
	struct tridentfb_par *par = info->par;

	gw_tri_ops = *info->fbops;
	gw_tri_ops.fb_set_par = gw_tri_set_par;
	gw_tri_ops.fb_imageblit = gw_tri_imageblit;
	if (par->chip_id == TGUI9440 || par->chip_id == TGUI9660 || par->chip_id == CYBER9320) {
		/* the last KB of video memory is the pointer's */
		info->fix.smem_len -= 1024;
		gw_tri_cur = info->fix.smem_len;
		gw_tri_ops.fb_cursor = gw_tri_cursor;
		gw_pal_next = gw_tri_ops.fb_setcolreg;
		gw_tri_ops.fb_setcolreg = gw_pal_setcolreg;
		gw_tri_glue.cursor_shape = gw_tri_cursor_shape;
		gw_tri_glue.cursor_w = gw_tri_glue.cursor_h = 32;
	}
	info->fbops = &gw_tri_ops;
}

static struct gw_glue gw_tri_glue = {
	.driver = "tridentfb",
	.restore = gw_tri_restore,
	.save = gw_tri_save,
	.attach = gw_tri_attach,
};

static int gw_tri_glue_init(void)
{
	gwcore_glue_register(&gw_tri_glue);
	return 0;
}
gw_glue_initcall(gw_tri_glue_init);
