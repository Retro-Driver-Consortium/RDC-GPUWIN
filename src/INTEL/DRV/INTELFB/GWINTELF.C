/*
 * GPUWIN glue for intelfb (Intel 830M, 845G, 852GM/855GM, 854, 865G,
 * 915G/GM, 945G/GM/GME, 965G/GM integrated graphics), from Linux 6.7, the
 * last release with it. Built in place of intelfbdrv.c, which it includes
 * unchanged.
 *
 * intelfb reads the state the video BIOS left (save_state) but never puts
 * it back. The glue adds:
 *   - the hardware cursor, which intelfb leaves off unless asked
 *     ("hwcursor" option);
 *   - the return to VGA text: the BIOS's PLL, pipe, plane, DAC and
 *     VGACNTRL values from save_state, then the VGA registers, fonts and
 *     palette saved through vgastate.c right before the probe;
 *   - the pitch of the new mode before intelfb_set_par: intelfb builds the
 *     display stride from dinfo->pitch but updates dinfo->pitch only after
 *     programming the mode, so a mode with a new pitch came up with the
 *     old stride;
 *   - fb_cursor with the hot spot and negative positions (sign bits of
 *     CURSOR_A_POSITION), colours from the colour map in every depth
 *     (intelfb put palette indices in the cursor palette in 8 bpp), and
 *     the Windows AND/XOR pointer in the two-plane layout of
 *     intelfbhw_cursor_load (16 bytes a line: plane 0 the AND mask, plane
 *     1 the XOR mask). On the desktop 845G/865G the glue takes the
 *     2-colour format, the AND/XOR one with inversion, where intelfb
 *     chose the 3-colour format.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "intelfbdrv.c"
#include <video/vga.h>
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_INTELFB_MAX  4

/* ---- firmware state ------------------------------------------------------------- */

static struct gw_intelfb_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_intelfb_fw[GW_INTELFB_MAX];

static struct gw_intelfb_fw *gw_intelfb_find(struct pci_dev *pdev, int add)
{
	int i;

	for (i = 0; i < GW_INTELFB_MAX; i++)
		if (gw_intelfb_fw[i].pdev == pdev)
			return &gw_intelfb_fw[i];
	for (i = 0; add && i < GW_INTELFB_MAX; i++)
		if (!gw_intelfb_fw[i].pdev) {
			gw_intelfb_fw[i].pdev = pdev;
			return &gw_intelfb_fw[i];
		}
	return NULL;
}

