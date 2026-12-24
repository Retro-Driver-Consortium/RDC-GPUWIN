/*
 * GPUWIN LKPI - memory, files and DMA for the DRM core: struct page and
 * folio (one page each), the shmem files GEM objects live in (one zeroed,
 * nonpaged kernel block per file, so a vmap of its pages is the block),
 * the file, inode and mapping types DRM's file code names, virtual memory
 * areas, DMA mapping (CPU and bus addresses are the same), work queues
 * beyond LKPI.H, kthread workers, x86 CPU features and the small kernel
 * services DRM's device and sysfs code call. Implementations: LKPIMM.C.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPIMM_H
#define GPUWIN_LKPIMM_H

/* ---- pages and folios ------------------------------------------------------- */

struct address_space;
struct page {
	void *virt;                         /* kernel address of the page */
	phys_addr_t phys;
	unsigned long flags;
	unsigned long index;
	struct address_space *mapping;
	atomic_t _refcount;
	unsigned long private;
	struct list_head lru;
};
struct folio { struct page page; };
#define page_folio(p) ((struct folio *)(p))
#define folio_page(f, n) (&(f)->page + (n))
#define folio_nr_pages(f) 1L
#define folio_size(f) PAGE_SIZE
#define folio_order(f) 0
#define folio_address(f) ((f)->page.virt)
#define folio_pfn(f) ((unsigned long)((f)->page.phys >> PAGE_SHIFT))
#define folio_get(f) atomic_inc(&(f)->page._refcount)
#define folio_put(f) lkpi_page_put(&(f)->page)
#define folio_mark_dirty(f) true
#define folio_mark_accessed(f) do { } while (0)
#define folio_lock(f) do { } while (0)
#define folio_unlock(f) do { } while (0)
#define folio_test_dirty(f) 0
#define folio_mapping(f) ((f)->page.mapping)
#define folio_test_highmem(f) 0
#define folio_test_large(f) 0
#define folio_index(f) ((f)->page.index)
#define page_address(p) ((p)->virt)
#define page_to_phys(p) ((p)->phys)
#define page_to_pfn(p) ((unsigned long)((p)->phys >> PAGE_SHIFT))
#define lowmem_page_address(p) page_address(p)
#define get_page(p) atomic_inc(&(p)->_refcount)
#define put_page(p) lkpi_page_put(p)
#define set_page_dirty(p) 1
#define set_page_dirty_lock(p) 1
#define mark_page_accessed(p) do { } while (0)
#define PageHighMem(p) 0
#define page_count(p) atomic_read(&(p)->_refcount)
#define nth_page(p, n) ((p) + (n))
#define page_size(p) PAGE_SIZE
#define page_offset(p) ((loff_t)(p)->index << PAGE_SHIFT)
#define offset_in_page(p) ((unsigned long)(p) & ~PAGE_MASK)
#define PAGE_ALIGN_DOWN(a) ALIGN_DOWN(a, PAGE_SIZE)
#define PFN_UP(x) (((x) + PAGE_SIZE - 1) >> PAGE_SHIFT)
#define PFN_DOWN(x) ((x) >> PAGE_SHIFT)
#define PFN_PHYS(x) ((phys_addr_t)(x) << PAGE_SHIFT)
#define PHYS_PFN(x) ((unsigned long)((x) >> PAGE_SHIFT))
/* functions, not macros: nouveau has a kmap member it calls (->kmap(m, &p)) */
static inline void *kmap(struct page *p) { return page_address(p); }
#define kunmap(p) do { } while (0)
#define kmap_local_page(p) page_address(p)
#define kmap_local_folio(f, o) ((u8 *)folio_address(f) + (o))
#define kunmap_local(a) do { (void)(a); } while (0)
#define kmap_atomic(p) page_address(p)
#define kunmap_atomic(a) do { (void)(a); } while (0)
#define flush_dcache_page(p) do { } while (0)
#define flush_dcache_folio(f) do { } while (0)
#define memcpy_from_page(d, p, o, n) memcpy(d, (u8 *)page_address(p) + (o), n)
#define memcpy_to_page(p, o, s, n) memcpy((u8 *)page_address(p) + (o), s, n)
#define memzero_page(p, o, n) memset((u8 *)page_address(p) + (o), 0, n)
#define clear_page(a) memset(a, 0, PAGE_SIZE)
#define copy_page(d, s) memcpy(d, s, PAGE_SIZE)
void lkpi_page_put(struct page *p);
struct page *alloc_pages(gfp_t gfp, unsigned int order);
#define alloc_page(g) alloc_pages(g, 0)
void __free_pages(struct page *p, unsigned int order);
#define __free_page(p) __free_pages(p, 0)
#define free_page(a) lkpi_free_page_addr(a)
void lkpi_free_page_addr(unsigned long a);
unsigned long get_zeroed_page(gfp_t gfp);
#define __get_free_page(g) get_zeroed_page(g)
struct page *virt_to_page(const void *v);
#define virt_to_folio(v) page_folio(virt_to_page(v))
#define pfn_valid(p) 0
#define page_to_virt(p) page_address(p)
#define is_vmalloc_addr(a) lkpi_is_vmalloc((const void *)(a))
#define is_vmalloc_or_module_addr(a) 0
#define vmalloc_to_page(a) virt_to_page(a)
#define totalram_pages() (256UL * 1024 * 1024 / PAGE_SIZE)
#define si_mem_available() totalram_pages()
#define __GFP_HIGHMEM 0x02u
#define __GFP_DMA32 0x04u
#define __GFP_DMA 0x01u
#define __GFP_MOVABLE 0x08u
#define __GFP_RECLAIMABLE 0x10u
#define __GFP_NORETRY 0x1000u
#define __GFP_NOFAIL 0x8000u
#define __GFP_COMP 0x4000u
#define __GFP_NOMEMALLOC 0x10000u
#define __GFP_RECLAIM 0x400u
#define __GFP_DIRECT_RECLAIM 0x400u
#define __GFP_KSWAPD_RECLAIM 0x800u
#define __GFP_ACCOUNT 0x400000u
#define __GFP_THISNODE 0x200000u
#define __GFP_IO 0x40u
#define __GFP_FS 0x80u
#define GFP_HIGHUSER (GFP_USER | __GFP_HIGHMEM)
#define GFP_HIGHUSER_MOVABLE (GFP_HIGHUSER | __GFP_MOVABLE)
#define GFP_NOIO 0u
#define GFP_NOFS GFP_KERNEL
#define GFP_TRANSHUGE_LIGHT GFP_KERNEL
#define GFP_KERNEL_ACCOUNT GFP_KERNEL
#define gfpflags_allow_blocking(g) 1
#define current_gfp_context(g) (g)

