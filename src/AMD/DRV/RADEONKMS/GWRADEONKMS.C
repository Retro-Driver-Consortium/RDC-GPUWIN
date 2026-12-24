/*
 * GPUWIN glue for radeon (the KMS driver: R100 to Sea Islands).
 *
 * radeon has no way back to VGA text of its own. Right before its probe
 * the glue saves the VGA registers, fonts and palette (Linux vgastate.c);
 * restore turns the outputs off through GWKMS and writes them back. The
 * video BIOS's mode set the front-ends do next programs the CRTC and the
 * PLLs again (radeon's own registers are left as radeon programmed them).
 *
 * In the product radeon takes the R500 (AVIVO) chips and later; R100 to
 * R420 stay with radeonfb, which accelerates them without CP microcode; Sea
 * Islands (Bonaire, Hawaii, Kaveri, Kabini, Mullins) go to amdgpu, as Linux
 * has it. In test builds (-DGW_RADEON_ALL) radeon takes every chip it knows.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/pci.h>
#include <linux/fb.h>
#include <drm/drm_pciids.h>
#include "radeon.h"
#include "radeon_object.h"
#include <drm/drm_fourcc.h>
#include <video/vga.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_RADEON_MAX 4

static struct gw_radeon_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_radeon_fw[GW_RADEON_MAX];

static void gw_radeon_save(struct pci_dev *pdev)
{
	struct gw_radeon_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_RADEON_MAX && !fw; i++)
		if (!gw_radeon_fw[i].pdev || gw_radeon_fw[i].pdev == pdev)
			fw = &gw_radeon_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_radeon_restore(struct fb_info *info)
{
	struct pci_dev *pdev;
	struct gw_radeon_fw *fw = NULL;
	int i;

	if (!info->device)
		return -ENODEV;
	pdev = to_pci_dev(info->device);
	for (i = 0; i < GW_RADEON_MAX; i++)
		if (gw_radeon_fw[i].pdev == pdev)
			fw = &gw_radeon_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	restore_vga(&fw->vga);
	return 0;
}

static const struct pci_device_id gw_radeon_ids[] = {
	radeon_PCI_IDS
};

static int gw_radeon_accept(struct pci_dev *pdev)
{
#ifdef GW_RADEON_ALL
	(void)pdev;
	return 1;
#else
	const struct pci_device_id *id = pci_match_id(gw_radeon_ids, pdev);

	return id && (id->driver_data & RADEON_FAMILY_MASK) >= CHIP_RS600 &&
	       (id->driver_data & RADEON_FAMILY_MASK) <= CHIP_HAINAN;
#endif
}

/* the formats radeon's CRTCs scan out (dce4_/avivo_crtc_do_set_base,
 * radeon_crtc_do_set_base): 8 bpp through the LUT, 15 and 16 bpp */
static const u32 gw_radeon_formats[] = {
	DRM_FORMAT_C8, DRM_FORMAT_XRGB1555, DRM_FORMAT_RGB565, 0
};

/* ---- drawing with the asynchronous DMA engine (R700 to Southern Islands):
 * fills (CONSTANT_FILL) and copies (linear dword copies) a row at a
 * time, queued on radeon's DMA ring behind one fence ------------------- */

#define GW_RK_ROWS 256                  /* rows a submission */

static struct radeon_fence *gw_rk_fence;

/* the frame buffer's place in the GPU's space, when the DMA engine can draw */
static struct radeon_device *gw_rk_dev(struct fb_info *info, u64 *base)
{
	struct drm_gem_object *gem = gwkms_bo(info);
	struct radeon_device *rdev;
	struct radeon_bo *rbo;

	if (!gem)
		return NULL;
	rbo = gem_to_radeon_bo(gem);
	rdev = rbo->rdev;
	if (!rdev->accel_working || rdev->family < CHIP_RV770 || rdev->family > CHIP_HAINAN ||
	    !rdev->ring[R600_RING_TYPE_DMA_INDEX].ready || !rbo->tbo.pin_count || !rbo->tbo.resource ||
	    rbo->tbo.resource->mem_type != TTM_PL_VRAM)
		rdev = NULL;
	else
		*base = radeon_bo_gpu_offset(rbo);
	drm_gem_object_put(gem);
	return rdev;
}

static void gw_rk_put(u32 **w, u32 v)
{
	*(*w)++ = v;
}

