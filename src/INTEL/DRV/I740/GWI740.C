/*
 * GPUWIN glue for i740fb (Intel 740, Real3D StarFighter). Built in place of
 * upstream i740fb.c, which it includes unchanged.
 *
 * i740fb draws with the CPU and keeps no state for a return to VGA text.
 * The glue adds:
 *   - the firmware state, saved right before the driver's probe: the i740
 *     extension registers (XR, CR30-CR70, MR3C) through the MMIO BAR and
 *     the VGA registers, fonts and palette through Linux vgastate.c; put
 *     back for VGA text;
 *   - the pixel clock limits of i740fb_decode_var (DAC speed per depth,
 *     memory) in check_var, which i740fb applies only in set_par, so that
 *     the mode list offers only modes set_par accepts.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "i740fb.c"
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_I740_MAX 4

static const u8 gw_i740_xr[] = {
	IO_CTNL, ADDRESS_MAPPING, BITBLT_CNTL, DISPLAY_CNTL, DRAM_EXT_CNTL, DPMS_SYNC_SELECT,
	PIXPIPE_CONFIG_0, PIXPIPE_CONFIG_1, PIXPIPE_CONFIG_2, VCLK2_VCO_M, VCLK2_VCO_N,
	VCLK2_VCO_MN_MSBS, VCLK2_VCO_DIV_SEL, PLL_CNTL,
};
static const u8 gw_i740_cr[] = {
	EXT_VERT_TOTAL, EXT_VERT_DISPLAY, EXT_VERT_SYNC_START, EXT_VERT_BLANK_START, EXT_HORIZ_TOTAL,
	EXT_HORIZ_BLANK, EXT_START_ADDR, EXT_OFFSET, EXT_START_ADDR_HI, INTERLACE_CNTL,
};

static struct gw_i740_fw {
	struct pci_dev *pdev;
	u8 xr[ARRAY_SIZE(gw_i740_xr)];
	u8 cr[ARRAY_SIZE(gw_i740_cr)];
	u8 mr3c;
	struct vgastate vga;
	int vga_saved;
} gw_i740_fw[GW_I740_MAX];

static void gw_i740_save(struct pci_dev *pdev)
{
	struct i740fb_par tmp;
	struct gw_i740_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_I740_MAX && !fw; i++)
		if (!gw_i740_fw[i].pdev || gw_i740_fw[i].pdev == pdev)
			fw = &gw_i740_fw[i];
	if (!fw || !pci_resource_start(pdev, 1))
		return;
	memset(&tmp, 0, sizeof(tmp));
	tmp.regs = ioremap(pci_resource_start(pdev, 1), 0x1000);
	if (!tmp.regs)
		return;
	fw->pdev = pdev;
	for (i = 0; i < ARRAY_SIZE(gw_i740_xr); i++)
		fw->xr[i] = i740inreg(&tmp, XRX, gw_i740_xr[i]);
	for (i = 0; i < ARRAY_SIZE(gw_i740_cr); i++)
		fw->cr[i] = i740inreg(&tmp, VGA_CRT_IC, gw_i740_cr[i]);
	fw->mr3c = i740inreg(&tmp, MRX, COL_KEY_CNTL_1);
	iounmap(tmp.regs);
	if (!fw->vga_saved) {
		memset(&fw->vga, 0, sizeof(fw->vga));
		fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
		fw->vga_saved = save_vga(&fw->vga) == 0;
	}
}

static int gw_i740_restore(struct fb_info *info)
{
	struct i740fb_par *par = info->par;
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct gw_i740_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_I740_MAX; i++)
		if (gw_i740_fw[i].pdev && gw_i740_fw[i].pdev == pdev)
			fw = &gw_i740_fw[i];
	if (!fw)
		return -ENODEV;
	vga_protect(par);
	for (i = 0; i < ARRAY_SIZE(gw_i740_xr); i++)
		i740outreg(par, XRX, gw_i740_xr[i], fw->xr[i]);
	for (i = 0; i < ARRAY_SIZE(gw_i740_cr); i++)
		i740outreg(par, VGA_CRT_IC, gw_i740_cr[i], fw->cr[i]);
	i740outreg(par, MRX, COL_KEY_CNTL_1, fw->mr3c);
	if (fw->vga_saved)
		restore_vga(&fw->vga);
	vga_unprotect(par);
	return 0;
}

/* i740fb_check_var and the limits i740fb_decode_var applies in set_par,
 * on a scratch copy of the driver state */
static int gw_i740_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	struct i740fb_par *tmp;
	int r = i740fb_check_var(var, info);

	if (r)
		return r;
	tmp = kmalloc(sizeof(*tmp), GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;
	memcpy(tmp, info->par, sizeof(*tmp));
	r = i740fb_decode_var(var, tmp, info);
	kfree(tmp);
	return r;
}

static struct fb_ops gw_i740_ops;

static void gw_i740_attach(struct fb_info *info)
{
	gw_i740_ops = *info->fbops;
	gw_i740_ops.fb_check_var = gw_i740_check_var;
	info->fbops = &gw_i740_ops;
}

static const struct gw_glue gw_i740_glue = {
	.driver = "i740fb",
	.restore = gw_i740_restore,
	.save = gw_i740_save,
	.attach = gw_i740_attach,
};

static int gw_i740_glue_init(void)
{
	gwcore_glue_register(&gw_i740_glue);
	return 0;
}
gw_glue_initcall(gw_i740_glue_init);
