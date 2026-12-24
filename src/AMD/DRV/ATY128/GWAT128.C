/*
 * GPUWIN glue for aty128fb (ATI Rage 128, Rage 128 Pro, Rage 128 Pro
 * Ultra, Rage Mobility M3/M4). Built in place of upstream aty128fb.c,
 * which it includes unchanged, so that the glue can use the driver's own
 * register access, engine set-up and FIFO functions.
 *
 * Upstream aty128fb draws with the CPU (cfb), has no hardware cursor and
 * does not keep the firmware's CRTC and PLL state. The glue adds:
 *   - the firmware state, read right before the driver's probe, and its
 *     restore for the switch back to VGA text;
 *   - solid fills, screen-to-screen copies and monochrome expansion on the
 *     Rage 128 2D engine, as the Linux 2.4 aty128fb and the XFree86 r128
 *     driver programmed it (24 bpp as 8 bpp with three times the width);
 *   - the 64x64 monochrome hardware cursor (AND and XOR planes
 *     interleaved per line, 16 bytes a line) in the last 4 KB of video
 *     memory, which the glue takes from the frame buffer;
 *   - a corrected 16 bpp pseudo palette (see gw_r128_setcolreg) and the
 *     8-bit DAC on every mode set (see gw_r128_set_par).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aty128fb.c"
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_CUR_OFFSET           0x0260
#define GW_CUR_HORZ_VERT_POSN   0x0264
#define GW_CUR_HORZ_VERT_OFF    0x0268
#define GW_CUR_CLR0             0x026c
#define GW_CUR_CLR1             0x0270
#define GW_CUR_LOCK             0x80000000
#define GW_CRTC_CUR_EN          0x00010000
#define GW_SRC_Y_X              0x1434
#define GW_DST_Y_X              0x1438
#define GW_DST_HEIGHT_WIDTH     0x143c
#define GW_DP_CNTL              0x16c0
#define GW_DP_SRC_FRGD_CLR      0x15d8
#define GW_DP_SRC_BKGD_CLR      0x15dc
#define GW_HOST_DATA0           0x17c0
#define GW_HOST_DATA_LAST       0x17e0
#define GW_DST_X_LEFT_TO_RIGHT  0x00000001
#define GW_DST_Y_TOP_TO_BOTTOM  0x00000002
#define GW_GMC_DST_CLIPPING     0x00000008
#define GW_GMC_BRUSH_NONE       0x000000f0
#define GW_GMC_SRC_MONO_FG_BG   0x00000000
#define GW_GMC_SRC_COLOR        0x00003000
#define GW_GMC_SRC_MEMORY       0x02000000
#define GW_GMC_SRC_HOST         0x03000000
#define GW_GMC_COMMON           (GMC_3D_FCN_EN_CLR | GMC_DST_CLR_CMP_FCN_CLEAR | \
				 GMC_AUX_CLIP_CLEAR | GMC_WRITE_MASK_SET | GMC_BYTE_ORDER_MSB_TO_LSB)
#define GW_R128_CURSOR_SIZE     4096

/* ---- firmware state ------------------------------------------------------------- */

#define GW_R128_MAX 4

static const u32 gw_r128_crtc_regs[] = {
	CRTC_H_TOTAL_DISP, CRTC_H_SYNC_STRT_WID, CRTC_V_TOTAL_DISP, CRTC_V_SYNC_STRT_WID,
	CRTC_OFFSET, CRTC_OFFSET_CNTL, CRTC_PITCH, DDA_CONFIG, DDA_ON_OFF, DAC_CNTL,
	GEN_INT_CNTL, CNFG_CNTL, LVDS_GEN_CNTL,
};

static struct gw_r128_fw {
	struct pci_dev *pdev;
	u32 regs[ARRAY_SIZE(gw_r128_crtc_regs)];
	u32 gen_cntl, ext_cntl, clock_index;
	u32 ppll_cntl, ref_div, div[4], htotal_cntl;
} gw_r128_fw[GW_R128_MAX];

