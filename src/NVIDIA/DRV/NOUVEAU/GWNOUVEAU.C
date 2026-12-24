/*
 * GPUWIN glue for nouveau (NVIDIA NV04 to Blackwell).
 *
 * Right before nouveau's probe the glue saves the VGA registers, fonts and
 * palette (Linux vgastate.c); restore turns the outputs off through GWKMS
 * and writes them back, so the video BIOS's mode set that follows finds
 * the VGA state the machine booted with.
 *
 * In the product nouveau takes the GeForce 8 (NV50, G80) and later; the
 * older chips stay with rivafb and nvidiafb, which accelerate them through
 * PGRAPH without nouveau's channels. The chipset comes from PMC_BOOT_0, as
 * nouveau reads it. In test builds (-DGW_NOUVEAU_ALL) nouveau takes every chip it knows.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/pci.h>
#include <linux/fb.h>
#include <linux/io.h>
#include <drm/drm_fourcc.h>
#include <video/vga.h>
#include "nouveau_drv.h"
#include "nouveau_bo.h"
#include "nouveau_gem.h"
#include "nouveau_chan.h"
#include "nouveau_fence.h"
#include "nouveau_vmm.h"
#include <nvif/push006c.h>
#include <nvif/class.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_NOUVEAU_MAX 4

static struct gw_nouveau_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_nouveau_fw[GW_NOUVEAU_MAX];

static void gw_nouveau_save(struct pci_dev *pdev)
{
	struct gw_nouveau_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_NOUVEAU_MAX && !fw; i++)
		if (!gw_nouveau_fw[i].pdev || gw_nouveau_fw[i].pdev == pdev)
			fw = &gw_nouveau_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_nouveau_restore(struct fb_info *info)
{
	struct gw_nouveau_fw *fw = NULL;
	struct pci_dev *pdev;
	int i;

	if (!info->device)
		return -ENODEV;
	pdev = to_pci_dev(info->device);
	for (i = 0; i < GW_NOUVEAU_MAX; i++)
		if (gw_nouveau_fw[i].pdev == pdev)
			fw = &gw_nouveau_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	restore_vga(&fw->vga);
	return 0;
}

/* the chipset as nvkm_device_ctor finds it (PMC_BOOT_0) */
static int gw_nouveau_chipset(struct pci_dev *pdev)
{
	void __iomem *mmio = pci_iomap(pdev, 0, 0x1000);
	u32 boot0;
	int chipset;

	if (!mmio)
		return -1;
	boot0 = ioread32(mmio);
	pci_iounmap(pdev, mmio);
	if (boot0 == 0xffffffff)
		return -1;
	if (boot0 & 0x1f000000)
		chipset = (boot0 & 0x1ff00000) >> 20;
	else if ((boot0 & 0xff00fff0) == 0x20004000)
		chipset = (boot0 & 0x00f00000) ? 0x05 : 0x04;
	else
		chipset = -1;
	return chipset;
}

static int gw_nouveau_accept(struct pci_dev *pdev)
{
#ifdef GW_NOUVEAU_ALL
	(void)pdev;
	return 1;
#else
	int chipset = gw_nouveau_chipset(pdev);

	/* NV50 and later; the NV4x IGPs C67/C68 (0x6x) stay with nvidiafb */
	return chipset >= 0x50 && (chipset & 0x1f0) != 0x060;
#endif
}

static const u32 gw_nouveau_formats[] = {
	DRM_FORMAT_C8, DRM_FORMAT_XRGB1555, DRM_FORMAT_RGB565, 0
};

/* ---- 2D: solid rectangles and blits in the pitch-linear frame buffer, at
 * its address in the channel's VM; one fence behind the last.
 *
 * G84 to GT218 and Fermi: the 2D engine, class 502D or 902D (the same
 * methods, no context DMAs) on nouveau's kernel channel (its subchannel 3);
 * Fermi's PGRAPH runs with nouveau's own microcode. Kepler and later: the copy engine (class A0B5 and
 * its successors) on the channel nouveau moves its buffers with (its
 * subchannel 4), which needs no PGRAPH and so none of its firmware: a fill
 * is a copy whose components all come from a constant. ----------------- */

#define GW_NV_2D_HANDLE 0x47572d00      /* "GW-" */

