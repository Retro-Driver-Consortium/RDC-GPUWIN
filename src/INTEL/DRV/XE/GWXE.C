/*
 * GPUWIN glue for xe (Intel Lunar Lake, Battlemage and later; test builds
 * with GW_XE_ALL also take the GPUs that i915 drives, from Tiger Lake on).
 *
 * Back to VGA text: xe has no way back of its own. The VGA registers, fonts
 * and palette are saved right before the probe. Restore leaves the outputs
 * to the driver: it sets a plain mode through GWKMS (720x400 where the
 * monitor has it, else 640x480), writes the VGA registers back and shows
 * the VGA plane instead of the pipe's own first plane. No clock and no PHY
 * is programmed behind the driver's back.
 *
 * The frame buffer: one piece of the card's memory (GWXEBO.C), which
 * front-ends see through BAR 2.
 *
 * 2D: a queue of GPUWIN's own on the copy engine, in an address space with
 * two buffers, the commands and the frame buffer.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include <linux/pci.h>
#include <video/vga.h>
#include <drm/drm_gem.h>
#include <uapi/drm/xe_drm.h>
#include "xe_device.h"
#include "xe_bo.h"
#include "xe_exec_queue.h"
#include "xe_gt.h"
#include "xe_map.h"
#include "xe_mmio.h"
#include "xe_module.h"
#include "xe_sched_job.h"
#include "xe_tile.h"
#include "xe_ttm_stolen_mgr.h"
#include "xe_vm.h"
#include "xe_vram.h"
#include "xe_vram_types.h"
#include "instructions/xe_gpu_commands.h"
#include "instructions/xe_mi_commands.h"
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"
#include "../../../COMMON/CORE/GWMODE.H"

/* ---- VGA text -------------------------------------------------------------- */

#define GW_VGA_CONTROL	0x41000
#define GW_VGA_DISABLE	0x80000000u
#define GW_PLANE_CTL_1A	0x70180
#define GW_PLANE_SURF_1A 0x7019c

static struct vgastate gw_xe_vga;
static bool gw_xe_vga_saved;
static struct pci_dev *gw_xe_pdev;

static void gw_xe_save(struct pci_dev *pdev)
{
	if (gw_xe_pdev)
		return;
	gw_xe_pdev = pdev;
	gw_xe_vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	gw_xe_vga_saved = save_vga(&gw_xe_vga) == 0;
}

static int gw_xe_restore(struct fb_info *info)
{
	struct drm_device *drm = gwkms_drm(info);
	struct xe_mmio *mmio;

	if (!gw_xe_vga_saved || !drm || to_pci_dev(drm->dev) != gw_xe_pdev)
		return -ENODEV;
	mmio = xe_root_tile_mmio(to_xe_device(drm));
	if (gw_mode_set(info, 720, 400, 32, 70) && gw_mode_set(info, 640, 480, 32, 60))
		return -EIO;
	xe_mmio_write32(mmio, XE_REG(GW_PLANE_CTL_1A), 0);
	xe_mmio_write32(mmio, XE_REG(GW_PLANE_SURF_1A), 0);
	xe_mmio_write32(mmio, XE_REG(GW_VGA_CONTROL), 0);
	xe_mmio_read32(mmio, XE_REG(GW_VGA_CONTROL));
	restore_vga(&gw_xe_vga);
	return 0;
}

/* as intel_vga_disable; GWCORE turns the outputs off and sets the next mode whole */
static void gw_xe_leave_text(struct fb_info *info)
{
	struct drm_device *drm = gwkms_drm(info);
	struct xe_mmio *mmio;

	if (!drm)
		return;
	mmio = xe_root_tile_mmio(to_xe_device(drm));
	outb(VGA_SEQ_CLOCK_MODE, VGA_SEQ_I);
	outb(inb(VGA_SEQ_D) | VGA_SR01_SCREEN_OFF, VGA_SEQ_D);
	udelay(300);
	xe_mmio_write32(mmio, XE_REG(GW_VGA_CONTROL), GW_VGA_DISABLE);
	xe_mmio_read32(mmio, XE_REG(GW_VGA_CONTROL));
}

