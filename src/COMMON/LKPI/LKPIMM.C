/*
 * GPUWIN LKPI - memory, files and DMA for the DRM core (LKPIMM.H): pages,
 * shmem files, inodes and files, vmap, CPU
 * features.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/sort.h>
#include "../GWOS/GWOS.H"

/* ---- page blocks -----------------------------------------------------------
 * Every block of pages LKPI hands out (alloc_pages, a shmem file) is listed,
 * so that virt_to_page finds the struct page of a kernel address. */

#define LKPI_LOOSE_PAGES 128

struct lkpi_block {
	struct lkpi_block *next;
	u8 *virt;                   /* page aligned */
	void *raw;                  /* what to free: gwos_alloc'd or contiguous */
	unsigned long npages;
	int contig;
	long arena;                 /* first page in the arena, or -1 */
	int loose;                  /* single pages given out one by one ... */
	unsigned long nused, used[(LKPI_LOOSE_PAGES + BITS_PER_LONG - 1) / BITS_PER_LONG];    /* ... these */
	struct page *pages;
};

static struct lkpi_block *lkpi_blocks;

/* ---- the page arena ---------------------------------------------------------
 * Contiguous pages (alloc_pages) come from one physically contiguous arena
 * while it has room, each block right after the previous one where it can:
 * a driver that builds an object from several blocks (i915's internal
 * objects: 2^k pages, then 2^(k-1), ...) then gets pages that also lie in
 * a row, which vmap can map without page tables of its own. Past the arena
 * the blocks come from the OS one by one. */
#define LKPI_ARENA_PAGES 2048       /* 8 MB */

static u8 *lkpi_arena_virt;
static gw_u64 lkpi_arena_phys;
static unsigned long lkpi_arena_np;
static u32 lkpi_arena_map[LKPI_ARENA_PAGES / 32];
static unsigned long lkpi_arena_hint;
static int lkpi_arena_tried;

static int lkpi_arena_used(unsigned long i)
{
	return (lkpi_arena_map[i / 32] >> (i % 32)) & 1;
}

static void lkpi_arena_mark(unsigned long i, unsigned long n, int used)
{
	for (; n; n--, i++)
		if (used)
			lkpi_arena_map[i / 32] |= 1u << (i % 32);
		else
			lkpi_arena_map[i / 32] &= ~(1u << (i % 32));
}

/* n free pages in a row from start, or -1 */
static long lkpi_arena_scan(unsigned long start, unsigned long end, unsigned long n)
{
	unsigned long i, run = 0;

	for (i = start; i < end; i++) {
		run = lkpi_arena_used(i) ? 0 : run + 1;
		if (run == n)
			return (long)(i + 1 - n);
	}
	return -1;
}

static void lkpi_arena_open(void)
{
	gw_u64 phys = 0;

	lkpi_arena_tried = 1;
	lkpi_arena_virt = gwos_alloc_contig(LKPI_ARENA_PAGES * PAGE_SIZE, &phys);
	if (lkpi_arena_virt) {
		lkpi_arena_phys = phys;
		lkpi_arena_np = LKPI_ARENA_PAGES;
	}
}

static long lkpi_arena_take(unsigned long n)
{
	long at;

	if (!lkpi_arena_tried)
		lkpi_arena_open();
	if (!lkpi_arena_np || n > lkpi_arena_np)
		return -1;
	at = lkpi_arena_scan(lkpi_arena_hint, lkpi_arena_np, n);
	if (at < 0)
		at = lkpi_arena_scan(0, lkpi_arena_np, n);
	if (at < 0)
		return -1;
	lkpi_arena_mark((unsigned long)at, n, 1);
	lkpi_arena_hint = (unsigned long)at + n;
	memset(lkpi_arena_virt + (unsigned long)at * PAGE_SIZE, 0, n * PAGE_SIZE);
	return at;
}

static struct lkpi_block *lkpi_block_new(unsigned long npages, int contig)
{
	struct lkpi_block *b = kzalloc(sizeof(*b), GFP_KERNEL);
	unsigned long i;
	gw_u64 phys = 0;

