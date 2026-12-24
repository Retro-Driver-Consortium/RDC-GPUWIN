/*
 * GPUWIN glue for tdfxfb (3dfx Voodoo Banshee, Voodoo3, Voodoo4 and 5). Built
 * in place of upstream tdfxfb.c, which it includes unchanged. tdfxfb fills,
 * copies and draws text with the chip and has its pointer; the glue adds:
 *   - the frame buffer without the tiled part (left to the BIOS by tdfxfb);
 *   - the pointer with Windows' AND/XOR shapes, inverted pixels included;
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tdfxfb.c"
#include "../COMMON/GWVGAX.H"

static const u32 gw_tdfx_regs[] = { GW_CR(0x1a), GW_CR(0x1b) };
static const u16 gw_tdfx_mm[] = {
	LFBMEMORYCONFIG, VGAINIT0, VGAINIT1, PLLCTRL0, DACMODE, VIDSCREENSIZE, VIDDESKSTRIDE, VIDDESKSTART, HWCURPATADDR,
	VIDPROCCFG,
};

static struct gw_glue gw_tdfx_glue;
static struct fb_ops gw_tdfx_ops;

static void gw_tdfx_save(struct pci_dev *pdev)
{
	struct gw_vgax *x = gw_vgax_save(pdev, gw_tdfx_regs, ARRAY_SIZE(gw_tdfx_regs));
	void __iomem *m = x ? ioremap(pci_resource_start(pdev, 0), 0x1000) : NULL;
	int i;

	if (!m)
		return;
	for (i = 0; i < ARRAY_SIZE(gw_tdfx_mm); i++)
		x->dw[i] = readl(m + gw_tdfx_mm[i]);
	/* the tiled part of the frame buffer's window starts at its end */
	writel((x->dw[0] & ~0x1fffu) | 0x1fff, m + LFBMEMORYCONFIG);
	iounmap(m);
}

static int gw_tdfx_restore(struct fb_info *info)
{
	struct tdfx_par *par = info->par;
	struct gw_vgax *x = gw_vgax_of(to_pci_dev(info->device), false);
	int i;

	if (!x)
		return -ENODEV;
	banshee_wait_idle(info);
	for (i = 1; i < ARRAY_SIZE(gw_tdfx_mm); i++)
		tdfx_outl(par, gw_tdfx_mm[i], x->dw[i]);
	return gw_vgax_restore(to_pci_dev(info->device), gw_tdfx_regs, ARRAY_SIZE(gw_tdfx_regs)) ? 0 : -ENODEV;
}

/* 64 bits of the AND mask, 64 of the XOR mask, line by line, in the page
 * tdfxfb keeps behind the frame buffer */
static int gw_tdfx_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct tdfx_par *par = info->par;
	u8 __iomem *p = (u8 __iomem *)info->screen_base + info->fix.smem_len;
	int x, y, bpr = (w + 7) / 8;

	if (w > 64 || h > 64)
		return -EINVAL;
	for (y = 0; y < 64; y++, p += 16)
		for (x = 0; x < 8; x++) {
			bool in = y < h && x < bpr;

			writeb(in ? and_mask[y * bpr + x] : 0xff, p + x);
			writeb(in ? xor_mask[y * bpr + x] : 0x00, p + x + 8);
		}
	banshee_make_room(par, 3);
	tdfx_outl(par, HWCURPATADDR, info->fix.smem_len);
	tdfx_outl(par, HWCURC0, 0x000000);
	tdfx_outl(par, HWCURC1, 0xffffff);
	return 0;
}

static int gw_tdfx_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct tdfx_par *par = info->par;
	u32 v;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], x[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_tdfx_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {
		int px = max((int)c->image.dx - (int)c->hot.x + 63, 0), py = max((int)c->image.dy - (int)c->hot.y + 63, 0);

		banshee_make_room(par, 1);
		tdfx_outl(par, HWCURLOC, py << 16 | px);
	}
	v = tdfx_inl(par, VIDPROCCFG) & ~(VIDCFG_HWCURSOR_ENABLE | VIDCFG_CURS_X11);
	tdfx_outl(par, VIDPROCCFG, c->enable ? v | VIDCFG_HWCURSOR_ENABLE : v);
	return 0;
}

static void gw_tdfx_attach(struct fb_info *info)
{
	gw_tdfx_ops = *info->fbops;
	gw_tdfx_ops.fb_cursor = gw_tdfx_cursor;
	info->fbops = &gw_tdfx_ops;
	gw_tdfx_glue.cursor_shape = gw_tdfx_cursor_shape;
	gw_tdfx_glue.cursor_w = gw_tdfx_glue.cursor_h = 64;
}

static struct gw_glue gw_tdfx_glue = {
	.driver = "tdfxfb",
	.restore = gw_tdfx_restore,
	.save = gw_tdfx_save,
	.attach = gw_tdfx_attach,
};

static int gw_tdfx_glue_init(void)
{
	gwcore_glue_register(&gw_tdfx_glue);
	return 0;
}
gw_glue_initcall(gw_tdfx_glue_init);
