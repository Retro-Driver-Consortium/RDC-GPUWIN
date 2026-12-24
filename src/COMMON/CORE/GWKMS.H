/*
 * GPUWIN GWKMS - GPUWIN's DRM client (GWKMS.C): what GWCORE and the DRM
 * driver glues call.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWKMS_H
#define GPUWIN_GWKMS_H

struct fb_info;

/* a rectangle drawn directly into the frame buffer goes to the driver */
void gwkms_flush(struct fb_info *info, unsigned int x, unsigned int y, unsigned int w, unsigned int h);
/* every output off (before a glue puts the firmware state back); the next
 * fb_set_par sets the whole mode again */
int gwkms_off(struct fb_info *info);
/* whether an fb_info is GWKMS's */
/* GWCORE: gwcore_collect for the adapter with this fb_info */
int gwcore_offer(struct fb_info *info, unsigned int x, unsigned int y, unsigned int w, unsigned int h);
int gwkms_is_kms(struct fb_info *info);
/* the DRM device behind a GWKMS fb_info (NULL for others) */
struct drm_device;
struct drm_device *gwkms_drm(struct fb_info *info);
/* the GEM object behind every mode (with a reference: drm_gem_object_put) */
struct drm_gem_object;
struct drm_gem_object *gwkms_bo(struct fb_info *info);
void gwkms_update_accel(struct fb_info *info);
/* the hardware cursor through the CRTC's cursor plane (64x64 ARGB): 1 and
 * the size if the driver has one */
int gwkms_cursor_size(struct fb_info *info, int *w, int *h);
/* Windows AND/XOR planes of up to 64x64 */
int gwkms_cursor_shape(struct fb_info *info, int w, int h, const unsigned char *and_mask,
		       const unsigned char *xor_mask);
/* a glue maps the frame buffer through a PCI aperture of its GPU: GWKMS
 * draws there and front-ends get its physical address */
void gwkms_set_aperture(struct fb_info *info, unsigned long long phys, void __iomem *virt);

#endif /* GPUWIN_GWKMS_H */
