/*
 * GPUWIN glue for radeonfb (ATI Radeon R100, RV100-RV280, R200, R300-R420
 * and the Mobility parts radeonfb drives). Built in place of upstream
 * radeon_base.c, which it includes unchanged, so that the glue can use the
 * driver's register access and mode functions.
 *
 * radeonfb keeps the CRTC, PLL and DAC state the firmware left (init_state,
 * saved in probe), has no hardware cursor and expands monochrome images
 * with the CPU. The glue adds:
 *   - the VGA registers, fonts and palette, saved through Linux vgastate.c
 *     right before the probe (VGA memory is the start of video memory,
 *     which the modes draw over), and the restore for VGA text:
 *     radeon_write_mode with init_state, as radeonfb's own remove does,
 *     then the VGA state;
 *   - monochrome expansion on the Radeon 2D engine (host data, the right
 *     edge cut off by the scissor), as the XFree86 radeon driver does it;
 *   - the 64x64 monochrome hardware cursor of CRTC 1 (CUR_OFFSET,
 *     CUR_HORZ_VERT_POSN/OFF, CUR_CLR0/1, AND and XOR planes interleaved
 *     per line, the same layout as the Rage 128) in the last 4 KB of video
 *     memory, which the glue takes from the frame buffer;
 *   - the pixel clock ceiling of the BIOS PLL range, which radeonfb's
 *     check_var does not apply.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "radeon_base.c"
#include <video/vga.h>
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_RADEON_CURSOR_SIZE   4096
#define GW_RADEON_MAX           4
#define GW_CUR_LOCK             0x80000000
#define GW_CRTC_CUR_MODE_MASK   0x00700000
#define GW_HOST_DATA_LAST       0x17e0
#define GW_SC_TOP_LEFT          0x16ec
#define GW_SC_BOTTOM_RIGHT      0x16f0
#define GW_GMC_DST_CLIPPING     0x00000008
#define GW_GMC_BRUSH_NONE       0x000000f0
#define GW_GMC_SRC_MONO_FG_BG   0x00000000
#define GW_GMC_BYTE_MSB_TO_LSB  0x00000000
#define GW_DP_SRC_HOST          0x03000000

/* ---- firmware state ------------------------------------------------------------- */

static struct gw_radeon_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_radeon_fw[GW_RADEON_MAX];

static struct gw_radeon_fw *gw_radeon_find(struct pci_dev *pdev, int add)
{
	int i;

	for (i = 0; i < GW_RADEON_MAX; i++)
		if (gw_radeon_fw[i].pdev == pdev)
			return &gw_radeon_fw[i];
	for (i = 0; add && i < GW_RADEON_MAX; i++)
		if (!gw_radeon_fw[i].pdev) {
			gw_radeon_fw[i].pdev = pdev;
			return &gw_radeon_fw[i];
		}
	return NULL;
}