/* nrows rows from first (step +1 or -1), each a fill or a copy of n dwords */
static int gw_rk_submit(struct radeon_device *rdev, int fill, u64 dst, u64 src, u32 pitch, u32 n,
			int nrows, int step, u32 value)
{
	struct radeon_ring *ring = &rdev->ring[R600_RING_TYPE_DMA_INDEX];
	bool eg = rdev->family >= CHIP_CEDAR;
	struct radeon_fence *fence;
	int i, r;

	r = radeon_ring_lock(rdev, ring, nrows * 5 + 16);
	if (r)
		return r;
	for (i = 0; i < nrows; i++) {
		u64 d = dst + (s64)(i * step) * pitch, sa = src + (s64)(i * step) * pitch;
		u32 pk[5], *w = pk, k;

		if (fill) {                     /* dst, value, dst hi << 16 */
			gw_rk_put(&w, (0xdu << 28) | n);
			gw_rk_put(&w, lower_32_bits(d) & ~3u);
			gw_rk_put(&w, value);
			gw_rk_put(&w, (upper_32_bits(d) & 0xff) << 16);
		} else if (eg) {                /* Evergreen and later: dst, src, dst hi, src hi */
			gw_rk_put(&w, (0x3u << 28) | n);
			gw_rk_put(&w, lower_32_bits(d) & ~3u);
			gw_rk_put(&w, lower_32_bits(sa) & ~3u);
			gw_rk_put(&w, upper_32_bits(d) & 0xff);
			gw_rk_put(&w, upper_32_bits(sa) & 0xff);
		} else {                        /* R700: dst, src, dst hi << 16 | src hi */
			gw_rk_put(&w, (0x3u << 28) | n);
			gw_rk_put(&w, lower_32_bits(d) & ~3u);
			gw_rk_put(&w, lower_32_bits(sa) & ~3u);
			gw_rk_put(&w, ((upper_32_bits(d) & 0xff) << 16) | (upper_32_bits(sa) & 0xff));
		}
		for (k = 0; k < (u32)(w - pk); k++)
			radeon_ring_write(ring, pk[k]);
	}
	r = radeon_fence_emit(rdev, &fence, ring->idx);
	if (r) {
		radeon_ring_unlock_undo(rdev, ring);
		return r;
	}
	/* the HDP flush: what the CPU wrote through the aperture first */
	radeon_ring_unlock_commit(rdev, ring, true);
	radeon_fence_unref(&gw_rk_fence);
	gw_rk_fence = fence;
	return 0;
}

static int gw_rk_fill(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value)
{
	struct radeon_device *rdev;
	u64 base;
	u32 xb = x * cpp, wb = w * cpp;

	if ((xb | wb | pitch) & 3 || !w || !h)
		return -EINVAL;                 /* whole dwords only */
	rdev = gw_rk_dev(info, &base);
	if (!rdev)
		return -ENODEV;
	while (h) {
		u32 k = min_t(u32, h, GW_RK_ROWS);

		if (gw_rk_submit(rdev, 1, base + (u64)y * pitch + xb, 0, pitch, wb / 4, k, 1, value))
			return -EIO;
		y += k;
		h -= k;
	}
	return 0;
}

static int gw_rk_copy(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	struct radeon_device *rdev;
	u64 base;
	u32 dxb = dx * cpp, sxb = sx * cpp, wb = w * cpp;
	int up;

	if ((dxb | sxb | wb | pitch) & 3 || !w || !h)
		return -EINVAL;
	/* overlapping within a row towards higher addresses: not with a
	 * forward copy */
	if (dy == sy && dx > sx && dx < sx + w)
		return -EINVAL;
	rdev = gw_rk_dev(info, &base);
	if (!rdev)
		return -ENODEV;
	up = dy > sy;                           /* overlapping downwards: from the last row */
	while (h) {
		u32 k = min_t(u32, h, GW_RK_ROWS);
		u32 r0 = up ? h - 1 : 0;
		u64 d = base + (u64)(dy + r0) * pitch + dxb, s = base + (u64)(sy + r0) * pitch + sxb;

		if (gw_rk_submit(rdev, 0, d, s, pitch, wb / 4, k, up ? -1 : 1, 0))
			return -EIO;
		if (!up) {
			dy += k;
			sy += k;
		}
		h -= k;
	}
	return 0;
}

static bool gw_rk_accel(struct fb_info *info)
{
	u64 base;

	return gw_rk_dev(info, &base) != NULL;
}

static void gw_rk_sync(struct fb_info *info)
{
	(void)info;
	if (gw_rk_fence) {
		radeon_fence_wait(gw_rk_fence, false);
		radeon_fence_unref(&gw_rk_fence);
	}
}

static const struct gw_glue gw_radeon_glue = {
	.accept = gw_radeon_accept,
	.kms_formats = gw_radeon_formats,
	.driver = "radeon",
	.save = gw_radeon_save,
	.restore = gw_radeon_restore,
	.kms_fill = gw_rk_fill,
	.kms_copy = gw_rk_copy,
	.kms_sync = gw_rk_sync,
	.kms_accel = gw_rk_accel,
};

static int gw_radeon_glue_init(void)
{
	gwcore_glue_register(&gw_radeon_glue);
	return 0;
}
gw_glue_initcall(gw_radeon_glue_init);
