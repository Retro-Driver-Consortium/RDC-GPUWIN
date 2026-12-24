/*
 * GPUWIN glue for virtio_gpu (QEMU's virtio-vga, a DRM driver on virtio-pci).
 * Built in place of drivers/gpu/drm/virtio/virtgpu_drv.c, which it includes
 * unchanged. The glue adds the way back to VGA text and forth: the adapter
 * shows its VGA only after a reset, so the driver's own hibernation path runs
 * (outputs off, queues drained, device reset) and, before the next mode, its
 * wake-up path (queues, features and every buffer of the host again).
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef CONFIG_PM_SLEEP
#define CONFIG_PM_SLEEP 1
#endif
#include "virtgpu_drv.c"
#include <video/vga.h>
#include <linux/fb.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

static struct vgastate gw_vio_vga;
static struct pci_dev *gw_vio_pdev;     /* the adapter with the VGA */
static int gw_vio_saved, gw_vio_frozen;

static void gw_vio_save(struct pci_dev *pdev)
{
	if ((pdev->class >> 8) != PCI_CLASS_DISPLAY_VGA || gw_vio_saved)
		return;
	gw_vio_pdev = pdev;
	gw_vio_vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	gw_vio_saved = save_vga(&gw_vio_vga) == 0;
}

/* the DRM device hangs under the PCI one, whose driver is virtio-pci */
static struct virtio_device *gw_vio_dev(struct fb_info *info)
{
	struct virtio_gpu_device *vgdev = gwkms_drm(info)->dev_private;

	return vgdev->vdev;
}

static int gw_vio_restore(struct fb_info *info)
{
	struct virtio_device *vdev = gw_vio_dev(info);
	struct virtio_gpu_device *vgdev = ((struct drm_device *)vdev->priv)->dev_private;
	int r;

	if (!gw_vio_saved || &gw_vio_pdev->dev != vdev->dev.parent)
		return -ENODEV;
	gwkms_off(info);
	vgdev->hibernated = true;               /* the host's buffers go with the reset */
	r = virtgpu_freeze(vdev);
	if (r)
		return r;
	gw_vio_frozen = 1;
	restore_vga(&gw_vio_vga);
	return 0;
}

static void gw_vio_leave_text(struct fb_info *info)
{
	struct virtio_device *vdev = gw_vio_dev(info);

	if (!gw_vio_frozen)
		return;
	gw_vio_frozen = 0;
	/* drivers/virtio/virtio.c's virtio_device_restore(), which Linux builds
	 * with power management only: the start of a device after a reset */
	virtio_reset_device(vdev);
	virtio_add_status(vdev, VIRTIO_CONFIG_S_ACKNOWLEDGE);
	virtio_add_status(vdev, VIRTIO_CONFIG_S_DRIVER);
	if (vdev->config->finalize_features(vdev))
		return;
	if (virtio_has_feature(vdev, VIRTIO_F_VERSION_1))
		virtio_add_status(vdev, VIRTIO_CONFIG_S_FEATURES_OK);
	virtgpu_restore(vdev);
}

static const struct gw_glue gw_vio_glue = {
	.driver = "virtio-pci",
	.restore = gw_vio_restore,
	.leave_text = gw_vio_leave_text,
	.save = gw_vio_save,
};

static int gw_vio_glue_init(void)
{
	gwcore_glue_register(&gw_vio_glue);
	return 0;
}
gw_glue_initcall(gw_vio_glue_init);