static void gw_intelfb_save(struct pci_dev *pdev)
{
	struct gw_intelfb_fw *fw = gw_intelfb_find(pdev, 1);

	if (!fw || fw->vga_saved)
		return;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_intelfb_restore(struct fb_info *info)
{
	struct intelfb_info *dinfo = GET_DINFO(info);
	const struct intelfb_hwstate *hw = &dinfo->save_state;
	struct gw_intelfb_fw *fw = gw_intelfb_find(dinfo->pdev, 0);
	int i;

	if (dinfo->ring_active)
		intelfbhw_2d_stop(dinfo);
	if (dinfo->hwcursor)
		intelfbhw_cursor_hide(dinfo);
	/* plane and pipe off, then the BIOS's clocks, timings and outputs */
	OUTREG(DSPACNTR, INREG(DSPACNTR) & ~DISPPLANE_PLANE_ENABLE);
	OUTREG(DSPABASE, INREG(DSPABASE));
	OUTREG(PIPEACONF, INREG(PIPEACONF) & ~PIPECONF_ENABLE);
	OUTREG(DPLL_A, hw->dpll_a & ~DPLL_VCO_ENABLE);
	OUTREG(FPA0, hw->fpa0);
	OUTREG(FPA1, hw->fpa1);
	OUTREG(VGA0_DIVISOR, hw->vga0_divisor);
	OUTREG(VGA1_DIVISOR, hw->vga1_divisor);
	OUTREG(VGAPD, hw->vga_pd);
	OUTREG(DPLL_A, hw->dpll_a);
	udelay(150);
	OUTREG(HTOTAL_A, hw->htotal_a);
	OUTREG(HBLANK_A, hw->hblank_a);
	OUTREG(HSYNC_A, hw->hsync_a);
	OUTREG(VTOTAL_A, hw->vtotal_a);
	OUTREG(VBLANK_A, hw->vblank_a);
	OUTREG(VSYNC_A, hw->vsync_a);
	OUTREG(SRC_SIZE_A, hw->src_size_a);
	for (i = 0; i < PALETTE_8_ENTRIES; i++)
		OUTREG(PALETTE_A + (i << 2), hw->palette_a[i]);
	OUTREG(DSPASTRIDE, hw->disp_a_stride);
	OUTREG(DSPABASE, hw->disp_a_base);
	OUTREG(PIPEACONF, hw->pipe_a_conf);
	OUTREG(DSPACNTR, hw->disp_a_ctrl);
	OUTREG(DSPABASE, hw->disp_a_base);
	OUTREG(ADPA, hw->adpa);
	OUTREG(VGACNTRL, hw->vgacntrl);
	if (fw && fw->vga_saved)
		restore_vga(&fw->vga);
	return 0;
}

/* ---- mode set ------------------------------------------------------------------- */

static int gw_intelfb_set_par(struct fb_info *info)
{
	update_dinfo(GET_DINFO(info), &info->var);
	return intelfb_set_par(info);
}

/* ---- hardware cursor ------------------------------------------------------------ */

static int gw_intelfb_physical_cursor(struct intelfb_info *dinfo)
{
	return dinfo->mobile || IS_I9XX(dinfo);
}

static void gw_intelfb_cursor_base(struct intelfb_info *dinfo)
{
	u32 physical = gw_intelfb_physical_cursor(dinfo) ? dinfo->cursor.physical :
		       (dinfo->cursor.offset << 12);

	if (INREG(CURSOR_A_BASEADDR) != physical)
		intelfbhw_cursor_init(dinfo);
	/* intelfb's cursor_init (also run from set_par) picks the 3-colour
	 * format on 845G/865G; the glue wants the AND/XOR one every time */
	if (!gw_intelfb_physical_cursor(dinfo) &&
	    (INREG(CURSOR_CONTROL) & CURSOR_FORMAT_MASK) != CURSOR_FORMAT_2C)
		OUTREG(CURSOR_CONTROL, (INREG(CURSOR_CONTROL) & ~CURSOR_FORMAT_MASK) | CURSOR_FORMAT_2C);
}

static void gw_intelfb_colors(struct fb_info *info, u32 bg_idx, u32 fg_idx)
{
	struct intelfb_info *dinfo = GET_DINFO(info);
	u32 bg = (info->cmap.red[bg_idx] >> 8) << 16 | (info->cmap.green[bg_idx] >> 8) << 8 |
		 info->cmap.blue[bg_idx] >> 8;
	u32 fg = (info->cmap.red[fg_idx] >> 8) << 16 | (info->cmap.green[fg_idx] >> 8) << 8 |
		 info->cmap.blue[fg_idx] >> 8;

	intelfbhw_cursor_setcolor(dinfo, bg, fg);
}

static void gw_intelfb_planes(struct intelfb_info *dinfo, int w, int h, const u8 *and_mask,
			      const u8 *xor_mask, int and_fixed)
{
	u8 __iomem *dst = (u8 __iomem *)dinfo->cursor.virtual;
	int x, y, bpr = (w + 7) / 8;

	for (y = 0; y < 64; y++) {
		for (x = 0; x < 8; x++) {
			u8 a = 0xff, c = 0;

			if (y < h && x < bpr) {
				int keep = w - x * 8 >= 8 ? 8 : w - x * 8;
				u8 m = (u8)(0xff00 >> keep);

				a = (and_fixed ? 0 : (and_mask[y * bpr + x] & m)) | (u8)~m;
				c = xor_mask[y * bpr + x] & m;
			}
			writeb(a, dst + y * 16 + x);
			writeb(c, dst + y * 16 + 8 + x);
		}
	}
}

/* Windows AND/XOR planes, outside the shape AND 1, XOR 0 (transparent) */
static int gw_intelfb_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask,
				   const u8 *xor_mask)
{
	struct intelfb_info *dinfo = GET_DINFO(info);

	if (w > 64 || h > 64 || !dinfo->hwcursor || !dinfo->cursor.virtual)
		return -EINVAL;
	gw_intelfb_cursor_base(dinfo);
	/* Windows mono pointer: AND 0 XOR 0 black, AND 0 XOR 1 white */
	intelfbhw_cursor_setcolor(dinfo, 0x000000, 0xffffff);
	gw_intelfb_planes(dinfo, w, h, and_mask, xor_mask, 0);
	return 0;
}

