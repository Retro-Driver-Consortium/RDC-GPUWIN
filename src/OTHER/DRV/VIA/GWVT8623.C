/*
 * GPUWIN glue for vt8623fb (VIA VT8623, the CLE266's graphics). Built in place
 * of upstream vt8623fb.c, which it includes unchanged. vt8623fb sets modes and
 * pans; drawing is the processor's. The glue adds the way back to VGA text and
 * forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "vt8623fb.c"
#include "../COMMON/GWVGAG.H"

static const u32 gw_vt_regs[] = {
	GW_SR(0x15), GW_SR(0x16), GW_SR(0x17), GW_SR(0x18), GW_SR(0x1a), GW_SR(0x1c), GW_SR(0x1d), GW_SR(0x1e), GW_SR(0x2a),
	GW_SR(0x46), GW_SR(0x47),
	GW_CR(0x32), GW_CR(0x33), GW_CR(0x34), GW_CR(0x35), GW_CR(0x36), GW_CR(0x48), GW_CR(0x6a),
	GW_GR(0x20), GW_GR(0x21), GW_GR(0x22),
};

static void gw_vt_unlock(void)
{
	gw_xr_mask(GW_SR(0x10), 0x01, 0x01);
	gw_xr_mask(GW_CR(0x47), 0x00, 0x01);
}

GW_VGAG_GLUE(gw_vt, "vt8623fb", gw_vt_regs, gw_vt_unlock, gw_vgag_nothing, NULL);