/* folio batches (shmem page lookups) */
#define PAGEVEC_SIZE 31
struct folio_batch { unsigned char nr, i; bool percpu_pvec_drained; struct folio *folios[PAGEVEC_SIZE]; };
#define folio_batch_init(b) do { (b)->nr = 0; (b)->i = 0; } while (0)
#define folio_batch_reinit(b) ((b)->nr = 0)
#define folio_batch_count(b) ((b)->nr)
#define folio_batch_space(b) (PAGEVEC_SIZE - (b)->nr)
#define folio_batch_add(b, f) ((b)->folios[(b)->nr++] = (f), folio_batch_space(b))
void __folio_batch_release(struct folio_batch *b);
#define folio_batch_release(b) __folio_batch_release(b)
#define folio_file_page(f, i) folio_page(f, 0)
#define check_move_unevictable_folios(b) do { } while (0)

/* ---- files, inodes, mappings ------------------------------------------------ */

struct inode;
struct file;
struct dentry { struct inode *d_inode; const char *d_name; };
struct path { void *mnt; struct dentry *dentry; };
struct vfsmount { struct dentry *mnt_root; void *mnt_sb; };
struct super_block { void *s_fs_info; };
struct poll_table_struct;
typedef struct poll_table_struct poll_table;
struct kiocb;
struct iov_iter;
struct vm_area_struct;
struct seq_file;
struct fs_context { void *fs_private; };
struct pseudo_fs_context { const void *ops; unsigned long magic; };
struct address_space_operations { int dummy; };
struct address_space {
	struct inode *host;
	gfp_t gfp_mask;
	unsigned long flags;
	void *base;                         /* shmem: the block behind the pages */
	struct page *pages;
	unsigned long nrpages;
	const struct address_space_operations *a_ops;
	void *private_data;
};
struct inode {
	umode_t i_mode;
	dev_t i_rdev;
	loff_t i_size;
	unsigned long i_ino;
	struct address_space *i_mapping;
	struct address_space i_data;
	struct super_block *i_sb;
	void *i_private;
	const struct file_operations *i_fop;
	atomic_t i_count;
};
struct file_operations {
	struct module *owner;
	unsigned int fop_flags;
	loff_t (*llseek)(struct file *, loff_t, int);
	ssize_t (*read)(struct file *, char __user *, size_t, loff_t *);
	ssize_t (*write)(struct file *, const char __user *, size_t, loff_t *);
	ssize_t (*read_iter)(struct kiocb *, struct iov_iter *);
	ssize_t (*write_iter)(struct kiocb *, struct iov_iter *);
	__poll_t (*poll)(struct file *, struct poll_table_struct *);
	long (*unlocked_ioctl)(struct file *, unsigned int, unsigned long);
	long (*compat_ioctl)(struct file *, unsigned int, unsigned long);
	int (*mmap)(struct file *, struct vm_area_struct *);
	int (*open)(struct inode *, struct file *);
	int (*flush)(struct file *, void *);
	int (*release)(struct inode *, struct file *);
	int (*fsync)(struct file *, loff_t, loff_t, int);
	int (*fasync)(int, struct file *, int);
	unsigned long (*get_unmapped_area)(struct file *, unsigned long, unsigned long, unsigned long, unsigned long);
	void (*show_fdinfo)(struct seq_file *, struct file *);
};
#define FOP_UNSIGNED_OFFSET 0x10u
#define FOP_BUFFER_RASYNC 0x1u
#define FOP_BUFFER_WASYNC 0x2u
struct file {
	const struct file_operations *f_op;
	struct address_space *f_mapping;
	struct inode *f_inode;
	struct path f_path;
	void *private_data;
	unsigned int f_flags;
	fmode_t f_mode;
	loff_t f_pos;
	atomic_long_t f_count;
	struct mutex f_pos_lock;
	void *f_cred;
	struct file *gw_next;
};
#define file_inode(f) ((f)->f_inode)
#define file_count(f) atomic_long_read(&(f)->f_count)
#define get_file(f) ({ atomic_long_inc(&(f)->f_count); (f); })
void fput(struct file *f);
#define fget(fd) ((struct file *)NULL)
#define fdget(fd) ({ (void)(fd); (struct fd){ NULL }; })
struct fd { struct file *file; };
#define fd_file(f) ((f).file)
#define fd_empty(f) ((f).file == NULL)
#define fdput(f) do { (void)(f); } while (0)
DEFINE_CLASS(fd, struct fd, fdput(_T), fdget(fd), int fd)
#define get_unused_fd_flags(f) (-EMFILE)
#define put_unused_fd(fd) do { } while (0)
#define fd_install(fd, f) do { } while (0)
#define close_fd(fd) 0
#define iminor(i) ((unsigned int)((i)->i_rdev & 0xfffff))
#define imajor(i) ((unsigned int)((i)->i_rdev >> 20))
#define MINORBITS 20
#define MINORMASK ((1U << MINORBITS) - 1)
#define MAJOR(d) ((unsigned int)((d) >> MINORBITS))
#define MINOR(d) ((unsigned int)((d) & MINORMASK))
#define MKDEV(ma, mi) (((ma) << MINORBITS) | (mi))
#define iput(i) do { } while (0)
#define ihold(i) do { } while (0)
#define igrab(i) (i)
#define mapping_gfp_mask(m) ((m)->gfp_mask)
#define mapping_set_gfp_mask(m, g) ((m)->gfp_mask = (g))
#define mapping_gfp_constraint(m, g) ((m)->gfp_mask & (g))
#define mapping_set_unevictable(m) do { } while (0)
#define mapping_clear_unevictable(m) do { } while (0)
#define mapping_set_large_folios(m) do { } while (0)
#define unmap_mapping_range(m, s, l, e) do { } while (0)
#define invalidate_mapping_pages(m, s, e) 0UL
#define noop_llseek NULL
#define no_llseek NULL
#define default_llseek NULL
#define nonseekable_open(i, f) 0
#define stream_open(i, f) 0
#define simple_read_from_buffer(t, c, p, f, a) lkpi_simple_read(t, c, p, f, a)
ssize_t lkpi_simple_read(void *to, size_t count, loff_t *ppos, const void *from, size_t available);
#define O_RDONLY 00000000
#define O_WRONLY 00000001
#define O_RDWR 00000002
#define O_ACCMODE 00000003
#define O_NONBLOCK 00004000
#define O_EXCL 00000200
#define O_CREAT 00000100
#define O_TRUNC 00001000
#define O_CLOEXEC 02000000
#define O_LARGEFILE 0
#define FMODE_READ 0x1u
#define FMODE_WRITE 0x2u
#define FMODE_UNSIGNED_OFFSET 0x2000u
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define S_IFCHR 0020000
#define S_IRUGO 00444
#define S_IWUSR 00200
#ifndef S_IWGRP
#define S_IWGRP 00020
#define S_IWOTH 00002
#define S_IRGRP 00040
#define S_IROTH 00004
#endif
#define S_IRUSR 00400
#define S_IWUGO 00222
#define S_IRWXUGO 00777
#define DRM_MAJOR 226
struct file *shmem_file_setup(const char *name, loff_t size, unsigned long flags);
struct file *shmem_file_setup_with_mnt(struct vfsmount *mnt, const char *name, loff_t size, unsigned long flags);
struct folio *shmem_read_folio_gfp(struct address_space *m, pgoff_t index, gfp_t gfp);
ssize_t lkpi_shmem_write(struct file *f, const void *buf, size_t n, loff_t *pos);
#define shmem_read_folio(m, i) shmem_read_folio_gfp(m, i, (m)->gfp_mask)
#define shmem_read_mapping_page_gfp(m, i, g) folio_page(shmem_read_folio_gfp(m, i, g), 0)
#define shmem_read_mapping_page(m, i) shmem_read_mapping_page_gfp(m, i, (m)->gfp_mask)
#define shmem_truncate_range(i, s, e) do { } while (0)
#define shmem_file(f) 1
#define shmem_get_folio(i, x, w, f, s) (-ENOSYS)
#define VM_NORESERVE 0x00200000UL
#define alloc_anon_inode(sb) lkpi_alloc_inode()
struct inode *lkpi_alloc_inode(void);
#define simple_pin_fs(t, m, c) 0
#define simple_release_fs(m, c) do { } while (0)
#define kern_mount(t) ((struct vfsmount *)NULL)
#define kern_unmount(m) do { } while (0)
#define init_pseudo(fc, magic) ((struct pseudo_fs_context *)NULL)
#define kill_anon_super NULL
struct file_system_type {
	const char *name;
	struct module *owner;
	int (*init_fs_context)(struct fs_context *);
	void (*kill_sb)(struct super_block *);
	int fs_flags;
};
#define alloc_file_pseudo(i, m, n, f, fo) lkpi_alloc_file(i, f, fo)
struct file *lkpi_alloc_file(struct inode *i, int flags, const struct file_operations *fop);
struct file *lkpi_anon_inode_getfile(const char *name, const struct file_operations *fop, void *priv, int flags);
#define anon_inode_getfile(n, fo, p, f) lkpi_anon_inode_getfile(n, fo, p, f)
#define replace_fops(f, fo) ((f)->f_op = (fo))
#define fops_get(fo) (fo)
#define fops_put(fo) do { } while (0)
#define register_chrdev(ma, n, fo) 0
#define unregister_chrdev(ma, n) do { } while (0)
#define drm_fs_magic 0x010101ff

