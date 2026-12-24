/*
 * GPUWIN LKPI overlay for asm/intel-family.h: the Intel CPU models
 * (family 6) the ported drivers compare against. Only files that include
 * this header see the names, as in Linux (i915's platform names differ).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_ASM_INTEL_FAMILY_H
#define GPUWIN_ASM_INTEL_FAMILY_H

#define IFM(f, m) (((f) << 8) | (m))
#define INTEL_KABYLAKE IFM(6, 0x9E)
#define INTEL_KABYLAKE_L IFM(6, 0x8E)
#define INTEL_COMETLAKE IFM(6, 0xA5)
#define INTEL_COMETLAKE_L IFM(6, 0xA6)
#define INTEL_ROCKETLAKE IFM(6, 0xA7)
#define INTEL_ALDERLAKE IFM(6, 0x97)
#define INTEL_ALDERLAKE_L IFM(6, 0x9A)
#define INTEL_RAPTORLAKE IFM(6, 0xB7)
#define INTEL_RAPTORLAKE_P IFM(6, 0xBA)
#define INTEL_RAPTORLAKE_S IFM(6, 0xBF)
#define INTEL_METEORLAKE_L IFM(6, 0xAA)
#define INTEL_TIGERLAKE_L IFM(6, 0x8C)
#define INTEL_TIGERLAKE IFM(6, 0x8D)

#endif
