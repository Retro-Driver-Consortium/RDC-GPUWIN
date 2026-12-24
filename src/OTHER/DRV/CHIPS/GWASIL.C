/*
 * GPUWIN glue for asiliantfb (Asiliant, earlier Chips & Technologies, 69000).
 * Built in place of upstream asiliantfb.c, which it includes unchanged.
 * asiliantfb sets modes and draws with the processor; the glue adds:
 *   - only modes the chip has: 8, 16 and 24 bits that fit in its 2 MB;
 *   - the VGA's graphics registers for packed pixels;
 *   - fills and copies with the chip's drawing engine;
 *   - the chip's pointer with Windows' AND/XOR shapes;
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "asiliantfb.c"
#include "../COMMON/GWVGAX.H"

#define GW_XRX(i) GW_XR(0x3d6, i)
#define GW_FR(i) GW_XR(0x3d0, i)

static const u32 gw_asi_regs[] = {
	GW_XRX(0x09), GW_XRX(0x0a), GW_XRX(0x0b), GW_XRX(0x0e), GW_XRX(0x20), GW_XRX(0x40), GW_XRX(0x80), GW_XRX(0x81),
	GW_XRX(0x82), GW_XRX(0xa0), GW_XRX(0xc4), GW_XRX(0xc5), GW_XRX(0xc7), GW_XRX(0xd0), GW_XRX(0xd1),
	GW_FR(0x01), GW_FR(0x03), GW_FR(0x08), GW_FR(0x0a), GW_FR(0x0b), GW_FR(0x10), GW_FR(0x11), GW_FR(0x12), GW_FR(0x13),
	GW_FR(0x16), GW_FR(0x17), GW_FR(0x18), GW_FR(0x1a), GW_FR(0x1e), GW_FR(0x20), GW_FR(0x21), GW_FR(0x22), GW_FR(0x23),
	GW_FR(0x24), GW_FR(0x25), GW_FR(0x26), GW_FR(0x27), GW_FR(0x30), GW_FR(0x31), GW_FR(0x32), GW_FR(0x33), GW_FR(0x34),
	GW_FR(0x35), GW_FR(0x36), GW_FR(0x37), GW_FR(0x40), GW_FR(0x41), GW_FR(0x48), GW_FR(0x4d), GW_FR(0x4e),
	GW_CR(0x30), GW_CR(0x31), GW_CR(0x32), GW_CR(0x33), GW_CR(0x38), GW_CR(0x3c), GW_CR(0x40), GW_CR(0x41), GW_CR(0x70),
};

static struct gw_glue gw_asi_glue;
static struct fb_ops gw_asi_ops;
static u32 gw_asi_cur;                  /* the pointer's place in video memory: the last 4 KB */

/* ---- the engine: registers BR00 to BR08 at the start of the register window ---------- */

#define ASI_BR(p, n) ((p)->screen_base + 0x400000 + (n) * 4)

static int gw_asi_sync(struct fb_info *p)
{
	int i;

	for (i = 0; i < 4000000 && (readl(ASI_BR(p, 4)) & 0x80000000); i++)
		cpu_relax();
	return 0;
}

static void gw_asi_fillrect(struct fb_info *p, const struct fb_fillrect *r)
{
	u32 cpp = p->var.bits_per_pixel / 8, pitch = p->fix.line_length;

	if (!r->width || !r->height)
		return;
	gw_asi_sync(p);
	writel(pitch << 16 | pitch, ASI_BR(p, 0));
	writel(gw_fb_pixel(p, r->color), ASI_BR(p, 1));
	writel(gw_fb_pixel(p, r->color), ASI_BR(p, 2));
	writel(0, ASI_BR(p, 3));
	/* the pattern is one colour; P, or D xor P */
	writel(1 << 19 | 1 << 18 | (r->rop == ROP_XOR ? 0x5a : 0xf0), ASI_BR(p, 4));
	writel(0, ASI_BR(p, 5));
	writel(0, ASI_BR(p, 6));
	writel(r->dy * pitch + r->dx * cpp, ASI_BR(p, 7));
	writel(r->height << 16 | r->width * cpp, ASI_BR(p, 8));
}

static void gw_asi_copyarea(struct fb_info *p, const struct fb_copyarea *a)
{
	u32 cpp = p->var.bits_per_pixel / 8, pitch = p->fix.line_length, ctl = 0xcc;
	u32 s = a->sy * pitch + a->sx * cpp, d = a->dy * pitch + a->dx * cpp;

	if (!a->width || !a->height)
		return;
	if (a->dy > a->sy) {                    /* from the last line up */
		ctl |= 1 << 9;
		s += (a->height - 1) * pitch;
		d += (a->height - 1) * pitch;
	}
	if (a->dx > a->sx) {                    /* from the last pixel to the left */
		ctl |= 1 << 8;
		s += a->width * cpp - 1;
		d += a->width * cpp - 1;
	}
	gw_asi_sync(p);
	writel(pitch << 16 | pitch, ASI_BR(p, 0));
	writel(0, ASI_BR(p, 3));
	writel(ctl, ASI_BR(p, 4));
	writel(s, ASI_BR(p, 6));
	writel(d, ASI_BR(p, 7));
	writel(a->height << 16 | a->width * cpp, ASI_BR(p, 8));
}

static void gw_asi_imageblit(struct fb_info *p, const struct fb_image *image)
{
	gw_asi_sync(p);
	cfb_imageblit(p, image);
}

/* ---- modes ------------------------------------------------------------------------ */