/* poll */
typedef void (*poll_queue_proc)(struct file *, wait_queue_head_t *, struct poll_table_struct *);
struct poll_table_struct { poll_queue_proc _qproc; __poll_t _key; };
static inline void poll_wait(struct file *f, wait_queue_head_t *q, poll_table *p) { (void)f; (void)q; (void)p; }
#define EPOLLIN 0x00000001
#define EPOLLPRI 0x00000002
#define EPOLLOUT 0x00000004
#define EPOLLERR 0x00000008
#define EPOLLHUP 0x00000010
#define EPOLLRDNORM 0x00000040
#define EPOLLWRNORM 0x00000100

/* ---- sizes (include/linux/sizes.h) ----------------------------------------- */

#define SZ_1 0x00000001
#define SZ_2 0x00000002
#define SZ_4 0x00000004
#define SZ_8 0x00000008
#define SZ_16 0x00000010
#define SZ_32 0x00000020
#define SZ_64 0x00000040
#define SZ_128 0x00000080
#define SZ_256 0x00000100
#define SZ_512 0x00000200
#define SZ_1K 0x00000400
#define SZ_2K 0x00000800
#define SZ_4K 0x00001000
#define SZ_8K 0x00002000
#define SZ_16K 0x00004000
#define SZ_32K 0x00008000
#define SZ_64K 0x00010000
#define SZ_128K 0x00020000
#define SZ_256K 0x00040000
#define SZ_512K 0x00080000
#define SZ_1M 0x00100000
#define SZ_2M 0x00200000
#define SZ_4M 0x00400000
#define SZ_8M 0x00800000
#define SZ_16M 0x01000000
#define SZ_32M 0x02000000
#define SZ_64M 0x04000000
#define SZ_128M 0x08000000
#define SZ_256M 0x10000000
#define SZ_512M 0x20000000
#define SZ_1G 0x40000000
#define SZ_2G 0x80000000
#define SZ_4G _AC(0x100000000, ULL)
#define SZ_8G _AC(0x200000000, ULL)
#define SZ_16G _AC(0x400000000, ULL)
#define SZ_32G _AC(0x800000000, ULL)
#define SZ_64T _AC(0x400000000000, ULL)
#define _AC(X, Y) (X##Y)
#define _AT(T, X) ((T)(X))
#define _UL(x) (_AC(x, UL))
#define _ULL(x) (_AC(x, ULL))

