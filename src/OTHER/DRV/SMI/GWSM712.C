/*
 * GPUWIN glue for sm712fb (Silicon Motion SM710, SM712, SM720). Built in place
 * of upstream sm712fb.c, which it includes unchanged. sm712fb has a table of
 * 60 Hz modes of 16, 24 and 32 bits for panels; drawing is the processor's.
 * The glue adds:
 *   - a no to modes outside that table (sm712fb takes them all and leaves the
 *     chip as it was), and the CRTC unlocked before the next one;
 *   - back to VGA text and forth.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sm712fb.c"
#include "../COMMON/GWVGAX.H"

static struct fb_ops gw_sm_ops;

/* what the table's modes write, but for what the driver never writes back */
static u8 gw_sm_sr[0xb0], gw_sm_cr[0x80];
static const struct { u8 set, from, to; } gw_sm_range[] = {
	{ 'S', 0x10, 0x24 }, { 'S', 0x31, 0x61 }, { 'S', 0x63, 0x6f }, { 'S', 0x72, 0x73 }, { 'S', 0x80, 0x93 }, { 'S', 0xa0, 0xaf },
	{ 'C', 0x30, 0x3a }, { 'C', 0x40, 0x4d },
};
static u8 gw_sm_cr9[0x18];

static void gw_sm_regs(bool put)
{
	int i, j;

	for (i = 0; i < ARRAY_SIZE(gw_sm_range); i++)
		for (j = gw_sm_range[i].from; j <= gw_sm_range[i].to; j++) {
			bool s = gw_sm_range[i].set == 'S';
			u8 *p = s ? &gw_sm_sr[j] : &gw_sm_cr[j];

			if (put)
				gw_xr_out(s ? GW_SR(j) : GW_CR(j), *p);
			else
				*p = gw_xr_in(s ? GW_SR(j) : GW_CR(j));
		}
	for (j = 0; j < 0x18; j++)
		if (put)
			gw_xr_out(GW_CR(0x90 + j), gw_sm_cr9[j]);
		else
			gw_sm_cr9[j] = gw_xr_in(GW_CR(0x90 + j));
}

static void gw_sm_save(struct pci_dev *pdev)
{
	if (gw_vgax_save(pdev, NULL, 0))
		gw_sm_regs(false);
}

static int gw_sm_restore(struct fb_info *info)
{
	struct smtcfb_info *sfb = info->par;

	writel(0, sfb->vp_regs + 0x00);         /* the picture is the VGA's again */
	writel(0, sfb->vp_regs + 0x10);
	gw_sm_regs(true);
	return gw_vgax_restore(to_pci_dev(info->device), NULL, 0) ? 0 : -ENODEV;
}

static int gw_sm_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	u32 line = var->xres + var->left_margin + var->right_margin + var->hsync_len;
	u32 lines = var->yres + var->upper_margin + var->lower_margin + var->vsync_len;
	u32 hz = var->pixclock ? PICOS2KHZ(var->pixclock) * 1000 / (line * lines) : 60;
	int i, r = smtc_check_var(var, info);

	if (r)
		return r;
	if (hz < 58 || hz > 62)
		return -EINVAL;
	/* the table's 1024x600 and 320x240 are pictures on a panel of 1024x768 */
	if (var->xres < 640 || (var->yres == 600 && var->xres != 800))
		return -EINVAL;
	if (var->xres_virtual != var->xres || var->xres * var->yres * (var->bits_per_pixel / 8) > info->fix.smem_len)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(vgamode); i++)
		if (vgamode[i].mmsizex == var->xres && vgamode[i].mmsizey == var->yres && vgamode[i].bpp == var->bits_per_pixel)
			return 0;
	return -EINVAL;
}

static int gw_sm_set_par(struct fb_info *info)
{
	gw_xr_mask(GW_CR(0x11), 0x00, 0x80);    /* the mode before may have locked CR0 to CR7 */
	return smtc_set_par(info);
}

static void gw_sm_attach(struct fb_info *info)
{
	gw_sm_ops = *info->fbops;
	gw_sm_ops.fb_check_var = gw_sm_check_var;
	gw_sm_ops.fb_set_par = gw_sm_set_par;
	info->fbops = &gw_sm_ops;
}

static struct gw_glue gw_sm_glue = {
	.driver = "smtcfb",
	.restore = gw_sm_restore,
	.save = gw_sm_save,
	.attach = gw_sm_attach,
};

static int gw_sm_glue_init(void)
{
	gwcore_glue_register(&gw_sm_glue);
	return 0;
}
gw_glue_initcall(gw_sm_glue_init);
