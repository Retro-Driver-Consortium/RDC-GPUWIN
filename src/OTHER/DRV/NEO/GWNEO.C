/*
 * GPUWIN glue for neofb (NeoMagic MagicGraph 128 to MagicMedia 256XL+). Built
 * in place of upstream neofb.c, which it includes unchanged. The NM2200 and
 * later fill, copy and draw text with the chip. The glue adds the way back to
 * VGA text and forth. The pointer is the core's own, drawn: neofb's code for
 * the chip's one is a comment.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "neofb.c"
#include "../COMMON/GWVGAG.H"

static const u32 gw_neo_regs[] = {
	GW_GR(0x90), GW_GR(0x0a), GW_GR(0x0e), GW_GR(0x0f), GW_GR(0x10), GW_GR(0x11), GW_GR(0x15), GW_GR(0x16), GW_GR(0x20),
	GW_GR(0x25), GW_GR(0x28), GW_GR(0x29), GW_GR(0x2a), GW_GR(0x30), GW_GR(0x32), GW_GR(0x33), GW_GR(0x34), GW_GR(0x35),
	GW_GR(0x36), GW_GR(0x37), GW_GR(0x38), GW_GR(0x8f), GW_GR(0x93), GW_GR(0x9b), GW_GR(0x9f), GW_CR(0x23), GW_CR(0x70),
};

static void gw_neo_unlock(void) { gw_xr_out(GW_GR(0x09), 0x26); }

GW_VGAG_GLUE(gw_neo, "neofb", gw_neo_regs, gw_neo_unlock, gw_vgag_nothing, NULL);