/* ---- 2D --------------------------------------------------------------------- */

#define GW_XE_SLOTS	64
#define GW_XE_SLOT	1024            /* bytes of commands in each */
#define GW_XE_FB_VA	SZ_4M           /* the frame buffer; the commands are at 0 */
#define GW_XE_BANDS	16

static struct {
	struct xe_device *xe;
	struct xe_gt *gt;
	struct xe_vm *vm;
	struct xe_exec_queue *q;
	struct xe_bo *cmds, *fb;
	struct dma_fence *busy[GW_XE_SLOTS];
	unsigned int next;
	bool ready, tried;
} gw_xe;

static int gw_xe_bind(struct xe_bo *bo, u64 va, enum xe_cache_level cache)
{
	struct dma_fence *fence = xe_vm_bind_kernel_bo(gw_xe.vm, bo, NULL, va, cache);
	long left;

	if (IS_ERR(fence))
		return PTR_ERR(fence);
	left = dma_fence_wait_timeout(fence, false, HZ);
	dma_fence_put(fence);
	return left > 0 ? 0 : -ETIME;
}

static void gw_xe_start(void)
{
	struct xe_tile *tile = xe_device_get_root_tile(gw_xe.xe);
	struct xe_hw_engine *hwe;
	int err;

	if (gw_xe.tried)
		return;
	gw_xe.tried = true;
	gw_xe.gt = tile->primary_gt;
	hwe = xe_gt_hw_engine(gw_xe.gt, XE_ENGINE_CLASS_COPY, 0, true);
	if (!hwe)
		return;
	gw_xe.cmds = xe_bo_create_pin_map_novm(gw_xe.xe, tile, SZ_64K, ttm_bo_type_kernel,
					       XE_BO_FLAG_SYSTEM | XE_BO_FLAG_PINNED | XE_BO_FLAG_NEEDS_UC, false);
	if (IS_ERR(gw_xe.cmds)) {
		err = PTR_ERR(gw_xe.cmds);
		goto out;
	}
	gw_xe.vm = xe_vm_create(gw_xe.xe, 0, NULL);
	if (IS_ERR(gw_xe.vm)) {
		err = PTR_ERR(gw_xe.vm);
		goto out;
	}
	err = gw_xe_bind(gw_xe.cmds, 0, XE_CACHE_NONE);
	if (!err)
		err = gw_xe_bind(gw_xe.fb, GW_XE_FB_VA, XE_CACHE_NONE);
	if (err)
		goto out;
	gw_xe.q = xe_exec_queue_create(gw_xe.xe, gw_xe.vm, BIT(hwe->logical_instance), 1, hwe,
				       EXEC_QUEUE_FLAG_KERNEL | EXEC_QUEUE_FLAG_PERMANENT, 0);
	err = PTR_ERR_OR_ZERO(gw_xe.q);
	gw_xe.ready = !err;
out:
	if (err)
		pr_err("GPUWIN: xe 2D: %d\n", err);
}

