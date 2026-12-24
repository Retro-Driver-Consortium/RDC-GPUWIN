/*
 * GPUWIN glue for amdgpu: 2D drawing with the system DMA engine through
 * amdgpu's buffer functions (the ring TTM moves memory with; SDMA on every
 * generation). Apart from GWAMDGPU.C, which includes radeon's family list
 * for its ID table.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include "amdgpu.h"
#include "amdgpu_ttm.h"
#include "amdgpu_job.h"
#include "amdgpu_dm.h"
#include "dc.h"
#include "core_types.h"
#include "hw/ipp.h"
#include <drm/drm_modeset_helper_vtables.h>
#include <drm/drm_atomic.h>
#include <drm/drm_fourcc.h>
#include "../../../COMMON/CORE/GWKMS.H"

/* ---- drawing with the system DMA engine (amdgpu's buffer functions, the
 * ring TTM moves memory with: SDMA on every generation): fills and copies
 * a row at a time, up to GW_AG_ROWS rows a job behind one fence --------- */

#define GW_AG_ROWS 256

static struct dma_fence *gw_ag_fence;

/* the frame buffer's place in the GPU's space, when the engine can draw */
static struct amdgpu_device *gw_ag_dev(struct fb_info *info, u64 *base)
{
	struct drm_gem_object *gem = gwkms_bo(info);
	struct amdgpu_device *adev = NULL;
	struct amdgpu_bo *abo;

	if (!gem)
		return NULL;
	abo = gem_to_amdgpu_bo(gem);
	adev = amdgpu_ttm_adev(abo->tbo.bdev);
	if (!adev->mman.buffer_funcs_enabled || !adev->mman.buffer_funcs || !abo->tbo.pin_count ||
	    !abo->tbo.resource || abo->tbo.resource->mem_type != TTM_PL_VRAM)
		adev = NULL;
	else
		*base = amdgpu_bo_gpu_offset(abo);
	drm_gem_object_put(gem);
	return adev;
}

/* nrows rows from the first (step +1 or -1), each a fill or a copy of n bytes */
static int gw_ag_submit(struct amdgpu_device *adev, int fill, u64 dst, u64 src, u32 pitch, u32 n,
			int nrows, int step, u32 value)
{
	struct amdgpu_ttm_buffer_entity *entity = &adev->mman.default_entity;
	const struct amdgpu_buffer_funcs *bf = adev->mman.buffer_funcs;
	struct amdgpu_ring *ring = to_amdgpu_ring(adev->mman.buffer_funcs_scheds[0]);
	unsigned int num_dw = ALIGN(nrows * (fill ? bf->fill_num_dw : bf->copy_num_dw), 8);
	struct amdgpu_job *job;
	struct dma_fence *f;
	int i, r;

	if (n > (fill ? bf->fill_max_bytes : bf->copy_max_bytes))
		return -EINVAL;
	mutex_lock(&entity->lock);
	r = amdgpu_job_alloc_with_ib(adev, &entity->base, AMDGPU_FENCE_OWNER_UNDEFINED, num_dw * 4,
				     AMDGPU_IB_POOL_DELAYED, 0, &job);
	if (r) {
		mutex_unlock(&entity->lock);
		return r;
	}
	for (i = 0; i < nrows; i++) {
		u64 d = dst + (s64)(i * step) * pitch, sa = src + (s64)(i * step) * pitch;

		if (fill)
			amdgpu_emit_fill_buffer(adev, &job->ibs[0], value, d, n);
		else
			amdgpu_emit_copy_buffer(adev, &job->ibs[0], sa, d, n, 0);
	}
	amdgpu_ring_pad_ib(ring, &job->ibs[0]);
	f = amdgpu_job_submit(job);
	mutex_unlock(&entity->lock);
	dma_fence_put(gw_ag_fence);
	gw_ag_fence = f;
	return 0;
}

