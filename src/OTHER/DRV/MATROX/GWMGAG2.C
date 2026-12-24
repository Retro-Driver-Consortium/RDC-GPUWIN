/*
 * GPUWIN glue for mgag200 (Matrox G200 of PCI and AGP cards, the G200e of
 * servers), a DRM driver. Built in place of upstream mgag200_drv.c, which it
 * includes unchanged. mgag200 sets modes and copies a picture kept in memory;
 * the glue adds the way back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "mgag200_drv.c"
#include "../COMMON/GWVGAX.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_EXT(i) GW_XR(0x3de, i)
static const u32 gw_mg_regs[] = {
	GW_EXT(0), GW_EXT(1), GW_EXT(2), GW_EXT(3), GW_EXT(4), GW_EXT(5), GW_EXT(6),
};
static const u8 gw_mg_dac[] = { MGA1064_MUL_CTL, MGA1064_MISC_CTL, MGA1064_PIX_CLK_CTL };
static struct gw_glue gw_mg_glue;
static u8 gw_mg_ext3 = 0x80, gw_mg_gr6 = 0x05;        /* of the last mode, for the way back to it */

static void gw_mg_save(struct pci_dev *pdev)
{
	struct gw_vgax *x = gw_vgax_save(pdev, gw_mg_regs, ARRAY_SIZE(gw_mg_regs));
	void __iomem *m = x ? ioremap(pci_resource_start(pdev, 1), 0x4000) : NULL;
	int i;

	if (!m)
		return;
	for (i = 0; i < ARRAY_SIZE(gw_mg_dac); i++) {
		writeb(gw_mg_dac[i], m + DAC_INDEX);
		x->dw[i] = readb(m + DAC_DATA);
	}
	iounmap(m);
}

static int gw_mg_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct mga_device *mdev = to_mga_device((struct drm_device *)pci_get_drvdata(pdev));
	struct gw_vgax *x = gw_vgax_of(pdev, false);
	int i;

	if (!x)
		return -ENODEV;
	gwkms_off(info);
	RREG_ECRT(0x03, gw_mg_ext3);
	WREG8(GFX_INDEX, 6);
	gw_mg_gr6 = RREG8(GFX_DATA);
	for (i = 0; i < ARRAY_SIZE(gw_mg_dac); i++)
		WREG_DAC(gw_mg_dac[i], x->dw[i]);
	return gw_vgax_restore(pdev, gw_mg_regs, ARRAY_SIZE(gw_mg_regs)) ? 0 : -ENODEV;
}

/* what mgag200 sets once, when it starts, and VGA text undid */
static void gw_mg_leave_text(struct fb_info *info)
{
	struct mga_device *mdev = to_mga_device((struct drm_device *)pci_get_drvdata(to_pci_dev(info->device)));

	mgag200_init_registers(mdev);
	WREG_ECRT(0x03, gw_mg_ext3 | MGAREG_CRTCEXT3_MGAMODE);
	WREG_GFX(6, gw_mg_gr6);
}

static struct gw_glue gw_mg_glue = {
	.driver = DRIVER_NAME,
	.restore = gw_mg_restore,
	.save = gw_mg_save,
	.leave_text = gw_mg_leave_text,
};

static int gw_mg_glue_init(void)
{
	gwcore_glue_register(&gw_mg_glue);
	return 0;
}
gw_glue_initcall(gw_mg_glue_init);
