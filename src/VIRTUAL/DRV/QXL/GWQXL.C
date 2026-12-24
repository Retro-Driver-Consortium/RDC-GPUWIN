/*
 * GPUWIN glue for qxl (QEMU's QXL adapter, SPICE; a DRM driver). Built in
 * place of drivers/gpu/drm/qxl/qxl_drv.c, which it includes unchanged. The
 * glue adds:
 *   - every colour depth: qxl shows 32 bpp only, GWKMS converts from system
 *     memory;
 *   - the firmware state, saved right before the driver's probe (Linux
 *     vgastate.c), and back to VGA text and forth: the driver's own suspend
 *     path and a reset, after which the adapter is a VGA; its resume path.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "qxl_drv.c"
#include <video/vga.h>
#include <linux/fb.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_QXL_MAX 4

static struct gw_qxl_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_qxl_fw[GW_QXL_MAX];
static int gw_qxl_frozen;

static void gw_qxl_save(struct pci_dev *pdev)
{
	struct gw_qxl_fw *fw = NULL;
	int i;

	if ((pdev->class >> 8) != PCI_CLASS_DISPLAY_VGA)
		return;                         /* a second QXL has no VGA */
	for (i = 0; i < GW_QXL_MAX && !fw; i++)
		if (!gw_qxl_fw[i].pdev || gw_qxl_fw[i].pdev == pdev)
			fw = &gw_qxl_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_qxl_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct gw_qxl_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_QXL_MAX; i++)
		if (gw_qxl_fw[i].pdev == pdev)
			fw = &gw_qxl_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	i = qxl_drm_freeze(pci_get_drvdata(pdev));
	if (i)
		return i;
	qxl_io_reset(to_qxl(pci_get_drvdata(pdev)));
	gw_qxl_frozen = 1;
	restore_vga(&fw->vga);
	return 0;
}

static void gw_qxl_leave_text(struct fb_info *info)
{
	struct drm_device *dev = pci_get_drvdata(to_pci_dev(info->device));

	if (!gw_qxl_frozen)
		return;
	gw_qxl_frozen = 0;
	qxl_io_reset(to_qxl(dev));
	qxl_drm_resume(dev, false);
}

static const struct gw_glue gw_qxl_glue = {
	.driver = "qxl",
	.restore = gw_qxl_restore,
	.leave_text = gw_qxl_leave_text,
	.save = gw_qxl_save,
	.kms_shadow = true,
};

static int gw_qxl_glue_init(void)
{
	gwcore_glue_register(&gw_qxl_glue);
	return 0;
}
gw_glue_initcall(gw_qxl_glue_init);