static int gw_xe_emit(const u32 *cmd, unsigned int n)
{
	unsigned int s = gw_xe.next;
	struct xe_sched_job *job;
	struct iosys_map map;
	u32 end = MI_BATCH_BUFFER_END;
	u64 addr;

	if (!gw_xe.ready || (n + 1) * 4 > GW_XE_SLOT - 512)     /* the engine reads ahead */
		return -ENODEV;
	if (gw_xe.busy[s]) {
		dma_fence_wait(gw_xe.busy[s], false);
		dma_fence_put(gw_xe.busy[s]);
		gw_xe.busy[s] = NULL;
	}
	map = IOSYS_MAP_INIT_OFFSET(&gw_xe.cmds->vmap, s * GW_XE_SLOT);
	xe_map_memcpy_to(gw_xe.xe, &map, 0, cmd, n * 4);
	xe_map_memcpy_to(gw_xe.xe, &map, n * 4, &end, 4);
	wmb();                                  /* and the CPU's drawing before it */
	addr = s * GW_XE_SLOT;
	down_read(&gw_xe.vm->lock);
	xe_vm_lock(gw_xe.vm, false);
	job = xe_sched_job_create(gw_xe.q, &addr);
	if (IS_ERR(job)) {
		xe_vm_unlock(gw_xe.vm);
		up_read(&gw_xe.vm->lock);
		return PTR_ERR(job);
	}
	xe_sched_job_arm(job);
	gw_xe.busy[s] = dma_fence_get(&job->drm.s_fence->finished);
	xe_sched_job_push(job);
	xe_vm_unlock(gw_xe.vm);
	up_read(&gw_xe.vm->lock);
	gw_xe.next = (s + 1) % GW_XE_SLOTS;
	return 0;
}

static void gw_xe_sync(struct fb_info *info)
{
	unsigned int i;

	(void)info;
	for (i = 0; i < GW_XE_SLOTS; i++)
		if (gw_xe.busy[i]) {
			dma_fence_wait(gw_xe.busy[i], false);
			dma_fence_put(gw_xe.busy[i]);
			gw_xe.busy[i] = NULL;
		}
}

static int gw_xe_fill(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value)
{
	bool xe2 = GRAPHICS_VERx100(gw_xe.xe) >= 2000;
	u32 n = GRAPHICS_VERx100(gw_xe.xe) >= 1250 ? 16 : 11, c[16] = { 0 };

	(void)info;
	if (cpp == 3 || pitch > 0x20000 || x + w > 32767 || y + h > 32767)
		return -EINVAL;
	c[0] = XY_FAST_COLOR_BLT_CMD | (cpp == 4 ? 2u : cpp == 2 ? 1u : 0) << 19 | (n - 2);
	c[1] = (xe2 ? FIELD_PREP(XE2_XY_FAST_COLOR_BLT_MOCS_INDEX_MASK, gw_xe.gt->mocs.uc_index) :
		      FIELD_PREP(XY_FAST_COLOR_BLT_MOCS_MASK, gw_xe.gt->mocs.uc_index)) | (pitch - 1);
	c[2] = y << 16 | x;
	c[3] = (y + h) << 16 | (x + w);
	c[4] = GW_XE_FB_VA;
	c[6] = (u32)!xe_bo_is_vram(gw_xe.fb) << XY_FAST_COLOR_BLT_MEM_TYPE_SHIFT;
	c[7] = value;
	return gw_xe_emit(c, n);
}

/* XY_FAST_COPY_BLT wants no overlap: bands as high (or wide) as the way
 * moved, in the order in which none overwrites what a later one reads, each
 * finished before the next (MI_FLUSH_DW). Many small ones: the CPU does it */