static void gw_radeon_save(struct pci_dev *pdev)
{
	struct gw_radeon_fw *fw = gw_radeon_find(pdev, 1);

	if (!fw || fw->vga_saved)
		return;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_radeon_restore(struct fb_info *info)
{
	struct radeonfb_info *rinfo = info->par;
	struct gw_radeon_fw *fw = gw_radeon_find(rinfo->pdev, 0);

	radeon_engine_idle();
	radeon_write_mode(rinfo, &rinfo->init_state, 1);
	if (fw && fw->vga_saved)
		restore_vga(&fw->vga);
	return 0;
}

static unsigned int gw_radeon_max_pixclock(struct fb_info *info)
{
	struct radeonfb_info *rinfo = info->par;

	return rinfo->pll.ppll_max * 10;        /* 10 kHz units */
}

/* ---- monochrome expansion --------------------------------------------------------- */

static u32 gw_radeon_pixel(struct fb_info *info, u32 c)
{
	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		return ((u32 *)info->pseudo_palette)[c];
	return c;
}

/* radeon_fixup_offset of radeon_accel.c (static there): the engine's
 * pitch/offset again if something moved the memory controller window */
static void gw_radeon_fixup_offset(struct radeonfb_info *rinfo)
{
	u32 local_base;

	radeon_fifo_wait(1);
	local_base = INREG(MC_FB_LOCATION) << 16;
	if (local_base == rinfo->fb_local_base)
		return;
	rinfo->fb_local_base = local_base;
	radeon_fifo_wait(3);
	OUTREG(DEFAULT_PITCH_OFFSET, (rinfo->pitch << 0x16) | (rinfo->fb_local_base >> 10));
	OUTREG(DST_PITCH_OFFSET, (rinfo->pitch << 0x16) | (rinfo->fb_local_base >> 10));
	OUTREG(SRC_PITCH_OFFSET, (rinfo->pitch << 0x16) | (rinfo->fb_local_base >> 10));
}

/* 1 bpp image through host data: whole dwords a line, the right edge cut
 * off by the scissor (right and bottom edges exclusive on the Radeon);
 * radeonfb_engine_init has set up the engine and the default
 * pitch/offset */
static void gw_radeon_imageblit(struct fb_info *info, const struct fb_image *img)
{
	struct radeonfb_info *rinfo = info->par;
	const u8 *src = (const u8 *)img->data;
	u32 bpl = (img->width + 7) / 8, dw = (img->width + 31) / 32, n = 0, total;
	u32 x, y, i;

	if (info->state != FBINFO_STATE_RUNNING)
		return;
	if ((info->flags & FBINFO_HWACCEL_DISABLED) || img->depth != 1 || !img->width ||
	    !img->height || rinfo->depth == 24) {
		radeonfb_imageblit(info, img);
		return;
	}
	if (img->dx + img->width > info->var.xres_virtual ||
	    img->dy + img->height > info->var.yres_virtual) {
		radeonfb_imageblit(info, img);
		return;
	}
	total = dw * img->height;
	gw_radeon_fixup_offset(rinfo);
	radeon_fifo_wait(9);
	OUTREG(DP_GUI_MASTER_CNTL, rinfo->dp_gui_master_cntl | GW_GMC_DST_CLIPPING |
	       GW_GMC_BRUSH_NONE | GW_GMC_SRC_MONO_FG_BG | GW_GMC_BYTE_MSB_TO_LSB | ROP3_S |
	       GW_DP_SRC_HOST);
	OUTREG(GW_SC_TOP_LEFT, (img->dy << 16) | img->dx);
	OUTREG(GW_SC_BOTTOM_RIGHT, ((img->dy + img->height) << 16) | (img->dx + img->width));
	OUTREG(DP_SRC_FRGD_CLR, gw_radeon_pixel(info, img->fg_color));
	OUTREG(DP_SRC_BKGD_CLR, gw_radeon_pixel(info, img->bg_color));
	OUTREG(DP_WRITE_MSK, 0xffffffff);
	OUTREG(DP_CNTL, DST_X_LEFT_TO_RIGHT | DST_Y_TOP_TO_BOTTOM);
	OUTREG(DST_Y_X, (img->dy << 16) | img->dx);
	OUTREG(DST_HEIGHT_WIDTH, (img->height << 16) | (dw * 32));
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
				radeon_fifo_wait(8);
			n++;
			/* radeonfb's OUTREG does not bracket its address */
			OUTREG((n == total ? GW_HOST_DATA_LAST : HOST_DATA0 + ((n - 1) & 7) * 4), v);
		}
	}
}

/* ---- hardware cursor ------------------------------------------------------------ */

static u32 gw_radeon_cursor_base(struct fb_info *info)
{
	return info->fix.smem_len;              /* the 4 KB the glue keeps for itself */
}

/* ... mapped on their own: radeonfb maps 16 MB of the video memory at most
 * (MAX_MAPPED_VRAM), and these are at its end */
#define GW_RADEON_MAX 4
static struct {
	struct fb_info *info;
	u8 __iomem *mem;
} gw_radeon_cur[GW_RADEON_MAX];

static u8 __iomem *gw_radeon_cursor_mem(struct fb_info *info)
{
	int i;

	for (i = 0; i < GW_RADEON_MAX; i++)
		if (gw_radeon_cur[i].info == info)
			return gw_radeon_cur[i].mem;
	return NULL;
}

static bool gw_radeon_cursor_map(struct fb_info *info)
{
	int i;

	for (i = 0; i < GW_RADEON_MAX; i++)
		if (!gw_radeon_cur[i].info || gw_radeon_cur[i].info == info) {
			if (gw_radeon_cur[i].mem)
				iounmap(gw_radeon_cur[i].mem);
			gw_radeon_cur[i].info = info;
			gw_radeon_cur[i].mem = ioremap_wc(info->fix.smem_start + gw_radeon_cursor_base(info),
							  GW_RADEON_CURSOR_SIZE);
			return gw_radeon_cur[i].mem != NULL;
		}
	return false;
}

