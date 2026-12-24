/*
 * GPUWIN glue for arkfb (ARK Logic 2000PV). Built in place of upstream
 * arkfb.c, which it includes unchanged. arkfb sets modes and pans; drawing is
 * the processor's. The glue adds a no to lines the chip cannot count (its
 * offset has 9 bits, arkfb takes 10) and the way back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "arkfb.c"
#include "../COMMON/GWVGAG.H"

static const u32 gw_ark_regs[] = {
	GW_SR(0x10), GW_SR(0x11), GW_SR(0x12), GW_SR(0x13), GW_SR(0x14), GW_SR(0x15), GW_SR(0x16), GW_SR(0x18), GW_SR(0x1c),
	GW_CR(0x40), GW_CR(0x41), GW_CR(0x42), GW_CR(0x44), GW_CR(0x46),
};

static void gw_ark_dac(void)            /* the RAMDAC back to eight bits a pixel */
{
	u8 v = gw_xr_in(GW_SR(0x1c));

	gw_xr_out(GW_SR(0x1c), v | 0x80);
	outb(0x00, 0x3c6);
	gw_xr_out(GW_SR(0x1c), v & 0x7f);
	outb(0xff, 0x3c6);
}

static struct fb_ops gw_ark_ops;

static int gw_ark_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	int r = arkfb_check_var(var, info);

	return r ? r : var->xres_virtual * var->bits_per_pixel / 64 > 511 ? -EINVAL : 0;
}

static void gw_ark_attach(struct fb_info *info)
{
	gw_ark_ops = *info->fbops;
	gw_ark_ops.fb_check_var = gw_ark_check_var;
	info->fbops = &gw_ark_ops;
}

GW_VGAG_GLUE(gw_ark, "arkfb", gw_ark_regs, gw_vgag_nothing, gw_ark_dac, gw_ark_attach);