static void gw_r128_save(struct pci_dev *pdev)
{
	struct aty128fb_par tmp;
	struct aty128fb_par *par = &tmp;
	struct gw_r128_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_R128_MAX && !fw; i++)
		if (!gw_r128_fw[i].pdev || gw_r128_fw[i].pdev == pdev)
			fw = &gw_r128_fw[i];
	if (!fw || !pci_resource_start(pdev, 2))
		return;
	memset(&tmp, 0, sizeof(tmp));
	tmp.regbase = ioremap(pci_resource_start(pdev, 2), 0x4000);
	if (!tmp.regbase)
		return;
	fw->pdev = pdev;
	for (i = 0; i < ARRAY_SIZE(gw_r128_crtc_regs); i++)
		fw->regs[i] = aty_ld_le32(gw_r128_crtc_regs[i]);
	fw->gen_cntl = aty_ld_le32(CRTC_GEN_CNTL);
	fw->ext_cntl = aty_ld_le32(CRTC_EXT_CNTL);
	fw->clock_index = aty_ld_le32(CLOCK_CNTL_INDEX);
	fw->ppll_cntl = aty_ld_pll(PPLL_CNTL);
	fw->ref_div = aty_ld_pll(PPLL_REF_DIV);
	for (i = 0; i < 4; i++)
		fw->div[i] = aty_ld_pll(PPLL_DIV_0 + i);
	fw->htotal_cntl = aty_ld_pll(HTOTAL_CNTL);
	aty_st_le32(CLOCK_CNTL_INDEX, fw->clock_index);
	iounmap(tmp.regbase);
}

static void gw_r128_pll(struct aty128fb_par *par, u32 index, u32 val)
{
	aty_pll_wait_readupdate(par);
	aty_st_pll(index, val);
	aty_pll_writeupdate(par);
}

static int gw_r128_restore(struct fb_info *info)
{
	struct aty128fb_par *par = info->par;
	struct gw_r128_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_R128_MAX; i++)
		if (gw_r128_fw[i].pdev && gw_r128_fw[i].pdev == par->pdev)
			fw = &gw_r128_fw[i];
	if (!fw)
		return -ENODEV;
	if (par->blitter_may_be_busy)
		wait_for_idle(par);
	aty_st_8(CRTC_EXT_CNTL + 1, 4);         /* display off */

	/* pixel clock: the same steps as aty128_set_pll, every divider */
	aty_st_pll(PPLL_CNTL, aty_ld_pll(PPLL_CNTL) | PPLL_RESET | PPLL_ATOMIC_UPDATE_EN);
	gw_r128_pll(par, PPLL_REF_DIV, fw->ref_div & 0x3ff);
	for (i = 0; i < 4; i++)
		gw_r128_pll(par, PPLL_DIV_0 + i, fw->div[i]);
	gw_r128_pll(par, HTOTAL_CNTL, fw->htotal_cntl);
	aty_st_le32(CLOCK_CNTL_INDEX, fw->clock_index & ~PLL_WR_EN);
	aty_st_pll(PPLL_CNTL, fw->ppll_cntl);
	aty_st_le32(CLOCK_CNTL_INDEX, fw->clock_index & ~PLL_WR_EN);

	for (i = 0; i < ARRAY_SIZE(gw_r128_crtc_regs); i++)
		if (gw_r128_crtc_regs[i] != LVDS_GEN_CNTL || par->chip_gen == rage_M3)
			aty_st_le32(gw_r128_crtc_regs[i], fw->regs[i]);
	aty_st_le32(CRTC_GEN_CNTL, fw->gen_cntl);
	aty_st_le32(CRTC_EXT_CNTL, fw->ext_cntl);
	return 0;
}

/* ---- 2D engine ------------------------------------------------------------------ */

static int gw_r128_accel(struct fb_info *info)
{
	struct aty128fb_par *par = info->par;

	return info->state == FBINFO_STATE_RUNNING && !par->asleep &&
	       (par->accel_flags & FB_ACCELF_TEXT);
}

static u32 gw_r128_pixel(struct fb_info *info, u32 c)
{
	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		return ((u32 *)info->pseudo_palette)[c];
	return c;
}