	if (!b)
		return NULL;
	b->npages = npages;
	b->contig = contig;
	b->arena = -1;
	b->pages = kcalloc(npages ? npages : 1, sizeof(struct page), GFP_KERNEL);
	if (!b->pages)
		goto fail;
	if (contig && (b->arena = lkpi_arena_take(npages)) >= 0) {
		b->virt = lkpi_arena_virt + (unsigned long)b->arena * PAGE_SIZE;
		phys = lkpi_arena_phys + (gw_u64)b->arena * PAGE_SIZE;
	} else if (contig) {
		b->raw = gwos_alloc_contig(npages * PAGE_SIZE, &phys);
		b->virt = b->raw;
	} else {
		/* zeroed, nonpaged; aligned up to a page boundary by hand */
		b->raw = gwos_alloc((npages + 1) * PAGE_SIZE);
		b->virt = b->raw ? (u8 *)PTR_ALIGN((u8 *)b->raw, PAGE_SIZE) : NULL;
	}
	if (!b->virt)
		goto fail;
	if (contig && b->arena < 0)
		memset(b->virt, 0, npages * PAGE_SIZE);
	for (i = 0; i < npages; i++) {
		struct page *p = &b->pages[i];

		p->virt = b->virt + i * PAGE_SIZE;
		p->phys = contig ? phys + i * PAGE_SIZE : gwos_virt_to_phys(p->virt);
		p->index = i;
		atomic_set(&p->_refcount, 1);
		INIT_LIST_HEAD(&p->lru);
	}
	b->next = lkpi_blocks;
	lkpi_blocks = b;
	return b;
fail:
	kfree(b->pages);
	kfree(b);
	return NULL;
}

static void lkpi_block_free(struct lkpi_block *b)
{
	struct lkpi_block **pp;

	for (pp = &lkpi_blocks; *pp; pp = &(*pp)->next)
		if (*pp == b) {
			*pp = b->next;
			break;
		}
	if (b->arena >= 0)
		lkpi_arena_mark((unsigned long)b->arena, b->npages, 0);
	else if (b->contig)
		gwos_free_contig(b->raw, b->npages * PAGE_SIZE);
	else
		gwos_free(b->raw);
	kfree(b->pages);
	kfree(b);
}

static struct lkpi_block *lkpi_block_of_page(const struct page *p)
{
	struct lkpi_block *b;

	for (b = lkpi_blocks; b; b = b->next)
		if (p >= b->pages && p < b->pages + b->npages)
			return b;
	return NULL;
}

/* pages of memory that did not come from the page allocator (kmalloc, the
 * stack, static data): a page description made on first use and kept, so that
 * a scatterlist of such a buffer (virtio's commands) has its physical address */
#define LKPI_XPAGE_HASH 256
struct lkpi_xpage { struct lkpi_xpage *next; struct page page; };
static struct lkpi_xpage *lkpi_xpages[LKPI_XPAGE_HASH];

static struct page *lkpi_xpage(const void *v)
{
	u8 *base = (u8 *)((unsigned long)v & PAGE_MASK);
	unsigned int h = (unsigned int)(((unsigned long)base >> PAGE_SHIFT) % LKPI_XPAGE_HASH);
	struct lkpi_xpage *x;

	for (x = lkpi_xpages[h]; x; x = x->next)
		if (x->page.virt == base)
			return &x->page;
	x = gwos_alloc(sizeof(*x));
	if (!x)
		return NULL;
	x->page.virt = base;
	x->page.phys = gwos_virt_to_phys(base);
	atomic_set(&x->page._refcount, 1);
	INIT_LIST_HEAD(&x->page.lru);
	x->next = lkpi_xpages[h];
	lkpi_xpages[h] = x;
	return &x->page;
}

struct page *virt_to_page(const void *v)
{
	struct lkpi_block *b;