static int gw_asi_check_var(struct fb_var_screeninfo *var, struct fb_info *p)
{
	u32 bpp = var->bits_per_pixel == 15 ? 16 : var->bits_per_pixel;

	if ((bpp != 8 && bpp != 16 && bpp != 24) || (var->xres & 7) ||
	    var->xres * (bpp / 8) * var->yres > p->fix.smem_len || var->xres * (bpp / 8) > 4088)
		return -EINVAL;
	/* the RAMDAC: 170 MHz, less where the 64-bit memory at 83 MHz cannot feed it */
	if (!var->pixclock || PICOS2KHZ(var->pixclock) > (bpp == 8 ? 170000 : bpp == 16 ? 135000 : 100000))
		return -EINVAL;
	return asiliantfb_check_var(var, p);
}

static int gw_asi_set_par(struct fb_info *p)
{
	static const u8 gr[] = { 0, 0, 0, 0, 0, 0x40, 0x05, 0x0f, 0xff };
	int i, r;

	gw_asi_sync(p);
	r = asiliantfb_set_par(p);
	for (i = 0; i < ARRAY_SIZE(gr); i++)
		write_gr(i, gr[i]);
	return r;
}

/* ---- the pointer ------------------------------------------------------------------ */

static void gw_asi_xr(struct fb_info *p, u8 r, u8 v)
{
	write_xr(r, v);
}

static int gw_asi_cursor_shape(struct fb_info *p, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	u8 __iomem *m = (u8 __iomem *)p->screen_base + gw_asi_cur;
	int x, y, i, bpr = (w + 7) / 8;
	u8 xr80;

	if (w > 64 || h > 64)
		return -EINVAL;
	gw_asi_sync(p);
	for (y = 0; y < 64; y++, m += 16)
		for (x = 0; x < 8; x++) {
			bool in = y < h && x < bpr;

			writeb(in ? and_mask[y * bpr + x] : 0xff, m + x);
			writeb(in ? xor_mask[y * bpr + x] : 0x00, m + x + 8);
		}
	/* colours 4 and 5 of the pointers' own palette: black, white */
	writeb(0x80, mmio_base + 0x7ac);
	xr80 = readb(mmio_base + 0x7ad);
	gw_asi_xr(p, 0x80, xr80 | 1);
	writeb(4, mmio_base + 0x790);
	for (i = 0; i < 6; i++)
		writeb(i < 3 ? 0 : 0xff, mmio_base + 0x791);
	gw_asi_xr(p, 0x80, xr80 & ~1);
	gw_asi_xr(p, 0xa2, gw_asi_cur >> 8);
	gw_asi_xr(p, 0xa3, gw_asi_cur >> 16);
	return 0;
}

static int gw_asi_cursor(struct fb_info *p, struct fb_cursor *c)
{
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], x[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_asi_cursor_shape(p, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {           /* sign and magnitude */
		int px = (int)c->image.dx - (int)c->hot.x, py = (int)c->image.dy - (int)c->hot.y;

		gw_asi_xr(p, 0xa4, px < 0 ? -px : px);
		gw_asi_xr(p, 0xa5, px < 0 ? 0x80 | (-px >> 8) : px >> 8);
		gw_asi_xr(p, 0xa6, py < 0 ? -py : py);
		gw_asi_xr(p, 0xa7, py < 0 ? 0x80 | (-py >> 8) : py >> 8);
	}
	gw_asi_xr(p, 0xa0, c->enable ? 0x05 : 0);       /* 64x64, AND and XOR */
	return 0;
}

static void gw_asi_attach(struct fb_info *p)
{
	p->fix.smem_len -= 4096;
	gw_asi_cur = p->fix.smem_len;
	gw_asi_ops = *p->fbops;
	gw_asi_ops.fb_check_var = gw_asi_check_var;
	gw_asi_ops.fb_set_par = gw_asi_set_par;
	gw_asi_ops.fb_fillrect = gw_asi_fillrect;
	gw_asi_ops.fb_copyarea = gw_asi_copyarea;
	gw_asi_ops.fb_imageblit = gw_asi_imageblit;
	gw_asi_ops.fb_sync = gw_asi_sync;
	gw_asi_ops.fb_cursor = gw_asi_cursor;
	p->fbops = &gw_asi_ops;
	p->flags |= FBINFO_HWACCEL_FILLRECT | FBINFO_HWACCEL_COPYAREA;
	gw_asi_glue.cursor_shape = gw_asi_cursor_shape;
	gw_asi_glue.cursor_w = gw_asi_glue.cursor_h = 64;
}

static void gw_asi_save(struct pci_dev *pdev)
{
	gw_vgax_save(pdev, gw_asi_regs, ARRAY_SIZE(gw_asi_regs));
}

static int gw_asi_restore(struct fb_info *p)
{
	gw_asi_sync(p);
	return gw_vgax_restore(to_pci_dev(p->device), gw_asi_regs, ARRAY_SIZE(gw_asi_regs)) ? 0 : -ENODEV;
}

/* asiliantfb writes the extended registers once, at its start */
static void gw_asi_leave_text(struct fb_info *p)
{
	writeb(0xff, mmio_base + 0x78c);
	chips_hw_init(p);
}

static struct gw_glue gw_asi_glue = {
	.driver = "asiliantfb",
	.restore = gw_asi_restore,
	.leave_text = gw_asi_leave_text,
	.save = gw_asi_save,
	.attach = gw_asi_attach,
};

static int gw_asi_glue_init(void)
{
	gwcore_glue_register(&gw_asi_glue);
	return 0;
}
gw_glue_initcall(gw_asi_glue_init);