static void gw_r128_fillrect(struct fb_info *info, const struct fb_fillrect *r)
{
	struct aty128fb_par *par = info->par;
	u32 color, dst = depth_to_dst(par->crtc.depth), x = r->dx, w = r->width;

	if (!gw_r128_accel(info) || r->rop != ROP_COPY || !r->width || !r->height) {
		cfb_fillrect(info, r);
		return;
	}
	color = gw_r128_pixel(info, r->color);
	if (dst == DST_24BPP) {
		/* the engine draws 24 bpp as bytes: grey only */
		if (((color >> 8) & 0xff) != (color & 0xff) || ((color >> 16) & 0xff) != (color & 0xff)) {
			cfb_fillrect(info, r);
			return;
		}
		dst = DST_8BPP;
		color &= 0xff;
		x *= 3;
		w *= 3;
	}
	wait_for_fifo(5, par);
	aty_st_le32(DP_GUI_MASTER_CNTL, GMC_BRUSH_SOLIDCOLOR | (dst << 8) | GW_GMC_SRC_COLOR |
		    ROP3_PATCOPY | GW_GMC_SRC_MEMORY | GW_GMC_COMMON);
	aty_st_le32(DP_BRUSH_FRGD_CLR, color);
	aty_st_le32(GW_DP_CNTL, GW_DST_X_LEFT_TO_RIGHT | GW_DST_Y_TOP_TO_BOTTOM);
	aty_st_le32(GW_DST_Y_X, (r->dy << 16) | x);
	aty_st_le32(GW_DST_HEIGHT_WIDTH, (r->height << 16) | w);
	par->blitter_may_be_busy = 1;
}

static void gw_r128_copyarea(struct fb_info *info, const struct fb_copyarea *a)
{
	struct aty128fb_par *par = info->par;
	u32 dst = depth_to_dst(par->crtc.depth), cntl = 0;
	u32 sx = a->sx, sy = a->sy, dx = a->dx, dy = a->dy, w = a->width, h = a->height;

	if (!gw_r128_accel(info) || !w || !h) {
		cfb_copyarea(info, a);
		return;
	}
	if (dst == DST_24BPP) {
		dst = DST_8BPP;
		sx *= 3;
		dx *= 3;
		w *= 3;
	}
	/* overlap: start from the far side, naming the far edge */
	if (sy < dy) {
		sy += h - 1;
		dy += h - 1;
	} else {
		cntl |= GW_DST_Y_TOP_TO_BOTTOM;
	}
	if (sx < dx) {
		sx += w - 1;
		dx += w - 1;
	} else {
		cntl |= GW_DST_X_LEFT_TO_RIGHT;
	}
	wait_for_fifo(5, par);
	aty_st_le32(DP_GUI_MASTER_CNTL, GW_GMC_BRUSH_NONE | (dst << 8) | GW_GMC_SRC_COLOR |
		    ROP3_SRCCOPY | GW_GMC_SRC_MEMORY | GW_GMC_COMMON);
	aty_st_le32(GW_DP_CNTL, cntl);
	aty_st_le32(GW_SRC_Y_X, (sy << 16) | sx);
	aty_st_le32(GW_DST_Y_X, (dy << 16) | dx);
	aty_st_le32(GW_DST_HEIGHT_WIDTH, (h << 16) | w);
	par->blitter_may_be_busy = 1;
}

/* 1 bpp image through host data: whole dwords a line, the right edge cut
 * off by the scissor */
static void gw_r128_imageblit(struct fb_info *info, const struct fb_image *img)
{
	struct aty128fb_par *par = info->par;
	u32 dst = depth_to_dst(par->crtc.depth);
	const u8 *src = (const u8 *)img->data;
	u32 bpl = (img->width + 7) / 8, dw = (img->width + 31) / 32, n = 0, total;
	u32 x, y, i;

	if (!gw_r128_accel(info) || img->depth != 1 || dst == DST_24BPP || !img->width ||
	    !img->height) {
		cfb_imageblit(info, img);
		return;
	}
	total = dw * img->height;
	wait_for_fifo(8, par);
	aty_st_le32(DP_GUI_MASTER_CNTL, GW_GMC_DST_CLIPPING | GW_GMC_BRUSH_NONE | (dst << 8) |
		    GW_GMC_SRC_MONO_FG_BG | ROP3_SRCCOPY | GW_GMC_SRC_HOST | GW_GMC_COMMON);
	aty_st_le32(SC_TOP_LEFT, (img->dy << 16) | img->dx);
	aty_st_le32(SC_BOTTOM_RIGHT, ((img->dy + img->height - 1) << 16) | (img->dx + img->width - 1));
	aty_st_le32(GW_DP_SRC_FRGD_CLR, gw_r128_pixel(info, img->fg_color));
	aty_st_le32(GW_DP_SRC_BKGD_CLR, gw_r128_pixel(info, img->bg_color));
	aty_st_le32(GW_DP_CNTL, GW_DST_X_LEFT_TO_RIGHT | GW_DST_Y_TOP_TO_BOTTOM);
	aty_st_le32(GW_DST_Y_X, (img->dy << 16) | img->dx);
	aty_st_le32(GW_DST_HEIGHT_WIDTH, (img->height << 16) | (dw * 32));
	for (y = 0; y < img->height; y++) {
		const u8 *line = src + y * bpl;

		for (x = 0; x < dw; x++) {
			u32 v = 0;

			for (i = 0; i < 4; i++) {
				u32 b = x * 4 + i;

				if (b < bpl)
					v |= (u32)line[b] << (i * 8);
			}
			if ((n & 7) == 0)
				wait_for_fifo(8, par);
			n++;
			aty_st_le32(n == total ? GW_HOST_DATA_LAST : GW_HOST_DATA0 + ((n - 1) & 7) * 4, v);
		}
	}
	par->blitter_may_be_busy = 1;
}

