/*
 * GPUWIN LKPI overlay for linux/memremap.h: the device page map type that
 * drivers embed (amdgpu's KFD part); GPUWIN maps no device memory as pages.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LINUX_MEMREMAP_H
#define GPUWIN_LINUX_MEMREMAP_H

struct dev_pagemap_ops;

enum memory_type {
	MEMORY_DEVICE_PRIVATE = 1,
	MEMORY_DEVICE_COHERENT,
	MEMORY_DEVICE_FS_DAX,
	MEMORY_DEVICE_GENERIC,
	MEMORY_DEVICE_PCI_P2PDMA,
};

struct gw_range { u64 start, end; };

struct dev_pagemap {
	struct percpu_ref *ref;
	enum memory_type type;
	unsigned int flags;
	unsigned long vmemmap_shift;
	const struct dev_pagemap_ops *ops;
	void *owner;
	int nr_range;
	union {
		struct gw_range range;
		struct { struct gw_range __pad; struct gw_range ranges[]; };
	};
};

static inline void *devm_memremap_pages(struct device *dev, struct dev_pagemap *pgmap)
{
	(void)dev;
	(void)pgmap;
	return ERR_PTR(-ENODEV);
}

#define devm_memunmap_pages(dev, pgmap) do { } while (0)

#endif