/* ---- more kernel services the DRM core calls ------------------------------- */

#define BUILD_BUG_ON_INVALID(e) ((void)(sizeof((long)(e))))
#define RCU_INITIALIZER(v) (v)
#define __GENMASK(h, l) GENMASK(h, l)
#define __GENMASK_ULL(h, l) GENMASK_ULL(h, l)
#define const_true(x) (__builtin_constant_p(x) && (x))
#define atomic_dec_and_mutex_lock(a, m) ({ bool _z = false; mutex_lock(m); \
	if (atomic_dec_and_test(a)) _z = true; else mutex_unlock(m); _z; })
#define clear_bit_unlock(n, a) clear_bit(n, a)
#define test_and_set_bit_lock(n, a) test_and_set_bit(n, a)
#define d_path(p, b, l) ((char *)ERR_PTR(-ENOSYS))
#define dev_driver_string(d) ((d)->driver && (d)->driver->name ? (d)->driver->name : "")
struct dmem_cgroup_region;
#define dmem_cgroup_register_region(s, fmt, ...) ((struct dmem_cgroup_region *)NULL)
#define dmem_cgroup_unregister_region(r) do { } while (0)
struct eventfd_ctx;
#define eventfd_ctx_fdget(fd) ((struct eventfd_ctx *)ERR_PTR(-EBADF))
#define eventfd_ctx_put(c) do { } while (0)
#define eventfd_signal(c) do { } while (0)
#define file_clone_open(f) ((struct file *)ERR_PTR(-ENOSYS))
#define file_update_time(f) 0
extern const char hex_asc[];
extern const char hex_asc_upper[];
#define hex_asc_lo(x) hex_asc[((x) & 0x0f)]
#define hex_asc_hi(x) hex_asc[((x) & 0xf0) >> 4]
#define hex_asc_upper_lo(x) hex_asc_upper[((x) & 0x0f)]
#define hex_asc_upper_hi(x) hex_asc_upper[((x) & 0xf0) >> 4]
int hex_to_bin(unsigned char ch);
#define in_dbg_master() 0
#define isascii(c) (((unsigned char)(c)) <= 0x7f)
#define isgraph(c) ((c) > 0x20 && (c) < 0x7f)
#define ispunct(c) (isgraph(c) && !isalnum(c))
#define iscntrl(c) ((unsigned char)(c) < 0x20 || (c) == 0x7f)
/* the FPU in kernel code (amdgpu's display calculations): the interrupted
 * x87/SSE state saved and the unit handed over clean, nesting allowed */
void lkpi_fpu_begin(void);
void lkpi_fpu_end(void);
#define kernel_fpu_begin() lkpi_fpu_begin()
#define kernel_fpu_end() lkpi_fpu_end()
#define kernel_fpu_available() true
#define may_use_simd() 0
#define kstrdup_const(s, g) kstrdup(s, g)
#define kfree_const(p) kfree(p)
#define kmalloc_node_track_caller(s, g, n) kmalloc(s, g)
#define kmalloc_track_caller(s, g) kmalloc(s, g)
#define kmalloc_size_roundup(s) (s)
#define krealloc_array(p, n, s, g) krealloc(p, size_mul(n, s), g)
char *kvasprintf(gfp_t gfp, const char *fmt, va_list ap);
#define kvasprintf_const(g, f, a) kvasprintf(g, f, a)
#define le16_to_cpup(p) (*(const u16 *)(p))
#define le32_to_cpup(p) (*(const u32 *)(p))
#define le64_to_cpup(p) (*(const u64 *)(p))
#define be32_to_cpup(p) be32_to_cpu(*(const u32 *)(p))
struct list_head;
void list_sort(void *priv, struct list_head *head,
	       int (*cmp)(void *priv, const struct list_head *a, const struct list_head *b));
/* sort and sort_r: linux/sort.h (src/COMMON/LKPI/INC), as in Linux: some code has a sort() of its own */
bool mem_is_zero(const void *s, size_t n);
#define memchr_inv(s, c, n) lkpi_memchr_inv(s, c, n)
void *lkpi_memchr_inv(const void *s, int c, size_t n);
#define memdup_array_user(p, n, s) kmemdup((const void *)(p), size_mul(n, s), GFP_KERNEL)
#define vmemdup_array_user(p, n, s) memdup_array_user(p, n, s)
#define vmemdup_user(p, n) memdup_user(p, n)
#define memdup_user_nul(p, n) ({ char *_b = kmalloc((n) + 1, GFP_KERNEL); \
	if (_b) { memcpy(_b, (const void *)(p), n); _b[n] = 0; } _b ? (void *)_b : ERR_PTR(-ENOMEM); })
