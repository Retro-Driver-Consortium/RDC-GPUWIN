/*
 * GPUWIN glue for cirrus-qemu (QEMU's Cirrus Logic GD5446, a DRM driver that
 * binds only the emulated chip). Built in place of
 * drivers/gpu/drm/tiny/cirrus-qemu.c, which it includes unchanged. The glue adds:
 *   - the firmware state, saved right before the driver's probe: the VGA
 *     registers, fonts and palette through Linux vgastate.c;
 *   - back to VGA text: the outputs off through GWKMS, the Cirrus extended
 *     modes off, the saved VGA state back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cirrus-qemu.c"
#include <video/vga.h>
#include <linux/fb.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_CIRRUS_MAX 4

static struct gw_cirrus_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_cirrus_fw[GW_CIRRUS_MAX];

static void gw_cirrus_save(struct pci_dev *pdev)
{
	struct gw_cirrus_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_CIRRUS_MAX && !fw; i++)
		if (!gw_cirrus_fw[i].pdev || gw_cirrus_fw[i].pdev == pdev)
			fw = &gw_cirrus_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_cirrus_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct drm_device *dev = pci_get_drvdata(pdev);
	struct cirrus_device *cirrus = to_cirrus(dev);
	struct gw_cirrus_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_CIRRUS_MAX; i++)
		if (gw_cirrus_fw[i].pdev == pdev)
			fw = &gw_cirrus_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	/* the extended modes off: SR7 (linear, packed pixels), the hidden DAC register */
	wreg_seq(cirrus, 0x07, 0x00);
	iowrite8(0xff, cirrus->mmio + VGA_DAC_MASK);
	wreg_hdr(cirrus, 0x00);
	restore_vga(&fw->vga);
	return 0;
}

/* The hidden DAC register is behind four reads of the pixel mask register,
 * counted by the chip; a DOS program or the VDD that read the mask leaves the
 * count somewhere, the driver's own write then goes to the mask and 16 bpp
 * comes out as 15. A write starts the count anew. */
static void gw_cirrus_leave_text(struct fb_info *info)
{
	struct drm_device *dev = pci_get_drvdata(to_pci_dev(info->device));

	iowrite8(0xff, to_cirrus(dev)->mmio + VGA_DAC_MASK);
}

static const struct gw_glue gw_cirrus_glue = {
	.driver = DRIVER_NAME,
	.restore = gw_cirrus_restore,
	.leave_text = gw_cirrus_leave_text,
	.save = gw_cirrus_save,
};

static int gw_cirrus_glue_init(void)
{
	gwcore_glue_register(&gw_cirrus_glue);
	return 0;
}
gw_glue_initcall(gw_cirrus_glue_init);
