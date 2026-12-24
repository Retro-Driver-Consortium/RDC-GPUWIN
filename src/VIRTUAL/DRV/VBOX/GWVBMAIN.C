/*
 * vboxvideo's vbox_main.c, unchanged, with pcim_request_region() as Linux has
 * it: 0 is success. (LKPI's own macro answers as atyfb and aty128fb expect.)
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <linux/pci.h>
#undef pcim_request_region
#define pcim_request_region pci_request_region
#include "vbox_main.c"
