/*
 * GPUWIN LKPI - Kconfig symbols common to every GPUWIN build. Driver-specific
 * symbols (for example CONFIG_FB_ATY_CT) come from the build command line.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPICFG_H
#define GPUWIN_LKPICFG_H

#define CONFIG_PCI 1
#define CONFIG_NEED_SG_DMA_LENGTH 1        /* as on x86: i915 counts sg->length and the DMA length apart */
#define CONFIG_X86 1
#define CONFIG_FB 1
#define CONFIG_FB_CORE 1
#define CONFIG_FB_MODE_HELPERS 1
#define CONFIG_FB_TILEBLITTING 1    /* the drivers on svgalib (S3, VT8623, ARK) */
#define CONFIG_FB_CFB_FILLRECT 1
#define CONFIG_FB_CFB_COPYAREA 1
#define CONFIG_FB_CFB_IMAGEBLIT 1
#define CONFIG_FB_IOMEM_HELPERS 1
#define CONFIG_FB_DEFERRED_IO 1     /* struct fb_info has fbdefio (DRM fbdev) */
#define CONFIG_HAS_IOMEM 1
#define CONFIG_HAS_IOPORT 1
#define CONFIG_MMU 1
#define CONFIG_PM_SLEEP 1
#define CONFIG_HZ 1000
#define CONFIG_NR_CPUS 1

#if defined(__x86_64__)
#define CONFIG_X86_64 1
#define CONFIG_64BIT 1
#else
#define CONFIG_X86_32 1
#endif

#endif /* GPUWIN_LKPICFG_H */
