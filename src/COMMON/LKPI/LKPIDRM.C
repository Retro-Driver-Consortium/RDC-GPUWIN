/*
 * GPUWIN LKPI - parts of the kernel only DRM driver sets need: DMA mapping of
 * scatter tables, and dma-buf and sync_file, which share buffers and fences
 * between processes through file descriptors. GPUWIN's front-ends use GEM
 * objects inside the driver only, so buffer sharing is refused.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/dma-buf.h>
#include <linux/sync_file.h>
#include <linux/scatterlist.h>
#include "../GWOS/GWOS.H"

/* ---- scatter tables: the part of lib/scatterlist.c DRM uses ----------------
 * One allocation per table (no chaining); a segment joins pages whose kernel
 * addresses follow each other. */

void sg_init_table(struct scatterlist *sgl, unsigned int nents)
{
	memset(sgl, 0, sizeof(*sgl) * nents);
	sg_init_marker(sgl, nents);
}

void sg_init_one(struct scatterlist *sg, const void *buf, unsigned int buflen)
{
	sg_init_table(sg, 1);
	sg_set_buf(sg, buf, buflen);
}

int sg_alloc_table(struct sg_table *t, unsigned int nents, gfp_t gfp)
{
	memset(t, 0, sizeof(*t));
	if (!nents)
		return -EINVAL;
	t->sgl = kcalloc(nents, sizeof(struct scatterlist), gfp);
	if (!t->sgl)
		return -ENOMEM;
	sg_init_table(t->sgl, nents);
	t->nents = t->orig_nents = nents;
	return 0;
}

void sg_free_table(struct sg_table *t)
{
	kfree(t->sgl);
	t->sgl = NULL;
	t->nents = t->orig_nents = 0;
}

int sg_alloc_table_from_pages_segment(struct sg_table *sgt, struct page **pages, unsigned int n_pages,
				      unsigned int offset, unsigned long size, unsigned int max_segment,
				      gfp_t gfp_mask)
{
	unsigned int i, chunks = 0, seg = 0;
	struct scatterlist *sg;
	int r;

	if (!max_segment)
		max_segment = UINT_MAX;
	max_segment = ALIGN_DOWN(max_segment, PAGE_SIZE);
	if (!n_pages || !max_segment)
		return -EINVAL;
	/* count the segments */
	for (i = 0; i < n_pages; i++) {
		if (!i || seg + PAGE_SIZE > max_segment ||
		    (u8 *)pages[i]->virt != (u8 *)pages[i - 1]->virt + PAGE_SIZE ||
		    pages[i]->phys != pages[i - 1]->phys + PAGE_SIZE) {
			chunks++;
			seg = 0;
		}
		seg += PAGE_SIZE;
	}
	r = sg_alloc_table(sgt, chunks, gfp_mask);
	if (r)
		return r;
	sg = sgt->sgl;
	for (i = 0; i < n_pages;) {
		unsigned int j = i + 1;
		unsigned long len;

		while (j < n_pages && (j - i + 1) * PAGE_SIZE <= max_segment &&
		       (u8 *)pages[j]->virt == (u8 *)pages[j - 1]->virt + PAGE_SIZE &&
		       pages[j]->phys == pages[j - 1]->phys + PAGE_SIZE)
			j++;
		len = min((unsigned long)(j - i) * PAGE_SIZE - offset, size);
		sg_set_page(sg, pages[i], len, offset);
		size -= len;
		offset = 0;
		i = j;
		if (i < n_pages)
			sg = sg_next(sg);
	}
	return 0;
}

static int lkpi_sg_page_count(struct scatterlist *sg)
{
	return PAGE_ALIGN(sg->offset + sg->length) >> PAGE_SHIFT;
}

static int lkpi_sg_dma_page_count(struct scatterlist *sg)
{
	return PAGE_ALIGN(sg->offset + sg_dma_len(sg)) >> PAGE_SHIFT;
}

void __sg_page_iter_start(struct sg_page_iter *piter, struct scatterlist *sglist, unsigned int nents,
			  unsigned long pgoffset)
{
	piter->__pg_advance = 0;
	piter->__nents = nents;
	piter->sg = sglist;
	piter->sg_pgoffset = pgoffset;
}

bool __sg_page_iter_next(struct sg_page_iter *piter)
{
	if (!piter->__nents || !piter->sg)
		return false;
	piter->sg_pgoffset += piter->__pg_advance;
	piter->__pg_advance = 1;
	while (piter->sg_pgoffset >= (unsigned long)lkpi_sg_page_count(piter->sg)) {
		piter->sg_pgoffset -= lkpi_sg_page_count(piter->sg);
		piter->sg = sg_next(piter->sg);
		if (!--piter->__nents || !piter->sg)
			return false;
	}
	return true;
}

bool __sg_page_iter_dma_next(struct sg_dma_page_iter *dma_iter)
{
	struct sg_page_iter *piter = &dma_iter->base;

	if (!piter->__nents || !piter->sg)
		return false;
	piter->sg_pgoffset += piter->__pg_advance;
	piter->__pg_advance = 1;
	while (piter->sg_pgoffset >= (unsigned long)lkpi_sg_dma_page_count(piter->sg)) {
		piter->sg_pgoffset -= lkpi_sg_dma_page_count(piter->sg);
		piter->sg = sg_next(piter->sg);
		if (!--piter->__nents || !piter->sg)
			return false;
	}
	return true;
}