	for (b = lkpi_blocks; b; b = b->next)
		if ((const u8 *)v >= b->virt && (const u8 *)v < b->virt + b->npages * PAGE_SIZE)
			return &b->pages[((const u8 *)v - b->virt) >> PAGE_SHIFT];
	return v ? lkpi_xpage(v) : NULL;
}

struct page *lkpi_pfn_to_page(unsigned long pfn)
{
	struct lkpi_block *b;
	unsigned long i;
	phys_addr_t phys = (phys_addr_t)pfn << PAGE_SHIFT;

	for (b = lkpi_blocks; b; b = b->next)
		for (i = 0; i < b->npages; i++)
			if (b->pages[i].phys == phys)
				return &b->pages[i];
	return NULL;
}

/* single pages without the arena (Windows 3.x and 9x have no 8 MB in a row
 * by the time a GPU driver starts): from blocks of 128 pages that need not
 * lie in a row, since the OS gives out few, large blocks more readily than
 * thousands of pages, and since every block makes virt_to_page slower */

static struct page *lkpi_loose_take(void)
{
	struct lkpi_block *b;
	unsigned long i;

	for (b = lkpi_blocks; b; b = b->next)
		if (b->loose && b->nused < b->npages)
			break;
	if (!b) {
		b = lkpi_block_new(LKPI_LOOSE_PAGES, 0);
		if (!b)
			return NULL;
		b->loose = 1;
		for (i = 0; i < b->npages; i++)
			atomic_set(&b->pages[i]._refcount, 0);
	}
	for (i = 0; i < b->npages; i++) {
		struct page *p = &b->pages[i];

		if (test_bit(i, b->used))
			continue;
		set_bit(i, b->used);
		b->nused++;
		memset(p->virt, 0, PAGE_SIZE);
		p->mapping = NULL;
		p->index = i;
		p->private = 0;
		atomic_set(&p->_refcount, 1);
		INIT_LIST_HEAD(&p->lru);
		return p;
	}
	return NULL;
}

struct page *alloc_pages(gfp_t gfp, unsigned int order)
{
	struct lkpi_block *b;

	(void)gfp;
	if (!order) {
		if (!lkpi_arena_tried)
			lkpi_arena_open();
		if (!lkpi_arena_np)
			return lkpi_loose_take();
	}
	b = lkpi_block_new(1UL << order, 1);
	return b ? b->pages : NULL;
}

void __free_pages(struct page *p, unsigned int order)
{
	struct lkpi_block *b = lkpi_block_of_page(p);

	(void)order;
	if (b && b->loose) {
		unsigned long i = (unsigned long)(p - b->pages);

		if (!test_bit(i, b->used))
			return;
		clear_bit(i, b->used);
		if (!--b->nused)
			lkpi_block_free(b);
		return;
	}
	if (b && p == b->pages)
		lkpi_block_free(b);
}

void lkpi_page_put(struct page *p)
{
	/* pages of shmem files live as long as their file; others are freed
	 * with their block when the last reference goes */
	if (atomic_dec_and_test(&p->_refcount) && !p->mapping)
		__free_pages(p, 0);
}

unsigned long get_zeroed_page(gfp_t gfp)
{
	struct page *p = alloc_page(gfp);

	return p ? (unsigned long)p->virt : 0;
}

void lkpi_free_page_addr(unsigned long a)
{
	struct page *p = a ? virt_to_page((void *)a) : NULL;

	if (p)
		__free_pages(p, 0);
}

/* page-list mappings the OS made (gwos_map_pages), for vunmap */
struct lkpi_vmap_list {
	struct lkpi_vmap_list *next;
	void *va;
	unsigned int n;
};
static struct lkpi_vmap_list *lkpi_vmap_lists;

static void *lkpi_map_list(const gw_u64 *phys, unsigned int n, int cached)
{
	struct lkpi_vmap_list *m = kmalloc(sizeof(*m), GFP_KERNEL);

	if (!m)
		return NULL;
	m->va = gwos_map_pages(phys, n, cached);
	if (!m->va) {
		kfree(m);
		return NULL;
	}
	m->n = n;
	m->next = lkpi_vmap_lists;
	lkpi_vmap_lists = m;
	return m->va;
}

