/*
 * GPUWIN glue for matroxfb (Matrox Millennium, Millennium II, Mystique, G100
 * to G550). Built in place of upstream matroxfb_base.c, which it includes
 * unchanged. matroxfb fills, copies and draws text with the chip itself; the
 * glue adds:
 *   - the RAMDAC's pointer with Windows' AND/XOR shapes: the TVP3026's of the
 *     Millenniums, the chip's own of the others;
 *   - back to VGA text and forth: the RAMDAC's, the extended CRTC's and the
 *     VGA's registers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "matroxfb_base.c"
#include "../COMMON/GWVGAX.H"

/* the TVP3026, as matroxfb_Ti3026.c names it */
#define TVP3026_PALWRADD 0x00
#define TVP3026_CURCOLWRADD 0x04
#define TVP3026_CLCOLOR0 0x01
#define TVP3026_CURCOLDATA 0x05
#define TVP3026_CURRAMDATA 0x0b
#define TVP3026_CURPOSXL 0x0c
#define TVP3026_CURPOSXH 0x0d
#define TVP3026_CURPOSYL 0x0e
#define TVP3026_CURPOSYH 0x0f
#define TVP3026_XCURCTRL 0x06
#define TVP3026_XCURCTRL_XGA 0x02

static const u32 gw_mga_regs[] = {
	GW_XR(0x3de, 0), GW_XR(0x3de, 1), GW_XR(0x3de, 2), GW_XR(0x3de, 3), GW_XR(0x3de, 4), GW_XR(0x3de, 5),
	GW_XR(0x3de, 6), GW_XR(0x3de, 7), GW_XR(0x3de, 8),
};
static const u8 gw_mga_dac1064[] = {
	0x18, 0x19, 0x1a, 0x1b, 0x1d, 0x1e, 0x2a, 0x38, 0x40, 0x41, 0x42, 0x43,
	0x44, 0x45, 0x46, 0x48, 0x49, 0x4a, 0x4c, 0x4d, 0x4e,
};
static const u8 gw_mga_dac3026[] = { 0x06, 0x0f, 0x18, 0x19, 0x1a, 0x1c, 0x1d, 0x1e, 0x38, 0x39 };

static struct gw_mga_fw {
	struct pci_dev *pdev;
	u8 dac[32], pix[3], loop[3];
	u32 option;
} gw_mga_fw[GW_VGAX_MAX];

static struct gw_glue gw_mga_glue;
static int (*gw_mga_set_par0)(struct fb_info *);

static bool gw_mga_3026(struct pci_dev *pdev)
{
	return pdev->device == PCI_DEVICE_ID_MATROX_MIL || pdev->device == PCI_DEVICE_ID_MATROX_MIL_2 ||
	       pdev->device == PCI_DEVICE_ID_MATROX_MIL_2_AGP;
}

/* the BAR of the registers: 0 on the oldest chips (dev_list's DEVF_SWAPS) */
static int gw_mga_bar(struct pci_dev *pdev)
{
	return pdev->device == PCI_DEVICE_ID_MATROX_MIL ||
	       ((pdev->device == PCI_DEVICE_ID_MATROX_MYS || pdev->device == PCI_DEVICE_ID_MATROX_MYS_AGP) &&
		pdev->revision <= 2) ? 0 : 1;
}

static u8 gw_mga_in(void __iomem *m, u8 r)
{
	writeb(r, m + M_RAMDAC_BASE + M_X_INDEX);
	return readb(m + M_RAMDAC_BASE + M_X_DATAREG);
}

static void gw_mga_out(void __iomem *m, u8 r, u8 v)
{
	writeb(r, m + M_RAMDAC_BASE + M_X_INDEX);
	writeb(v, m + M_RAMDAC_BASE + M_X_DATAREG);
}