/* bus addresses are physical addresses */
int dma_map_sgtable(struct device *dev, struct sg_table *sgt, enum dma_data_direction dir, unsigned long attrs)
{
	struct scatterlist *sg;
	unsigned int i;

	(void)dev;
	(void)dir;
	(void)attrs;
	for_each_sgtable_sg(sgt, sg, i) {
		sg->dma_address = sg_phys(sg);
		sg_dma_len(sg) = sg->length;
	}
	sgt->nents = sgt->orig_nents;
	return 0;
}

struct dma_buf *dma_buf_export(const struct dma_buf_export_info *exp_info)
{
	(void)exp_info;
	return ERR_PTR(-ENOSYS);
}

struct dma_buf *dma_buf_get(int fd)
{
	(void)fd;
	return ERR_PTR(-EBADF);
}

void dma_buf_put(struct dma_buf *dmabuf)
{
	(void)dmabuf;
}

struct dma_buf_attachment *dma_buf_attach(struct dma_buf *dmabuf, struct device *dev)
{
	(void)dmabuf;
	(void)dev;
	return ERR_PTR(-ENOSYS);
}

/* buffers shared between devices: GPUWIN has one driver per device and no importers */
struct dma_buf_attachment *dma_buf_dynamic_attach(struct dma_buf *dmabuf, struct device *dev,
						  const struct dma_buf_attach_ops *importer_ops, void *importer_priv)
{
	(void)importer_ops;
	(void)importer_priv;
	return dma_buf_attach(dmabuf, dev);
}

int dma_buf_pin(struct dma_buf_attachment *attach)
{
	(void)attach;
	return -ENOSYS;
}

void dma_buf_unpin(struct dma_buf_attachment *attach)
{
	(void)attach;
}

void dma_buf_invalidate_mappings(struct dma_buf *dma_buf)
{
	(void)dma_buf;
}

void dma_buf_detach(struct dma_buf *dmabuf, struct dma_buf_attachment *attach)
{
	(void)dmabuf;
	(void)attach;
}

int dma_buf_begin_cpu_access(struct dma_buf *dma_buf, enum dma_data_direction dir)
{
	(void)dma_buf;
	(void)dir;
	return 0;
}

int dma_buf_end_cpu_access(struct dma_buf *dma_buf, enum dma_data_direction dir)
{
	(void)dma_buf;
	(void)dir;
	return 0;
}

struct sg_table *dma_buf_map_attachment_unlocked(struct dma_buf_attachment *attach, enum dma_data_direction direction)
{
	(void)attach;
	(void)direction;
	return ERR_PTR(-ENOSYS);
}

void dma_buf_unmap_attachment_unlocked(struct dma_buf_attachment *attach, struct sg_table *sg_table,
				       enum dma_data_direction direction)
{
	(void)attach;
	(void)sg_table;
	(void)direction;
}

int dma_buf_mmap(struct dma_buf *dmabuf, struct vm_area_struct *vma, unsigned long pgoff)
{
	(void)dmabuf;
	(void)vma;
	(void)pgoff;
	return -ENOSYS;
}

int dma_buf_vmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	(void)dmabuf;
	(void)map;
	return -ENOSYS;
}

void dma_buf_vunmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	(void)dmabuf;
	(void)map;
}

struct sg_table *dma_buf_map_attachment(struct dma_buf_attachment *attach, enum dma_data_direction direction)
{
	(void)attach;
	(void)direction;
	return ERR_PTR(-ENOSYS);
}

void dma_buf_unmap_attachment(struct dma_buf_attachment *attach, struct sg_table *sg_table,
			      enum dma_data_direction direction)
{
	(void)attach;
	(void)sg_table;
	(void)direction;
}

int dma_map_sg_attrs(struct device *d, struct scatterlist *sgl, int n, enum dma_data_direction dir, unsigned long a)
{
	struct scatterlist *sg;
	int i;

	(void)d;
	(void)dir;
	(void)a;
	for_each_sg(sgl, sg, n, i) {
		sg->dma_address = sg_phys(sg);
		sg_dma_len(sg) = sg->length;
	}
	return n;
}

struct dma_fence *sync_file_get_fence(int fd)
{
	(void)fd;
	return NULL;
}

/* DRM debug output (drm.debug) when the front end asked for debug level 2 or more
 * (NT: Gpuwin.Debug = 2): drivers, KMS, atomic and the state dumps */
extern unsigned long __drm_debug;

static int lkpi_drm_debug_init(void)
{
	if (lkpi_debug >= 2) {
		__drm_debug = 0x1ff;
		printk(KERN_INFO "GPUWIN: DRM debug output on\n");
	}
	return 0;
}
static const struct lkpi_initcall __lkpi_ic_lkpi_drm_debug_init __used LKPI_INITCALL_ALIGN
	__section(LKPI_INIT_SECTION) = { lkpi_drm_debug_init, NULL, "@lkpi_drm_debug_init" };