void *vmap(struct page **pages, unsigned int count, unsigned long flags, pgprot_t prot)
{
	unsigned int i;
	gw_u64 *phys;
	void *v;

	(void)flags;
	(void)prot;
	if (!count)
		return NULL;
	for (i = 1; i < count; i++)
		if ((u8 *)pages[i]->virt != (u8 *)pages[0]->virt + i * PAGE_SIZE)
			break;
	if (i == count)
		return pages[0]->virt;  /* one block: already mapped */
	/* pages from here and there (TTM's pool): the OS maps them in a row */
	phys = kmalloc_array(count, sizeof(*phys), GFP_KERNEL);
	if (!phys)
		return NULL;
	for (i = 0; i < count; i++)
		phys[i] = page_to_phys(pages[i]);
	v = lkpi_map_list(phys, count, 1);
	kfree(phys);
	return v;
}

/* vmap_pfn: frames in a row (an aperture or other device memory) are mapped
 * with ioremap; frames of an LKPI page block are already mapped */
struct lkpi_vmap_pfn {
	struct lkpi_vmap_pfn *next;
	void *va;
};
static struct lkpi_vmap_pfn *lkpi_vmap_pfns;

void *vmap_pfn(unsigned long *pfns, unsigned int count, pgprot_t prot)
{
	struct lkpi_vmap_pfn *n;
	struct page *p;
	unsigned int i;
	void *v;

	(void)prot;
	if (!count)
		return NULL;
	for (i = 1; i < count; i++)
		if (pfns[i] != pfns[0] + i)
			break;
	if (i < count) {
		/* frames from here and there: the OS maps them in a row */
		gw_u64 *phys = kmalloc_array(count, sizeof(*phys), GFP_KERNEL);

		if (!phys)
			return NULL;
		for (i = 0; i < count; i++)
			phys[i] = (gw_u64)pfns[i] << PAGE_SHIFT;
		v = lkpi_map_list(phys, count, 0);
		kfree(phys);
		return v;
	}
	p = lkpi_pfn_to_page(pfns[0]);
	if (p) {
		for (i = 1; i < count; i++)
			if (lkpi_pfn_to_page(pfns[i]) != p + i)
				return NULL;
		return p->virt;
	}
	/* a card's memory that is mapped as a whole (DG1's and DG2's page
	 * tables are hundreds of such ranges) */
	v = lkpi_io_mapping_find((phys_addr_t)pfns[0] << PAGE_SHIFT, (size_t)count << PAGE_SHIFT);
	if (v)
		return v;
	n = kmalloc_obj(*n, GFP_KERNEL);
	if (!n)
		return NULL;
	v = ioremap((phys_addr_t)pfns[0] << PAGE_SHIFT, (size_t)count << PAGE_SHIFT);
	if (!v) {
		kfree(n);
		return NULL;
	}
	n->va = v;
	n->next = lkpi_vmap_pfns;
	lkpi_vmap_pfns = n;
	return v;
}

void vunmap(const void *addr)
{
	struct lkpi_vmap_pfn **p;
	struct lkpi_vmap_list **l;

	if (addr && lkpi_io_mapping_has(addr))
		return;                         /* part of a card's memory mapped as a whole */
	for (p = &lkpi_vmap_pfns; addr && *p; p = &(*p)->next)
		if ((*p)->va == addr) {
			struct lkpi_vmap_pfn *n = *p;

			*p = n->next;
			kfree(n);
			iounmap((void *)addr);
			return;
		}
	for (l = &lkpi_vmap_lists; addr && *l; l = &(*l)->next)
		if ((*l)->va == addr) {
			struct lkpi_vmap_list *m = *l;

			*l = m->next;
			gwos_unmap_pages(m->va, m->n);
			kfree(m);
			return;
		}
}

/* ---- inodes, files and shmem files ----------------------------------------- */

