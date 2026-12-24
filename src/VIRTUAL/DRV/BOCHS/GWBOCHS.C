/*
 * GPUWIN glue for bochs (the QEMU and Bochs standard VGA, a DRM driver).
 * Built in place of drivers/gpu/drm/tiny/bochs.c, which it includes
 * unchanged. The glue adds:
 *   - the firmware state, saved right before the driver's probe: the VGA
 *     registers, fonts and palette through Linux vgastate.c;
 *   - back to VGA text: the outputs off through GWKMS, the VBE extensions
 *     off, the saved VGA state back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "bochs.c"
#include <video/vga.h>
#include <linux/fb.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_BOCHS_MAX 4

static struct gw_bochs_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_bochs_fw[GW_BOCHS_MAX];

static void gw_bochs_save(struct pci_dev *pdev)
{
	struct gw_bochs_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_BOCHS_MAX && !fw; i++)
		if (!gw_bochs_fw[i].pdev || gw_bochs_fw[i].pdev == pdev)
			fw = &gw_bochs_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_bochs_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct drm_device *dev = pci_get_drvdata(pdev);
	struct bochs_device *bochs = to_bochs_device(dev);
	struct gw_bochs_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_BOCHS_MAX; i++)
		if (gw_bochs_fw[i].pdev == pdev)
			fw = &gw_bochs_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	bochs_dispi_write(bochs, VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
	restore_vga(&fw->vga);
	return 0;
}

static const struct gw_glue gw_bochs_glue = {
	.driver = "bochs-drm",
	.restore = gw_bochs_restore,
	.save = gw_bochs_save,
};

static int gw_bochs_glue_init(void)
{
	gwcore_glue_register(&gw_bochs_glue);
	return 0;
}
gw_glue_initcall(gw_bochs_glue_init);