int gw_ag_fill(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value)
{
	struct amdgpu_device *adev;
	u64 base;
	u32 xb = x * cpp, wb = w * cpp;

	if ((xb | wb | pitch) & 3 || !w || !h)
		return -EINVAL;                 /* whole dwords only */
	adev = gw_ag_dev(info, &base);
	if (!adev)
		return -ENODEV;
	while (h) {
		u32 k = min_t(u32, h, GW_AG_ROWS);

		if (gw_ag_submit(adev, 1, base + (u64)y * pitch + xb, 0, pitch, wb, k, 1, value))
			return -EIO;
		y += k;
		h -= k;
	}
	return 0;
}

int gw_ag_copy(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	struct amdgpu_device *adev;
	u64 base;
	u32 dxb = dx * cpp, sxb = sx * cpp, wb = w * cpp;
	int up;

	if ((dxb | sxb | wb | pitch) & 3 || !w || !h)
		return -EINVAL;
	/* overlapping within a row towards higher addresses: not with a
	 * forward copy */
	if (dy == sy && dx > sx && dx < sx + w)
		return -EINVAL;
	adev = gw_ag_dev(info, &base);
	if (!adev)
		return -ENODEV;
	up = dy > sy;                           /* overlapping downwards: from the last row */
	while (h) {
		u32 k = min_t(u32, h, GW_AG_ROWS);
		u32 r0 = up ? h - 1 : 0;
		u64 d = base + (u64)(dy + r0) * pitch + dxb, s = base + (u64)(sy + r0) * pitch + sxb;

		if (gw_ag_submit(adev, 0, d, s, pitch, wb, k, up ? -1 : 1, 0))
			return -EIO;
		if (!up) {
			dy += k;
			sy += k;
		}
		h -= k;
	}
	return 0;
}

bool gw_ag_accel(struct fb_info *info)
{
	static int told;
	struct amdgpu_device *adev;
	u64 base;

	adev = gw_ag_dev(info, &base);
	if (!told++)
		printk(KERN_INFO "GPUWIN: amdgpu 2D on the %s: %s\n", adev ?
		       to_amdgpu_ring(adev->mman.buffer_funcs_scheds[0])->name : "buffer ring", adev ? "yes" : "no");
	return adev != NULL;
}

void gw_ag_sync(struct fb_info *info)
{
	(void)info;
	if (gw_ag_fence) {
		dma_fence_wait(gw_ag_fence, false);
		dma_fence_put(gw_ag_fence);
		gw_ag_fence = NULL;
	}
}


/* ---- 8 bpp on DC's display engines -------------------------------------
 * DC programs palette surfaces (SURFACE_PIXEL_FORMAT_GRPH_PALETA_256_COLORS,
 * where the pipe's 256-entry input LUT is the palette) but never loads that
 * LUT for them (dce_use_lut takes 32 bpp alone), and amdgpu's display
 * manager offers no C8 plane. The glue adds C8 to the primary planes;
 * behind amdgpu's atomic check it takes the CRTC's 256-entry legacy gamma
 * (where GWKMS keeps the palette) as the plane's LUT and sets degamma and
 * regamma to bypass, so each colour is shown once and exactly; behind
 * amdgpu's commit it loads that LUT into the pipe through DC's own input
 * pixel processor.
 * Only the DCE engines (radeon-era display blocks: Tonga to Vega) take the
 * plane LUT this way; on DCN, which has no palette mode, nothing is added. */

static int (*gw_ag_dm_check)(struct drm_device *dev, struct drm_atomic_commit *state);
static struct drm_mode_config_funcs gw_ag_mcf;