struct inode *lkpi_alloc_inode(void)
{
	struct inode *i = kzalloc(sizeof(*i), GFP_KERNEL);

	if (!i)
		return ERR_PTR(-ENOMEM);
	i->i_mapping = &i->i_data;
	i->i_data.host = i;
	i->i_data.gfp_mask = GFP_KERNEL;
	atomic_set(&i->i_count, 1);
	return i;
}

struct file *lkpi_alloc_file(struct inode *i, int flags, const struct file_operations *fop)
{
	struct file *f = kzalloc(sizeof(*f), GFP_KERNEL);

	if (!f)
		return ERR_PTR(-ENOMEM);
	f->f_op = fop;
	f->f_inode = i;
	f->f_mapping = i ? i->i_mapping : NULL;
	f->f_flags = flags;
	f->f_mode = FMODE_READ | FMODE_WRITE;
	atomic_long_set(&f->f_count, 1);
	mutex_init(&f->f_pos_lock);
	return f;
}

/* apply_to_page_range on a GWDRM mapping: each page's callback writes a
 * pte (LKPIEXT.H's pfn_pte), which becomes the mapping's frame */
int lkpi_apply_to_page_range(struct mm_struct *mm, unsigned long addr, unsigned long size,
			     int (*fn)(void *pte, unsigned long addr, void *data), void *data)
{
	struct vm_area_struct *v = mm ? mm->lkpi_vma : NULL;
	unsigned long a;

	if (!v)
		return -ENOSYS;
	for (a = addr; a < addr + size; a += PAGE_SIZE) {
		pte_t pte = { 0 };
		int r = fn(&pte, a, data);

		if (r)
			return r;
		if (pte_present(pte) && lkpi_vma_set(v, a, pte_pfn(pte), 0))
			return -EFAULT;
	}
	return 0;
}

/* an anonymous inode's file: no inode of its own, private_data set */
struct file *lkpi_anon_inode_getfile(const char *name, const struct file_operations *fop, void *priv, int flags)
{
	struct file *f = lkpi_alloc_file(NULL, flags, fop);

	(void)name;
	if (!IS_ERR(f))
		f->private_data = priv;
	return f;
}

extern const struct file_operations lkpi_shmem_fops;    /* LKPIEXT.C */

/* a shmem file gets its memory, all of it in one block, with the first page
 * a driver asks for, as on Linux: many buffer objects have such a file and
 * never look into it (TTM's keep their pages elsewhere) */
struct file *shmem_file_setup(const char *name, loff_t size, unsigned long flags)
{
	struct inode *i;
	struct file *f;

	(void)name;
	(void)flags;
	i = lkpi_alloc_inode();
	if (IS_ERR(i))
		return ERR_CAST(i);
	i->i_size = size;
	i->i_data.nrpages = (unsigned long)((size + PAGE_SIZE - 1) >> PAGE_SHIFT);
	f = lkpi_alloc_file(i, O_RDWR, &lkpi_shmem_fops);
	if (IS_ERR(f))
		kfree(i);
	return f;
}

static int lkpi_shmem_fill(struct address_space *m)
{
	struct lkpi_block *b;
	unsigned long k;

	if (m->pages)
		return 0;
	b = lkpi_block_new(m->nrpages, 0);
	if (!b)
		return -ENOMEM;
	m->base = b;
	m->pages = b->pages;
	for (k = 0; k < m->nrpages; k++)
		b->pages[k].mapping = m;
	return 0;
}

struct file *shmem_file_setup_with_mnt(struct vfsmount *mnt, const char *name, loff_t size, unsigned long flags)
{
	(void)mnt;
	return shmem_file_setup(name, size, flags);
}

struct folio *shmem_read_folio_gfp(struct address_space *m, pgoff_t index, gfp_t gfp)
{
	struct page *p;

	(void)gfp;
	if (index >= m->nrpages)
		return ERR_PTR(-EINVAL);
	if (lkpi_shmem_fill(m))
		return ERR_PTR(-ENOMEM);
	p = &m->pages[index];
	atomic_inc(&p->_refcount);
	return page_folio(p);
}

