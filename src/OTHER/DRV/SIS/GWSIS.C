/*
 * GPUWIN glue for sisfb (SiS 300, 305, 540, 630, 315, 330, 650, 740 and
 * relatives, XGI Volari). Built in place of upstream sis_main.c, which it
 * includes unchanged. sisfb sets the modes of its own table and draws fills and
 * copies with the chip; the glue adds the way back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sis_main.c"
#include "../COMMON/GWVGAG.H"

/* not SR14h (the memory's size), SR15h to SR1Dh of the memory's timing, SR11h (DDC) */
static const u32 gw_sis_regs[] = {
	GW_SR(0x06), GW_SR(0x07), GW_SR(0x08), GW_SR(0x09), GW_SR(0x0a), GW_SR(0x0b), GW_SR(0x0c), GW_SR(0x0d), GW_SR(0x0e),
	GW_SR(0x0f), GW_SR(0x10), GW_SR(0x12), GW_SR(0x16), GW_SR(0x17), GW_SR(0x1e), GW_SR(0x1f), GW_SR(0x20), GW_SR(0x21),
	GW_SR(0x26), GW_SR(0x27), GW_SR(0x2a), GW_SR(0x2b), GW_SR(0x2c), GW_SR(0x2d), GW_SR(0x2e), GW_SR(0x31), GW_SR(0x32),
	GW_SR(0x37), GW_SR(0x3b),
	GW_CR(0x19), GW_CR(0x1a), GW_CR(0x30), GW_CR(0x31), GW_CR(0x33), GW_CR(0x34), GW_CR(0x35), GW_CR(0x51), GW_CR(0x52),
	GW_CR(0x55), GW_CR(0x58), GW_CR(0x5b), GW_CR(0x63),
};

static void gw_sis_unlock(void)
{
	gw_xr_out(GW_SR(IND_SIS_PASSWORD), SIS_PASSWORD);
}

/* sisfb fills its fix record at the first mode only; the core asks before */
static void gw_sis_attach(struct fb_info *info)
{
	if (!info->fix.smem_len)
		sisfb_get_fix(&info->fix, -1, info);
}

GW_VGAG_GLUE(gw_sis, "sisfb", gw_sis_regs, gw_sis_unlock, gw_vgag_nothing, gw_sis_attach);
