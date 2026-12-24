/*
 * GPUWIN glue for kyrofb (ST/PowerVR Kyro, Kyro II: STG4000). Built in place
 * of upstream kyro/fbdev.c, which it includes unchanged. kyrofb sets modes;
 * drawing is the processor's. The glue adds:
 *   - the timing that was asked for: kyrofb's check puts the timing of the
 *     mode before it into every request but a trial one;
 *   - no palette modes and only widths the scan-out counts (128 bits);
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "fbdev.c"
#include "../COMMON/GWVGAX.H"

#define GW_KYRO(r) offsetof(STG4000REG, r)
static struct fb_ops gw_kyro_ops;
static const u16 gw_kyro_mm[] = {
	GW_KYRO(DACPLLMode), GW_KYRO(DACPrimAddress), GW_KYRO(DACPrimSize), GW_KYRO(DACPixelFormat), GW_KYRO(DACHorTim1),
	GW_KYRO(DACHorTim2), GW_KYRO(DACHorTim3), GW_KYRO(DACVerTim1), GW_KYRO(DACVerTim2), GW_KYRO(DACVerTim3),
	GW_KYRO(DACStreamCtrl), GW_KYRO(DACBurstCtrl), GW_KYRO(DACSyncCtrl),
};

static void gw_kyro_save(struct pci_dev *pdev)
{
	struct gw_vgax *x = gw_vgax_save(pdev, NULL, 0);
	void __iomem *m = x ? ioremap(pci_resource_start(pdev, 1), 0x2000) : NULL;
	int i;

	if (!m)
		return;
	for (i = 0; i < ARRAY_SIZE(gw_kyro_mm); i++)
		x->dw[i] = readl(m + gw_kyro_mm[i]);
	iounmap(m);
}

static int gw_kyro_restore(struct fb_info *info)
{
	struct gw_vgax *x = gw_vgax_of(to_pci_dev(info->device), false);
	u8 __iomem *m = (u8 __iomem *)deviceInfo.pSTGReg;
	int i;

	if (!x)
		return -ENODEV;
	StopVTG(deviceInfo.pSTGReg);
	DisableRamdacOutput(deviceInfo.pSTGReg);
	DisableVGA(deviceInfo.pSTGReg);         /* its registers through their reset */
	for (i = 0; i < ARRAY_SIZE(gw_kyro_mm); i++)
		writel(x->dw[i], m + gw_kyro_mm[i]);
	return gw_vgax_restore(to_pci_dev(info->device), NULL, 0) ? 0 : -ENODEV;
}

static int gw_kyro_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	u32 act = var->activate;
	int r;

	if (var->xres * var->bits_per_pixel % 128 || (u64)var->xres * var->yres * var->bits_per_pixel / 8 > info->fix.smem_len)
		return -EINVAL;
	if (var->xres > 2048 || var->yres > 2048)
		return -EINVAL;
	var->activate = FB_ACTIVATE_TEST;
	r = kyrofb_check_var(var, info);
	var->activate = act;
	return r;
}

static void gw_kyro_attach(struct fb_info *info)
{
	gw_kyro_ops = *info->fbops;
	gw_kyro_ops.fb_check_var = gw_kyro_check_var;
	info->fbops = &gw_kyro_ops;
}

static struct gw_glue gw_kyro_glue = {
	.driver = "kyrofb",
	.restore = gw_kyro_restore,
	.save = gw_kyro_save,
	.attach = gw_kyro_attach,
};

static int gw_kyro_glue_init(void)
{
	gwcore_glue_register(&gw_kyro_glue);
	return 0;
}
gw_glue_initcall(gw_kyro_glue_init);