/* ---- hardware cursor ------------------------------------------------------------ */

static u32 gw_r128_cursor_base(struct fb_info *info)
{
	return info->fix.smem_len;              /* the 4 KB the glue keeps for itself */
}

/* Windows AND/XOR planes into the hardware layout: each line 8 bytes of
 * AND then 8 bytes of XOR, leftmost pixel in the top bit of the first
 * byte; outside the shape AND 1, XOR 0 (transparent) */
static int gw_r128_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask,
				const u8 *xor_mask)
{
	u8 __iomem *dst = (u8 __iomem *)info->screen_base + gw_r128_cursor_base(info);
	int x, y, bpr = (w + 7) / 8;

	if (w > 64 || h > 64)
		return -EINVAL;
	for (y = 0; y < 64; y++) {
		for (x = 0; x < 8; x++) {
			u8 a = 0xff, c = 0;

			if (y < h && x < bpr) {
				int keep = w - x * 8 >= 8 ? 8 : w - x * 8;
				u8 m = (u8)(0xff00 >> keep);

				a = (and_mask[y * bpr + x] & m) | (u8)~m;
				c = xor_mask[y * bpr + x] & m;
			}
			fb_writeb(a, dst + y * 16 + x);
			fb_writeb(c, dst + y * 16 + 8 + x);
		}
	}
	return 0;
}

/* fb_cursor as Linux drivers do it (atyfb's mach64_cursor.c): colours
 * from the colour map, the image opaque in the foreground (set bits) and
 * background colours, transparent outside it; GWCORE sets the shape with
 * gw_r128_cursor_shape and only moves and shows the cursor through here */
static int gw_r128_cursor(struct fb_info *info, struct fb_cursor *cur)
{
	struct aty128fb_par *par = info->par;
	u32 gen;

	if (par->asleep)
		return -EPERM;
	if (cur->image.width > 64 || cur->image.height > 64)
		return -EINVAL;
	if (cur->set & FB_CUR_SETCMAP) {
		u32 fg = cur->image.fg_color, bg = cur->image.bg_color;

		aty_st_le32(GW_CUR_CLR0, (info->cmap.red[bg] >> 8) << 16 | (info->cmap.green[bg] >> 8) << 8 |
			    info->cmap.blue[bg] >> 8);
		aty_st_le32(GW_CUR_CLR1, (info->cmap.red[fg] >> 8) << 16 | (info->cmap.green[fg] >> 8) << 8 |
			    info->cmap.blue[fg] >> 8);
	}
	if (cur->set & (FB_CUR_SETSHAPE | FB_CUR_SETIMAGE)) {
		u8 __iomem *dst = (u8 __iomem *)info->screen_base + gw_r128_cursor_base(info);
		const u8 *src = (const u8 *)cur->image.data, *msk = (const u8 *)cur->mask;
		u32 bpr = (cur->image.width + 7) / 8, x, y;

		for (y = 0; y < 64; y++) {
			for (x = 0; x < 8; x++) {
				u8 a = 0xff, c = 0;

				if (y < cur->image.height && x < bpr) {
					u32 keep = cur->image.width - x * 8 >= 8 ? 8 : cur->image.width - x * 8;
					u8 m = (u8)(0xff00 >> keep);
					u8 b = src[y * bpr + x], k = msk ? msk[y * bpr + x] : 0xff;

					a = (u8)~m;
					c = (cur->rop == ROP_XOR ? b ^ k : b & k) & m;
				}
				fb_writeb(a, dst + y * 16 + x);
				fb_writeb(c, dst + y * 16 + 8 + x);
			}
		}
	}
	if (cur->set & FB_CUR_SETPOS) {
		int x = (int)cur->image.dx - cur->hot.x - (int)info->var.xoffset;
		int y = (int)cur->image.dy - cur->hot.y - (int)info->var.yoffset;
		u32 xo = x < 0 ? -x : 0, yo = y < 0 ? -y : 0;

		if (xo > 63)
			xo = 63;
		if (yo > 63)
			yo = 63;
		aty_st_le32(GW_CUR_HORZ_VERT_OFF, GW_CUR_LOCK | (xo << 16) | yo);
		aty_st_le32(GW_CUR_HORZ_VERT_POSN, GW_CUR_LOCK | ((x < 0 ? 0 : x) << 16) | (y < 0 ? 0 : y));
		aty_st_le32(GW_CUR_OFFSET, gw_r128_cursor_base(info) + yo * 16);
		aty_st_le32(GW_CUR_HORZ_VERT_POSN, ((x < 0 ? 0 : x) << 16) | (y < 0 ? 0 : y));
	}
	gen = aty_ld_le32(CRTC_GEN_CNTL);
	if (cur->enable)
		gen |= GW_CRTC_CUR_EN;
	else
		gen &= ~GW_CRTC_CUR_EN;
	aty_st_le32(CRTC_GEN_CNTL, gen);
	return 0;
}