/* kernel_write to a shmem file (i915 puts the GuC's and HuC's firmware there) */
ssize_t lkpi_shmem_write(struct file *f, const void *buf, size_t n, loff_t *pos)
{
	struct address_space *m = f->f_mapping;
	size_t left = n;
	int r;

	if (!m)
		return -ENOSYS;
	r = lkpi_shmem_fill(m);
	if (r)
		return r;
	while (left) {
		unsigned long i = (unsigned long)(*pos >> PAGE_SHIFT), o = (unsigned long)*pos & (PAGE_SIZE - 1);
		size_t k = min_t(size_t, left, PAGE_SIZE - o);

		if (i >= m->nrpages)
			return n == left ? -EFBIG : (ssize_t)(n - left);
		memcpy((char *)page_address(&m->pages[i]) + o, buf, k);
		buf = (const char *)buf + k;
		*pos += k;
		left -= k;
	}
	return (ssize_t)n;
}

void fput(struct file *f)
{
	struct inode *i;

	if (!f || atomic_long_dec_return(&f->f_count))
		return;
	i = f->f_inode;
	if (f->f_op && f->f_op->release)
		f->f_op->release(i, f);
	if (i && atomic_dec_and_test(&i->i_count)) {
		if (i->i_data.base)
			lkpi_block_free(i->i_data.base);
		kfree(i);
	}
	kfree(f);
}

ssize_t lkpi_simple_read(void *to, size_t count, loff_t *ppos, const void *from, size_t available)
{
	loff_t pos = *ppos;

	if (pos < 0)
		return -EINVAL;
	if ((size_t)pos >= available || !count)
		return 0;
	if (count > available - pos)
		count = available - pos;
	memcpy(to, (const u8 *)from + pos, count);
	*ppos = pos + count;
	return count;
}

/* ---- work queues and kthread workers --------------------------------------- */

/* ---- CPU and resources ------------------------------------------------------ */

struct cpuinfo_x86 boot_cpu_data = { .x86 = 6, .x86_clflush_size = 64 };

int lkpi_cpu_has(int feature)
{
	return feature == X86_FEATURE_ALWAYS;
}

struct resource *lkpi_iomem_resource(void)
{
	static struct resource r = { .start = 0, .end = ~(resource_size_t)0, .flags = IORESOURCE_MEM };

	return &r;
}

/* ---- the device model (LKPIDEV.H): recorded, never shown ------------------ */

void *lkpi_class_create(const char *name)
{
	struct class *c = kzalloc(sizeof(*c), GFP_KERNEL);

	if (!c)
		return ERR_PTR(-ENOMEM);
	c->name = name;
	return c;
}

void device_initialize(struct device *dev)
{
	INIT_LIST_HEAD(&dev->devres);
}

/* the driver core for buses other than PCI: devices and drivers are listed;
 * a device that the bus's match accepts for a driver is probed (the bus's
 * probe, else the driver's) */
#define LKPI_BUS_DEVS 32
#define LKPI_BUS_DRVS 16
static struct device *lkpi_bus_devs[LKPI_BUS_DEVS];
static struct device_driver *lkpi_bus_drvs[LKPI_BUS_DRVS];

static void lkpi_bus_bind(struct device *dev, struct device_driver *drv)
{
	const struct bus_type *bus = dev->bus;
	int r;

	if (dev->driver || !bus || drv->bus != bus || (bus->match && bus->match(dev, drv) <= 0))
		return;
	dev->driver = drv;
	r = bus->probe ? bus->probe(dev) : drv->probe ? drv->probe(dev) : 0;
	if (r) {
		dev->driver = NULL;
		dev_info(dev, "GPUWIN: %s: probe %d\n", drv->name ? drv->name : "driver", r);
	}
}

static void lkpi_bus_unbind(struct device *dev)
{
	if (!dev->driver)
		return;
	if (dev->bus && dev->bus->remove)
		dev->bus->remove(dev);
	else if (dev->driver->remove)
		dev->driver->remove(dev);
	dev->driver = NULL;
}

