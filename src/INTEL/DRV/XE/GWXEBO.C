/*
 * GPUWIN glue for xe's buffer creation. Built in place of upstream xe_bo.c,
 * which it includes unchanged.
 *
 * Windows' display drivers draw into one range of addresses. So a dumb
 * buffer (the frame buffer) is asked for in one piece: in the card's own
 * memory (a pinned buffer there is contiguous), or, for a GPU without any,
 * in the stolen memory, where the CPU reaches it through BAR 2 (Meteor Lake
 * and later). Where that has no room it is an ordinary buffer.
 *
 * GWKMS draws there itself, so the buffer has the vmap function that xe
 * leaves out (its own fbdev maps kernel buffers).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define xe_bo_dumb_create xe_bo_dumb_create_linux
#include "xe_bo.c"
#undef xe_bo_dumb_create

int xe_bo_dumb_create(struct drm_file *file_priv, struct drm_device *dev, struct drm_mode_create_dumb *args);

/* mapped: it stays where it is */
static int gw_xe_dumb_vmap(struct drm_gem_object *obj, struct iosys_map *map)
{
	struct xe_bo *bo = gem_to_xe_bo(obj);
	int r;

	ttm_bo_pin(&bo->ttm);
	r = ttm_bo_vmap(&bo->ttm, map);
	if (r)
		ttm_bo_unpin(&bo->ttm);
	return r;
}

static void gw_xe_dumb_vunmap(struct drm_gem_object *obj, struct iosys_map *map)
{
	struct xe_bo *bo = gem_to_xe_bo(obj);

	ttm_bo_vunmap(&bo->ttm, map);
	ttm_bo_unpin(&bo->ttm);
}

static const struct drm_gem_object_funcs gw_xe_dumb_funcs = {
	.free = xe_gem_object_free,
	.close = xe_gem_object_close,
	.mmap = xe_gem_object_mmap,
	.export = xe_gem_prime_export,
	.vm_ops = &xe_gem_vm_ops,
	.vmap = gw_xe_dumb_vmap,
	.vunmap = gw_xe_dumb_vunmap,
};

static int gw_xe_dumb_system(struct drm_file *file_priv, struct drm_device *dev, struct drm_mode_create_dumb *args)
{
	struct drm_gem_object *obj;
	int err = xe_bo_dumb_create_linux(file_priv, dev, args);

	if (err)
		return err;
	obj = drm_gem_object_lookup(file_priv, args->handle);
	if (obj) {
		obj->funcs = &gw_xe_dumb_funcs;
		drm_gem_object_put(obj);
	}
	return 0;
}

int xe_bo_dumb_create(struct drm_file *file_priv, struct drm_device *dev, struct drm_mode_create_dumb *args)
{
	struct xe_device *xe = to_xe_device(dev);
	struct xe_bo *bo;
	u32 handle;
	int err;

	if (!IS_DGFX(xe) && xe_ttm_stolen_cpu_access_needs_ggtt(xe))
		return gw_xe_dumb_system(file_priv, dev, args);
	err = drm_mode_size_dumb(dev, args, SZ_64, xe->info.vram_flags & XE_VRAM_FLAGS_NEED64K ? SZ_64K : SZ_4K);
	if (err)
		return err;
	if (IS_DGFX(xe))
		bo = xe_bo_create_novm(xe, xe_device_get_root_tile(xe), args->size, DRM_XE_GEM_CPU_CACHING_WC,
				       ttm_bo_type_device,
				       XE_BO_FLAG_USER | XE_BO_FLAG_VRAM0 | XE_BO_FLAG_FORCE_WC |
				       XE_BO_FLAG_NEEDS_CPU_ACCESS | XE_BO_FLAG_PINNED, 0, true);
	else
		bo = xe_bo_create_novm(xe, xe_device_get_root_tile(xe), args->size, DRM_XE_GEM_CPU_CACHING_WC,
				       ttm_bo_type_device,
				       XE_BO_FLAG_USER | XE_BO_FLAG_STOLEN | XE_BO_FLAG_FORCE_WC, 0, true);
	if (IS_ERR(bo)) {
		if (IS_DGFX(xe))
			return -ENOMEM;         /* GWKMS asks for a smaller one */
		return gw_xe_dumb_system(file_priv, dev, args);
	}
	/* the flag was for the place alone: xe takes a frame buffer that has it for a kernel one
	 * and unpins it at the end */
	bo->flags &= ~XE_BO_FLAG_PINNED;
	bo->ttm.base.funcs = &gw_xe_dumb_funcs;
	err = drm_gem_handle_create(file_priv, &bo->ttm.base, &handle);
	drm_gem_object_put(&bo->ttm.base);
	if (!err)
		args->handle = handle;
	return err;
}
