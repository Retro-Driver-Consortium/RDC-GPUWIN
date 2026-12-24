/*
 * GPUWIN glue for cirrusfb (Cirrus Logic GD5430 to GD5480, Laguna). Built in
 * place of upstream cirrusfb.c, which it includes unchanged. cirrusfb fills,
 * copies and draws text with the chip; the glue adds:
 *   - the GD5480's real memory size (cirrusfb takes its window's 32 MB);
 *   - the chip's pointer with Windows' AND/XOR shapes (GD543x to GD5480);
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cirrusfb.c"
#include "../COMMON/GWVGAX.H"

static const u32 gw_cir_regs[] = {
	GW_SR(0x07), GW_SR(0x0b), GW_SR(0x0c), GW_SR(0x0d), GW_SR(0x0e), GW_SR(0x0f), GW_SR(0x12), GW_SR(0x13), GW_SR(0x16),
	GW_SR(0x17), GW_SR(0x18), GW_SR(0x1b), GW_SR(0x1c), GW_SR(0x1d), GW_SR(0x1e), GW_SR(0x1f),
	GW_CR(0x19), GW_CR(0x1a), GW_CR(0x1b), GW_CR(0x1d), GW_GR(0x09), GW_GR(0x0a), GW_GR(0x0b), GW_GR(0x0e), GW_GR(0x31),
};

static struct gw_glue gw_cir_glue;
static struct fb_ops gw_cir_ops;
static u32 gw_cir_vram;

static u8 gw_cir_hdr_in(void)           /* the hidden RAMDAC register */
{
	int i;
	u8 v;

	outb(0xff, VGA_PEL_MSK);
	for (i = 0; i < 4; i++)
		inb(VGA_PEL_MSK);
	v = inb(VGA_PEL_MSK);
	inb(VGA_PEL_IW);
	return v;
}

static void gw_cir_hdr_out(u8 v)
{
	int i;

	outb(0xff, VGA_PEL_MSK);
	for (i = 0; i < 4; i++)
		inb(VGA_PEL_MSK);
	outb(v, VGA_PEL_MSK);
	inb(VGA_PEL_IW);
}

static void gw_cir_save(struct pci_dev *pdev)
{
	struct gw_vgax *x;

	gw_xr_out(GW_SR(0x06), 0x12);   /* the extended registers */
	x = gw_vgax_save(pdev, gw_cir_regs, ARRAY_SIZE(gw_cir_regs));
	if (x)
		x->dw[0] = gw_cir_hdr_in();
}

static int gw_cir_restore(struct fb_info *info)
{
	struct gw_vgax *x = gw_vgax_of(to_pci_dev(info->device), false);

	if (!x)
		return -ENODEV;
	cirrusfb_sync(info);
	gw_xr_out(GW_SR(0x06), 0x12);
	gw_cir_hdr_out(x->dw[0]);
	return gw_vgax_restore(to_pci_dev(info->device), gw_cir_regs, ARRAY_SIZE(gw_cir_regs)) ? 0 : -ENODEV;
}

/* ---- the pointer: 64x64 in the last 16 KB; a line is 8 bytes of plane 0 and 8 of
 * plane 1: 0 and 1 the inverted pixel, 1 and 0 the background, 1 and 1 the foreground
 * colour, 0 and 0 nothing (plane 1, plane 0) ------------------------------------------ */

static int gw_cir_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct cirrusfb_info *cinfo = info->par;
	u8 __iomem *p = (u8 __iomem *)info->screen_base + gw_cir_vram - 0x4000;
	int x, y, i, bpr = (w + 7) / 8;
	u8 sr12;

	if (w > 64 || h > 64)
		return -EINVAL;
	cirrusfb_sync(info);
	for (y = 0; y < 64; y++, p += 16)
		for (x = 0; x < 8; x++) {
			bool in = y < h && x < bpr;

			writeb(in ? xor_mask[y * bpr + x] : 0, p + x);
			writeb(in ? ~and_mask[y * bpr + x] : 0, p + x + 8);
		}
	/* colours 0 and 15 of the pointer's own palette */
	sr12 = vga_rseq(cinfo->regbase, CL_SEQR12);
	vga_wseq(cinfo->regbase, CL_SEQR12, sr12 | 0x02);
	WGen(cinfo, VGA_PEL_IW, 0);
	for (i = 0; i < 3; i++)
		WGen(cinfo, VGA_PEL_D, 0);
	WGen(cinfo, VGA_PEL_IW, 15);
	for (i = 0; i < 3; i++)
		WGen(cinfo, VGA_PEL_D, 0xff);
	vga_wseq(cinfo->regbase, CL_SEQR12, sr12 & ~0x02);
	vga_wseq(cinfo->regbase, CL_SEQR13, 0);
	return 0;
}

static int gw_cir_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct cirrusfb_info *cinfo = info->par;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], x[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_cir_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {
		/* (no part of it left of or above the screen: Windows' own is drawn there
		 * from the shape's corner on, a pixel or two away at most) */
		int px = max((int)c->image.dx - (int)c->hot.x, 0), py = max((int)c->image.dy - (int)c->hot.y, 0);

		vga_wseq(cinfo->regbase, 0x10 | (px & 7) << 5, px >> 3);
		vga_wseq(cinfo->regbase, 0x11 | (py & 7) << 5, py >> 3);
	}
	vga_wseq(cinfo->regbase, CL_SEQR12, c->enable ? 0x05 : 0x04);
	return 0;
}

static void gw_cir_attach(struct fb_info *info)
{
	struct cirrusfb_info *cinfo = info->par;

	if (cinfo->btype == BT_GD5480) {
		info->screen_size = cirrusfb_get_memsize(info, cinfo->regbase);
		info->fix.smem_len = info->screen_size;
	}
	if (is_laguna(cinfo))
		return;
	gw_cir_vram = info->screen_size;
	info->screen_size -= 0x4000;            /* the pointer's */
	info->fix.smem_len = info->screen_size;
	gw_cir_ops = *info->fbops;
	gw_cir_ops.fb_cursor = gw_cir_cursor;
	info->fbops = &gw_cir_ops;
	gw_cir_glue.cursor_shape = gw_cir_cursor_shape;
	gw_cir_glue.cursor_w = gw_cir_glue.cursor_h = 64;
}

static struct gw_glue gw_cir_glue = {
	.driver = "cirrusfb",
	.restore = gw_cir_restore,
	.save = gw_cir_save,
	.attach = gw_cir_attach,
};

static int gw_cir_glue_init(void)
{
	gwcore_glue_register(&gw_cir_glue);
	return 0;
}
gw_glue_initcall(gw_cir_glue_init);
