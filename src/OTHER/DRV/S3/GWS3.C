/*
 * GPUWIN glue for s3fb (S3 Trio, Aurora64V+, ViRGE, Trio3D). Built in place of
 * upstream s3fb.c, which it includes unchanged. s3fb sets modes and draws with
 * the processor; the glue adds:
 *   - the frame buffer's window in its full size (s3fb leaves that to the BIOS);
 *   - fills and copies with the chip: the drawing engine of the Trios, which
 *     knows certain line lengths only, and the S3D engine's 2D part of the
 *     ViRGEs and Trio3D/2X (32 bits a pixel as pairs of 16);
 *   - the hardware pointer with Windows' AND/XOR shapes;
 *   - back to VGA text and forth.
 * Registers after S3's Trio64V+ and ViRGE data books as Linux, XFree86 and
 * 86Box use them.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "s3fb.c"
#include "../COMMON/GWVGAX.H"

static const u32 gw_s3_regs[] = {
	GW_SR(0x09), GW_SR(0x0a), GW_SR(0x0b), GW_SR(0x0d), GW_SR(0x12), GW_SR(0x13), GW_SR(0x15), GW_SR(0x18), GW_SR(0x29),
	GW_CR(0x31), GW_CR(0x32), GW_CR(0x33), GW_CR(0x34), GW_CR(0x35), GW_CR(0x3a), GW_CR(0x3b), GW_CR(0x3c),
	GW_CR(0x40), GW_CR(0x42), GW_CR(0x43), GW_CR(0x45), GW_CR(0x50), GW_CR(0x51), GW_CR(0x53), GW_CR(0x54), GW_CR(0x55),
	GW_CR(0x58), GW_CR(0x5d), GW_CR(0x5e), GW_CR(0x60), GW_CR(0x61), GW_CR(0x62), GW_CR(0x63), GW_CR(0x65), GW_CR(0x66),
	GW_CR(0x67), GW_CR(0x69), GW_CR(0x6a), GW_CR(0x86), GW_CR(0x90), GW_CR(0x91),
};

static struct gw_glue gw_s3_glue;
static struct fb_ops gw_s3_ops;
static void __iomem *gw_s3_mmio;        /* the ViRGE's registers */
static u32 gw_s3_cur;                   /* the pointer's place in video memory */
static bool gw_s3_draws;                /* the engine knows the mode's line length */

static bool gw_s3_virge(struct s3fb_info *par)
{
	switch (par->chip) {
	case CHIP_325_VIRGE:
	case CHIP_988_VIRGE_VX:
	case CHIP_375_VIRGE_DX:
	case CHIP_385_VIRGE_GX:
	case CHIP_357_VIRGE_GX2:
	case CHIP_359_VIRGE_GX2P:
	case CHIP_260_VIRGE_MX:
	case CHIP_362_TRIO3D_2X:
	case CHIP_368_TRIO3D_2X:
		return true;
	}
	return false;
}

static bool gw_s3_trio(struct s3fb_info *par)
{
	switch (par->chip) {
	case CHIP_732_TRIO32:
	case CHIP_764_TRIO64:
	case CHIP_765_TRIO64VP:
	case CHIP_767_TRIO64UVP:
	case CHIP_775_TRIO64V2_DX:
	case CHIP_785_TRIO64V2_GX:
	case CHIP_551_PLATO_PX:
	case CHIP_M65_AURORA64VP:
		return true;
	}
	return false;
}

static void gw_s3_unlock(void)
{
	gw_xr_out(GW_SR(0x08), 0x06);
	gw_xr_out(GW_CR(0x38), 0x48);
	gw_xr_out(GW_CR(0x39), 0xa5);
}

static void gw_s3_window(void)
{
	gw_xr_mask(GW_CR(0x58), 0x03, 0x03);
}

/* ---- the Trios' engine ------------------------------------------------------------ */

