/*
 * GPUWIN glue for amdgpu (Sea and Volcanic Islands, GCN 2 and 3, and
 * later: Polaris, Vega, Navi/RDNA 1 to 4 and the APUs).
 *
 * amdgpu's own ID table names the Southern Islands chips too; GPUWIN
 * leaves those to radeon, which has its own glue, and takes the Sea Islands
 * and what radeon does not know.
 *
 * Like radeon, amdgpu has no way back to VGA text: right before its probe
 * the glue saves the VGA registers, fonts and palette (vgastate.c), and
 * restore turns the outputs off through GWKMS and writes them back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/pci.h>
#include <linux/fb.h>
/* radeon's families and flags, which its ID list names */
#include "../../radeon/radeon_family.h"
#include <drm/drm_pciids.h>
#include <drm/drm_fourcc.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"
#include <video/vga.h>

#define GW_AMDGPU_MAX 4

static struct gw_amdgpu_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_amdgpu_fw[GW_AMDGPU_MAX];

static void gw_amdgpu_save(struct pci_dev *pdev)
{
	struct gw_amdgpu_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_AMDGPU_MAX && !fw; i++)
		if (!gw_amdgpu_fw[i].pdev || gw_amdgpu_fw[i].pdev == pdev)
			fw = &gw_amdgpu_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_amdgpu_restore(struct fb_info *info)
{
	struct pci_dev *pdev;
	struct gw_amdgpu_fw *fw = NULL;
	int i;

	if (!info->device)
		return -ENODEV;
	pdev = to_pci_dev(info->device);
	for (i = 0; i < GW_AMDGPU_MAX; i++)
		if (gw_amdgpu_fw[i].pdev == pdev)
			fw = &gw_amdgpu_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	restore_vga(&fw->vga);
	return 0;
}

static const struct pci_device_id gw_amdgpu_radeon_ids[] = {
	radeon_PCI_IDS
};

static int gw_amdgpu_accept(struct pci_dev *pdev)
{
	const struct pci_device_id *id = pci_match_id(gw_amdgpu_radeon_ids, pdev);

	return !id || (id->driver_data & RADEON_FAMILY_MASK) >= CHIP_BONAIRE;
}

/* amdgpu's DC display scans out 8 bpp through the LUT and 16 bpp too */
static const u32 gw_amdgpu_formats[] = {
	DRM_FORMAT_C8, DRM_FORMAT_RGB565, 0
};


/* GWAMDGPA.C: drawing with the system DMA engine */
int gw_ag_fill(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value);
int gw_ag_copy(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h);
bool gw_ag_accel(struct fb_info *info);
void gw_ag_sync(struct fb_info *info);
void gw_ag_attach(struct fb_info *info);
void gw_ag_report(struct file *filp);

static const struct gw_glue gw_amdgpu_glue = {
	.driver = "amdgpu",
	.accept = gw_amdgpu_accept,
	.kms_formats = gw_amdgpu_formats,
	.save = gw_amdgpu_save,
	.restore = gw_amdgpu_restore,
	.attach = gw_ag_attach,
	.kms_fill = gw_ag_fill,
	.kms_copy = gw_ag_copy,
	.kms_sync = gw_ag_sync,
	.kms_accel = gw_ag_accel,
	.kms_report = gw_ag_report,
	/* DCN surfaces: the pitch in 256-byte units */
	.kms_pitch_align = 256,
};

static int gw_amdgpu_glue_init(void)
{
	gwcore_glue_register(&gw_amdgpu_glue);
	return 0;
}
gw_glue_initcall(gw_amdgpu_glue_init);
