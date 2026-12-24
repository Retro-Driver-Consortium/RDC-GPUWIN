/*
 * GPUWIN glue for chipsfb (Chips & Technologies 65550 of notebooks). Built in
 * place of upstream chipsfb.c, which it includes unchanged. chipsfb knows one
 * size, 800 x 600 at 60 Hz in 8 and 15 bits, and draws nothing; the glue adds
 * the way back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "chipsfb.c"
#include "../COMMON/GWVGAG.H"

#define GW_CX(i) GW_XR(0x3d6, i)
#define GW_FX(i) GW_XR(0x3d0, i)
static const u32 gw_ct_regs[] = {
	GW_CX(0xce), GW_CX(0xcc), GW_CX(0xcd), GW_CX(0xc8), GW_CX(0xc9), GW_CX(0xca), GW_CX(0xcb), GW_CX(0xcf), GW_CX(0xd0),
	GW_CX(0x09), GW_CX(0x0a), GW_CX(0x0b), GW_CX(0x20), GW_CX(0x40), GW_CX(0x41), GW_CX(0x42), GW_CX(0x80), GW_CX(0x81),
	GW_CX(0x82), GW_CX(0xa0), GW_CX(0xa8), GW_CX(0xce),
	GW_FX(0x01), GW_FX(0x03), GW_FX(0x04), GW_FX(0x05), GW_FX(0x08), GW_FX(0x0a), GW_FX(0x0b), GW_FX(0x10), GW_FX(0x11),
	GW_FX(0x20), GW_FX(0x21), GW_FX(0x22), GW_FX(0x23), GW_FX(0x24), GW_FX(0x26), GW_FX(0x27), GW_FX(0x30), GW_FX(0x31),
	GW_FX(0x32), GW_FX(0x33), GW_FX(0x34), GW_FX(0x35), GW_FX(0x36), GW_FX(0x37),
	GW_CR(0x30), GW_CR(0x31), GW_CR(0x32), GW_CR(0x33), GW_CR(0x40), GW_CR(0x41),
};

/* chipsfb expects the timing registers open; a VGA BIOS locks them */
static void gw_ct_unlock(void)
{
	gw_xr_mask(GW_CR(0x11), 0x00, 0x80);
}

/* what chipsfb sets once, when it starts, and VGA text undid */
static void gw_ct_leave_text(struct fb_info *info)
{
	gw_ct_unlock();
	chips_hw_init();
}

static struct fb_ops gw_ct_ops;
static u32 gw_ct_pal[16];

/* one size: chipsfb rounds every smaller one up to it. The colours' places
 * are there before the mode is set, not after */
static int gw_ct_check(struct fb_var_screeninfo *var, struct fb_info *info)
{
	int r;

	if (var->xres != 800 || var->yres != 600)
		return -EINVAL;
	r = chipsfb_check_var(var, info);
	if (r)
		return r;
	var->pixclock = chipsfb_var.pixclock * 5 / 2;           /* what the registers of the only mode give: 60 Hz */
	var->left_margin = 88;
	var->right_margin = 40;
	var->hsync_len = 128;
	var->upper_margin = 23;
	var->lower_margin = 1;
	var->vsync_len = 4;
	if (var->bits_per_pixel == 16) {
		var->red.offset = 10;
		var->green.offset = 5;
		var->blue.offset = 0;
		var->red.length = var->green.length = var->blue.length = 5;
	} else {
		var->red.offset = var->green.offset = var->blue.offset = 0;
		var->red.length = var->green.length = var->blue.length = 8;
	}
	return 0;
}

/* the colours of 15 bits for fbdev's own drawing: chipsfb keeps none */
static int gw_ct_color(u_int n, u_int r, u_int g, u_int b, u_int t, struct fb_info *info)
{
	if (n < 16)
		gw_ct_pal[n] = (r >> 11) << 10 | (g >> 11) << 5 | b >> 11;
	return chipsfb_setcolreg(n, r, g, b, t, info);
}

static void gw_ct_attach(struct fb_info *info)
{
	gw_ct_ops = *info->fbops;
	gw_ct_ops.fb_check_var = gw_ct_check;
	gw_ct_ops.fb_setcolreg = gw_ct_color;
	info->fbops = &gw_ct_ops;
	info->pseudo_palette = gw_ct_pal;
}

GW_VGAG_GLUE(gw_ct, "chipsfb", gw_ct_regs, gw_ct_unlock, gw_vgag_nothing, gw_ct_attach);

static int gw_ct_more(void)
{
	gw_ct_glue.leave_text = gw_ct_leave_text;
	return 0;
}
gw_glue_initcall(gw_ct_more);