#define S3_CUR_Y 0x82e8
#define S3_CUR_X 0x86e8
#define S3_DEST_Y 0x8ae8
#define S3_DEST_X 0x8ee8
#define S3_MAJ_AXIS 0x96e8
#define S3_CMD 0x9ae8                   /* read: GP_STAT, bit 9 the engine works */
#define S3_FRGD_COLOR 0xa6e8
#define S3_WRT_MASK 0xaae8
#define S3_RD_MASK 0xaee8
#define S3_BKGD_MIX 0xb6e8
#define S3_FRGD_MIX 0xbae8
#define S3_MULTIFUNC 0xbee8

static void gw_s3_idle(void)
{
	int i;

	for (i = 0; i < 4000000 && (inw(S3_CMD) & 0x0200); i++)
		cpu_relax();
}

static void gw_s3_room(int n)           /* the queue has room for n writes (up to 8) */
{
	int i;

	for (i = 0; i < 4000000 && (inw(S3_CMD) & (0x100 >> n)); i++)
		cpu_relax();
}

/* a 32-bit value in a register that is 16 bits wide in the others' modes */
static void gw_s3_color(struct fb_info *info, u16 port, u32 v)
{
	if (info->var.bits_per_pixel == 32)
		outl(v, port);
	else
		outw(v, port);
}

static void gw_s3_trio_set(struct fb_info *info)
{
	static const struct { u16 px; u8 cr50; } w[] = {
		{ 640, 0x40 }, { 800, 0x80 }, { 1024, 0x00 }, { 1152, 0x01 }, { 1280, 0xc0 }, { 1600, 0x81 }, { 2048, 0x00 },
	};
	u32 px = info->fix.line_length * 8 / info->var.bits_per_pixel;
	int i;

	gw_s3_draws = false;
	for (i = 0; i < ARRAY_SIZE(w); i++)
		if (w[i].px == px)
			break;
	if (i == ARRAY_SIZE(w))
		return;
	gw_xr_mask(GW_CR(0x50), w[i].cr50, 0xc1);
	gw_xr_mask(GW_CR(0x31), px == 2048 ? 0x02 : 0, 0x02);
	gw_xr_mask(GW_CR(0x40), 0x01, 0x01);
	outw(0x0001, 0x4ae8);
	gw_s3_idle();
	gw_s3_room(8);
	outw(0x1000, S3_MULTIFUNC);             /* the clip rectangle: everything */
	outw(0x2000, S3_MULTIFUNC);
	outw(0x3fff, S3_MULTIFUNC);
	outw(0x4fff, S3_MULTIFUNC);
	outw(0xa000, S3_MULTIFUNC);             /* foreground mix */
	outw(0xd000, S3_MULTIFUNC);
	outw(info->var.bits_per_pixel == 32 ? 0xe200 : 0xe000, S3_MULTIFUNC);
	gw_s3_room(8);
	gw_s3_color(info, S3_WRT_MASK, ~0u);
	gw_s3_color(info, S3_RD_MASK, ~0u);
	gw_s3_idle();
	gw_s3_draws = true;
}

static void gw_s3_trio_fill(struct fb_info *info, const struct fb_fillrect *r)
{
	gw_s3_room(8);
	outw(r->rop == ROP_XOR ? 0x25 : 0x27, S3_FRGD_MIX);
	gw_s3_color(info, S3_FRGD_COLOR, gw_fb_pixel(info, r->color));
	outw(r->dx, S3_CUR_X);
	outw(r->dy, S3_CUR_Y);
	outw(r->width - 1, S3_MAJ_AXIS);
	outw(r->height - 1, S3_MULTIFUNC);
	outw(0x40b1, S3_CMD);
}

static void gw_s3_trio_copy(struct fb_info *info, const struct fb_copyarea *a)
{
	u32 sx = a->sx, sy = a->sy, dx = a->dx, dy = a->dy, cmd = 0xc0b1;

	if (dy > sy || (dy == sy && dx > sx)) { /* from the last pixel to the first */
		sx += a->width - 1;
		dx += a->width - 1;
		sy += a->height - 1;
		dy += a->height - 1;
		cmd = 0xc011;
	}
	gw_s3_room(8);
	outw(0x67, S3_FRGD_MIX);
	outw(sx, S3_CUR_X);
	outw(sy, S3_CUR_Y);
	outw(dx, S3_DEST_X);
	outw(dy, S3_DEST_Y);
	outw(a->width - 1, S3_MAJ_AXIS);
	outw(a->height - 1, S3_MULTIFUNC);
	outw(cmd, S3_CMD);
}

