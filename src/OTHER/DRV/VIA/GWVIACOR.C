/*
 * GPUWIN glue for viafb (VIA UniChrome, UniChrome Pro, Chrome9), built in place
 * of upstream via-core.c, which it includes unchanged. viafb sets modes, fills,
 * copies and draws text with the chip; the glue adds the way back to VGA text
 * and forth and the chip's pointer with its AND and XOR planes (viafb fills one
 * plane, one byte a word), and gives the chip pictures of one bit in pieces,
 * because viafb reads eight times their length. The GPIO lines are for the OLPC
 * computer and cameras: no driver of them here.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "via-core.c"
#include "../COMMON/GWVGAX.H"

int viafb_gpio_init(void)
{
	return 0;
}

void viafb_gpio_exit(void)
{
}

static const u32 gw_via_regs[] = {
	GW_SR(0x15), GW_SR(0x16), GW_SR(0x17), GW_SR(0x18), GW_SR(0x19), GW_SR(0x1a), GW_SR(0x1b), GW_SR(0x1c), GW_SR(0x1d),
	GW_SR(0x1e), GW_SR(0x22), GW_SR(0x2a), GW_SR(0x2d), GW_SR(0x2e), GW_SR(0x3f), GW_SR(0x44), GW_SR(0x45), GW_SR(0x46),
	GW_SR(0x47), GW_SR(0x48), GW_SR(0x49), GW_SR(0x4a), GW_SR(0x4b), GW_SR(0x4c),
	GW_CR(0x32), GW_CR(0x33), GW_CR(0x34), GW_CR(0x35), GW_CR(0x36), GW_CR(0x37), GW_CR(0x45), GW_CR(0x48), GW_CR(0x6a),
	GW_CR(0x6b), GW_CR(0x6c), GW_CR(0x79), GW_CR(0x88), GW_CR(0x91), GW_CR(0x99), GW_CR(0x9b), GW_CR(0xd2), GW_CR(0xd3),
	GW_CR(0xf3), GW_CR(0xfd),
};

static struct fb_ops gw_via_ops;
static void (*gw_via_draw)(struct fb_info *info, const struct fb_image *image);
static int (*gw_via_pan0)(struct fb_var_screeninfo *var, struct fb_info *info);
static struct gw_glue gw_via_glue;

static void gw_via_save(struct pci_dev *pdev)
{
	gw_xr_mask(GW_SR(0x10), 0x01, 0x01);
	gw_xr_mask(GW_CR(0x47), 0x00, 0x01);
	gw_vgax_save(pdev, gw_via_regs, ARRAY_SIZE(gw_via_regs));
}

static int gw_via_restore(struct fb_info *info)
{
	if (info->fbops->fb_sync)
		info->fbops->fb_sync(info);
	if (global_dev.engine_mmio)
		viafb_show_hw_cursor(info, HW_Cursor_OFF);
	gw_xr_mask(GW_SR(0x10), 0x01, 0x01);
	gw_xr_mask(GW_CR(0x47), 0x00, 0x01);
	if (!gw_vgax_restore(to_pci_dev(info->device), gw_via_regs, ARRAY_SIZE(gw_via_regs)))
		return -ENODEV;
	gw_xr_mask(GW_SR(0x40), 0x07, 0x07);    /* the clocks start again */
	gw_xr_mask(GW_SR(0x40), 0x00, 0x07);
	return 0;
}

/* one bit a pixel: in rows whose bits times eight fit a buffer of our own */
static void gw_via_imageblit(struct fb_info *info, const struct fb_image *image)
{
	static u32 buf[2048];
	struct fb_image part = *image;
	u32 bpr = (image->width + 7) / 8, y, n;

	if (image->depth != 1 || !image->width) {
		gw_via_draw(info, image);
		return;
	}
	if ((image->width & 7) || image->width > sizeof(buf) || image->dx + image->width > info->var.xres_virtual) {
		if (info->fbops->fb_sync)
			info->fbops->fb_sync(info);
		cfb_imageblit(info, image);
		return;
	}
	for (y = 0; y < image->height; y += n) {
		n = min_t(u32, sizeof(buf) / image->width, image->height - y);
		memcpy(buf, image->data + y * bpr, n * bpr);
		part.data = (const char *)buf;
		part.dy = image->dy + y;
		part.height = n;
		gw_via_draw(info, &part);
	}
}