#define mm_get_unmapped_area(f, a, l, p, fl) ((unsigned long)-ENOSYS)
#define old_encode_dev(d) ((MAJOR(d) << 8) | MINOR(d))
#define new_encode_dev(d) (d)
bool page_range_contiguous(const struct page *p, unsigned long n);
struct platform_device { const char *name; int id; struct device dev; };
struct platform_driver { int (*probe)(struct platform_device *); void (*remove)(struct platform_device *); struct device_driver driver; };
/* the bus of devices a driver makes for itself (LKPIOTH.C) */
struct platform_device *platform_device_alloc(const char *name, int id);
int platform_device_add(struct platform_device *p);
void platform_device_put(struct platform_device *p);
void platform_device_unregister(struct platform_device *p);
int platform_driver_register(struct platform_driver *d);
void platform_driver_unregister(struct platform_driver *d);
#define platform_device_register_simple(n, i, r, c) ((struct platform_device *)ERR_PTR(-ENODEV))
#define platform_device_register_data(p, n, i, d, s) ((struct platform_device *)ERR_PTR(-ENODEV))
#define to_platform_device(d) container_of(d, struct platform_device, dev)
#define seq_mangle_path(m, p, e) 0
#define str_has_prefix(s, p) ({ size_t _l = strlen(p); strncmp(s, p, _l) ? 0 : _l; })
char *strnchr(const char *s, size_t n, int c);
#define strtomem_pad(d, s, pad) do { size_t _n = strnlen(s, sizeof(d)); memcpy(d, s, _n); \
	memset((char *)(d) + _n, pad, sizeof(d) - _n); } while (0)
#define strtomem(d, s) memcpy(d, s, strnlen(s, sizeof(d)))
bool sysfs_streq(const char *a, const char *b);
#define task_pid_vnr(t) ((t)->pid)
#define u64_to_user_ptr(x) ((void __user *)(uintptr_t)(x))
#define vga_switcheroo_lock_ddc(p) do { } while (0)
#define vga_switcheroo_unlock_ddc(p) 0
#define vga_switcheroo_process_delayed_switch() 0
#define vga_switcheroo_handler_flags() 0
#define vga_switcheroo_client_probe_defer(p) false
#define video_firmware_drivers_only() false
#define video_get_options(n) ((const char *)NULL)
#define vma_is_cow_mapping(v) (((v)->vm_flags & (VM_SHARED | VM_MAYWRITE)) == VM_MAYWRITE)
#define wait_event_lock_irq(q, cond, lock) do { spin_unlock_irq(&(lock)); wait_event(q, cond); \
	spin_lock_irq(&(lock)); } while (0)
#define wait_event_interruptible_lock_irq(q, cond, lock) ({ wait_event_lock_irq(q, cond, lock); 0; })
#define wake_up_interruptible_poll(q, m) wake_up(q)
#define wake_up_poll(q, m) wake_up(q)
#define wake_up_process(t) ({ struct task_struct *__wt = (t); if (__wt) __wt->woken = 1; 1; })
#define wake_up_state(t, s) wake_up_process(t)
#define xen_pv_domain() 0
#define xen_domain() 0
#ifndef KHZ2PICOS
#define KHZ2PICOS(a) (1000000000UL / (a))
#define PICOS2KHZ(a) (1000000000UL / (a))
#endif

/* ---- seq_file and debugfs: no debugfs; seq_file prints into its buffer ---- */

struct seq_operations;
struct seq_file {
	char *buf;
	size_t size, count;
	loff_t index;
	void *private;
	const struct seq_operations *op;
	struct file *file;
};
void seq_printf(struct seq_file *m, const char *fmt, ...) __printf(2, 3);
void seq_vprintf(struct seq_file *m, const char *fmt, va_list ap);
void seq_puts(struct seq_file *m, const char *s);
void seq_putc(struct seq_file *m, char c);
int seq_write(struct seq_file *m, const void *d, size_t n);
#define seq_has_overflowed(m) ((m)->count >= (m)->size)
#define single_open(f, show, d) (-ENOSYS)
#define single_release NULL
#define seq_read NULL
#define seq_lseek NULL
#define DEFINE_SHOW_ATTRIBUTE(__name) \
	static const struct file_operations __name##_fops = { .owner = THIS_MODULE }
#define DEFINE_DEBUGFS_ATTRIBUTE(__fops, __get, __set, __fmt) \
	static const struct file_operations __fops = { .owner = THIS_MODULE }
#define DEFINE_SIMPLE_ATTRIBUTE DEFINE_DEBUGFS_ATTRIBUTE
struct debugfs_reg32 { char *name; unsigned long offset; };
struct debugfs_blob_wrapper { void *data; unsigned long size; };
struct debugfs_regset32 {
	const struct debugfs_reg32 *regs;
	int nregs;
	void __iomem *base;
	struct device *dev;
};
#define debugfs_initialized() false
#define debugfs_create_dir(n, p) ((struct dentry *)ERR_PTR(-ENODEV))
#define debugfs_create_file(n, m, p, d, f) ((struct dentry *)ERR_PTR(-ENODEV))
#define debugfs_create_file_unsafe(n, m, p, d, f) ((struct dentry *)ERR_PTR(-ENODEV))
#define debugfs_create_bool(n, m, p, v) do { } while (0)
#define debugfs_create_u32(n, m, p, v) do { } while (0)
#define debugfs_create_x32(n, m, p, v) do { } while (0)
#define debugfs_create_ulong(n, m, p, v) do { } while (0)
#define debugfs_create_regset32(n, m, p, r) do { } while (0)
#define debugfs_remove(d) do { } while (0)
#define debugfs_remove_recursive(d) do { } while (0)
#define debugfs_lookup(n, p) ((struct dentry *)NULL)
#define debugfs_lookup_and_remove(n, p) do { } while (0)
#define debugfs_print_regs32(m, r, n, b, p) do { } while (0)

/* ---- virtual memory areas --------------------------------------------------- */

/* GWDRM gives each mapping an mm of its own: apply_to_page_range fills
 * that mapping's frame list */