/* ---- the ViRGEs' engine ----------------------------------------------------------- */

#define V_STATUS 0x8504                 /* bit 13: idle; bits 8 to 12: room in the queue */
#define V_SRC_BASE 0xa4d4
#define V_DEST_BASE 0xa4d8
#define V_CLIP_LR 0xa4dc
#define V_CLIP_TB 0xa4e0
#define V_STRIDE 0xa4e4
#define V_PAT0 0xa4e8
#define V_PAT1 0xa4ec
#define V_PAT_BG 0xa4f0
#define V_PAT_FG 0xa4f4
#define V_CMD 0xa500
#define V_SIZE 0xa504
#define V_SRC_XY 0xa508
#define V_DEST_XY 0xa50c

static void gw_s3_vidle(void)
{
	int i;

	for (i = 0; i < 4000000 && !(readl(gw_s3_mmio + V_STATUS) & 0x2000); i++)
		cpu_relax();
}

static void gw_s3_vroom(u32 n)
{
	int i;

	for (i = 0; i < 4000000 && (readl(gw_s3_mmio + V_STATUS) >> 8 & 0x1f) < n; i++)
		cpu_relax();
}

static void gw_s3_virge_set(struct fb_info *info)
{
	gw_xr_mask(GW_CR(0x53), 0x08, 0x08);    /* the registers behind the frame buffer */
	gw_xr_mask(GW_CR(0x66), 0x01, 0x01);    /* the engine */
	gw_s3_draws = info->fix.line_length < 4096 && !(info->fix.line_length & 7);
	if (!gw_s3_draws)
		return;
	gw_s3_vidle();
	writel(0x000007ff, gw_s3_mmio + V_CLIP_LR);
	writel(0x000007ff, gw_s3_mmio + V_CLIP_TB);
}

/* format bits; 32 bits a pixel are drawn as two pixels of 16 (mul) */
static u32 gw_s3_vfmt(struct fb_info *info, u32 *mul)
{
	*mul = info->var.bits_per_pixel == 32 ? 2 : 1;
	return info->var.bits_per_pixel == 8 ? 0 : info->var.bits_per_pixel == 24 ? 2 << 2 : 1 << 2;
}

#define GW_S3_CHUNK 512                 /* pixels: the coordinates have 11 bits */

static void gw_s3_virge_fill(struct fb_info *info, const struct fb_fillrect *r)
{
	u32 mul, fmt = gw_s3_vfmt(info, &mul), cpp = info->var.bits_per_pixel / 8, x, w, c = gw_fb_pixel(info, r->color);
	u32 cmd = 0x06000000 | 0x20 | 0x100 | (r->rop == ROP_XOR ? 0x5au : 0xf0u) << 17 | fmt;

	for (x = r->dx; x < r->dx + r->width; x += w) {
		u32 at = x & ~(u32)(GW_S3_CHUNK - 1);

		w = min(at + GW_S3_CHUNK, r->dx + r->width) - x;
		gw_s3_vroom(9);
		writel(at * cpp, gw_s3_mmio + V_DEST_BASE);
		writel(info->fix.line_length << 16 | info->fix.line_length, gw_s3_mmio + V_STRIDE);
		writel(mul == 2 ? 0xaaaaaaaa : ~0u, gw_s3_mmio + V_PAT0);
		writel(mul == 2 ? 0xaaaaaaaa : ~0u, gw_s3_mmio + V_PAT1);
		writel(mul == 2 ? c >> 16 : c, gw_s3_mmio + V_PAT_BG);
		writel(c, gw_s3_mmio + V_PAT_FG);
		writel((w * mul - 1) << 16 | r->height, gw_s3_mmio + V_SIZE);
		writel((x - at) * mul << 16 | r->dy, gw_s3_mmio + V_DEST_XY);
		writel(cmd, gw_s3_mmio + V_CMD);
	}
}

