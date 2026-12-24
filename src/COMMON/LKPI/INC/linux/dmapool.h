/*
 * GPUWIN LKPI overlay for linux/dmapool.h: every block is a coherent
 * allocation of its own (vmwgfx has a handful of them at a time).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef GPUWIN_LINUX_DMAPOOL_H
#define GPUWIN_LINUX_DMAPOOL_H

struct dma_pool {
	struct device *dev;
	size_t size;
};

static inline struct dma_pool *dma_pool_create(const char *name, struct device *dev, size_t size, size_t align,
					       size_t boundary)
{
	struct dma_pool *p = kzalloc(sizeof(*p), GFP_KERNEL);

	(void)name; (void)align; (void)boundary;        /* pages: aligned to 4096 */
	if (p) {
		p->dev = dev;
		p->size = size;
	}
	return p;
}

static inline void *dma_pool_zalloc(struct dma_pool *p, gfp_t gfp, dma_addr_t *h)
{
	void *v = dma_alloc_coherent(p->dev, p->size, h, gfp);

	if (v)
		memset(v, 0, p->size);
	return v;
}
#define dma_pool_alloc dma_pool_zalloc

static inline void dma_pool_free(struct dma_pool *p, void *v, dma_addr_t h)
{
	dma_free_coherent(p->dev, p->size, v, h);
}

static inline void dma_pool_destroy(struct dma_pool *p)
{
	kfree(p);
}

#endif