static void gw_mga_save(struct pci_dev *pdev)
{
	struct gw_vgax *x = gw_vgax_save(pdev, gw_mga_regs, ARRAY_SIZE(gw_mga_regs));
	struct gw_mga_fw *fw;
	void __iomem *m;
	int i;

	if (!x)
		return;
	fw = &gw_mga_fw[x - gw_vgax];
	pci_read_config_dword(pdev, PCI_OPTION_REG, &fw->option);
	m = ioremap(pci_resource_start(pdev, gw_mga_bar(pdev)), 0x4000);
	if (!m)
		return;
	if (gw_mga_3026(pdev)) {
		for (i = 0; i < ARRAY_SIZE(gw_mga_dac3026); i++)
			fw->dac[i] = gw_mga_in(m, gw_mga_dac3026[i]);
		for (i = 0; i < 3; i++) {
			gw_mga_out(m, 0x2c, i * 0x15);
			fw->pix[i] = gw_mga_in(m, 0x2d);
			gw_mga_out(m, 0x2c, i * 0x15);
			fw->loop[i] = gw_mga_in(m, 0x2f);
		}
	} else {
		for (i = 0; i < ARRAY_SIZE(gw_mga_dac1064); i++)
			fw->dac[i] = gw_mga_in(m, gw_mga_dac1064[i]);
	}
	fw->pdev = pdev;
	iounmap(m);
	/* matroxfb measures the memory while the VGA part is still in text mode;
	 * 86Box's model sends the frame buffer through it then: packed pixels */
	gw_xr_out(GW_SR(2), 0x0f);
	gw_xr_out(GW_SR(4), 0x0e);
	gw_xr_out(GW_GR(5), 0x40);
	gw_xr_out(GW_GR(6), 0x05);
	gw_xr_out(GW_GR(8), 0xff);
}

static int gw_mga_restore(struct fb_info *info)
{
	struct matrox_fb_info *minfo = info2minfo(info);
	struct pci_dev *pdev = minfo->pcidev;
	struct gw_vgax *x = gw_vgax_of(pdev, false);
	struct gw_mga_fw *fw = x ? &gw_mga_fw[x - gw_vgax] : NULL;
	void __iomem *m = minfo->mmio.vbase.vaddr;
	int i;

	if (!fw || fw->pdev != pdev)
		return -ENODEV;
	pci_write_config_dword(pdev, PCI_OPTION_REG, fw->option);
	if (gw_mga_3026(pdev)) {
		for (i = 0; i < 3; i++) {
			gw_mga_out(m, 0x2c, i * 0x15);
			gw_mga_out(m, 0x2d, fw->pix[i]);
			gw_mga_out(m, 0x2c, i * 0x15);
			gw_mga_out(m, 0x2f, fw->loop[i]);
		}
		for (i = 0; i < ARRAY_SIZE(gw_mga_dac3026); i++)
			gw_mga_out(m, gw_mga_dac3026[i], fw->dac[i]);
	} else {
		gw_mga_out(m, 0x06, 0);
		for (i = 0; i < ARRAY_SIZE(gw_mga_dac1064); i++)
			gw_mga_out(m, gw_mga_dac1064[i], fw->dac[i]);
	}
	return gw_vgax_restore(pdev, gw_mga_regs, ARRAY_SIZE(gw_mga_regs)) ? 0 : -ENODEV;
}

/* ---- the pointer ------------------------------------------------------------------ */

static u32 gw_mga_cur;          /* its place in video memory (all but the Millenniums) */

static int gw_mga_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct matrox_fb_info *minfo = info2minfo(info);
	void __iomem *m = minfo->mmio.vbase.vaddr;
	int x, y, k, bpr = (w + 7) / 8;

	if (w > 64 || h > 64)
		return -EINVAL;
	if (gw_mga_3026(minfo->pcidev)) {       /* the RAMDAC's memory: the XOR plane, then the AND plane */
		u8 ctl = gw_mga_in(m, TVP3026_XCURCTRL) & ~0x0f;

		for (k = 0; k < 4; k++) {       /* in four parts of 256 bytes */
			gw_mga_out(m, TVP3026_XCURCTRL, ctl | k << 2);
			writeb(0, m + M_RAMDAC_BASE + TVP3026_PALWRADD);
			for (y = 0; y < 32; y++)
				for (x = 0; x < 8; x++) {
					int row = y + (k & 1) * 32;
					bool in = row < h && x < bpr;

					writeb(k < 2 ? (in ? xor_mask[row * bpr + x] : 0) :
						       (in ? and_mask[row * bpr + x] : 0xff),
					       m + M_RAMDAC_BASE + TVP3026_CURRAMDATA);
				}
		}
		gw_mga_out(m, TVP3026_XCURCTRL, ctl);
	} else {                                /* 64 pixels of the XOR mask, 64 of the AND mask, last byte first */
		u8 __iomem *p = (u8 __iomem *)minfo->video.vbase.vaddr + gw_mga_cur;

		for (y = 0; y < 64; y++, p += 16)
			for (x = 0; x < 8; x++) {
				bool in = y < h && x < bpr;

				writeb(in ? xor_mask[y * bpr + x] : 0, p + 7 - x);
				writeb(in ? and_mask[y * bpr + x] : 0xff, p + 15 - x);
			}
	}
	return 0;
}