static void gw_s3_virge_copy(struct fb_info *info, const struct fb_copyarea *a)
{
	u32 mul, fmt = gw_s3_vfmt(info, &mul), cpp = info->var.bits_per_pixel / 8, done = 0;
	bool right = a->dx <= a->sx, down = a->dy <= a->sy;
	u32 cmd = 0x20 | 0xccu << 17 | fmt | (right ? 0x02000000 : 0) | (down ? 0x04000000 : 0);

	while (done < a->width) {
		u32 w = min(a->width - done, (u32)GW_S3_CHUNK), off = right ? done : a->width - done - w;
		u32 sx = a->sx + off, dx = a->dx + off, sb = sx & ~7u, db = dx & ~7u;

		sx = (sx - sb) * mul;
		dx = (dx - db) * mul;
		if (!right) {
			sx += w * mul - 1;
			dx += w * mul - 1;
		}
		gw_s3_vroom(7);
		writel(sb * cpp, gw_s3_mmio + V_SRC_BASE);
		writel(db * cpp, gw_s3_mmio + V_DEST_BASE);
		writel(info->fix.line_length << 16 | info->fix.line_length, gw_s3_mmio + V_STRIDE);
		writel((w * mul - 1) << 16 | a->height, gw_s3_mmio + V_SIZE);
		writel(sx << 16 | (down ? a->sy : a->sy + a->height - 1), gw_s3_mmio + V_SRC_XY);
		writel(dx << 16 | (down ? a->dy : a->dy + a->height - 1), gw_s3_mmio + V_DEST_XY);
		writel(cmd, gw_s3_mmio + V_CMD);
		done += w;
	}
}

/* ---- fbdev's side ----------------------------------------------------------------- */

static int gw_s3_sync(struct fb_info *info)
{
	if (gw_s3_draws && gw_s3_mmio)
		gw_s3_vidle();
	else if (gw_s3_draws)
		gw_s3_idle();
	return 0;
}

static void gw_s3_fillrect(struct fb_info *info, const struct fb_fillrect *r)
{
	if (!r->width || !r->height)
		return;
	if (gw_s3_draws && gw_s3_mmio) {
		gw_s3_virge_fill(info, r);
	} else if (gw_s3_draws) {
		gw_s3_trio_fill(info, r);
	} else {
		cfb_fillrect(info, r);
	}
}

static void gw_s3_copyarea(struct fb_info *info, const struct fb_copyarea *a)
{
	if (!a->width || !a->height)
		return;
	if (gw_s3_draws && gw_s3_mmio) {
		gw_s3_virge_copy(info, a);
	} else if (gw_s3_draws) {
		gw_s3_trio_copy(info, a);
	} else {
		cfb_copyarea(info, a);
	}
}

static void gw_s3_imageblit(struct fb_info *info, const struct fb_image *image)
{
	gw_s3_sync(info);
	cfb_imageblit(info, image);
}

static int gw_s3_set_par(struct fb_info *info)
{
	struct s3fb_info *par = info->par;
	int r;

	gw_s3_sync(info);
	r = s3fb_set_par(info);
	if (r)
		return r;
	gw_s3_window();
	if (gw_s3_mmio)
		gw_s3_virge_set(info);
	else if (gw_s3_trio(par))
		gw_s3_trio_set(info);
	return 0;
}

static int gw_s3_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	u8 __iomem *p = (u8 __iomem *)info->screen_base + gw_s3_cur;
	int x, y, bpr = (w + 7) / 8;

	if (w > 64 || h > 64)
		return -EINVAL;
	gw_s3_sync(info);
	for (y = 0; y < 64; y++)        /* 16 bits of the AND mask, 16 of the XOR mask, in turn */
		for (x = 0; x < 8; x++, p++) {
			bool in = y < h && x < bpr;

			writeb(in ? and_mask[y * bpr + x] : 0xff, p + (x & ~1));
			writeb(in ? xor_mask[y * bpr + x] : 0x00, p + (x & ~1) + 2);
			if (x == 7)
				p += 8;
		}
	return 0;
}

