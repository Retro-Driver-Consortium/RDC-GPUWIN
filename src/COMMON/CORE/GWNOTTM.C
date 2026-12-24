/*
 * GPUWIN: no driver of this build has its memory managed by TTM: the empty
 * list GWKMS.C looks into (gwkms_vram_kb).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <drm/ttm/ttm_device.h>

struct ttm_global ttm_glob;