/* ---- colour map ----------------------------------------------------------------- */

/*
 * In 5-6-5 the Rage 128 DAC looks green up at four times the green field
 * (XFree86 r128 R128LoadPalette, radeonfb), and aty128fb_setcolreg puts
 * the green of entry n there. Its pseudo palette entry for n, though,
 * carries 2n in the green field, so colour n showed the green of colour
 * 2n (console colour 1, blue, came out cyan). The glue sets the entry to
 * n in every field.
 */
static int gw_r128_setcolreg(u_int regno, u_int red, u_int green, u_int blue, u_int transp,
			     struct fb_info *info)
{
	struct aty128fb_par *par = info->par;
	int r = aty128fb_setcolreg(regno, red, green, blue, transp, info);

	if (!r && regno < 16 && par->crtc.depth == 16)
		((u32 *)info->pseudo_palette)[regno] = (regno << 11) | (regno << 5) | regno;
	return r;
}

/* ---- mode set ------------------------------------------------------------------- */

/*
 * aty128fb sets the 8-bit DAC once, in aty128_init; after the glue's
 * restore the DAC is the firmware's 6-bit one again, so each mode set
 * puts aty128_init's DAC settings back.
 */
static int gw_r128_set_par(struct fb_info *info)
{
	struct aty128fb_par *par = info->par;
	int r = aty128fb_set_par(info);
	u32 dac;

	if (r)
		return r;
	dac = aty_ld_le32(DAC_CNTL) | DAC_8BIT_EN | DAC_RANGE_CNTL | DAC_MASK;
	if (par->chip_gen == rage_M3)
		dac |= DAC_PALETTE2_SNOOP_EN;
	aty_st_le32(DAC_CNTL, dac);
	return 0;
}

/* ---- attach --------------------------------------------------------------------- */

static struct fb_ops gw_r128_ops;

static void gw_r128_attach(struct fb_info *info)
{
	struct aty128fb_par *par = info->par;

	gw_r128_ops = *info->fbops;
	gw_r128_ops.fb_setcolreg = gw_r128_setcolreg;
	gw_r128_ops.fb_set_par = gw_r128_set_par;
	gw_r128_ops.fb_fillrect = gw_r128_fillrect;
	gw_r128_ops.fb_copyarea = gw_r128_copyarea;
	gw_r128_ops.fb_imageblit = gw_r128_imageblit;
	if (par->vram_size > 2 * GW_R128_CURSOR_SIZE) {
		par->vram_size -= GW_R128_CURSOR_SIZE;
		info->fix.smem_len = par->vram_size;
		gw_r128_ops.fb_cursor = gw_r128_cursor;
	}
	info->fbops = &gw_r128_ops;
	info->flags |= FBINFO_HWACCEL_COPYAREA | FBINFO_HWACCEL_FILLRECT | FBINFO_HWACCEL_IMAGEBLIT;
}

static const struct gw_glue gw_r128_glue = {
	.driver = "aty128fb",
	.ramp = true,
	.cursor_w = 64,
	.cursor_h = 64,
	.cursor_shape = gw_r128_cursor_shape,
	.restore = gw_r128_restore,
	.save = gw_r128_save,
	.attach = gw_r128_attach,
};

static int gw_r128_glue_init(void)
{
	gwcore_glue_register(&gw_r128_glue);
	return 0;
}
gw_glue_initcall(gw_r128_glue_init);