static int gw_xe_copy(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	u32 c[GW_XE_BANDS * 14], n = 0, k, bands = 1, step = 0, mocs = 0;
	bool over = dx < sx + w && sx < dx + w && dy < sy + h && sy < dy + h, down = false, rows = true;

	(void)info;
	if (cpp == 3 || pitch > 0xffff || dx + w > 32767 || dy + h > 32767 || sx + w > 32767 || sy + h > 32767)
		return -EINVAL;
	if (over) {
		rows = dy != sy;
		step = rows ? (dy > sy ? dy - sy : sy - dy) : (dx > sx ? dx - sx : sx - dx);
		if (!step)
			return 0;
		down = rows ? dy > sy : dx > sx;
		bands = DIV_ROUND_UP(rows ? h : w, step);
		if (bands > GW_XE_BANDS / 2)
			return -EINVAL;
	}
	if (GRAPHICS_VERx100(gw_xe.xe) >= 2000)
		mocs = FIELD_PREP(XE2_XY_FAST_COPY_BLT_MOCS_INDEX_MASK, gw_xe.gt->mocs.uc_index);
	for (k = 0; k < bands; k++) {
		u32 b = down ? bands - 1 - k : k;
		u32 ox = over && !rows ? b * step : 0, oy = over && rows ? b * step : 0;
		u32 bw = over && !rows ? min(step, w - ox) : w, bh = over && rows ? min(step, h - oy) : h;

		c[n++] = XY_FAST_COPY_BLT_CMD | (10 - 2);
		c[n++] = (cpp == 4 ? 3u : cpp == 2 ? 1u : 0) << 24 | pitch | mocs;
		c[n++] = (dy + oy) << 16 | (dx + ox);
		c[n++] = (dy + oy + bh) << 16 | (dx + ox + bw);
		c[n++] = GW_XE_FB_VA;
		c[n++] = 0;
		c[n++] = (sy + oy) << 16 | (sx + ox);
		c[n++] = pitch | mocs;
		c[n++] = GW_XE_FB_VA;
		c[n++] = 0;
		if (bands > 1) {
			c[n++] = MI_FLUSH_DW + 1;
			c[n++] = 0;
			c[n++] = 0;
			c[n++] = 0;
		}
	}
	return gw_xe_emit(c, n);
}

static bool gw_xe_accel(struct fb_info *info)
{
	static bool said;

	(void)info;
	if (!gw_xe.xe)
		return false;
	gw_xe_start();
	if (!said) {
		said = true;
		pr_info("GPUWIN: xe 2D on the copy engine: %s\n", gw_xe.ready ? "yes" : "no");
	}
	return gw_xe.ready;
}

/* ---- the frame buffer -------------------------------------------------------- */

static void gw_xe_attach(struct fb_info *info)
{
	struct drm_gem_object *gem = gwkms_bo(info);
	resource_size_t phys = 0;
	void __iomem *virt;
	struct xe_bo *bo;

	if (!gem)
		return;
	bo = gem_to_xe_bo(gem);
	if (bo->flags & XE_BO_FLAG_STOLEN) {
		phys = xe_ttm_stolen_io_offset(bo, 0);
	} else if (xe_bo_is_vram(bo)) {
		struct xe_tile *tile = xe_device_get_root_tile(xe_bo_device(bo));
		u64 first = xe_bo_addr(bo, 0, XE_PAGE_SIZE), last = xe_bo_addr(bo, gem->size - XE_PAGE_SIZE, XE_PAGE_SIZE);

		if (last - first == gem->size - XE_PAGE_SIZE &&
		    first - tile->mem.vram->dpa_base + gem->size <= tile->mem.vram->io_size)
			phys = tile->mem.vram->io_start + (first - tile->mem.vram->dpa_base);
	}
	virt = phys ? ioremap_wc(phys, gem->size) : NULL;
	if (virt) {
		gwkms_set_aperture(info, phys, virt);
		if (!gw_xe.xe) {
			gw_xe.xe = xe_bo_device(bo);
			gw_xe.fb = xe_bo_get(bo);
		}
	}
	drm_gem_object_put(gem);
}

static const struct gw_glue gw_xe_glue = {
	.driver = "xe",
	.save = gw_xe_save,
	.restore = gw_xe_restore,
	.leave_text = gw_xe_leave_text,
	.attach = gw_xe_attach,
	.kms_fill = gw_xe_fill,
	.kms_copy = gw_xe_copy,
	.kms_sync = gw_xe_sync,
	.kms_accel = gw_xe_accel,
};

static int gw_xe_glue_init(void)
{
	static char all[] = "*";

	if (IS_ENABLED(CONFIG_GW_XE_ALL))
		xe_modparam.force_probe = all;
	gwcore_glue_register(&gw_xe_glue);
	return 0;
}
gw_glue_initcall(gw_xe_glue_init);
