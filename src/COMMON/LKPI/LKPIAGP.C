/*
 * GPUWIN LKPI - the AGP backend (linux/agp_backend.h) for Intel integrated
 * graphics with a GTT in the graphics device: i810, i810-DC100, i810E and
 * i815 (i810fb), 830M to 965GM (intelfb). Linux gives this to the drivers
 * through agpgart and intel-gtt.c; GPUWIN does the same steps itself.
 *
 * 830M and later: the video BIOS has set up the GTT and mapped the memory
 * it stole at the start of the aperture; the backend only writes PTEs
 * after it, where the drivers ask: at MMADR + 10000h (830 to 865), in the
 * GTTADR BAR (915, 945) or at MMADR + 512 KB (965, with address bits
 * 32-35 in PTE bits 4-7). The aperture is BAR 0 (830 to 865) or BAR 2.
 *
 * i810 family:
 *   - agp_backend_acquire: map the device's registers (MMADR, BAR 1),
 *     allocate the 64 KB translation table and enable it in PGETBL_CTL,
 *     as intel-gtt's i810_setup does;
 *   - agp_allocate_memory: physically contiguous system memory from the
 *     OS (GWOS), the physical address kept for AGP_PHYSICAL_MEMORY;
 *   - agp_bind_memory: one valid PTE per page through the PTE window at
 *     MMADR + 10000h, read back to flush posted writes.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/pci.h>
#include <linux/agp_backend.h>
#include <linux/errno.h>
#include "../GWOS/GWOS.H"

#define I810_PGETBL_CTL         0x2020
#define I810_PGETBL_ENABLED     0x00000001
#define I810_PTE_BASE           0x10000
#define I810_PTE_VALID          0x00000001
#define I810_GTT_SIZE           (64 * 1024)
#define LKPI_AGP_PHYSICAL       2           /* AGP_PHYSICAL_MEMORY (i810fb) */
#define LKPI_AGP_MAX            4

struct agp_bridge_data {
	struct pci_dev *dev;
	int gen;                /* 1: i810, 2: 830-865, 3: 915/945, 4: 965 */
	void __iomem *regs;
	void __iomem *ptes;     /* where the PTEs are written */
	void *gtt;
	gw_u64 gtt_phys;
	unsigned long aper_base;
	size_t aper_size;
	int users;
};

struct lkpi_agp_mem {
	struct agp_memory mem;
	void *virt;
	gw_u64 phys;
};

static struct agp_bridge_data lkpi_agp[LKPI_AGP_MAX];

struct agp_bridge_data *agp_bridge;
LIST_HEAD(agp_bridges);

static int lkpi_agp_aperture_bar(struct pci_dev *dev)
{
	/* the larger memory BAR: 32 or 64 MB of aperture, 512 KB of registers */
	return pci_resource_len(dev, 0) > 512 * 1024 ? 0 : 1;
}

/* 1: i810 family, 2: 830M-865G, 3: 915/945 (GTT BAR), 4: 965 */
static int lkpi_agp_gen(struct pci_dev *dev)
{
	switch (dev->device) {
	case 0x7121: case 0x7123: case 0x7125: case 0x1132:
		return 1;
	case 0x3577: case 0x2562: case 0x3582: case 0x358e: case 0x2572:
		return 2;
	case 0x29a2: case 0x2982: case 0x2992: case 0x2972: case 0x2a02: case 0x2a12:
		return 4;
	}
	return pci_resource_len(dev, 3) ? 3 : 4;
}

struct agp_bridge_data *agp_backend_acquire(struct pci_dev *dev)
{
	struct agp_bridge_data *b = NULL;
	int i, ab;

