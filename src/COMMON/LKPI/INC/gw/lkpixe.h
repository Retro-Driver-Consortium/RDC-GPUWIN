/*
 * LKPI for xe: what Intel's newest driver uses of the kernel that no other
 * driver of GPUWIN does. Included before every unit of the set (tools/
 * GWSRC.PY, "force"). Parts of the card GPUWIN does not serve (the card's
 * own I2C controller, NVM and telemetry devices, SR-IOV, shared virtual
 * memory) are left out here.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef LKPIXE_H
#define LKPIXE_H

#include <linux/args.h>
#include <linux/rbtree.h>
#include <linux/scatterlist.h>

#ifndef GCC_VERSION
#define GCC_VERSION (__GNUC__ * 10000 + __GNUC_MINOR__ * 100 + __GNUC_PATCHLEVEL__)
#endif
#undef const_ilog2
#define const_ilog2(n) (63 - __builtin_clzll(n))

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef EREMCHG
#define EREMCHG 78
#endif
#define HW_ERR "[Hardware Error]: "
#define STRING_UNITS_2 1

/* linux/pagewalk.h */
enum page_walk_action { ACTION_SUBTREE = 0, ACTION_CONTINUE = 1, ACTION_AGAIN = 2 };

/* linux/mmu_notifier.h: no shared virtual memory, no user pointers */
struct mmu_interval_notifier { struct mm_struct *mm; unsigned long invalidate_seq; };
struct mmu_interval_notifier_finish { void *notifier; };
struct mmu_notifier_range { struct mm_struct *mm; unsigned long start, end; unsigned int flags; };

/* linux/ptr_ring.h (SR-IOV migration only) */
struct ptr_ring { int producer; };

/* linux/ascii85.h (device core dumps) */
#define ASCII85_BUFSZ 6
static inline long ascii85_encode_len(long len) { return DIV_ROUND_UP(len, 4); }
static inline const char *ascii85_encode(u32 in, char *out) { (void)in; out[0] = 'z'; out[1] = 0; return out; }

#ifndef EBADRQC
#define EBADRQC 56
#endif
#ifndef MAX_UDELAY_MS
#define MAX_UDELAY_MS 5
#endif
#ifndef VM_MAYSHARE
#define VM_MAYSHARE 0x00000080UL
#endif
#define EPFNOSUPPORT 96
typedef int clockid_t;
#define CLOCK_MONOTONIC_RAW 4
#define CLOCK_BOOTTIME 7
#define CLOCK_TAI 11
#undef ktime_get_raw_ns
static inline u64 ktime_get_raw_ns(void) { return ktime_get_ns(); }
#undef ktime_get_real_ns
static inline u64 ktime_get_real_ns(void) { return ktime_get_ns(); }
#undef ktime_get_boottime_ns
static inline u64 ktime_get_boottime_ns(void) { return ktime_get_ns(); }
#undef ktime_get_clocktai_ns
static inline u64 ktime_get_clocktai_ns(void) { return ktime_get_ns(); }
#define for_each_or_bit(bit, a1, a2, size) \
	for ((bit) = 0; (bit) = min(find_next_bit((a1), (size), (bit)), find_next_bit((a2), (size), (bit))), \
	     (bit) < (size); (bit)++)
struct dma_iova_state { dma_addr_t addr; size_t size; };
#define memset_after(o, v, m) \
	memset((char *)(o) + offsetofend(__typeof__(*(o)), m), (v), sizeof(*(o)) - offsetofend(__typeof__(*(o)), m))
struct new_utsname { char sysname[65], nodename[65], release[65], version[65], machine[65]; };
struct new_utsname *init_utsname(void);
#define for_each_set_bitrange(b, e, addr, size) \
	for ((b) = 0; (b) = find_next_bit((addr), (size), (b)), (e) = find_next_zero_bit((addr), (size), (b) + 1), \
	     (b) < (size); (b) = (e) + 1)