static void gw_ag_c8_lut(struct dc_gamma *g, const struct drm_property_blob *blob)
{
	const struct drm_color_lut *lut = blob ? blob->data : NULL;
	int i;

	g->type = GAMMA_RGB_256;
	g->num_entries = GAMMA_RGB_256_ENTRIES;
	g->is_identity = false;
	for (i = 0; i < 256; i++) {
		u32 r = lut ? drm_color_lut_extract(lut[i].red, 16) : i * 0x101;
		u32 gr = lut ? drm_color_lut_extract(lut[i].green, 16) : i * 0x101;
		u32 b = lut ? drm_color_lut_extract(lut[i].blue, 16) : i * 0x101;

		g->entries.red[i] = dc_fixpt_from_int(r);
		g->entries.green[i] = dc_fixpt_from_int(gr);
		g->entries.blue[i] = dc_fixpt_from_int(b);
	}
}

static int gw_ag_atomic_check(struct drm_device *dev, struct drm_atomic_commit *state)
{
	struct drm_plane *plane;
	struct drm_plane_state *ps;
	int i, r = gw_ag_dm_check(dev, state);

	if (r)
		return r;
	for_each_new_plane_in_state(state, plane, ps, i) {
		struct dm_plane_state *dps = to_dm_plane_state(ps);
		struct drm_crtc_state *cs;
		struct dm_crtc_state *dcs;
		const struct drm_property_blob *lut;

		if (plane->type != DRM_PLANE_TYPE_PRIMARY || !ps->crtc || !ps->fb ||
		    ps->fb->format->format != DRM_FORMAT_C8 || !dps->dc_state)
			continue;
		cs = drm_atomic_get_new_crtc_state(state, ps->crtc);
		if (!cs)
			cs = ps->crtc->state;
		dcs = to_dm_crtc_state(cs);
		lut = cs->gamma_lut && drm_color_lut_size(cs->gamma_lut) == 256 ? cs->gamma_lut : NULL;
		gw_ag_c8_lut(&dps->dc_state->gamma_correction, lut);
		dps->dc_state->in_transfer_func.type = TF_TYPE_BYPASS;
		ps->color_mgmt_changed = true;
		if (dcs->stream)
			dcs->stream->out_transfer_func.type = TF_TYPE_BYPASS;
	}
	return 0;
}

static void (*gw_ag_dm_tail)(struct drm_atomic_commit *state);
static struct drm_mode_config_helper_funcs gw_ag_mch;

/* after amdgpu's commit: each pipe that scans out a palette surface gets
 * that surface's LUT */
static void gw_ag_commit_tail(struct drm_atomic_commit *state)
{
	struct amdgpu_device *adev = drm_to_adev(state->dev);
	struct dc *dc = adev->dm.dc;
	int i;

	gw_ag_dm_tail(state);
	mutex_lock(&adev->dm.dc_lock);
	for (i = 0; dc->current_state && i < MAX_PIPES; i++) {
		struct pipe_ctx *pipe = &dc->current_state->res_ctx.pipe_ctx[i];
		struct input_pixel_processor *ipp = pipe->plane_res.ipp;

		if (pipe->stream && pipe->plane_state && ipp && ipp->funcs->ipp_program_input_lut &&
		    pipe->plane_state->format == SURFACE_PIXEL_FORMAT_GRPH_PALETA_256_COLORS &&
		    pipe->plane_state->gamma_correction.num_entries == GAMMA_RGB_256_ENTRIES)
			ipp->funcs->ipp_program_input_lut(ipp, &pipe->plane_state->gamma_correction);
	}
	mutex_unlock(&adev->dm.dc_lock);
}

