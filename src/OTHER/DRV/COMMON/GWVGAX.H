/*
 * GPUWIN: what the glue of the fbdev drivers for VGA-compatible cards shares:
 * the firmware's state (extended registers from a list, then the VGA's own
 * registers, fonts and palette with Linux vgastate.c), saved right before the
 * driver's probe and put back for text; the pixel value of an fbdev colour.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWVGAX_H
#define GPUWIN_GWVGAX_H

#include <linux/pci.h>
#include <linux/fb.h>
#include <video/vga.h>
#include "../../../COMMON/CORE/GWGLUE.H"

#define GW_VGAX_MAX 4
#define GW_VGAX_REGS 160

/* a register behind an index port; GW_XR(0x3c4, 8) to GW_XR(0x3c4, 8) */
#define GW_XR(port, index) ((u32)(port) << 8 | (index))
#define GW_CR(i) GW_XR(0x3d4, i)
#define GW_SR(i) GW_XR(0x3c4, i)
#define GW_GR(i) GW_XR(0x3ce, i)

struct gw_vgax {
	struct pci_dev *pdev;
	struct vgastate vga;
	bool vga_saved;
	u8 reg[GW_VGAX_REGS];
	u32 dw[16];                     /* for the glue's own registers */
};

static struct gw_vgax gw_vgax[GW_VGAX_MAX];

static struct gw_vgax *gw_vgax_of(struct pci_dev *pdev, bool add)
{
	int i;

	for (i = 0; i < GW_VGAX_MAX; i++) {
		if (gw_vgax[i].pdev == pdev)
			return &gw_vgax[i];
		if (!gw_vgax[i].pdev && add) {
			gw_vgax[i].pdev = pdev;
			return &gw_vgax[i];
		}
	}
	return NULL;
}

static u8 gw_xr_in(u32 r)
{
	outb(r & 0xff, r >> 8);
	return inb((r >> 8) + 1);
}

static void gw_xr_out(u32 r, u8 v)
{
	outb(r & 0xff, r >> 8);
	outb(v, (r >> 8) + 1);
}

static void gw_xr_mask(u32 r, u8 v, u8 mask)
{
	gw_xr_out(r, (gw_xr_in(r) & ~mask) | (v & mask));
}

/* true the first time (the card's own registers may then be saved as well) */
static struct gw_vgax *gw_vgax_save(struct pci_dev *pdev, const u32 *list, int n)
{
	struct gw_vgax *x = gw_vgax_of(pdev, true);
	int i;

	if (!x || x->vga_saved)
		return NULL;
	for (i = 0; i < n && i < GW_VGAX_REGS; i++)
		x->reg[i] = gw_xr_in(list[i]);
	x->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	x->vga_saved = save_vga(&x->vga) == 0;
	return x;
}

static struct gw_vgax *gw_vgax_restore(struct pci_dev *pdev, const u32 *list, int n)
{
	struct gw_vgax *x = gw_vgax_of(pdev, false);
	int i;

	if (!x || !x->vga_saved)
		return NULL;
	for (i = 0; i < n && i < GW_VGAX_REGS; i++)
		gw_xr_out(list[i], x->reg[i]);
	restore_vga(&x->vga);
	return x;
}

/* the pixel of an fbdev drawing colour, repeated to 32 bits */
static u32 gw_fb_pixel(struct fb_info *info, u32 color)
{
	u32 bpp = info->var.bits_per_pixel;

	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		color = ((u32 *)info->pseudo_palette)[color];
	if (bpp == 8)
		color = (color & 0xff) * 0x01010101u;
	else if (bpp <= 16)
		color = (color & 0xffff) * 0x00010001u;
	return color;
}

/* the palette's lightest and darkest entries, for pointers whose colours are
 * numbers in it: gw_pal_setcolreg stands before the driver's own fb_setcolreg */
static int (*gw_pal_next)(unsigned int, unsigned int, unsigned int, unsigned int, unsigned int, struct fb_info *);
static u8 gw_pal_white = 0xff, gw_pal_black;

static int gw_pal_setcolreg(unsigned int n, unsigned int r, unsigned int g, unsigned int b, unsigned int t,
			    struct fb_info *info)
{
	static u8 light[256];
	int i;

	if (n < 256 && info->var.bits_per_pixel == 8) {
		light[n] = ((r >> 8) * 2 + (g >> 8) * 5 + (b >> 8)) >> 3;
		if (n == gw_pal_white || n == gw_pal_black || light[n] > light[gw_pal_white] || light[n] < light[gw_pal_black])
			for (i = 0; i < 256; i++) {
				if (light[i] > light[gw_pal_white])
					gw_pal_white = i;
				if (light[i] < light[gw_pal_black])
					gw_pal_black = i;
			}
	}
	return gw_pal_next(n, r, g, b, t, info);
}

#endif