struct vm_area_struct;
struct mm_struct { struct vm_area_struct *lkpi_vma; };
struct vm_area_struct;
struct vm_fault {
	struct vm_area_struct *vma;
	unsigned long address;
	pgoff_t pgoff;
	unsigned int flags;
	struct page *page;
};
struct vm_operations_struct {
	void (*open)(struct vm_area_struct *);
	void (*close)(struct vm_area_struct *);
	vm_fault_t (*fault)(struct vm_fault *);
	vm_fault_t (*huge_fault)(struct vm_fault *, unsigned int);
	vm_fault_t (*map_pages)(struct vm_fault *, pgoff_t, pgoff_t);
	int (*access)(struct vm_area_struct *, unsigned long, void *, int, int);
	vm_fault_t (*pfn_mkwrite)(struct vm_fault *);
	vm_fault_t (*page_mkwrite)(struct vm_fault *);
	int (*mremap)(struct vm_area_struct *);
	int (*may_split)(struct vm_area_struct *, unsigned long);
	const char *(*name)(struct vm_area_struct *);
};
struct vm_area_struct {
	unsigned long vm_start, vm_end;
	unsigned long vm_pgoff;
	vm_flags_t vm_flags;
	pgprot_t vm_page_prot;
	struct file *vm_file;
	void *vm_private_data;
	const struct vm_operations_struct *vm_ops;
	struct mm_struct *vm_mm;
	/* GWDRM: the frame number of each page (~0: none yet) */
	unsigned long *lkpi_pfns;
	unsigned long lkpi_npfn;
};

/* fault paths: 1 gives VM_FAULT_NOPAGE, 0 gives 0 or -EFAULT (vm_insert_*) */
static inline int lkpi_vma_set(struct vm_area_struct *v, unsigned long a, unsigned long pfn, int fault)
{
	unsigned long i = (a - v->vm_start) >> PAGE_SHIFT;

	if (!v->lkpi_pfns || a < v->vm_start || i >= v->lkpi_npfn)
		return fault ? 0x0002 /* VM_FAULT_SIGBUS */ : -14;
	v->lkpi_pfns[i] = pfn;
	return fault ? 0x0100 /* VM_FAULT_NOPAGE */ : 0;
}

static inline int lkpi_vma_range(struct vm_area_struct *v, unsigned long a, unsigned long pfn,
				 unsigned long size)
{
	unsigned long n;

	for (n = 0; n < (size + 4095) >> 12; n++)
		if (lkpi_vma_set(v, a + (n << 12), pfn + n, 0))
			return -14;
	return 0;
}
#define VM_READ 0x00000001UL
#define VM_WRITE 0x00000002UL
#define VM_EXEC 0x00000004UL
#define VM_SHARED 0x00000008UL
#define VM_MAYREAD 0x00000010UL
#define VM_MAYWRITE 0x00000020UL
#define VM_MAYEXEC 0x00000040UL
#define VM_IO 0x00004000UL
#define VM_DONTCOPY 0x00020000UL
#define VM_DONTEXPAND 0x00040000UL
#define VM_DONTDUMP 0x04000000UL
#define VM_PFNMAP 0x00000400UL
#define VM_MIXEDMAP 0x10000000UL
#define VM_ACCOUNT 0x00100000UL
#define VM_FAULT_OOM 0x000001
#define VM_FAULT_SIGBUS 0x000002
#define VM_FAULT_NOPAGE 0x000100
#define VM_FAULT_LOCKED 0x000200
#define VM_FAULT_RETRY 0x000400
#define VM_FAULT_FALLBACK 0x000800
#define VM_FAULT_SIGSEGV 0x000040
#define vm_flags_set(v, f) ((v)->vm_flags |= (f))
#define vm_flags_clear(v, f) ((v)->vm_flags &= ~(f))
#define vm_flags_mod(v, s, c) ((v)->vm_flags = ((v)->vm_flags | (s)) & ~(c))
#define vma_pages(v) (((v)->vm_end - (v)->vm_start) >> PAGE_SHIFT)
#define vm_get_page_prot(f) ((pgprot_t){ 0 })
#define vma_get_page_prot(v) ((pgprot_t){ 0 })
typedef unsigned long vma_flags_t;
#define VMA_NORESERVE_BIT VM_NORESERVE
#define mk_vma_flags(...) lkpi_or_flags(__VA_ARGS__)
#define lkpi_or_flags(a, ...) ((vma_flags_t)(a))
#define pgprot_writecombine(p) (p)
#define pgprot_noncached(p) (p)
#define pgprot_decrypted(p) (p)
#define pgprot_val(p) ((p).pgprot)
#define __pgprot(v) ((pgprot_t){ v })
#define PAGE_KERNEL ((pgprot_t){ 0 })
#define PAGE_KERNEL_IO ((pgprot_t){ 0 })
/* page insertion: there is no user page table; GWDRM (src/COMMON/CORE/GWDRM.C)
 * runs a mapping's faults up front and the frame numbers the driver
 * inserts land in the VMA's lkpi_pfns, which the OS maps for the process */
#define vmf_insert_pfn(v, a, p) lkpi_vma_set((v), (a), (p), 1)
#define vmf_insert_pfn_prot(v, a, p, pr) lkpi_vma_set((v), (a), (p), 1)
#define vmf_insert_page(v, a, p) lkpi_vma_set((v), (a), page_to_pfn(p), 1)
#define vmf_insert_mixed(v, a, p) lkpi_vma_set((v), (a), (unsigned long)(p), 1)
#define vmf_insert_pfn_pmd(f, p, w) VM_FAULT_FALLBACK
#define vm_insert_page(v, a, p) lkpi_vma_set((v), (a), page_to_pfn(p), 0)
#define remap_pfn_range(v, a, p, s, pr) lkpi_vma_range((v), (a), (p), (s))
#define io_remap_pfn_range(v, a, p, s, pr) lkpi_vma_range((v), (a), (p), (s))
#define vm_iomap_memory(v, s, l) lkpi_vma_range((v), (v)->vm_start, ((s) >> PAGE_SHIFT) + (v)->vm_pgoff, \
					     min_t(unsigned long, (l), (v)->vm_end - (v)->vm_start))
/* the VMA takes a reference on the new file and drops the old one's */
static inline void vma_set_file(struct vm_area_struct *vma, struct file *file)
{
	struct file *old = vma->vm_file;

	vma->vm_file = get_file(file);
	if (old)
		fput(old);
}
#define vma_is_anonymous(v) 0
#define mmap_read_lock(m) do { } while (0)
#define mmap_read_unlock(m) do { } while (0)
#define mmap_write_lock(m) do { } while (0)
#define mmap_write_unlock(m) do { } while (0)
#define zap_vma_ptes(v, a, s) do { } while (0)
#define pmd_trans_huge(p) 0
#define PMD_SIZE (1UL << 21)
#define PMD_MASK (~(PMD_SIZE - 1))
#define PMD_ORDER 9
#define PUD_SIZE (1UL << 30)
#define HPAGE_PMD_SIZE PMD_SIZE

