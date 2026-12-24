/*
 * GPUWIN glue for ast (ASPEED AST2000 to AST2600 of servers), a DRM driver.
 * Built in place of upstream ast_drv.c, which it includes unchanged. ast sets
 * modes, copies a picture kept in memory and has the chip's pointer; the glue
 * adds the way back to VGA text and forth, with the legacy ports, which ast
 * turns off, open for it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ast_drv.c"
#include "../COMMON/GWVGAX.H"
#include "../../../COMMON/CORE/GWKMS.H"

static const u32 gw_ast_regs[] = {
	GW_CR(0x8c), GW_CR(0x8d), GW_CR(0x8e), GW_CR(0x91), GW_CR(0x92), GW_CR(0x93), GW_CR(0x94), GW_CR(0x95), GW_CR(0x96),
	GW_CR(0x97), GW_CR(0xa0), GW_CR(0xa3), GW_CR(0xa6), GW_CR(0xa7), GW_CR(0xa8), GW_CR(0xac), GW_CR(0xad), GW_CR(0xae),
	GW_CR(0xaf), GW_CR(0xb0), GW_CR(0xb6), GW_CR(0xbb), GW_CR(0xc0), GW_CR(0xc1), GW_CR(0xcb), GW_CR(0xfc),
};

static void gw_ast_save(struct pci_dev *pdev)
{
	gw_xr_out(GW_CR(0x80), AST_IO_VGACR80_PASSWORD);
	gw_vgax_save(pdev, gw_ast_regs, ARRAY_SIZE(gw_ast_regs));
}

static int gw_ast_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct ast_device *ast = to_ast_device((struct drm_device *)pci_get_drvdata(pdev));

	gwkms_off(info);
	ast_set_index_reg(ast, AST_IO_VGACRI, 0xa1, AST_IO_VGACRA1_MMIO_ENABLED);
	return gw_vgax_restore(pdev, gw_ast_regs, ARRAY_SIZE(gw_ast_regs)) ? 0 : -ENODEV;
}

static struct gw_glue gw_ast_glue = {
	.driver = DRIVER_NAME,
	.restore = gw_ast_restore,
	.save = gw_ast_save,
};

static int gw_ast_glue_init(void)
{
	gwcore_glue_register(&gw_ast_glue);
	return 0;
}
gw_glue_initcall(gw_ast_glue_init);