#define for_each_clear_bitrange(b, e, addr, size) \
	for ((b) = 0; (b) = find_next_zero_bit((addr), (size), (b)), (e) = find_next_bit((addr), (size), (b) + 1), \
	     (b) < (size); (b) = (e) + 1)

/* bits */
static inline unsigned long find_last_bit(const unsigned long *a, unsigned long n)
{
	unsigned long i = n;

	while (i--)
		if (test_bit(i, a))
			return i;
	return n;
}
static inline unsigned int bitmap_weighted_or(unsigned long *d, const unsigned long *a, const unsigned long *b,
					      unsigned int n)
{
	bitmap_or(d, a, b, n);
	return bitmap_weight(d, n);
}
static inline void bitmap_shift_left(unsigned long *d, const unsigned long *a, unsigned int sh, unsigned int n)
{
	unsigned int i = n;

	while (i--)
		if (i >= sh && test_bit(i - sh, a))
			__set_bit(i, d);
		else
			__clear_bit(i, d);
}
static inline void bitmap_set_value8(unsigned long *m, unsigned long v, unsigned long at)
{
	unsigned int i;

	for (i = 0; i < 8; i++)
		if (v >> i & 1)
			__set_bit(at + i, m);
		else
			__clear_bit(at + i, m);
}
#define DIV_U64_ROUND_UP(a, b) ({ u32 _b = (b); div_u64((a) + _b - 1, _b); })
#define ioread64(p) readq(p)

/* kunit: no tests in the build */
#define KUNIT_STATIC_STUB_REDIRECT(f, ...) do { } while (0)
#define kunit_get_current_test() NULL

static inline int string_get_size(u64 size, u64 blk, int units, char *buf, int len)
{
	(void)units;
	return snprintf(buf, len, "%llu KiB", size * blk >> 10);
}

/* user fences write into a program's memory from a worker: no way there */
#define mmget_not_zero(m) false
#define mmput(m) do { (void)(m); } while (0)
#define mmgrab(m) do { (void)(m); } while (0)
#define mmdrop(m) do { (void)(m); } while (0)
#define kthread_use_mm(m) do { } while (0)
#define kthread_unuse_mm(m) do { } while (0)
#define mmu_interval_check_retry(n, s) false

/* SR-IOV: neither host nor guest */
#define pci_sriov_get_totalvfs(d) 0
#define pci_sriov_set_totalvfs(d, n) 0
#define mempool_initialized(p) ((p)->size != 0)
#define mempool_init_kmalloc_pool(p, n, s) ({ (p)->size = (s); 0; })
#define mempool_exit(p) do { (p)->size = 0; } while (0)
#define ___ratelimit(rs, f) 1

#define pci_dev_msi_enabled(d) ((d)->msi_enabled)
#define pci_msix_vec_count(d) (-EINVAL)
/* xe asks for an MSI alone. The GPU signals on its interrupt pin too, and the front-ends
 * have the line or poll where the system gives no MSI: INTx is taken as well */
static inline int gw_xe_irq_vectors(struct pci_dev *d, unsigned int mn, unsigned int mx, unsigned int f)
{
	return pci_alloc_irq_vectors(d, mn, mx, f | PCI_IRQ_INTX);
}
#define pci_alloc_irq_vectors gw_xe_irq_vectors
#define pci_pme_capable(d, s) false
#define dev_pm_smart_suspend(d) false
static inline void pci_clear_and_set_config_dword(const struct pci_dev *d, int pos, u32 clear, u32 set)
{
	u32 v;

	pci_read_config_dword((struct pci_dev *)d, pos, &v);
	pci_write_config_dword((struct pci_dev *)d, pos, (v & ~clear) | set);
}
#define sysfs_match_string(a, s) match_string(a, ARRAY_SIZE(a), s)
#define perf_allow_cpu() 0
#define __init_rwsem(s, n, k) init_rwsem(s)

#endif