/* vmap: pages of one block are already contiguous in the kernel */
#define VM_MAP 0x00000004UL
#define VM_USERMAP 0x00000008UL
void *vmap(struct page **pages, unsigned int count, unsigned long flags, pgprot_t prot);
void vunmap(const void *addr);
#define vm_map_ram(p, c, n) vmap(p, c, 0, PAGE_KERNEL)
#define vm_unmap_ram(a, c) vunmap(a)
void *vmap_pfn(unsigned long *pfns, unsigned int count, pgprot_t prot);
#define set_pages_array_wb(p, n) 0
#define set_pages_array_wc(p, n) 0
#define set_pages_array_uc(p, n) 0
#define set_pages_wb(p, n) 0
#define set_pages_uc(p, n) 0
#define set_memory_wb(a, n) 0
#define set_memory_wc(a, n) 0
#define set_memory_uc(a, n) 0

/* ---- DMA: bus addresses are physical addresses ----------------------------- */

enum dma_data_direction { DMA_BIDIRECTIONAL = 0, DMA_TO_DEVICE = 1, DMA_FROM_DEVICE = 2, DMA_NONE = 3 };
struct sg_table;
int dma_map_sgtable(struct device *dev, struct sg_table *sgt, enum dma_data_direction dir, unsigned long attrs);
#define dma_unmap_sgtable(d, s, dir, a) do { } while (0)
#define DMA_ATTR_WEAK_ORDERING (1UL << 1)
#define DMA_ATTR_WRITE_COMBINE (1UL << 2)
#define DMA_ATTR_NO_KERNEL_MAPPING (1UL << 4)
#define DMA_ATTR_SKIP_CPU_SYNC (1UL << 5)
#define DMA_ATTR_FORCE_CONTIGUOUS (1UL << 6)
#define DMA_ATTR_NO_WARN (1UL << 8)
#define DMA_ATTR_DEBUGGING_IGNORE_CACHELINES (1UL << 9)
#define dma_need_sync(d, a) false
#define dma_sync_single_range_for_cpu(d, a, o, s, dir) do { } while (0)
#define dma_sync_single_range_for_device(d, a, o, s, dir) do { } while (0)
#define kmsan_handle_dma(p, s, d) do { } while (0)
#define DMA_BIT_MASK(n) (((n) == 64) ? ~0ULL : ((1ULL << (n)) - 1))
#define dma_map_page(d, p, o, s, dir) (page_to_phys(p) + (o))
#define dma_map_page_attrs(d, p, o, s, dir, a) (page_to_phys(p) + (o))
#define dma_unmap_page(d, a, s, dir) do { } while (0)
#define dma_unmap_page_attrs(d, a, s, dir, at) do { } while (0)
#define dma_map_resource(d, p, s, dir, a) ((dma_addr_t)(p))
#define dma_unmap_resource(d, a, s, dir, at) do { } while (0)
#define dma_mapping_error(d, a) 0
#define dma_sync_single_for_cpu(d, a, s, dir) do { } while (0)
#define dma_sync_single_for_device(d, a, s, dir) do { } while (0)
#define dma_sync_sgtable_for_cpu(d, sg, dir) do { } while (0)
#define dma_sync_sgtable_for_device(d, sg, dir) do { } while (0)
#define dma_set_max_seg_size(d, s) 0
#define dma_get_max_seg_size(d) 0x7fffffffU
#define dma_max_mapping_size(d) SIZE_MAX
#define dma_addressing_limited(d) false
#define dma_get_mask(d) DMA_BIT_MASK(32)
#define dma_coerce_mask_and_coherent(d, m) 0
#define dma_device_dma_ops(d) NULL
#define dma_get_sgtable(d, sgt, c, a, s) (-ENOSYS)
#define dma_mmap_coherent(d, v, c, a, s) (-ENOSYS)
#define dma_mmap_wc(d, v, c, a, s) (-ENOSYS)
#define dma_mmap_attrs(d, v, c, a, s, at) (-ENOSYS)
#define dma_alloc_wc(d, s, h, g) dma_alloc_coherent(d, s, h, g)
#define dma_free_wc(d, s, c, h) dma_free_coherent(d, s, c, h)
#define dma_alloc_attrs(d, s, h, g, a) dma_alloc_coherent(d, s, h, g)
#define dma_free_attrs(d, s, c, h, a) dma_free_coherent(d, s, c, h)
#define dma_alloc_noncoherent(d, s, h, dir, g) dma_alloc_coherent(d, s, h, g)
#define dma_free_noncoherent(d, s, c, h, dir) dma_free_coherent(d, s, c, h)
#define dma_buf_pin_check() 0
#define is_swiotlb_active(d) false
#define swiotlb_max_segment() 0U
#define arch_dma_ops NULL
#ifndef IOMMU_DOMAIN_IDENTITY
#define IOMMU_DOMAIN_BLOCKED 0
#define IOMMU_DOMAIN_IDENTITY 1
#define IOMMU_DOMAIN_UNMANAGED 2
#define IOMMU_DOMAIN_DMA 3
struct iommu_domain { unsigned int type; };
#endif
#define iommu_get_domain_for_dev(d) ((struct iommu_domain *)NULL)
#define device_iommu_mapped(d) false
#define cc_platform_has(a) false
#define CC_ATTR_MEM_ENCRYPT 0
#define CC_ATTR_GUEST_MEM_ENCRYPT 1
#define mem_encrypt_active() false
#define sme_me_mask 0ULL

/* ---- work queues beyond LKPI.H and kthread workers ------------------------- */