/* once per adapter (glue attach): C8 on the DCE primary planes */
void gw_ag_attach(struct fb_info *info)
{
	struct drm_gem_object *gem = gwkms_bo(info);
	struct drm_device *dev;
	struct amdgpu_device *adev;
	struct drm_plane *plane;

	if (!gem)
		return;
	dev = gem->dev;
	drm_gem_object_put(gem);
	adev = drm_to_adev(dev);
	if (!amdgpu_device_has_dc_support(adev) || adev->dm.dc->caps.color.dpp.dcn_arch ||
	    dev->mode_config.funcs->atomic_check == gw_ag_atomic_check)
		return;
	drm_for_each_plane(plane, dev) {
		u32 *f;
		unsigned int k;

		if (plane->type != DRM_PLANE_TYPE_PRIMARY)
			continue;
		for (k = 0; k < plane->format_count; k++)
			if (plane->format_types[k] == DRM_FORMAT_C8)
				break;
		if (k < plane->format_count)
			continue;
		f = kmalloc_array(plane->format_count + 1, sizeof(*f), GFP_KERNEL);
		if (!f)
			return;
		memcpy(f, plane->format_types, plane->format_count * sizeof(*f));
		f[plane->format_count] = DRM_FORMAT_C8;
		kfree(plane->format_types);
		plane->format_types = f;
		plane->format_count++;
	}
	gw_ag_mch = *dev->mode_config.helper_private;
	gw_ag_dm_tail = gw_ag_mch.atomic_commit_tail;
	gw_ag_mch.atomic_commit_tail = gw_ag_commit_tail;
	dev->mode_config.helper_private = &gw_ag_mch;
	gw_ag_mcf = *dev->mode_config.funcs;
	gw_ag_dm_check = gw_ag_mcf.atomic_check;
	gw_ag_mcf.atomic_check = gw_ag_atomic_check;
	dev->mode_config.funcs = &gw_ag_mcf;
}

static void gw_ag_fence_report(const char *what, struct dma_fence *f)
{
	struct drm_sched_fence *s = f ? to_drm_sched_fence(f) : NULL;

	if (!f || dma_fence_is_signaled(f))
		return;
	printk("GPUWIN: %s waits for %s/%s %llx:%llx%s\n", what, f->ops->get_driver_name(f),
	       f->ops->get_timeline_name(f), (unsigned long long)f->context, (unsigned long long)f->seqno,
	       !s ? "" : s->parent ? " (with the GPU)" : " (not with the GPU yet)");
}

static void gw_ag_entity_report(const char *what, struct drm_sched_entity *e)
{
	int n = (int)spsc_queue_count(&e->job_queue);

	if (!n)
		return;
	printk("GPUWIN: %s: %d jobs queued%s\n", what, n, e->stopped ? ", stopped" : "");
	gw_ag_fence_report(what, READ_ONCE(e->dependency));
}

void gw_ag_report(struct file *filp)
{
	struct amdgpu_fpriv *fpriv;
	struct amdgpu_device *adev;
	unsigned int i;

	if (amdgpu_file_to_fpriv(filp, &fpriv))
		return;
	adev = drm_to_adev(((struct drm_file *)filp->private_data)->minor->dev);
	gw_ag_entity_report("page tables, immediate", &fpriv->vm.immediate);
	gw_ag_entity_report("page tables, delayed", &fpriv->vm.delayed);
	gw_ag_fence_report("page tables", fpriv->vm.last_unlocked);
	gw_ag_fence_report("TLB flush", fpriv->vm.last_tlb_flush);
	for (i = 0; i < AMDGPU_MAX_RINGS; i++) {
		struct amdgpu_ring *r = adev->rings[i];

		if (!r || !r->fence_drv.initialized || !r->fence_drv.cpu_addr ||
		    (r->fence_drv.sync_seq == le32_to_cpu(*r->fence_drv.cpu_addr) &&
		     !atomic_read(&r->sched.credit_count)))
			continue;
		printk("GPUWIN: ring %s: fences %x sent, %x seen, %x written by the GPU; %u jobs, rptr %llx wptr %llx\n",
		       r->name, r->fence_drv.sync_seq, (unsigned int)atomic_read(&r->fence_drv.last_seq),
		       le32_to_cpu(*r->fence_drv.cpu_addr), (unsigned int)atomic_read(&r->sched.credit_count),
		       (unsigned long long)amdgpu_ring_get_rptr(r), (unsigned long long)r->wptr);
	}
}