int driver_register(struct device_driver *drv)
{
	int i;

	for (i = 0; i < LKPI_BUS_DRVS; i++)
		if (!lkpi_bus_drvs[i]) {
			lkpi_bus_drvs[i] = drv;
			break;
		}
	if (i == LKPI_BUS_DRVS)
		return -ENOMEM;
	for (i = 0; i < LKPI_BUS_DEVS; i++)
		if (lkpi_bus_devs[i])
			lkpi_bus_bind(lkpi_bus_devs[i], drv);
	return 0;
}

void driver_unregister(struct device_driver *drv)
{
	int i;

	for (i = 0; i < LKPI_BUS_DEVS; i++)
		if (lkpi_bus_devs[i] && lkpi_bus_devs[i]->driver == drv)
			lkpi_bus_unbind(lkpi_bus_devs[i]);
	for (i = 0; i < LKPI_BUS_DRVS; i++)
		if (lkpi_bus_drvs[i] == drv)
			lkpi_bus_drvs[i] = NULL;
}

int device_add(struct device *dev)
{
	int i;

	dev->registered = 1;
	if (!dev->bus)
		return 0;
	for (i = 0; i < LKPI_BUS_DEVS; i++)
		if (!lkpi_bus_devs[i]) {
			lkpi_bus_devs[i] = dev;
			break;
		}
	for (i = 0; i < LKPI_BUS_DRVS && !dev->driver; i++)
		if (lkpi_bus_drvs[i])
			lkpi_bus_bind(dev, lkpi_bus_drvs[i]);
	return 0;
}

void device_del(struct device *dev)
{
	int i;

	dev->registered = 0;
	if (!dev->bus)
		return;
	lkpi_bus_unbind(dev);
	for (i = 0; i < LKPI_BUS_DEVS; i++)
		if (lkpi_bus_devs[i] == dev)
			lkpi_bus_devs[i] = NULL;
}

int device_register(struct device *dev)
{
	device_initialize(dev);
	return device_add(dev);
}

void device_unregister(struct device *dev)
{
	device_del(dev);
	if (dev->release)
		dev->release(dev);
	else if (dev->type && dev->type->release)
		dev->type->release(dev);
	else if (dev->class && dev->class->dev_release)
		dev->class->dev_release(dev);
}

int dev_set_name(struct device *dev, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(dev->name, sizeof(dev->name), fmt, ap);
	va_end(ap);
	dev->kobj.name = dev->name;
	return 0;
}

int sysfs_emit(char *buf, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, PAGE_SIZE, fmt, ap);
	va_end(ap);
	return n;
}

int sysfs_emit_at(char *buf, int at, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (at < 0 || at >= (int)PAGE_SIZE)
		return 0;
	va_start(ap, fmt);
	n = vsnprintf(buf + at, PAGE_SIZE - at, fmt, ap);
	va_end(ap);
	return n;
}

/* ---- seq_file ---------------------------------------------------------------- */

void seq_vprintf(struct seq_file *m, const char *fmt, va_list ap)
{
	if (m->buf && m->count < m->size)
		m->count += vsnprintf(m->buf + m->count, m->size - m->count, fmt, ap);
}

void seq_printf(struct seq_file *m, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	seq_vprintf(m, fmt, ap);
	va_end(ap);
}

void seq_puts(struct seq_file *m, const char *s)
{
	seq_write(m, s, strlen(s));
}

void seq_putc(struct seq_file *m, char c)
{
	seq_write(m, &c, 1);
}

int seq_write(struct seq_file *m, const void *d, size_t n)
{
	if (!m->buf || m->count + n > m->size) {
		m->count = m->size;
		return -1;
	}
	memcpy(m->buf + m->count, d, n);
	m->count += n;
	return 0;
}

/* ---- more kernel services --------------------------------------------------- */

const char hex_asc[] = "0123456789abcdef";
const char hex_asc_upper[] = "0123456789ABCDEF";