static int gw_s3_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct s3fb_info *par = info->par;
	/* the GX2 and MX have true colours here in every depth */
	bool c8 = info->var.bits_per_pixel == 8 && par->chip != CHIP_357_VIRGE_GX2 && par->chip != CHIP_359_VIRGE_GX2P &&
		  par->chip != CHIP_260_VIRGE_MX;
	int x, y, xo = 0, yo = 0, i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], m[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			m[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_s3_cursor_shape(info, c->image.width, c->image.height, a, m);
	}
	gw_xr_mask(GW_CR(0x55), 0, 0x10);       /* Windows' meaning of the two masks */
	gw_xr_in(GW_CR(0x45));                  /* the colours' byte counters start again */
	for (i = 0; i < 4; i++)
		gw_xr_out(GW_CR(0x4a), c8 ? gw_pal_white : 0xff);
	gw_xr_in(GW_CR(0x45));
	for (i = 0; i < 4; i++)
		gw_xr_out(GW_CR(0x4b), c8 ? gw_pal_black : 0x00);
	gw_xr_out(GW_CR(0x4c), gw_s3_cur >> 18);
	gw_xr_out(GW_CR(0x4d), gw_s3_cur >> 10);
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

static void gw_s3_attach(struct fb_info *info)
{
	struct s3fb_info *par = info->par;

	gw_s3_window();
	gw_s3_ops = *info->fbops;
	gw_s3_ops.fb_set_par = gw_s3_set_par;
	gw_s3_ops.fb_setcolreg = gw_pal_setcolreg;
	gw_pal_next = info->fbops->fb_setcolreg;
	if (gw_s3_virge(par) && pci_resource_len(to_pci_dev(info->device), 0) > MMIO_OFFSET)
		gw_s3_mmio = ioremap(info->fix.smem_start + MMIO_OFFSET, 0x10000);
	if (gw_s3_mmio || gw_s3_trio(par)) {
		gw_s3_ops.fb_fillrect = gw_s3_fillrect;
		gw_s3_ops.fb_copyarea = gw_s3_copyarea;
		gw_s3_ops.fb_imageblit = gw_s3_imageblit;
		gw_s3_ops.fb_sync = gw_s3_sync;
		info->flags |= FBINFO_HWACCEL_FILLRECT | FBINFO_HWACCEL_COPYAREA;
	}
	/* the last KB of video memory is the pointer's */
	info->screen_size -= 1024;
	gw_s3_cur = info->screen_size;
	gw_s3_ops.fb_cursor = gw_s3_cursor;
	gw_s3_glue.cursor_shape = gw_s3_cursor_shape;
	gw_s3_glue.cursor_w = gw_s3_glue.cursor_h = 64;
	info->fbops = &gw_s3_ops;
}

static void gw_s3_save(struct pci_dev *pdev)
{
	gw_s3_unlock();
	gw_vgax_save(pdev, gw_s3_regs, ARRAY_SIZE(gw_s3_regs));
}

static int gw_s3_restore(struct fb_info *info)
{
	gw_s3_sync(info);
	gw_s3_draws = false;
	gw_s3_unlock();
	return gw_vgax_restore(to_pci_dev(info->device), gw_s3_regs, ARRAY_SIZE(gw_s3_regs)) ? 0 : -ENODEV;
}

static struct gw_glue gw_s3_glue = {
	.driver = "s3fb",
	.restore = gw_s3_restore,
	.save = gw_s3_save,
	.attach = gw_s3_attach,
};

static int gw_s3_glue_init(void)
{
	gwcore_glue_register(&gw_s3_glue);
	return 0;
}
gw_glue_initcall(gw_s3_glue_init);
