/*
 * GPUWIN LKPI - see LKPIOTH.H.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/interrupt.h>
#include <linux/pci.h>
#include "../GWOS/GWOS.H"

static struct lkpi_threaded {
	void *dev;
	irq_handler_t first, second;
} lkpi_threaded[8];

static irqreturn_t lkpi_threaded_isr(int irq, void *dev)
{
	unsigned int i;
	irqreturn_t r;

	for (i = 0; i < ARRAY_SIZE(lkpi_threaded); i++)
		if (lkpi_threaded[i].dev == dev) {
			r = lkpi_threaded[i].first ? lkpi_threaded[i].first(irq, dev) : IRQ_WAKE_THREAD;
			if (r == IRQ_WAKE_THREAD)
				r = lkpi_threaded[i].second(irq, dev);
			return r;
		}
	return IRQ_NONE;
}

int request_threaded_irq(unsigned int irq, irq_handler_t handler, irq_handler_t thread_fn, unsigned long flags,
			 const char *name, void *dev)
{
	unsigned int i;

	if (!thread_fn)
		return request_irq(irq, handler, flags, name, dev);
	for (i = 0; i < ARRAY_SIZE(lkpi_threaded); i++)
		if (!lkpi_threaded[i].dev || lkpi_threaded[i].dev == dev) {
			lkpi_threaded[i].dev = dev;
			lkpi_threaded[i].first = handler;
			lkpi_threaded[i].second = thread_fn;
			return request_irq(irq, lkpi_threaded_isr, flags, name, dev);
		}
	return -ENOMEM;
}

/* a buffer as a file descriptor of a program: there are none here */
struct dma_buf;
int dma_buf_fd(struct dma_buf *b, int flags);
int dma_buf_fd(struct dma_buf *b, int flags)
{
	(void)b;
	(void)flags;
	return -EMFILE;
}

unsigned long bitmap_find_next_zero_area_off(unsigned long *map, unsigned long size, unsigned long start,
					     unsigned int nr, unsigned long align_mask, unsigned long align_offset)
{
	unsigned long i, end, first;

	for (first = start;; first = i + 1) {
		first = find_next_zero_bit(map, size, first);
		first = ((first + align_offset + align_mask) & ~align_mask) - align_offset;
		end = first + nr;
		if (end > size)
			return end;
		i = find_next_bit(map, end, first);
		if (i >= end)
			return first;
	}
}

static void lkpi_pcim_unmap(void *p)
{
	if (!GW_IO_PORT(p))
		iounmap((void __iomem *)p);
}

void __iomem *pcim_iomap_range(struct pci_dev *pdev, int bar, unsigned long off, unsigned long len)
{
	void __iomem *p;
	int r;

	if (off >= pci_resource_len(pdev, bar) || len > pci_resource_len(pdev, bar) - off)
		return IOMEM_ERR_PTR(-EINVAL);
	p = pci_iomap_range(pdev, bar, off, len);              /* also of a port BAR */
	if (!p)
		return IOMEM_ERR_PTR(-ENOMEM);
	r = devm_add_action_or_reset(&pdev->dev, lkpi_pcim_unmap, p);
	return r ? IOMEM_ERR_PTR(r) : p;
}

struct lkpi_devres {
	struct lkpi_devres *next;
	struct device *dev;
	dr_release_t release;
	void *pad;
	unsigned char data[] __aligned(8);
};
static struct lkpi_devres *lkpi_devres_list;

void *devres_alloc(dr_release_t release, size_t size, gfp_t gfp)
{
	struct lkpi_devres *r = kzalloc(sizeof(*r) + size, gfp);

	if (!r)
		return NULL;
	r->release = release;
	return r->data;
}

void devres_free(void *res)
{
	if (res)
		kfree(container_of(res, struct lkpi_devres, data));
}

static void lkpi_devres_run(void *p)
{
	struct lkpi_devres *r = p, **pp;

	for (pp = &lkpi_devres_list; *pp; pp = &(*pp)->next)
		if (*pp == r) {
			*pp = r->next;
			break;
		}
	r->release(r->dev, r->data);
	kfree(r);
}

void devres_add(struct device *dev, void *res)
{
	struct lkpi_devres *r = container_of(res, struct lkpi_devres, data);

	r->dev = dev;
	r->next = lkpi_devres_list;
	lkpi_devres_list = r;
	devm_add_action_or_reset(dev, lkpi_devres_run, r);
}

void *devres_find(struct device *dev, dr_release_t release, dr_match_t match, void *data)
{
	struct lkpi_devres *r;

	for (r = lkpi_devres_list; r; r = r->next)
		if (r->dev == dev && r->release == release && (!match || match(dev, r->data, data)))
			return r->data;
	return NULL;
}

/* platform devices: a driver's own parts by name, bound when both sides are there */
#define LKPI_PLAT 8
static struct { struct platform_device *dev; bool bound; } lkpi_pdev[LKPI_PLAT];
static struct platform_driver *lkpi_pdrv[LKPI_PLAT];

static void lkpi_plat_match(void)
{
	int i, k;

	for (i = 0; i < LKPI_PLAT; i++)
		for (k = 0; k < LKPI_PLAT && lkpi_pdev[i].dev && !lkpi_pdev[i].bound; k++)
			if (lkpi_pdrv[k] && lkpi_pdrv[k]->driver.name && lkpi_pdrv[k]->probe &&
			    !strcmp(lkpi_pdrv[k]->driver.name, lkpi_pdev[i].dev->name))
				lkpi_pdev[i].bound = lkpi_pdrv[k]->probe(lkpi_pdev[i].dev) == 0;
}

struct platform_device *platform_device_alloc(const char *name, int id)
{
	struct platform_device *p = kzalloc(sizeof(*p), GFP_KERNEL);

	if (p) {
		p->name = name;
		p->id = id;
	}
	return p;
}

int platform_device_add(struct platform_device *p)
{
	int i;

	for (i = 0; i < LKPI_PLAT; i++)
		if (!lkpi_pdev[i].dev) {
			lkpi_pdev[i].dev = p;
			lkpi_pdev[i].bound = false;
			lkpi_plat_match();
			return 0;
		}
	return -ENOMEM;
}

void platform_device_put(struct platform_device *p)
{
	kfree(p);
}

void platform_device_unregister(struct platform_device *p)
{
	int i, k;

	if (IS_ERR_OR_NULL(p))
		return;
	for (i = 0; i < LKPI_PLAT; i++)
		if (lkpi_pdev[i].dev == p) {
			for (k = 0; k < LKPI_PLAT && lkpi_pdev[i].bound; k++)
				if (lkpi_pdrv[k] && !strcmp(lkpi_pdrv[k]->driver.name, p->name) && lkpi_pdrv[k]->remove)
					lkpi_pdrv[k]->remove(p);
			lkpi_pdev[i].dev = NULL;
			lkpi_pdev[i].bound = false;
			kfree(p);
			return;
		}
}

int platform_driver_register(struct platform_driver *d)
{
	int i;

	for (i = 0; i < LKPI_PLAT; i++)
		if (!lkpi_pdrv[i]) {
			lkpi_pdrv[i] = d;
			lkpi_plat_match();
			return 0;
		}
	return -ENOMEM;
}

void platform_driver_unregister(struct platform_driver *d)
{
	int i;

	for (i = 0; i < LKPI_PLAT; i++)
		if (lkpi_pdrv[i] == d)
			lkpi_pdrv[i] = NULL;
}