int hex_to_bin(unsigned char ch)
{
	if (ch >= '0' && ch <= '9')
		return ch - '0';
	ch = tolower(ch);
	if (ch >= 'a' && ch <= 'f')
		return ch - 'a' + 10;
	return -1;
}

char *kvasprintf(gfp_t gfp, const char *fmt, va_list ap)
{
	va_list aq;
	int n;
	char *p;

	va_copy(aq, ap);
	n = vsnprintf(NULL, 0, fmt, aq);
	va_end(aq);
	p = kmalloc(n + 1, gfp);
	if (p)
		vsnprintf(p, n + 1, fmt, ap);
	return p;
}

void __folio_batch_release(struct folio_batch *b)
{
	unsigned int i;

	for (i = 0; i < b->nr; i++)
		folio_put(b->folios[i]);
	b->nr = 0;
}

/* insertion sort: the lists DRM sorts (modes) are short */
void list_sort(void *priv, struct list_head *head,
	       int (*cmp)(void *priv, const struct list_head *a, const struct list_head *b))
{
	struct list_head sorted, *e, *n, *at;

	INIT_LIST_HEAD(&sorted);
	list_for_each_safe(e, n, head) {
		list_del(e);
		for (at = sorted.prev; at != &sorted && cmp(priv, at, e) > 0; at = at->prev)
			;
		__list_add(e, at, at->next);
	}
	INIT_LIST_HEAD(head);
	list_splice(&sorted, head);
}

static void lkpi_swap_bytes(void *a, void *b, int size)
{
	u8 *x = a, *y = b, t;

	while (size--) {
		t = *x;
		*x++ = *y;
		*y++ = t;
	}
}

/* heap sort, as lib/sort.c */
void sort(void *base, size_t num, size_t size, int (*cmp)(const void *, const void *),
	  void (*swapf)(void *, void *, int))
{
	u8 *b = base;
	size_t i, n = num, c, r;

	if (!swapf)
		swapf = lkpi_swap_bytes;
	if (num < 2)
		return;
	for (i = n / 2; i-- > 0;)
		for (r = i; (c = 2 * r + 1) < n; r = c) {
			if (c + 1 < n && cmp(b + c * size, b + (c + 1) * size) < 0)
				c++;
			if (cmp(b + r * size, b + c * size) >= 0)
				break;
			swapf(b + r * size, b + c * size, (int)size);
		}
	for (i = n - 1; i > 0; i--) {
		swapf(b, b + i * size, (int)size);
		for (r = 0; (c = 2 * r + 1) < i; r = c) {
			if (c + 1 < i && cmp(b + c * size, b + (c + 1) * size) < 0)
				c++;
			if (cmp(b + r * size, b + c * size) >= 0)
				break;
			swapf(b + r * size, b + c * size, (int)size);
		}
	}
}

bool mem_is_zero(const void *s, size_t n)
{
	const u8 *p = s;

	while (n--)
		if (*p++)
			return false;
	return true;
}

void *lkpi_memchr_inv(const void *s, int c, size_t n)
{
	const u8 *p = s;

	for (; n--; p++)
		if (*p != (u8)c)
			return (void *)p;
	return NULL;
}

bool page_range_contiguous(const struct page *p, unsigned long n)
{
	unsigned long i;

	/* sg_set_page(sg, NULL, ...): i915's remapped and rotated views */
	if (!p)
		return true;
	for (i = 1; i < n; i++)
		if ((const u8 *)p[i].virt != (const u8 *)p[0].virt + i * PAGE_SIZE)
			return false;
	return true;
}

char *strnchr(const char *s, size_t n, int c)
{
	for (; n-- && *s; s++)
		if (*s == (char)c)
			return (char *)s;
	return NULL;
}

bool sysfs_streq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	if (*a == *b)
		return true;
	if (*a == '\n' && !a[1] && !*b)
		return true;
	if (*b == '\n' && !b[1] && !*a)
		return true;
	return false;
}