static struct nouveau_channel *gw_nv_chan;
static struct nvif_object gw_nv_2d;
static u64 gw_nv_fb;
static u32 gw_nv_fb_h;                  /* the buffer's height at this pitch */
static size_t gw_nv_fb_size;
static bool gw_nv_ok, gw_nv_ce, gw_nv_fermi;
static struct nouveau_fence *gw_nv_fence;

/* the 2D engine's methods, in the packet form of the channel: NV50's or
 * Fermi's (906F) */
#undef PUSH_MTHD_HDR
#define PUSH_MTHD_HDR(p, c, m, n) \
	PUSH_DATA((p), (gw_nv_fermi ? 0x20000000u | (u32)(n) << 16 | (u32)(m) >> 2 : (u32)(n) << 18 | (u32)(m)) | \
		       PUSH006C_SUBC_##c << 13)

static bool gw_nv_setup(struct fb_info *info)
{
	static int tried;
	struct drm_gem_object *gem;
	struct nouveau_drm *drm;
	struct nouveau_vma *vma;
	struct nouveau_bo *nvbo;
	struct nvif_push *push;
	const char *why = "no channel for it";
	int r;

	if (gw_nv_ok || tried++)
		return gw_nv_ok;
	gem = gwkms_bo(info);
	if (!gem)
		return false;
	drm = nouveau_drm(gem->dev);
	r = -ENODEV;
	/* nouveau's own move function tells that the channel has the copy class */
	gw_nv_fermi = drm->client.device.info.family >= NV_DEVICE_INFO_V0_FERMI;
#ifdef GW_NOUVEAU_2D_GR
	gw_nv_ce = false;                       /* bench: PGRAPH on the later chips too */
#else
	gw_nv_ce = drm->client.device.info.family >= NV_DEVICE_INFO_V0_KEPLER;
#endif
	gw_nv_chan = gw_nv_ce ? drm->cechan : drm->channel;
	if (gw_nv_ce && (!drm->ttm.move || drm->ttm.chan != drm->cechan))
		gw_nv_chan = NULL;
	if (!gw_nv_chan || drm->client.device.info.family < NV_DEVICE_INFO_V0_TESLA)
		goto out;
	/* the buffer belongs to GPUWIN's DRM client: mapped in the kernel
	 * channel's VM too (it stays; the buffer is pinned for scan-out) */
	why = "frame buffer not mapped in the channel's VM";
	nvbo = nouveau_gem_object(gem);
	if (ttm_bo_reserve(&nvbo->bo, false, false, NULL))
		goto out;
	r = nouveau_vma_new(nvbo, gw_nv_chan->vmm, &vma);
	ttm_bo_unreserve(&nvbo->bo);
	if (r || !vma || vma->addr == ~0ULL)
		goto out;
	gw_nv_fb = vma->addr;
	gw_nv_fb_size = gem->size;
	if (gw_nv_ce) {
		gw_nv_ok = true;                /* the class sits on its subchannel already */
		goto out;
	}
	r = nvif_object_ctor(&gw_nv_chan->user, "gpuwin2d", GW_NV_2D_HANDLE,
			     gw_nv_fermi ? FERMI_TWOD_A : NV50_TWOD, NULL, 0, &gw_nv_2d);
	why = "no 2D object";
	if (r)
		goto out;
	push = &gw_nv_chan->chan.push;
	why = "the channel takes no commands";
	r = PUSH_WAIT(push, 16);
	if (r) {
		nvif_object_dtor(&gw_nv_2d);
		goto out;
	}
	/* Fermi and later: a channel's subchannel takes the class itself */
	PUSH_NVSQ(push, NV502D, 0x0000, gw_nv_fermi ? FERMI_TWOD_A : gw_nv_2d.handle);
	if (!gw_nv_fermi) {
		PUSH_NVSQ(push, NV502D, 0x0184, gw_nv_chan->vram.handle,      /* DST, SRC context DMA */
					0x0188, gw_nv_chan->vram.handle);
	}
	PUSH_NVSQ(push, NV502D, 0x0290, 0);                           /* no clip */
	PUSH_NVSQ(push, NV502D, 0x02ac, 3);                           /* SRCCOPY */
	PUSH_NVSQ(push, NV502D, 0x0888, 1);                           /* overlapping blits */
	PUSH_KICK(push);
	gw_nv_ok = true;
out:
	if (gw_nv_ok)
		pr_info("GPUWIN: nouveau 2D on the %s\n", gw_nv_ce ? "copy engine" :
			gw_nv_fermi ? "2D engine (902D)" : "2D engine (502D)");
	else
		pr_info("GPUWIN: nouveau 2D: no: %s (%d)\n", why, r);
	drm_gem_object_put(gem);
	return gw_nv_ok;
}

static u32 gw_nv_fmt(u32 cpp)
{
	return cpp == 4 ? 0xcf : cpp == 2 ? 0xe8 : 0xf3;       /* A8R8G8B8, R5G6B5, Y8 */
}

/* a fence behind what was pushed, the last one kept */
static int gw_nv_fence_emit(void)
{
	struct nouveau_fence *f;

	if (nouveau_fence_new(&f, gw_nv_chan))
		return -EIO;
	nouveau_fence_unref(&gw_nv_fence);
	gw_nv_fence = f;
	return 0;
}

/* the destination and source surface: the frame buffer at this pitch */
static void gw_nv_surfaces(struct nvif_push *push, u32 pitch, u32 cpp, bool src)
{
	u32 fmt = gw_nv_fmt(cpp);

	gw_nv_fb_h = min_t(u32, gw_nv_fb_size / pitch, 8192);
	PUSH_NVSQ(push, NV502D, 0x0200, fmt, 0x0204, 1);              /* pitch layout */
	PUSH_NVSQ(push, NV502D, 0x0214, pitch, 0x0218, pitch / cpp, 0x021c, gw_nv_fb_h,
				0x0220, upper_32_bits(gw_nv_fb), 0x0224, lower_32_bits(gw_nv_fb));
	if (src) {
		PUSH_NVSQ(push, NV502D, 0x0230, fmt, 0x0234, 1);
		PUSH_NVSQ(push, NV502D, 0x0244, pitch, 0x0248, pitch / cpp, 0x024c, gw_nv_fb_h,
					0x0250, upper_32_bits(gw_nv_fb), 0x0254, lower_32_bits(gw_nv_fb));
	}
}

/* one launch of the copy engine: h lines of w pixels from src (or the
 * constant) to dst; the pitches may be negative. Not pipelined: a launch
 * begins when the one before has written everything */
static int gw_ce_launch(u64 dst, u64 src, s32 pitch, u32 cpp, u32 w, u32 h, bool fill, u32 value)
{
	struct nvif_push *push = &gw_nv_chan->chan.push;

#define GW_CE_HDR(m, n) (0x20000000 | (n) << 16 | 4 << 13 | (m) >> 2)   /* increasing methods, subchannel 4 */
	if (PUSH_WAIT(push, 16))
		return -EIO;
	if (fill) {
		PUSH_DATA(push, GW_CE_HDR(0x0700, 3));
		PUSH_DATA(push, value);                         /* SET_REMAP_CONST_A, _B, COMPONENTS */
		PUSH_DATA(push, 0);
		PUSH_DATA(push, 0x00006664 | (cpp - 1) << 16);  /* X: CONST_A, the others not written; one component */
	}
	PUSH_DATA(push, GW_CE_HDR(0x0400, 8));
	PUSH_DATA(push, upper_32_bits(src));
	PUSH_DATA(push, lower_32_bits(src));
	PUSH_DATA(push, upper_32_bits(dst));
	PUSH_DATA(push, lower_32_bits(dst));
	PUSH_DATA(push, (u32)pitch);
	PUSH_DATA(push, (u32)pitch);
	PUSH_DATA(push, fill ? w : w * cpp);                    /* elements with remapping, bytes without */
	PUSH_DATA(push, h);
	PUSH_DATA(push, GW_CE_HDR(0x0300, 1));
	/* NON_PIPELINED, FLUSH, both PITCH, MULTI_LINE, REMAP_ENABLE */
	PUSH_DATA(push, 0x00000002 | 0x00000004 | 0x00000080 | 0x00000100 | 0x00000200 | (fill ? 0x00000400 : 0));
#undef GW_CE_HDR
	return 0;
}

static int gw_ce_copy(u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	u64 dst = gw_nv_fb + (u64)dy * pitch + dx * cpp, src = gw_nv_fb + (u64)sy * pitch + sx * cpp;
	u32 step, x, n;
	int r;

	if (dy > sy && dy < sy + h)                     /* downwards: the last line first */
		return gw_ce_launch(dst + (u64)(h - 1) * pitch, src + (u64)(h - 1) * pitch, -(s32)pitch, cpp, w, h,
				    false, 0);
	if (dy != sy || dx <= sx || dx >= sx + w)
		return gw_ce_launch(dst, src, pitch, cpp, w, h, false, 0);
	/* to the right in the same lines: strips from the right, none wider
	 * than the way */
	step = dx - sx;
	if (w / step > 32)
		return -EINVAL;                         /* the processor draws it */
	for (x = w; x; x -= n) {
		n = min(x, step);
		r = gw_ce_launch(dst + (x - n) * cpp, src + (x - n) * cpp, pitch, cpp, n, h, false, 0);
		if (r)
			return r;
	}
	return 0;
}

static int gw_nv_fill(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value)
{
	struct nvif_push *push;

	if (!gw_nv_setup(info) || cpp == 3 || !w || !h)
		return -EINVAL;
	push = &gw_nv_chan->chan.push;
	if (gw_nv_ce) {
		if (gw_ce_launch(gw_nv_fb + (u64)y * pitch + x * cpp, 0, pitch, cpp, w, h, true, value))
			return -EIO;
		PUSH_KICK(push);
		return gw_nv_fence_emit();
	}
	if (PUSH_WAIT(push, 32))
		return -EIO;
	gw_nv_surfaces(push, pitch, cpp, false);
	PUSH_NVSQ(push, NV502D, 0x0580, 4, 0x0584, gw_nv_fmt(cpp),     /* RECTS */
				0x0588, cpp == 4 ? value : cpp == 2 ? value & 0xffff : value & 0xff);
	PUSH_NVSQ(push, NV502D, 0x0600, x, 0x0604, y, 0x0608, x + w, 0x060c, y + h);
	PUSH_KICK(push);
	return gw_nv_fence_emit();
}

static int gw_nv_copy(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	struct nvif_push *push;

	if (!gw_nv_setup(info) || cpp == 3 || !w || !h)
		return -EINVAL;
	push = &gw_nv_chan->chan.push;
	if (gw_nv_ce) {
		if (gw_ce_copy(pitch, cpp, dx, dy, sx, sy, w, h))
			return -EINVAL;
		PUSH_KICK(push);
		return gw_nv_fence_emit();
	}
	if (PUSH_WAIT(push, 40))
		return -EIO;
	gw_nv_surfaces(push, pitch, cpp, true);
	PUSH_NVSQ(push, NV502D, 0x08b0, dx, 0x08b4, dy, 0x08b8, w, 0x08bc, h,
				0x08c0, 0, 0x08c4, 1, 0x08c8, 0, 0x08cc, 1);
	PUSH_NVSQ(push, NV502D, 0x08d0, 0, 0x08d4, sx, 0x08d8, 0, 0x08dc, sy);
	PUSH_KICK(push);
	return gw_nv_fence_emit();
}

static void gw_nv_sync(struct fb_info *info)
{
	(void)info;
	if (gw_nv_fence) {
		nouveau_fence_wait(gw_nv_fence, false, false);
		nouveau_fence_unref(&gw_nv_fence);
	}
}

static bool gw_nv_accel(struct fb_info *info)
{
	return gw_nv_setup(info);
}

static const struct gw_glue gw_nouveau_glue = {
	.accept = gw_nouveau_accept,
	.kms_formats = gw_nouveau_formats,
	/* NV50 to Volta scan out pitch-linear surfaces in 256-byte units
	 * (SURFACE_SET_STORAGE PITCH = pitch >> 8) */
	.kms_pitch_align = 256,
	/* GF119 and later: legacy gamma with C8 needs every window to take
	 * the output LUT, the cursor too; the input LUT has no such rule */
	.kms_c8_degamma = true,
	.driver = "nouveau",
	.save = gw_nouveau_save,
	.restore = gw_nouveau_restore,
	.kms_fill = gw_nv_fill,
	.kms_copy = gw_nv_copy,
	.kms_sync = gw_nv_sync,
	.kms_accel = gw_nv_accel,
};

static int gw_nouveau_glue_init(void)
{
	gwcore_glue_register(&gw_nouveau_glue);
	return 0;
}
gw_glue_initcall(gw_nouveau_glue_init);
