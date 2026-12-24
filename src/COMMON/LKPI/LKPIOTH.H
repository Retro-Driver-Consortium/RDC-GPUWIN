/*
 * GPUWIN LKPI - what the drivers of the virtual GPUs and of the smaller makers
 * use beyond the other parts (vmwgfx, vboxvideo, fbdev drivers).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef GPUWIN_LKPIOTH_H
#define GPUWIN_LKPIOTH_H

#ifndef PFN_ALIGN
#define PFN_ALIGN(x) (((unsigned long)(x) + PAGE_SIZE - 1) & PAGE_MASK)
#endif
#ifndef get_count_order
#define get_count_order(n) order_base_2(n)
#endif
#ifndef MEMREMAP_DEC
#define MEMREMAP_DEC 16
#define MEMREMAP_ENC 8
#endif
#define devm_memremap(d, o, s, f) ((void *)devm_ioremap((d), (o), (s)))
#ifndef kmap_atomic_prot
#define kmap_atomic_prot(p, prot) ((void)(prot), kmap_atomic(p))
#endif

/* an interrupt with a second half: LKPI's handlers run in a task already, so
 * the second half follows the first at once */
int request_threaded_irq(unsigned int irq, irq_handler_t handler, irq_handler_t thread_fn, unsigned long flags,
			 const char *name, void *dev);

/* page tables of user mappings: GPUWIN maps buffers for programs with every
 * page present, and follows no writes through them */
#define clean_record_shared_mapping_range(m, f, n, b, bm, s, e) 0UL
#define wp_shared_mapping_range(m, f, n) 0UL
#define unmap_shared_mapping_range(m, s, n) unmap_mapping_range((m), (s), (n), 1)
#define LINUX_VERSION_MAJOR 7
#define LINUX_VERSION_PATCHLEVEL 3
#define LINUX_VERSION_SUBLEVEL 0
#ifndef UTS_RELEASE
#define UTS_RELEASE "7.3.0-gpuwin"
#endif
#define file_ref_get(r) (atomic_long_read(r) ? (atomic_long_inc(r), true) : false)
#define f_ref f_count
#ifndef VM_RAND_READ
#define VM_RAND_READ 0x00010000UL
#endif

/* lib/genalloc.c's needs, and managed mappings of a part of a BAR */
#ifndef BITMAP_FIRST_WORD_MASK
#define BITMAP_FIRST_WORD_MASK(start) (~0UL << ((start) & (BITS_PER_LONG - 1)))
#define BITMAP_LAST_WORD_MASK(n) (~0UL >> (-(n) & (BITS_PER_LONG - 1)))
#endif
#ifndef kmalloc_node
#define kmalloc_node(s, f, n) kmalloc((s), (f))
#endif
#ifndef vzalloc_node
#define vzalloc_node(s, n) vzalloc(s)
#endif
unsigned long bitmap_find_next_zero_area_off(unsigned long *map, unsigned long size, unsigned long start,
					     unsigned int nr, unsigned long align_mask, unsigned long align_offset);
#define bitmap_find_next_zero_area(m, s, st, nr, a) bitmap_find_next_zero_area_off((m), (s), (st), (nr), (a), 0)
void __iomem *pcim_iomap_range(struct pci_dev *pdev, int bar, unsigned long off, unsigned long len);
#define devm_arch_phys_wc_add(d, b, s) arch_phys_wc_add((b), (s))

/* resources of a device that a release function frees (drivers/base/devres.c) */
typedef void (*dr_release_t)(struct device *dev, void *res);
typedef int (*dr_match_t)(struct device *dev, void *res, void *match_data);
void *devres_alloc(dr_release_t release, size_t size, gfp_t gfp);
void devres_free(void *res);
void devres_add(struct device *dev, void *res);
void *devres_find(struct device *dev, dr_release_t release, dr_match_t match, void *data);

/* fbdev drivers of the other makers */
typedef u8 u_int8_t;
typedef u16 u_int16_t;
typedef u32 u_int32_t;
static inline void iowrite32_rep(void __iomem *a, const void *s, unsigned long n)
{
	const u32 *p = s;

	while (n--)
		writel(*p++, a);
}
#define machine_is_olpc() 0
/* a PC's bus addresses are the processor's */
struct pci_bus_region { resource_size_t start, end; };
#define pcibios_bus_to_resource(b, r, g) do { (r)->start = (g)->start; (r)->end = (g)->end; } while (0)
#ifndef I2C_CLIENT_END
#define I2C_CLIENT_END 0xfffe
#endif
#define i2c_new_scanned_device(a, i, l, p) ({ (void)(i); (void)(l); (struct i2c_client *)ERR_PTR(-ENODEV); })
#ifndef KERNEL_VERSION
#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))
#endif
#ifndef PCIBIOS_SUCCESSFUL
#define PCIBIOS_SUCCESSFUL 0
#define pcibios_err_to_errno(e) ((e) > 0 ? -EIO : (e))
#endif
#ifndef of_property_read_u32
#define of_property_read_u32(n, p, v) ((void)(v), -ENOSYS)
#endif
static inline void __iomem *pcim_iomap_region(struct pci_dev *pdev, int bar, const char *name)
{
	void __iomem *p = pcim_iomap_range(pdev, bar, 0, pci_resource_len(pdev, bar));

	return p ? p : (void __iomem *)ERR_PTR(-ENOMEM);
}
#define devm_arch_io_reserve_memtype_wc(d, s, n) arch_io_reserve_memtype_wc((s), (n))
/* /proc: GPUWIN has none */
struct proc_ops {
	int (*proc_open)(struct inode *, struct file *);
	ssize_t (*proc_read)(struct file *, char __user *, size_t, loff_t *);
	ssize_t (*proc_write)(struct file *, const char __user *, size_t, loff_t *);
	loff_t (*proc_lseek)(struct file *, loff_t, int);
	int (*proc_release)(struct inode *, struct file *);
};
struct proc_dir_entry;
#define proc_create_single(n, m, p, s) ((struct proc_dir_entry *)NULL)
#define proc_mkdir(n, p) ((struct proc_dir_entry *)NULL)
#define proc_create(n, m, p, o) ((struct proc_dir_entry *)(void *)((unsigned long)(o) & 0))
#define remove_proc_entry(n, p) do { } while (0)

#endif /* GPUWIN_LKPIOTH_H */