static int gw_intelfb_cursor(struct fb_info *info, struct fb_cursor *cur)
{
	struct intelfb_info *dinfo = GET_DINFO(info);

	if (!dinfo->hwcursor || !dinfo->cursor.virtual)
		return -ENODEV;
	if (cur->image.width > 64 || cur->image.height > 64)
		return -ENXIO;
	intelfbhw_cursor_hide(dinfo);
	gw_intelfb_cursor_base(dinfo);
	if (cur->set & FB_CUR_SETCMAP)
		gw_intelfb_colors(info, cur->image.bg_color, cur->image.fg_color);
	if ((cur->set & (FB_CUR_SETSHAPE | FB_CUR_SETIMAGE)) && cur->image.data) {
		/* the image opaque in foreground and background inside its
		 * width, transparent around it (atyfb's mach64_cursor.c) */
		const u8 *src = (const u8 *)cur->image.data, *msk = (const u8 *)cur->mask;
		u32 bpr = (cur->image.width + 7) / 8, n = bpr * cur->image.height, i;
		u8 *img = kmalloc(n ? n : 1, GFP_ATOMIC);

		if (img) {
			for (i = 0; i < n; i++) {
				u8 k = msk ? msk[i] : 0xff;

				img[i] = cur->rop == ROP_XOR ? src[i] ^ k : src[i] & k;
			}
			gw_intelfb_planes(dinfo, cur->image.width, cur->image.height, NULL, img, 1);
			kfree(img);
		}
	}
	if (cur->set & FB_CUR_SETPOS) {
		int x = (int)cur->image.dx - cur->hot.x - (int)info->var.xoffset;
		int y = (int)cur->image.dy - cur->hot.y - (int)info->var.yoffset;
		u32 pos = (x < 0 ? ((-x) & CURSOR_POS_MASK) | CURSOR_POS_SIGN : (x & CURSOR_POS_MASK)) |
			  (y < 0 ? (((-y) & CURSOR_POS_MASK) | CURSOR_POS_SIGN) << CURSOR_Y_SHIFT :
				   (y & CURSOR_POS_MASK) << CURSOR_Y_SHIFT);

		OUTREG(CURSOR_A_POSITION, pos);
		if (IS_I9XX(dinfo))
			OUTREG(CURSOR_A_BASEADDR, dinfo->cursor.physical);     /* latches the update */
	}
	if (cur->enable)
		intelfbhw_cursor_show(dinfo);
	return 0;
}

/* ---- attach --------------------------------------------------------------------- */

static struct fb_ops gw_intelfb_ops;

static void gw_intelfb_attach(struct fb_info *info)
{
	struct intelfb_info *dinfo = GET_DINFO(info);

	/* the 965G/965GM take the cursor at a graphics address (as i915 knows;
	 * intelfb hands them a physical one) */
	if (dinfo->chipset == INTEL_965G || dinfo->chipset == INTEL_965GM)
		dinfo->cursor.physical = dinfo->cursor.offset << 12;
	gw_intelfb_ops = *info->fbops;
	gw_intelfb_ops.fb_set_par = gw_intelfb_set_par;
	gw_intelfb_ops.fb_cursor = gw_intelfb_cursor;
	info->fbops = &gw_intelfb_ops;
}

static const struct gw_glue gw_intelfb_glue = {
	.driver = "intelfb",
	.cursor_w = 64,
	.cursor_h = 64,
	.cursor_shape = gw_intelfb_cursor_shape,
	.restore = gw_intelfb_restore,
	.save = gw_intelfb_save,
	.attach = gw_intelfb_attach,
};

static char gw_intelfb_options[] = "hwcursor";

static int gw_intelfb_glue_init(void)
{
	lkpi_fb_set_option("intelfb", gw_intelfb_options);
	gwcore_glue_register(&gw_intelfb_glue);
	return 0;
}
gw_glue_initcall(gw_intelfb_glue_init);
