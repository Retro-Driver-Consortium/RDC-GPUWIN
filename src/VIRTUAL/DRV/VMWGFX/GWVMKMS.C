/*
 * GPUWIN glue for vmwgfx_kms.c, which it includes unchanged: an adapter without
 * the display topology registers (QEMU's vmware-svga) answers 0 when asked for
 * the number of its displays, and vmwgfx then takes the monitor for unplugged.
 * It has one.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "vmwgfx_kms.h"

static unsigned int gw_vmw_reg(struct vmw_private *vmw, unsigned int reg)
{
	unsigned int v = vmw_read(vmw, reg);

	return reg == SVGA_REG_NUM_DISPLAYS && !v ? 1 : v;
}
#define vmw_read gw_vmw_reg
#include "vmwgfx_kms.c"