static int gw_via_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct viafb_par *par = info->par;
	u8 __iomem *p = (u8 __iomem *)info->screen_base + par->shared->cursor_vram_addr;
	void __iomem *mmio = global_dev.engine_mmio;
	u32 white = par->shared->chip_info.gfx_chip_name >= UNICHROME_CX700 &&
		par->shared->chip_info.gfx_chip_name != UNICHROME_CN750 &&
		par->shared->chip_info.gfx_chip_name != UNICHROME_K8M890 &&
		par->shared->chip_info.gfx_chip_name != UNICHROME_P4M890 &&
		par->shared->chip_info.gfx_chip_name != UNICHROME_P4M900 ? 0x3fffffff : 0xffffff;
	int bpr = (w + 7) / 8, x, y;

	if (w > 64 || h > 64)
		return -EINVAL;
	for (y = 0; y < 64; y++, p += 16)
		for (x = 0; x < 8; x++) {
			bool in = y < h && x < bpr;

			writeb(in ? xor_mask[y * bpr + x] : 0x00, p + x);
			writeb(in ? and_mask[y * bpr + x] : 0xff, p + x + 8);
		}
	writel(0, mmio + VIA_REG_CURSOR_BG);
	writel(white, mmio + VIA_REG_CURSOR_FG);
	return 0;
}

static int gw_via_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct viafb_par *par = info->par;
	void __iomem *mmio = global_dev.engine_mmio;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], x[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_via_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {
		int px = (int)c->image.dx - (int)c->hot.x, py = (int)c->image.dy - (int)c->hot.y;

		/* above or left of the screen: the picture's own origin moves */
		writel((px < 0 ? min(-px, 63) : 0) << 16 | (py < 0 ? min(-py, 63) : 0), mmio + VIA_REG_CURSOR_ORG);
		writel((u32)max(px, 0) << 16 | max(py, 0), mmio + VIA_REG_CURSOR_POS);
	}
	writel(par->shared->cursor_vram_addr | (c->enable ? 1 : 0), mmio + VIA_REG_CURSOR_MODE);
	return 0;
}

/* the first display's start counts in units of two bytes (as vt8623fb of the
 * same chip has it); viafb writes bytes */
static int gw_via_pan(struct fb_var_screeninfo *var, struct fb_info *info)
{
	struct viafb_par *par = info->par;
	int r = gw_via_pan0(var, info);

	if (!r)
		via_set_primary_address((par->vram_addr + var->yoffset * info->fix.line_length +
					 var->xoffset * info->var.bits_per_pixel / 8) >> 1);
	return r;
}

static void gw_via_attach(struct fb_info *info)
{
	gw_via_ops = *info->fbops;
	gw_via_pan0 = gw_via_ops.fb_pan_display;
	gw_via_ops.fb_pan_display = gw_via_pan;
	info->fbops = &gw_via_ops;
	if (info->flags & FBINFO_HWACCEL_DISABLED || !global_dev.engine_mmio)
		return;
	gw_via_draw = gw_via_ops.fb_imageblit;
	gw_via_ops.fb_imageblit = gw_via_imageblit;
	gw_via_ops.fb_cursor = gw_via_cursor;
	gw_via_glue.cursor_shape = gw_via_cursor_shape;
	gw_via_glue.cursor_w = gw_via_glue.cursor_h = 64;
}

static struct gw_glue gw_via_glue = {
	.driver = "viafb", .save = gw_via_save, .restore = gw_via_restore, .attach = gw_via_attach,
};

static int gw_via_glue_init(void)
{
	gwcore_glue_register(&gw_via_glue);
	return 0;
}
gw_glue_initcall(gw_via_glue_init);
