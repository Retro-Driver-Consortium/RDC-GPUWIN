/*
 * GPUWIN glue for i915's buffer creation. Built in place of upstream
 * gem/i915_gem_create.c, which it includes unchanged.
 *
 * On DG1 and Arc a dumb buffer lies in the card's own memory, in as many
 * pieces as the allocator likes. Windows' display drivers draw into one
 * range of addresses, so a dumb buffer (the frame buffer) is asked for in
 * one piece there.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define i915_gem_dumb_create i915_gem_dumb_create_linux
#include "gem/i915_gem_create.c"
#undef i915_gem_dumb_create

int i915_gem_dumb_create(struct drm_file *file, struct drm_device *dev, struct drm_mode_create_dumb *args);

int i915_gem_dumb_create(struct drm_file *file, struct drm_device *dev, struct drm_mode_create_dumb *args)
{
	struct drm_i915_private *i915 = to_i915(dev);
	struct intel_memory_region *mr;
	struct drm_i915_gem_object *obj;
	int cpp = DIV_ROUND_UP(args->bpp, 8);

	if (!HAS_LMEM(i915) || (cpp != 1 && cpp != 2 && cpp != 4))
		return i915_gem_dumb_create_linux(file, dev, args);
	args->pitch = ALIGN(args->width * cpp, 64);
	if (args->pitch > intel_dumb_fb_max_stride(dev, cpp == 1 ? DRM_FORMAT_C8 : cpp == 2 ? DRM_FORMAT_RGB565 :
						   DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR))
		args->pitch = ALIGN(args->pitch, 4096);
	if (args->pitch < args->width)
		return -EINVAL;
	args->size = mul_u32_u32(args->pitch, args->height);
	mr = intel_memory_region_by_type(i915, INTEL_MEMORY_LOCAL);
	obj = __i915_gem_object_create_user_ext(i915, args->size, &mr, 1, I915_BO_ALLOC_CONTIGUOUS);
	if (IS_ERR(obj))
		return PTR_ERR(obj) == -E2BIG ? -ENOMEM : PTR_ERR(obj);
	/* its place now, so that GWKMS learns here that a size has none and
	 * asks for a smaller one */
	if (i915_gem_object_pin_pages_unlocked(obj)) {
		i915_gem_object_put(obj);
		return -ENOMEM;
	}
	i915_gem_object_unpin_pages(obj);
	return i915_gem_publish(obj, file, &args->size, &args->handle);
}