	for (i = 0; i < LKPI_AGP_MAX; i++) {
		if (lkpi_agp[i].dev == dev)
			return &lkpi_agp[i];
		if (!lkpi_agp[i].dev && !b)
			b = &lkpi_agp[i];
	}
	if (!b || !dev)
		return NULL;
	b->gen = lkpi_agp_gen(dev);
	if (b->gen >= 2) {
		ab = b->gen == 2 ? 0 : 2;
		if (b->gen == 2) {
			b->regs = ioremap(pci_resource_start(dev, 1), 512 * 1024);
			b->ptes = b->regs ? (u8 __iomem *)b->regs + I810_PTE_BASE : NULL;
		} else if (b->gen == 3) {
			b->regs = ioremap(pci_resource_start(dev, 0), 512 * 1024);
			b->ptes = ioremap(pci_resource_start(dev, 3), pci_resource_len(dev, 3));
		} else {
			b->regs = ioremap(pci_resource_start(dev, 0), 1024 * 1024);
			b->ptes = b->regs ? (u8 __iomem *)b->regs + 512 * 1024 : NULL;
		}
		if (!b->regs || !b->ptes)
			return NULL;
		b->dev = dev;
		b->aper_base = pci_resource_start(dev, ab);
		b->aper_size = pci_resource_len(dev, ab);
		agp_bridge = b;
		return b;
	}
	ab = lkpi_agp_aperture_bar(dev);
	b->regs = ioremap(pci_resource_start(dev, ab ^ 1), 128 * 1024);
	if (!b->regs)
		return NULL;
	b->ptes = (u8 __iomem *)b->regs + I810_PTE_BASE;
	b->gtt = gwos_alloc_contig(I810_GTT_SIZE, &b->gtt_phys);
	if (!b->gtt) {
		iounmap(b->regs);
		return NULL;
	}
	b->dev = dev;
	b->aper_base = pci_resource_start(dev, ab);
	b->aper_size = pci_resource_len(dev, ab);
	writel((u32)b->gtt_phys | I810_PGETBL_ENABLED, b->regs + I810_PGETBL_CTL);
	readl(b->regs + I810_PGETBL_CTL);
	agp_bridge = b;
	return b;
}

void agp_backend_release(struct agp_bridge_data *bridge)
{
	(void)bridge;           /* the table stays: memory bound in it stays in use */
}

struct agp_memory *agp_allocate_memory(struct agp_bridge_data *bridge, size_t pages, u32 type)
{
	struct lkpi_agp_mem *m;

	if (!bridge || !pages)
		return NULL;
	m = kzalloc(sizeof(*m), GFP_KERNEL);
	if (!m)
		return NULL;
	m->virt = gwos_alloc_contig(pages * PAGE_SIZE, &m->phys);
	if (!m->virt) {
		kfree(m);
		return NULL;
	}
	memset(m->virt, 0, pages * PAGE_SIZE);
	m->mem.bridge = bridge;
	m->mem.page_count = pages;
	m->mem.type = type;
	m->mem.physical = type == LKPI_AGP_PHYSICAL ? (u32)m->phys : 0;
	return &m->mem;
}

void agp_free_memory(struct agp_memory *mem)
{
	struct lkpi_agp_mem *m = container_of(mem, struct lkpi_agp_mem, mem);

	if (!mem)
		return;
	if (mem->is_bound)
		agp_unbind_memory(mem);
	gwos_free_contig(m->virt, mem->page_count * PAGE_SIZE);
	kfree(m);
}

int agp_bind_memory(struct agp_memory *mem, off_t pg_start)
{
	struct lkpi_agp_mem *m = container_of(mem, struct lkpi_agp_mem, mem);
	struct agp_bridge_data *b;
	size_t i;

	if (!mem || mem->is_bound)
		return -EINVAL;
	b = mem->bridge;
	if ((pg_start + mem->page_count) * PAGE_SIZE > b->aper_size)
		return -EINVAL;
	for (i = 0; i < mem->page_count; i++) {
		gw_u64 pa = m->phys + i * PAGE_SIZE;
		u32 pte = (u32)pa | I810_PTE_VALID;

		if (b->gen >= 4)
			pte |= (u32)(pa >> 28) & 0xf0;  /* address bits 32-35 */
		writel(pte, (u8 __iomem *)b->ptes + (pg_start + i) * 4);
	}
	readl((u8 __iomem *)b->ptes + (pg_start + mem->page_count - 1) * 4);
	mem->pg_start = pg_start;
	mem->is_bound = true;
	return 0;
}

int agp_unbind_memory(struct agp_memory *mem)
{
	struct agp_bridge_data *b;
	size_t i;

	if (!mem || !mem->is_bound)
		return -EINVAL;
	b = mem->bridge;
	for (i = 0; i < mem->page_count; i++)
		writel(0, (u8 __iomem *)b->ptes + (mem->pg_start + i) * 4);
	readl((u8 __iomem *)b->ptes + mem->pg_start * 4);
	mem->is_bound = false;
	return 0;
}

int agp_copy_info(struct agp_bridge_data *bridge, struct agp_kern_info *info)
{
	memset(info, 0, sizeof(*info));
	if (!bridge) {
		info->chipset = NOT_SUPPORTED;
		return -EIO;
	}
	info->version.major = 1;
	info->device = bridge->dev;
	info->chipset = SUPPORTED;
	info->aper_base = bridge->aper_base;
	info->aper_size = bridge->aper_size >> 20;
	info->max_memory = bridge->aper_size >> PAGE_SHIFT;
	info->page_mask = ~0UL;
	return 0;
}

void agp_enable(struct agp_bridge_data *bridge, u32 mode)
{
	(void)bridge;
	(void)mode;
}