/* Windows AND/XOR planes into the hardware layout: each line 8 bytes of
 * AND then 8 bytes of XOR, leftmost pixel in the top bit of the first
 * byte; outside the shape AND 1, XOR 0 (transparent) */
static int gw_radeon_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask,
				  const u8 *xor_mask)
{
	u8 __iomem *dst = gw_radeon_cursor_mem(info);
	int x, y, bpr = (w + 7) / 8;

	if (w > 64 || h > 64 || !dst)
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
 * gw_radeon_cursor_shape and only moves and shows the cursor through here */
static int gw_radeon_cursor(struct fb_info *info, struct fb_cursor *cur)
{
	struct radeonfb_info *rinfo = info->par;
	u32 gen;

	if (rinfo->asleep)
		return -EPERM;
	if (cur->image.width > 64 || cur->image.height > 64)
		return -EINVAL;
	if (cur->set & FB_CUR_SETCMAP) {
		u32 fg = cur->image.fg_color, bg = cur->image.bg_color;

		OUTREG(CUR_CLR0, (info->cmap.red[bg] >> 8) << 16 | (info->cmap.green[bg] >> 8) << 8 |
		       info->cmap.blue[bg] >> 8);
		OUTREG(CUR_CLR1, (info->cmap.red[fg] >> 8) << 16 | (info->cmap.green[fg] >> 8) << 8 |
		       info->cmap.blue[fg] >> 8);
	}
	if ((cur->set & (FB_CUR_SETSHAPE | FB_CUR_SETIMAGE)) && cur->image.data && gw_radeon_cursor_mem(info)) {
		u8 __iomem *dst = gw_radeon_cursor_mem(info);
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
		OUTREG(CUR_HORZ_VERT_OFF, GW_CUR_LOCK | (xo << 16) | yo);
		OUTREG(CUR_HORZ_VERT_POSN, GW_CUR_LOCK | ((x < 0 ? 0 : x) << 16) | (y < 0 ? 0 : y));
		OUTREG(CUR_OFFSET, gw_radeon_cursor_base(info) + yo * 16);
		OUTREG(CUR_HORZ_VERT_POSN, ((x < 0 ? 0 : x) << 16) | (y < 0 ? 0 : y));
	}
	gen = INREG(CRTC_GEN_CNTL) & ~GW_CRTC_CUR_MODE_MASK; /* monochrome */
	if (cur->enable)
		gen |= CRTC_CUR_EN;
	else
		gen &= ~CRTC_CUR_EN;
	OUTREG(CRTC_GEN_CNTL, gen);
	return 0;
}

/* ---- attach --------------------------------------------------------------------- */

static struct fb_ops gw_radeon_ops;

static void gw_radeon_attach(struct fb_info *info)
{
	struct radeonfb_info *rinfo = info->par;

	gw_radeon_ops = *info->fbops;
	gw_radeon_ops.fb_imageblit = gw_radeon_imageblit;
	info->flags |= FBINFO_HWACCEL_IMAGEBLIT;
	if (info->fix.smem_len > 2 * GW_RADEON_CURSOR_SIZE) {
		info->fix.smem_len -= GW_RADEON_CURSOR_SIZE;
		rinfo->mapped_vram = min_t(unsigned long, rinfo->mapped_vram, info->fix.smem_len);
		if (gw_radeon_cursor_map(info))
			gw_radeon_ops.fb_cursor = gw_radeon_cursor;
	}
	info->fbops = &gw_radeon_ops;
}

static const struct gw_glue gw_radeon_glue = {
	.driver = "radeonfb",
	.ramp = true,
	.cursor_w = 64,
	.cursor_h = 64,
	.cursor_shape = gw_radeon_cursor_shape,
	.restore = gw_radeon_restore,
	.save = gw_radeon_save,
	.attach = gw_radeon_attach,
	.max_pixclock_khz = gw_radeon_max_pixclock,
};

static int gw_radeon_glue_init(void)
{
	gwcore_glue_register(&gw_radeon_glue);
	return 0;
}
gw_glue_initcall(gw_radeon_glue_init);
