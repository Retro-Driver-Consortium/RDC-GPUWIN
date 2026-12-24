/*
 * GPUWIN GWNAMES - the names people know the adapters by. tools/MKNAMES.PY
 * makes the table for the devices of each GPU driver file; the Linux
 * drivers' own labels ("ATY Mach64", "amdgpudrmfb") stay inside.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GWNAMES_H
#define GWNAMES_H

struct gw_name {
	unsigned short vendor, device;
	short rev;                      /* PCI revision, -1 for every one */
	unsigned int text;              /* offset in gw_names_text */
};

/* sorted by vendor and device, exact revisions before -1 */
extern const struct gw_name gw_names[];
extern const unsigned int gw_names_n;
extern const char gw_names_text[];

#endif