struct workqueue_struct { const char *name; int queued; int max_active; int running; };
extern struct workqueue_struct *system_wq, *system_unbound_wq, *system_highpri_wq,
	*system_long_wq, *system_percpu_wq, *system_dfl_wq, *system_freezable_wq;
#define WQ_UNBOUND 0x2u
#define WQ_HIGHPRI 0x10u
#define WQ_MEM_RECLAIM 0x8u
#define WQ_FREEZABLE 0x4u
#define WQ_PERCPU 0x100u
#define WQ_SYSFS 0x40u
#define WQ_MAX_ACTIVE 512
struct workqueue_struct *alloc_workqueue(const char *fmt, unsigned int flags, int max, ...);
#define alloc_ordered_workqueue(fmt, flags, ...) alloc_workqueue(fmt, flags, 1, ##__VA_ARGS__)
#define create_workqueue(n) alloc_workqueue(n, 0, 1)
#define create_singlethread_workqueue(n) alloc_workqueue(n, 0, 1)
void destroy_workqueue(struct workqueue_struct *wq);
#define queue_work_on(c, wq, w) queue_work(wq, w)
void flush_workqueue(struct workqueue_struct *wq);
#define drain_workqueue(wq) flush_workqueue(wq)
#define work_pending(w) ((w)->pending)
#define delayed_work_pending(w) work_pending(&(w)->work)
#define INIT_WORK_ONSTACK(w, f) INIT_WORK(w, f)
#define destroy_work_on_stack(w) do { } while (0)
#define INIT_DELAYED_WORK_ONSTACK(w, f) INIT_DELAYED_WORK(w, f)
#define DECLARE_WORK(n, f) struct work_struct n = { .func = (f) }
#define DECLARE_DELAYED_WORK(n, f) struct delayed_work n = { .work = { .func = (f) } }
struct kthread_work;
typedef void (*kthread_work_func_t)(struct kthread_work *);
struct kthread_worker { struct task_struct *task; unsigned int flags; struct workqueue_struct *wq; };
struct kthread_work { struct work_struct w; kthread_work_func_t func; struct kthread_worker *worker; };
struct kthread_delayed_work { struct kthread_work work; struct timer_list timer; };
void kthread_init_work(struct kthread_work *w, kthread_work_func_t fn);
bool kthread_queue_work(struct kthread_worker *k, struct kthread_work *w);
void kthread_flush_work(struct kthread_work *w);
bool kthread_cancel_work_sync(struct kthread_work *w);
void kthread_flush_worker(struct kthread_worker *k);
struct kthread_worker *kthread_run_worker(unsigned int flags, const char *fmt, ...);
#define kthread_create_worker(flags, fmt, ...) kthread_run_worker(flags, fmt, ##__VA_ARGS__)
void kthread_destroy_worker(struct kthread_worker *k);
#define kthread_work_pending(w) ((w)->w.pending)
struct task_struct *lkpi_kthread_create(int (*fn)(void *), void *data, const char *name);
#define kthread_create(fn, data, fmt, ...) lkpi_kthread_create(fn, data, fmt)
#define kthread_run(fn, data, fmt, ...) lkpi_kthread_create(fn, data, fmt)
int kthread_should_stop(void);
int kthread_stop(struct task_struct *t);

/* irq_work runs where a task waits, as it would after the interrupt
 * (LKPISCH.C) */
struct __call_single_node { struct llist_node llist; unsigned int u_flags; u16 src, dst; };
struct irq_work { struct __call_single_node node; void (*func)(struct irq_work *); struct irq_work *qnext; };
#define init_irq_work(w, f) do { memset(w, 0, sizeof(*(w))); (w)->func = (f); } while (0)
#define IRQ_WORK_INIT(f) { .func = (f) }
#define IRQ_WORK_INIT_HARD(f) IRQ_WORK_INIT(f)
#define DEFINE_IRQ_WORK(n, f) struct irq_work n = IRQ_WORK_INIT(f)
bool irq_work_queue(struct irq_work *w);
#define irq_work_queue_on(w, c) irq_work_queue(w)
void irq_work_sync(struct irq_work *w);
#define irq_work_is_busy(w) (((w)->node.u_flags & 3) != 0)
#define irq_work_is_pending(w) (((w)->node.u_flags & 1) != 0)

/* ---- x86 CPU ---------------------------------------------------------------- */

#define X86_FEATURE_CLFLUSH (0 * 32 + 19)
#define X86_FEATURE_PAT (0 * 32 + 16)
#define X86_FEATURE_XMM4_1 (4 * 32 + 19)
#define X86_FEATURE_HYPERVISOR (4 * 32 + 31)
#define X86_FEATURE_ALWAYS (3 * 32 + 21)
struct cpuinfo_x86 { u8 x86, x86_vendor, x86_model; u16 x86_clflush_size; u32 x86_capability[8]; };
extern struct cpuinfo_x86 boot_cpu_data;
#define boot_cpu_has(f) lkpi_cpu_has(f)
#define static_cpu_has(f) lkpi_cpu_has(f)
#define cpu_feature_enabled(f) lkpi_cpu_has(f)
#define this_cpu_has(f) lkpi_cpu_has(f)
int lkpi_cpu_has(int feature);
#define X86_VENDOR_INTEL 0
#define X86_VENDOR_AMD 2
#define pat_enabled() true     /* write-combined CPU maps are allowed */

/* ---- resources -------------------------------------------------------------- */

#define iomem_resource (*lkpi_iomem_resource())
struct resource *lkpi_iomem_resource(void);
#define resource_contains(r1, r2) ((r1)->start <= (r2)->start && (r1)->end >= (r2)->end)
#define resource_overlaps(r1, r2) ((r1)->start <= (r2)->end && (r1)->end >= (r2)->start)
#define DEFINE_RES_MEM(s, n) ((struct resource){ .start = (s), .end = (s) + (n) - 1, .flags = IORESOURCE_MEM })
#define DEFINE_RES_IRQ(i) ((struct resource){ .start = (i), .end = (i), .flags = IORESOURCE_IRQ })

#endif /* GPUWIN_LKPIMM_H */
