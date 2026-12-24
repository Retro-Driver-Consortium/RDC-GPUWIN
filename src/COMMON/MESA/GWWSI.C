/*
 * src/COMMON/MESA/GWWSI.C - the DRM side of Mesa's Vulkan WSI on Windows
 * (copied into the Mesa tree as src/vulkan/wsi/gwwsi.c by PATCH.PY)
 *
 * With GPUWIN_DRM, Windows is a DRM system for Mesa's drivers, but
 * presentation goes through the Win32 WSI (a window, GDI). wsi_common.c
 * still refers to the DRM WSI's functions (dma-buf images, sync files, the
 * KMS display): here they report that the feature is not there, so the
 * common code takes its other paths. Nothing here is reached on the Win32
 * path.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */
#include "wsi_common_private.h"

VkResult
wsi_create_image_explicit_sync_drm(const struct wsi_swapchain *chain, struct wsi_image *image)
{
   (void)chain;
   (void)image;
   return VK_ERROR_FEATURE_NOT_PRESENT;
}

void
wsi_destroy_image_explicit_sync_drm(const struct wsi_swapchain *chain, struct wsi_image *image)
{
   (void)chain;
   (void)image;
}

VkResult
wsi_create_sync_for_dma_buf_wait(const struct wsi_swapchain *chain, const struct wsi_image *image,
                                 enum vk_sync_features sync_features, struct vk_sync **sync_out)
{
   (void)chain;
   (void)image;
   (void)sync_features;
   *sync_out = NULL;
   return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult
wsi_create_sync_for_image_syncobj(const struct wsi_swapchain *chain, const struct wsi_image *image,
                                  enum vk_sync_features req_features, struct vk_sync **sync_out)
{
   (void)chain;
   (void)image;
   (void)req_features;
   *sync_out = NULL;
   return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult
wsi_signal_dma_buf_from_semaphore(const struct wsi_swapchain *chain, const struct wsi_image *image)
{
   (void)chain;
   (void)image;
   return VK_ERROR_FEATURE_NOT_PRESENT;
}

bool
wsi_device_matches_drm_fd(VkPhysicalDevice pdevice, int drm_fd)
{
   (void)pdevice;
   (void)drm_fd;
   return false;
}

bool
wsi_drm_image_needs_buffer_blit(const struct wsi_device *wsi, const struct wsi_drm_image_params *params)
{
   (void)wsi;
   (void)params;
   return false;
}

VkResult
wsi_drm_configure_image(const struct wsi_swapchain *chain, const VkSwapchainCreateInfoKHR *pCreateInfo,
                        const struct wsi_drm_image_params *params, struct wsi_image_info *info)
{
   (void)chain;
   (void)pCreateInfo;
   (void)params;
   (void)info;
   return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult
wsi_drm_init_swapchain_implicit_sync(struct wsi_swapchain *chain)
{
   (void)chain;
   return VK_SUCCESS;
}

/* no KMS display (VK_KHR_display) on Windows */
VkResult
wsi_display_init_wsi(struct wsi_device *wsi_device, const VkAllocationCallbacks *alloc, int display_fd)
{
   (void)wsi_device;
   (void)alloc;
   (void)display_fd;
   return VK_SUCCESS;
}

void
wsi_display_finish_wsi(struct wsi_device *wsi_device, const VkAllocationCallbacks *alloc)
{
   (void)wsi_device;
   (void)alloc;
}

void
wsi_display_setup_syncobj_fd(struct wsi_device *wsi_device, int fd)
{
   (void)wsi_device;
   (void)fd;
}
