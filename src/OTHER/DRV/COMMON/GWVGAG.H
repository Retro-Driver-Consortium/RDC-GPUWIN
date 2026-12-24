/*
 * GPUWIN: the whole glue of an fbdev driver that needs nothing but the way
 * back to VGA text: GW_VGAG_GLUE(name, driver, registers, unlock, last) saves
 * the listed registers and the VGA before the driver starts, and puts them
 * back. unlock() opens the chip's extended registers, last() runs at the end
 * of the way back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWVGAG_H
#define GPUWIN_GWVGAG_H

#include "GWVGAX.H"

#define GW_VGAG_GLUE(name, drv, regs, unlock, last, att)                                \
static void name##_save(struct pci_dev *pdev)                                           \
{                                                                                       \
	unlock();                                                                       \
	gw_vgax_save(pdev, regs, ARRAY_SIZE(regs));                                     \
}                                                                                       \
static int name##_restore(struct fb_info *info)                                         \
{                                                                                       \
	struct gw_vgax *x;                                                              \
	if (info->fbops->fb_sync)                                                       \
		info->fbops->fb_sync(info);                                             \
	unlock();                                                                       \
	x = gw_vgax_restore(to_pci_dev(info->device), regs, ARRAY_SIZE(regs));          \
	last();                                                                         \
	return x ? 0 : -ENODEV;                                                         \
}                                                                                       \
static struct gw_glue name##_glue = {                                                   \
	.driver = drv, .save = name##_save, .restore = name##_restore, .attach = att,   \
};                                                                                      \
static int name##_glue_init(void)                                                       \
{                                                                                       \
	gwcore_glue_register(&name##_glue);                                             \
	return 0;                                                                       \
}                                                                                       \
gw_glue_initcall(name##_glue_init)

static inline void gw_vgag_nothing(void) { }

#endif
