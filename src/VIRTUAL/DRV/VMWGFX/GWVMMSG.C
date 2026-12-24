/*
 * GPUWIN in the place of vmwgfx_msg.c: the messages a Linux guest writes into
 * the host's log through VMware's backdoor port, and the counters it gives the
 * host. Nothing of the display needs either.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "vmwgfx_drv.h"

void vmw_disable_backdoor(void)
{
}

int vmw_host_get_guestinfo(const char *guest_info_param, char *buffer, size_t *length)
{
	(void)guest_info_param; (void)buffer; (void)length;
	return -ENODEV;
}

int vmw_host_printf(const char *fmt, ...)
{
	(void)fmt;
	return -ENODEV;
}

int vmw_msg_ioctl(struct drm_device *dev, void *data, struct drm_file *file_priv)
{
	(void)dev; (void)data; (void)file_priv;
	return -ENODEV;
}

int vmw_mksstat_get_kern_slot(pid_t pid, struct vmw_private *dev_priv)
{
	(void)pid; (void)dev_priv;
	return -1;
}

int vmw_mksstat_reset_ioctl(struct drm_device *dev, void *data, struct drm_file *file_priv)
{
	(void)dev; (void)data; (void)file_priv;
	return -ENODEV;
}

int vmw_mksstat_add_ioctl(struct drm_device *dev, void *data, struct drm_file *file_priv)
{
	(void)dev; (void)data; (void)file_priv;
	return -ENODEV;
}

int vmw_mksstat_remove_ioctl(struct drm_device *dev, void *data, struct drm_file *file_priv)
{
	(void)dev; (void)data; (void)file_priv;
	return -ENODEV;
}

int vmw_mksstat_remove_all(struct vmw_private *dev_priv)
{
	(void)dev_priv;
	return 0;
}