static int gw_mga_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct matrox_fb_info *minfo = info2minfo(info);
	void __iomem *m = minfo->mmio.vbase.vaddr;
	bool dac3026 = gw_mga_3026(minfo->pcidev), c8 = info->var.bits_per_pixel == 8;
	int i;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 64 && c->image.height <= 64) {
		u8 a[64 * 8], x[64 * 8];        /* fbdev's own cursor: set bits the foreground */
		int n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_mga_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {
		int px = (int)c->image.dx - (int)c->hot.x + 64, py = (int)c->image.dy - (int)c->hot.y + 64;

		px = clamp(px, 0, 4095);
		py = clamp(py, 0, 4095);
		writeb(px, m + M_RAMDAC_BASE + TVP3026_CURPOSXL);
		writeb(px >> 8, m + M_RAMDAC_BASE + TVP3026_CURPOSXH);
		writeb(py, m + M_RAMDAC_BASE + TVP3026_CURPOSYL);
		writeb(py >> 8, m + M_RAMDAC_BASE + TVP3026_CURPOSYH);
	}
	if (dac3026) {
		if (c->enable) {
			writeb(TVP3026_CLCOLOR0, m + M_RAMDAC_BASE + TVP3026_CURCOLWRADD);
			for (i = 0; i < 6; i++)         /* black, white */
				writeb(i < 3 ? 0 : 0xff, m + M_RAMDAC_BASE + TVP3026_CURCOLDATA);
		}
		gw_mga_out(m, TVP3026_XCURCTRL, c->enable ? TVP3026_XCURCTRL_XGA : 0);
	} else {
		if (c->enable) {
			gw_mga_out(m, 0x04, gw_mga_cur >> 10);
			gw_mga_out(m, 0x05, gw_mga_cur >> 18);
			for (i = 0; i < 3; i++) {
				/* (through the palette in 86Box's model: in 8 bits the
				 * numbers of black and white, in Windows 0 and 255) */
				gw_mga_out(m, 0x08 + i, c8 ? gw_pal_black : 0);
				gw_mga_out(m, 0x0c + i, c8 ? gw_pal_white : 0xff);
			}
		}
		gw_mga_out(m, 0x06, c->enable ? 2 : 0);
	}
	return 0;
}

/* matroxfb's own set_par writes the operations again for every depth */
static int gw_mga_set_par(struct fb_info *info)
{
	struct matrox_fb_info *minfo = info2minfo(info);
	int i, r = gw_mga_set_par0(info);

	minfo->fbops.fb_cursor = gw_mga_cursor;
	if (info->var.bits_per_pixel > 8) {     /* the pointer's white (matroxfb writes the entries it needs) */
		mga_outb(M_DAC_REG, 255);
		for (i = 0; i < 3; i++)
			mga_outb(M_DAC_VAL, 255);
	}
	return r;
}

static void gw_mga_attach(struct fb_info *info)
{
	struct matrox_fb_info *minfo = info2minfo(info);

	gw_mga_set_par0 = minfo->fbops.fb_set_par;
	minfo->fbops.fb_set_par = gw_mga_set_par;
	gw_pal_next = minfo->fbops.fb_setcolreg;
	minfo->fbops.fb_setcolreg = gw_pal_setcolreg;
	minfo->fbops.fb_cursor = gw_mga_cursor;
	if (!gw_mga_3026(minfo->pcidev)) {      /* the last KB of video memory is the pointer's */
		minfo->video.len_usable -= PAGE_SIZE;
		info->fix.smem_len = minfo->video.len_usable - minfo->curr.ydstorg.bytes;
		gw_mga_cur = minfo->video.len_usable;
	}
	gw_mga_glue.cursor_shape = gw_mga_cursor_shape;
	gw_mga_glue.cursor_w = gw_mga_glue.cursor_h = 64;
}

/* the G200 on cards and in servers is mgag200's, which the bench has seen on it */
static int gw_mga_accept(struct pci_dev *pdev)
{
	return pdev->device < 0x0520 || pdev->device > 0x053f || pdev->device == 0x0525;
}

static struct gw_glue gw_mga_glue = {
	.driver = "matroxfb",
	.accept = gw_mga_accept,
	.restore = gw_mga_restore,
	.save = gw_mga_save,
	.attach = gw_mga_attach,
};

static int gw_mga_glue_init(void)
{
	gwcore_glue_register(&gw_mga_glue);
	return 0;
}
gw_glue_initcall(gw_mga_glue_init);
