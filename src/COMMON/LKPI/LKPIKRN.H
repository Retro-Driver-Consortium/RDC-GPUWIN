/*
 * GPUWIN LKPI - kernel infrastructure for the DRM core: limits and types,
 * 64-bit and long atomics, kref, reader-writer locks, sequence counts,
 * lockdep and RCU (one CPU, no preemption), wound/wait mutexes, scoped
 * guards, IDR/IDA and the XArray subset DRM uses, high-resolution timers,
 * the current task. Implementations are in LKPIKRN.C.
 *
 * The macros follow include/linux of Linux 7.3 (cleanup.h for the guards).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPIKRN_H
#define GPUWIN_LKPIKRN_H

/* ---- types and limits ------------------------------------------------------ */

typedef size_t __kernel_size_t;
typedef ssize_t __kernel_ssize_t;
typedef long __kernel_long_t;
typedef unsigned long __kernel_ulong_t;
typedef long long __kernel_loff_t;
typedef int __kernel_pid_t;
typedef unsigned int __kernel_uid32_t;
typedef unsigned int __kernel_gid32_t;
typedef unsigned int __poll_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef struct { uid_t val; } kuid_t;
typedef struct { gid_t val; } kgid_t;
typedef u32 depot_stack_handle_t;
typedef unsigned int fmode_t;
typedef u64 sector_t;
typedef unsigned long pgoff_t;
typedef unsigned long vm_flags_t;
typedef unsigned int __bitwise vm_fault_t;
typedef unsigned short __u16_t;
typedef struct { unsigned long pgprot; } pgprot_t;
typedef unsigned int dev_t;

#ifndef U64_MAX
#define U64_MAX ((u64)~0ULL)
#endif
#define S64_MAX ((s64)(U64_MAX >> 1))
#define S64_MIN ((s64)(-S64_MAX - 1))
#define S16_MAX ((s16)(U16_MAX >> 1))
#define S16_MIN ((s16)(-S16_MAX - 1))
#define S8_MAX ((s8)(U8_MAX >> 1))
#define S8_MIN ((s8)(-S8_MAX - 1))
#define S32_MIN ((s32)(-S32_MAX - 1))
#define LLONG_MAX ((long long)(~0ULL >> 1))
#define LLONG_MIN (-LLONG_MAX - 1)
#define ULLONG_MAX (~0ULL)
#define LONG_MIN (-LONG_MAX - 1)
#define SHRT_MAX ((short)(USHRT_MAX >> 1))
#define SIZE_MAX (~(size_t)0)
#define PHYS_ADDR_MAX (~(phys_addr_t)0)
#define DMA_MAPPING_ERROR (~(dma_addr_t)0)

#define TASK_COMM_LEN 16
#define _THIS_IP_ ({ __label__ __here; __here: (unsigned long)&&__here; })
#define _RET_IP_ ((unsigned long)__builtin_return_address(0))
struct va_format { const char *fmt; va_list *va; };

#define __pure __attribute__((pure))
#define __malloc __attribute__((malloc))
#define __alloc_size(...)
#define __realloc_size(...)
#define __assume_aligned(...)
#define __designated_init
#define __randomize_layout
#define __no_randomize_layout
#define __acquires(x)
#define __releases(x)
#define __must_hold(x)
#define __cond_acquires(...)
#define __context_unsafe(...)
#define __guarded_by(x)
#define __pt_guarded_by(x)
#define __no_context_analysis
#define __attribute_const__ __attribute__((const))
#define __no_sanitize_address
#define noinstr
#define __ro_after_init
#define __initdata_or_module
#define __visible
#define __flatten __attribute__((flatten))
#define __unused __attribute__((unused))
#define __diag_push()
#define __diag_pop()
#define __diag_ignore_all(o, c)
#define unreachable() __builtin_unreachable()
/* include/linux/compiler.h: an integer constant expression either way */
#define __is_constexpr(x) (sizeof(int) == sizeof(*(8 ? ((void *)((long)(x) * 0l)) : (int *)8)))
#define is_signed_type(t) (((t)(-1)) < (t)1)
#define is_unsigned_type(t) (!is_signed_type(t))
#define __scalar_type_to_expr_cases(type) unsigned type : (unsigned type)0, signed type : (signed type)0
#define typeof_member(T, m) __typeof__(((T *)0)->m)
#define sizeof_field(t, m) sizeof(((t *)0)->m)
#define offsetofend(t, m) (offsetof(t, m) + sizeof_field(t, m))
#define container_of_const(ptr, type, member) container_of(ptr, type, member)
#define ACCESS_PRIVATE(p, m) ((p)->m)
#define OPTIMIZER_HIDE_VAR(v) __asm__("" : "=r"(v) : "0"(v))
#define data_race(e) (e)
#define kasan_check_read(p, s) do { } while (0)
#define kasan_check_write(p, s) do { } while (0)
#define instrument_read(p, s) do { } while (0)
#define might_fault() do { } while (0)
#define might_resched() do { } while (0)
#define might_sleep_if(c) do { } while (0)
#define cant_sleep() do { } while (0)
#define in_interrupt() 0
#define in_irq() 0
#define in_atomic() 0
#define in_task() 1
#define in_nmi() 0
#define irqs_disabled() 0
#define preempt_disable() barrier()
#define preempt_enable() barrier()
#define preempt_disable_notrace() barrier()
#define preempt_enable_notrace() barrier()
#define migrate_disable() barrier()
#define migrate_enable() barrier()
void lkpi_bh_disable(void);
void lkpi_bh_enable(void);
#define local_bh_disable() lkpi_bh_disable()
#define local_bh_enable() lkpi_bh_enable()
#define preemptible() 0
#define smp_processor_id() 0
#define raw_smp_processor_id() 0
#define get_cpu() 0
#define put_cpu() barrier()
#define num_online_cpus() 1
#define num_possible_cpus() 1
#define nr_cpu_ids 1
#define for_each_possible_cpu(c) for ((c) = 0; (c) < 1; (c)++)
#define for_each_online_cpu(c) for ((c) = 0; (c) < 1; (c)++)
#define DEFINE_PER_CPU(t, n) t n
#define DECLARE_PER_CPU(t, n) extern t n
#define this_cpu_ptr(p) (p)
#define per_cpu_ptr(p, c) (p)
#define per_cpu(v, c) (v)
#define this_cpu_read(v) (v)
#define __this_cpu_read(v) (v)
#define this_cpu_write(v, x) ((v) = (x))
#define this_cpu_inc(v) ((v)++)
#define this_cpu_inc_return(v) (++(v))
#define this_cpu_dec_return(v) (--(v))
#define cache_line_size() 64
#define L1_CACHE_BYTES 64
#define SMP_CACHE_BYTES 64
#define ____cacheline_aligned __attribute__((aligned(64)))
#define ____cacheline_aligned_in_smp
#define __cacheline_aligned
#define __cacheline_aligned_in_smp
#define clflush_cache_range(a, s) do { } while (0)
#define clflushopt(a) do { } while (0)
#define wbinvd() __asm__ __volatile__("wbinvd" ::: "memory")
#define wbinvd_on_all_cpus() wbinvd()

/* ---- errno values beyond LKPI.H ---------------------------------------------- */

#ifndef ESRCH
#define ESRCH 3
#endif
#ifndef EBADF
#define EBADF 9
#endif
#ifndef ECHILD
#define ECHILD 10
#endif
#ifndef ENOTBLK
#define ENOTBLK 15
#endif
#ifndef EXDEV
#define EXDEV 18
#endif
#ifndef ENOTDIR
#define ENOTDIR 20
#endif
#ifndef EISDIR
#define EISDIR 21
#endif
#ifndef ENFILE
#define ENFILE 23
#endif
#ifndef EMFILE
#define EMFILE 24
#endif
#ifndef ENOTTY
#define ENOTTY 25
#endif
#ifndef ETXTBSY
#define ETXTBSY 26
#endif
#ifndef EFBIG
#define EFBIG 27
#endif
#ifndef ESPIPE
#define ESPIPE 29
#endif
#ifndef EROFS
#define EROFS 30
#endif
#ifndef EMLINK
#define EMLINK 31
#endif
#ifndef EPIPE
#define EPIPE 32
#endif
#ifndef EDOM
#define EDOM 33
#endif
#ifndef EDEADLK
#define EDEADLK 35
#endif
#ifndef ENAMETOOLONG
#define ENAMETOOLONG 36
#endif
#ifndef ENOLCK
#define ENOLCK 37
#endif
#ifndef ENOTEMPTY
#define ENOTEMPTY 39
#endif
#ifndef ELOOP
#define ELOOP 40
#endif
#ifndef ENOMSG
#define ENOMSG 42
#endif
#ifndef EIDRM
#define EIDRM 43
#endif
#ifndef ENOSTR
#define ENOSTR 60
#endif
#ifndef ENOSR
#define ENOSR 63
#endif
#ifndef ENOLINK
#define ENOLINK 67
#endif
#ifndef ECOMM
#define ECOMM 70
#endif
#ifndef EPROTO
#define EPROTO 71
#endif
#ifndef EBADMSG
#define EBADMSG 74
#endif
#ifndef ENOTUNIQ
#define ENOTUNIQ 76
#endif
#ifndef EBADFD
#define EBADFD 77
#endif
#ifndef EILSEQ
#define EILSEQ 84
#endif
#ifndef ERESTART
#define ERESTART 85
#endif
#ifndef EUSERS
#define EUSERS 87
#endif
#ifndef EMSGSIZE
#define EMSGSIZE 90
#endif
#ifndef EPROTONOSUPPORT
#define EPROTONOSUPPORT 93
#endif
#ifndef EAFNOSUPPORT
#define EAFNOSUPPORT 97
#endif
#ifndef EADDRINUSE
#define EADDRINUSE 98
#endif
#ifndef ENETDOWN
#define ENETDOWN 100
#endif
#ifndef ENOBUFS
#define ENOBUFS 105
#endif
#ifndef ENOTCONN
#define ENOTCONN 107
#endif
#ifndef ECONNREFUSED
#define ECONNREFUSED 111
#endif
#ifndef EHOSTUNREACH
#define EHOSTUNREACH 113
#endif
#ifndef EALREADY
#define EALREADY 114
#endif
#ifndef EINPROGRESS
#define EINPROGRESS 115
#endif
#ifndef ESTALE
#define ESTALE 116
#endif
#ifndef EUCLEAN
#define EUCLEAN 117
#endif
#ifndef EREMOTEIO
#define EREMOTEIO 121
#endif
#ifndef EDQUOT
#define EDQUOT 122
#endif
#ifndef ENOMEDIUM
#define ENOMEDIUM 123
#endif
#ifndef EMEDIUMTYPE
#define EMEDIUMTYPE 124
#endif
#ifndef ECANCELED
#define ECANCELED 125
#endif
#ifndef ENOKEY
#define ENOKEY 126
#endif
#ifndef EKEYEXPIRED
#define EKEYEXPIRED 127
#endif
#ifndef EKEYREVOKED
#define EKEYREVOKED 128
#endif
#ifndef EKEYREJECTED
#define EKEYREJECTED 129
#endif
#ifndef EOWNERDEAD
#define EOWNERDEAD 130
#endif
#ifndef ENOTRECOVERABLE
#define ENOTRECOVERABLE 131
#endif
#ifndef EHWPOISON
#define EHWPOISON 133
#endif
#ifndef ERESTARTSYS
#define ERESTARTSYS 512
#endif
#ifndef ERESTARTNOINTR
#define ERESTARTNOINTR 513
#endif
#ifndef ERESTARTNOHAND
#define ERESTARTNOHAND 514
#endif
#ifndef EBADHANDLE
#define EBADHANDLE 521
#endif
#ifndef ENOTSYNC
#define ENOTSYNC 522
#endif
#ifndef EBADCOOKIE
#define EBADCOOKIE 523
#endif
#ifndef ETOOSMALL
#define ETOOSMALL 525
#endif
#ifndef ESERVERFAULT
#define ESERVERFAULT 526
#endif
#ifndef EBADTYPE
#define EBADTYPE 527
#endif
#ifndef EJUKEBOX
#define EJUKEBOX 528
#endif
#ifndef EIOCBQUEUED
#define EIOCBQUEUED 529
#endif

/* ---- error pointers beyond LKPI.H ------------------------------------------ */

static inline void *ERR_CAST(const void *p) { return (void *)p; }
#define ERR_PTR_PCPU(e) ERR_PTR(e)

/* ---- ioctl numbers and small helpers --------------------------------------- */

#define _IOC_NRMASK ((1 << _IOC_NRBITS) - 1)
#define _IOC_TYPEMASK ((1 << _IOC_TYPEBITS) - 1)
#define _IOC_SIZEMASK ((1 << _IOC_SIZEBITS) - 1)
#define _IOC_DIRMASK 3
#define _IOC_DIR(nr) (((nr) >> _IOC_DIRSHIFT) & _IOC_DIRMASK)
#define _IOC_TYPE(nr) (((nr) >> _IOC_TYPESHIFT) & _IOC_TYPEMASK)
#define _IOC_NR(nr) (((nr) >> _IOC_NRSHIFT) & _IOC_NRMASK)
#define _IOC_SIZE(nr) (((nr) >> _IOC_SIZESHIFT) & _IOC_SIZEMASK)
#define IOC_IN (_IOC_WRITE << _IOC_DIRSHIFT)
#define IOC_OUT (_IOC_READ << _IOC_DIRSHIFT)
#define IOC_INOUT ((_IOC_WRITE | _IOC_READ) << _IOC_DIRSHIFT)
#define IOCSIZE_MASK (_IOC_SIZEMASK << _IOC_SIZESHIFT)
#define IOCSIZE_SHIFT (_IOC_SIZESHIFT)
#define for_each_if(condition) if (!(condition)) {} else
#define find_closest(x, a, as) ({ __typeof__(as) _i, _b = 0; __typeof__(x) _x = (x); \
	for (_i = 1; _i < (as); _i++) if (abs_diff(_x, (a)[_i]) < abs_diff(_x, (a)[_b])) _b = _i; _b; })
#define is_insidevar(p, v) ((uintptr_t)(p) >= (uintptr_t)&(v) && (uintptr_t)(p) < (uintptr_t)(&(v) + 1))

/* ---- typed bits (include/linux/bits.h) and bit fields (bitfield.h) -------- */

#define GENMASK_TYPE(t, h, l) ((t)((t)~(t)0 >> (sizeof(t) * 8 - 1 - (h))) & (t)((t)~(t)0 << (l)))
#define GENMASK_U8(h, l) GENMASK_TYPE(u8, h, l)
#define GENMASK_U16(h, l) GENMASK_TYPE(u16, h, l)
#define GENMASK_U32(h, l) GENMASK_TYPE(u32, h, l)
#define GENMASK_U64(h, l) GENMASK_TYPE(u64, h, l)
#define BIT_TYPE(t, nr) ((t)(1ULL << (nr)))
#define BIT_U8(nr) BIT_TYPE(u8, nr)
#define BIT_U16(nr) BIT_TYPE(u16, nr)
#define BIT_U32(nr) BIT_TYPE(u32, nr)
#define BIT_U64(nr) BIT_TYPE(u64, nr)
#define __bf_shf(x) (__builtin_ffsll(x) - 1)
#define u32_encode_bits(v, f) ((u32)(((v) << __bf_shf(f)) & (f)))
#define u32_get_bits(v, f) ((u32)(((v) & (f)) >> __bf_shf(f)))
#define u16_encode_bits(v, f) ((u16)(((v) << __bf_shf(f)) & (f)))
#define u8_encode_bits(v, f) ((u8)(((v) << __bf_shf(f)) & (f)))
#define u32_replace_bits(o, v, f) (((o) & ~(f)) | u32_encode_bits(v, f))
#define FIELD_PREP_CONST(m, v) ((__typeof__(m))(((v) << __bf_shf(m)) & (m)))

/* ---- GUIDs (include/linux/uuid.h) ------------------------------------------- */

typedef struct { __u8 b[16]; } guid_t;
typedef struct { __u8 b[16]; } uuid_t;
#define GUID_INIT(a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) ((guid_t){ { \
	(a) & 0xff, ((a) >> 8) & 0xff, ((a) >> 16) & 0xff, ((a) >> 24) & 0xff, \
	(b) & 0xff, ((b) >> 8) & 0xff, (c) & 0xff, ((c) >> 8) & 0xff, \
	(d0), (d1), (d2), (d3), (d4), (d5), (d6), (d7) } })
#define guid_equal(a, b) (memcmp(a, b, sizeof(guid_t)) == 0)
#define guid_copy(d, s) memcpy(d, s, sizeof(guid_t))
#define guid_is_null(g) mem_is_zero(g, sizeof(guid_t))
#define UUID_SIZE 16

/* ---- hypervisor (include/asm/hypervisor.h) --------------------------------- */

enum x86_hypervisor_type { X86_HYPER_NATIVE = 0, X86_HYPER_VMWARE, X86_HYPER_MS_HYPERV, X86_HYPER_XEN_PV,
			   X86_HYPER_XEN_HVM, X86_HYPER_KVM, X86_HYPER_JAILHOUSE, X86_HYPER_ACRN };
#define hypervisor_is_type(t) ((t) == X86_HYPER_NATIVE)
#define x86_hyper_type X86_HYPER_NATIVE

/* ---- bitmaps (include/linux/find.h, bitmap.h) -------------------------------- */

#define BITS_PER_TYPE(t) (sizeof(t) * BITS_PER_BYTE)
#define MAX_T(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define MIN_T(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#define __deprecated
#define __must_check_overflow
unsigned long find_next_bit(const unsigned long *addr, unsigned long size, unsigned long offset);
unsigned long find_next_zero_bit(const unsigned long *addr, unsigned long size, unsigned long offset);
#define find_first_bit(a, s) find_next_bit(a, s, 0)
#define find_first_zero_bit(a, s) find_next_zero_bit(a, s, 0)
#define for_each_set_bit(b, a, s) for ((b) = find_first_bit(a, s); (b) < (s); (b) = find_next_bit(a, s, (b) + 1))
#define for_each_clear_bit(b, a, s) for ((b) = find_first_zero_bit(a, s); (b) < (s); (b) = find_next_zero_bit(a, s, (b) + 1))
#define for_each_set_bit_from(b, a, s) for ((b) = find_next_bit(a, s, b); (b) < (s); (b) = find_next_bit(a, s, (b) + 1))
#define bitmap_zero(d, n) memset(d, 0, BITS_TO_LONGS(n) * sizeof(unsigned long))
#define bitmap_fill(d, n) memset(d, 0xff, BITS_TO_LONGS(n) * sizeof(unsigned long))
#define bitmap_copy(d, s, n) memcpy(d, s, BITS_TO_LONGS(n) * sizeof(unsigned long))
unsigned int bitmap_weight(const unsigned long *s, unsigned int n);
#define bitmap_empty(s, n) (find_first_bit(s, n) >= (n))
#define bitmap_full(s, n) (find_first_zero_bit(s, n) >= (n))
void bitmap_set(unsigned long *map, unsigned int start, unsigned int n);
void bitmap_clear(unsigned long *map, unsigned int start, unsigned int n);
#define bitmap_alloc(n, g) ((unsigned long *)kmalloc_array(BITS_TO_LONGS(n), sizeof(unsigned long), g))
#define bitmap_zalloc(n, g) ((unsigned long *)kcalloc(BITS_TO_LONGS(n), sizeof(unsigned long), g))
#define bitmap_free(b) kfree(b)
#define change_bit(n, a) ((a)[BIT_WORD(n)] ^= BIT_MASK(n))
#define __test_and_set_bit test_and_set_bit
#define __test_and_clear_bit test_and_clear_bit
#define assign_bit(n, a, v) ((v) ? set_bit(n, a) : clear_bit(n, a))
#define __assign_bit assign_bit

/* ---- sizes, user ids, alignment, lockdep acquire --------------------------- */

#define ARCH_KMALLOC_MINALIGN 16
#define ARCH_DMA_MINALIGN 16
#define ARCH_SLAB_MINALIGN 16
#define overflowuid 65534
#define overflowgid 65534
#define CEC_PHYS_ADDR_INVALID 0xffff
#define lock_acquire(l, s, t, r, c, n, i) do { } while (0)
#define lock_acquire_shared_recursive(l, s, t, n, i) do { } while (0)
#define lock_acquire_exclusive(l, s, t, n, i) do { } while (0)
#define lock_acquire_shared(l, s, t, n, i) do { } while (0)
#define lock_release(l, i) do { } while (0)
#define lockdep_register_key(k) do { } while (0)
#define lockdep_unregister_key(k) do { } while (0)

/* ---- overflow helpers ------------------------------------------------------ */

#define check_add_overflow(a, b, d) __builtin_add_overflow(a, b, d)
#define check_sub_overflow(a, b, d) __builtin_sub_overflow(a, b, d)
#define check_mul_overflow(a, b, d) __builtin_mul_overflow(a, b, d)
#define overflows_type(n, T) ({ __typeof__(T) _t; __builtin_add_overflow(n, 0, &_t); })
#define size_mul(a, b) ({ size_t _r; __builtin_mul_overflow((size_t)(a), (size_t)(b), &_r) ? SIZE_MAX : _r; })
#define size_add(a, b) ({ size_t _r; __builtin_add_overflow((size_t)(a), (size_t)(b), &_r) ? SIZE_MAX : _r; })
#define array3_size(a, b, c) size_mul(size_mul(a, b), c)
#define flex_array_size(p, m, n) size_mul(n, sizeof(*(p)->m))
#define in_range(v, start, len) ((v) >= (start) && (v) < (start) + (len))
#define range_overflows(start, size, max) ({ \
	__typeof__(start) _s = (start); __typeof__(size) _sz = (size); __typeof__(max) _m = (max); \
	_s >= _m || _sz > _m - _s; })
#define range_overflows_t(t, s, sz, m) range_overflows((t)(s), (t)(sz), (t)(m))
#define range_end_overflows(start, size, max) ({ \
	__typeof__(start) _s = (start); __typeof__(size) _sz = (size); __typeof__(max) _m = (max); \
	_s > _m || _sz > _m - _s; })
#define range_end_overflows_t(t, s, sz, m) range_end_overflows((t)(s), (t)(sz), (t)(m))

/* ---- math ------------------------------------------------------------------- */

#define DIV_ROUND_UP_ULL(ll, d) ((unsigned long long)div64_u64((ll) + (d) - 1, (d)))
#define DIV_ROUND_DOWN_ULL(ll, d) ((unsigned long long)div64_u64((ll), (d)))
#define DIV64_U64_ROUND_UP(ll, d) div64_u64((ll) + (d) - 1, (d))
#define DIV_ROUND_CLOSEST_ULL(x, d) div64_u64((x) + (d) / 2, (d))
#define DIV_ROUND_UP_SECTOR_T(ll, d) DIV_ROUND_UP_ULL(ll, d)
#define mul_u32_u32(a, b) ((u64)(u32)(a) * (u32)(b))
#define mul_u64_u32_div(a, mul, div) div64_u64((u64)(a) * (mul), (div))
#define mul_u64_u32_shr(a, mul, shift) (((u64)(a) * (mul)) >> (shift))
#define abs_diff(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a - _b : _b - _a; })
#define sign_extend32(v, i) ((s32)((u32)(v) << (31 - (i))) >> (31 - (i)))
#define sign_extend64(v, i) ((s64)((u64)(v) << (63 - (i))) >> (63 - (i)))
#define rounddown_pow_of_two(n) (1UL << ilog2(n))
#define roundup_pow_of_two(n) ((n) <= 1 ? 1UL : 1UL << (ilog2((n) - 1) + 1))
#define order_base_2(n) ((n) > 1 ? ilog2((n) - 1) + 1 : 0)
#define __round_mask(x, y) ((__typeof__(x))((y) - 1))
#define div_u64_rem(n, d, r) ({ u64 _n = (n); u32 _d = (d); *(r) = (u32)(_n % _d); _n / _d; })
#define div64_s64(a, b) ((s64)(a) / (s64)(b))
#define div64_ul(a, b) div64_u64(a, b)
#define DIV_ROUND_CLOSEST_ULL_U32(x, d) div_u64((x) + (d) / 2, (d))
u64 lkpi_div64_u64_rem(u64 a, u64 b, u64 *rem);
#define div64_u64_rem(a, b, r) lkpi_div64_u64_rem(a, b, r)
#define __ffs64(x) ((unsigned long)__builtin_ctzll(x))
#define fls64(x) ((x) ? 64 - __builtin_clzll(x) : 0)
#define ffz(x) __ffs(~(x))
#define hweight16(x) __builtin_popcount((u16)(x))
#define hweight64(x) __builtin_popcountll((u64)(x))
#define hweight_long(x) __builtin_popcountl(x)
#define rol32(w, s) (((u32)(w) << ((s) & 31)) | ((u32)(w) >> ((-(s)) & 31)))
#define ror32(w, s) (((u32)(w) >> ((s) & 31)) | ((u32)(w) << ((-(s)) & 31)))
#define array_index_nospec(i, size) (i)
#define FIELD_PREP(m, v) (((__typeof__(m))(v) << __builtin_ctzll(m)) & (m))
#define FIELD_GET(m, r) ((__typeof__(m))(((r) & (m)) >> __builtin_ctzll(m)))
#define FIELD_MAX(m) ((m) >> __builtin_ctzll(m))
#define FIELD_FIT(m, v) (!((((__typeof__(m))(v)) << __builtin_ctzll(m)) & ~(m)))
#define REG_FIELD_PREP(m, v) FIELD_PREP(m, v)
#define REG_FIELD_GET(m, v) FIELD_GET(m, v)

/* ---- atomics ---------------------------------------------------------------- */

#define cmpxchg(p, o, n) __sync_val_compare_and_swap(p, o, n)
#define cmpxchg_relaxed(p, o, n) cmpxchg(p, o, n)
#define try_cmpxchg(p, po, n) ({ __typeof__(*(po)) _o = *(po), _r = cmpxchg(p, _o, n); \
	bool _ok = _r == _o; if (!_ok) *(po) = _r; _ok; })
#define xchg(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define smp_store_release(p, v) do { barrier(); WRITE_ONCE(*(p), v); } while (0)
#define smp_load_acquire(p) ({ __typeof__(*(p)) _v = READ_ONCE(*(p)); barrier(); _v; })
#define smp_store_mb(v, x) do { WRITE_ONCE(v, x); mb(); } while (0)
#define smp_mb__before_atomic() barrier()
#define smp_mb__after_atomic() barrier()
#define smp_mb__after_spinlock() barrier()
#define smp_rmb__after_ctrl_dep() barrier()
#define smp_cond_load_relaxed(p, c) ({ __typeof__(*(p)) VAL; for (;;) { VAL = READ_ONCE(*(p)); if (c) break; cpu_relax(); } VAL; })
#define smp_cond_load_acquire(p, c) smp_cond_load_relaxed(p, c)
#define dma_wmb() wmb()
#define dma_rmb() rmb()
#define dma_mb() mb()

#define atomic_add_return(i, v) __sync_add_and_fetch(&(v)->counter, i)
#define atomic_sub_return(i, v) __sync_sub_and_fetch(&(v)->counter, i)
#define atomic_fetch_add(i, v) __sync_fetch_and_add(&(v)->counter, i)
#define atomic_fetch_inc(v) atomic_fetch_add(1, v)
#define atomic_fetch_dec(v) __sync_fetch_and_sub(&(v)->counter, 1)
#define atomic_fetch_or(i, v) __sync_fetch_and_or(&(v)->counter, i)
#define atomic_fetch_and(i, v) __sync_fetch_and_and(&(v)->counter, i)
#define atomic_or(i, v) ((void)__sync_fetch_and_or(&(v)->counter, i))
#define atomic_and(i, v) ((void)__sync_fetch_and_and(&(v)->counter, i))
#define atomic_andnot(i, v) ((void)__sync_fetch_and_and(&(v)->counter, ~(i)))
#define atomic_sub_and_test(i, v) (atomic_sub_return(i, v) == 0)
#define atomic_inc_and_test(v) (atomic_add_return(1, v) == 0)
#define atomic_add_negative(i, v) (atomic_add_return(i, v) < 0)
#define atomic_read_acquire(v) atomic_read(v)
#define atomic_set_release(v, i) atomic_set(v, i)
#define atomic_try_cmpxchg(v, po, n) try_cmpxchg(&(v)->counter, po, n)
#define atomic_add_unless(v, a, u) ({ int _c = atomic_read(v); bool _r = _c != (u); if (_r) atomic_add(a, v); _r; })
#define atomic_inc_not_zero(v) atomic_add_unless(v, 1, 0)
#define atomic_dec_if_positive(v) ({ int _c = atomic_read(v) - 1; if (_c >= 0) atomic_set(v, _c); _c; })
#define atomic_inc_unless_negative(v) ({ int _c = atomic_read(v); bool _r = _c >= 0; if (_r) atomic_inc(v); _r; })

/* 64-bit and long atomics: plain operations with interrupts off */
typedef struct { s64 counter; } atomic64_t;
typedef struct { long counter; } atomic_long_t;
#define ATOMIC64_INIT(i) { (i) }
#define ATOMIC_LONG_INIT(i) { (i) }
s64 lkpi_atomic64_op(atomic64_t *v, s64 add, int ret_old, int set, s64 setv);
#define atomic64_read(v) lkpi_atomic64_op((atomic64_t *)(v), 0, 0, 0, 0)
#define atomic64_set(v, i) ((void)lkpi_atomic64_op(v, 0, 0, 1, i))
#define atomic64_add_return(i, v) lkpi_atomic64_op(v, i, 0, 0, 0)
#define atomic64_sub_return(i, v) lkpi_atomic64_op(v, -(s64)(i), 0, 0, 0)
#define atomic64_fetch_add(i, v) lkpi_atomic64_op(v, i, 1, 0, 0)
#define atomic64_add(i, v) ((void)atomic64_add_return(i, v))
#define atomic64_sub(i, v) ((void)atomic64_sub_return(i, v))
#define atomic64_inc(v) atomic64_add(1, v)
#define atomic64_dec(v) atomic64_sub(1, v)
#define atomic64_inc_return(v) atomic64_add_return(1, v)
#define atomic64_dec_return(v) atomic64_sub_return(1, v)
#define atomic64_xchg(v, i) lkpi_atomic64_op(v, 0, 1, 1, i)
s64 lkpi_atomic64_cmpxchg(atomic64_t *v, s64 o, s64 n);
#define atomic64_cmpxchg(v, o, n) lkpi_atomic64_cmpxchg(v, o, n)
#define atomic_long_read(v) READ_ONCE((v)->counter)
#define atomic_long_set(v, i) WRITE_ONCE((v)->counter, i)
#define atomic_long_add_return(i, v) __sync_add_and_fetch(&(v)->counter, i)
#define atomic_long_sub_return(i, v) __sync_sub_and_fetch(&(v)->counter, i)
#define atomic_long_add(i, v) ((void)atomic_long_add_return(i, v))
#define atomic_long_sub(i, v) ((void)atomic_long_sub_return(i, v))
#define atomic_long_inc(v) atomic_long_add(1, v)
#define atomic_long_dec(v) atomic_long_sub(1, v)
#define atomic_long_inc_return(v) atomic_long_add_return(1, v)
#define atomic_long_dec_return(v) atomic_long_sub_return(1, v)
#define atomic_long_cmpxchg(v, o, n) cmpxchg(&(v)->counter, o, n)
#define atomic_long_xchg(v, n) xchg(&(v)->counter, n)

/* refcount_t beyond LKPI.H */
#define REFCOUNT_INIT(n) { .refs = (n) }
#define refcount_add(i, r) ((void)__sync_add_and_fetch(&(r)->refs, i))
#define refcount_sub_and_test(i, r) (__sync_sub_and_fetch(&(r)->refs, i) == 0)
#define refcount_inc_not_zero(r) ({ int _c = READ_ONCE((r)->refs); bool _ok = _c != 0; \
	if (_ok) __sync_add_and_fetch(&(r)->refs, 1); _ok; })
#define refcount_dec(r) ((void)__sync_sub_and_fetch(&(r)->refs, 1))
#define refcount_dec_not_one(r) ({ int _c = READ_ONCE((r)->refs); bool _ok = _c != 1; \
	if (_ok) __sync_sub_and_fetch(&(r)->refs, 1); _ok; })
#define refcount_dec_and_mutex_lock(r, m) ({ bool _z = false; mutex_lock(m); \
	if (refcount_dec_and_test(r)) _z = true; else mutex_unlock(m); _z; })
#define refcount_dec_and_lock(r, l) ({ bool _z = false; spin_lock(l); \
	if (refcount_dec_and_test(r)) _z = true; else spin_unlock(l); _z; })

/* ---- kref ------------------------------------------------------------------- */

struct kref { refcount_t refcount; };
#define KREF_INIT(n) { .refcount = REFCOUNT_INIT(n) }
static inline void kref_init(struct kref *k) { refcount_set(&k->refcount, 1); }
static inline unsigned int kref_read(const struct kref *k) { return refcount_read(&k->refcount); }
static inline void kref_get(struct kref *k) { refcount_inc(&k->refcount); }
static inline int kref_put(struct kref *k, void (*release)(struct kref *))
{
	if (refcount_dec_and_test(&k->refcount)) {
		release(k);
		return 1;
	}
	return 0;
}
static inline int kref_put_mutex(struct kref *k, void (*release)(struct kref *), struct mutex *m)
{
	if (refcount_dec_and_mutex_lock(&k->refcount, m)) {
		release(k);
		return 1;
	}
	return 0;
}
static inline int kref_put_lock(struct kref *k, void (*release)(struct kref *), spinlock_t *l)
{
	if (refcount_dec_and_lock(&k->refcount, l)) {
		release(k);
		return 1;
	}
	return 0;
}
static inline int kref_get_unless_zero(struct kref *k) { return refcount_inc_not_zero(&k->refcount); }

/* ---- locks ------------------------------------------------------------------ */

typedef spinlock_t rwlock_t;
#define DEFINE_RWLOCK(n) rwlock_t n = __SPIN_LOCK_UNLOCKED(n)
#define rwlock_init(l) spin_lock_init(l)
#define read_lock(l) spin_lock(l)
#define read_unlock(l) spin_unlock(l)
#define write_lock(l) spin_lock(l)
#define write_unlock(l) spin_unlock(l)
#define read_lock_irqsave(l, f) spin_lock_irqsave(l, f)
#define read_unlock_irqrestore(l, f) spin_unlock_irqrestore(l, f)
#define write_lock_irqsave(l, f) spin_lock_irqsave(l, f)
#define write_unlock_irqrestore(l, f) spin_unlock_irqrestore(l, f)
#define write_lock_irq(l) spin_lock_irq(l)
#define write_unlock_irq(l) spin_unlock_irq(l)
#define read_lock_irq(l) spin_lock_irq(l)
#define read_unlock_irq(l) spin_unlock_irq(l)
#define spin_trylock(l) ({ (l)->locked ? 0 : (lkpi_spin_lock(l), 1); })
#define spin_trylock_irqsave(l, f) ({ (f) = lkpi_irq_save(); spin_trylock(l) ? 1 : (lkpi_irq_restore(f), 0); })
#define spin_is_locked(l) ((l)->locked != 0)
#define assert_spin_locked(l) do { } while (0)
#define raw_spin_lock(l) spin_lock(l)
#define raw_spin_unlock(l) spin_unlock(l)
#define raw_spin_lock_irq(l) spin_lock_irq(l)
#define raw_spin_unlock_irq(l) spin_unlock_irq(l)
#define spin_lock_nested(l, s) spin_lock(l)
#define spin_lock_irqsave_nested(l, f, s) spin_lock_irqsave(l, f)
#define mutex_lock_nested(m, s) mutex_lock(m)
#define mutex_lock_killable(m) (mutex_lock(m), 0)
#define mutex_lock_interruptible_nested(m, s) (mutex_lock(m), 0)
#define mutex_lock_killable_nested(m, s) (mutex_lock(m), 0)
#define mutex_lock_io(m) mutex_lock(m)
#define mutex_trylock_recursive(m) mutex_trylock(m)
#define devm_mutex_init(d, m) (mutex_init(m), 0)
#define down_read_trylock(s) mutex_trylock(&(s)->m)
#define down_write_trylock(s) mutex_trylock(&(s)->m)
#define down_read_interruptible(s) (down_read(s), 0)
#define down_read_killable(s) (down_read(s), 0)
#define down_write_killable(s) (down_write(s), 0)
#define downgrade_write(s) do { } while (0)
#define DECLARE_RWSEM(n) struct rw_semaphore n = { .m = { __SPIN_LOCK_UNLOCKED(n), NULL } }
#define rwsem_is_locked(s) mutex_is_locked(&(s)->m)
#define rwsem_is_contended(s) 0             /* no one else waits on LKPI's tasks here */

/* lockdep: nothing to check */
struct lock_class_key { int dummy; };
struct lockdep_map { const char *name; };
#define lockdep_assert_held(l) do { (void)(l); } while (0)
#define lockdep_assert_held_once(l) do { (void)(l); } while (0)
#define lockdep_assert_held_write(l) do { (void)(l); } while (0)
#define lockdep_assert_held_read(l) do { (void)(l); } while (0)
#define lockdep_assert_not_held(l) do { (void)(l); } while (0)
#define lockdep_assert_none_held_once() do { } while (0)
#define lockdep_assert_irqs_disabled() do { } while (0)
#define lockdep_assert_irqs_enabled() do { } while (0)
#define lockdep_assert(c) do { } while (0)
#define lockdep_assert_once(c) do { } while (0)
#define lockdep_is_held(l) 1
#define lockdep_set_class(l, k) do { } while (0)
#define lockdep_set_class_and_name(l, k, n) do { } while (0)
#define lockdep_set_subclass(l, s) do { } while (0)
#define lockdep_init_map(m, n, k, s) do { } while (0)
#define lock_map_acquire(m) do { } while (0)
#define lock_map_release(m) do { } while (0)
#define lock_map_acquire_read(m) do { } while (0)
#define might_lock(l) do { } while (0)
#define might_lock_nested(l, s) do { } while (0)
#define lockdep_off() do { } while (0)
#define lockdep_on() do { } while (0)
#define STATIC_LOCKDEP_MAP_INIT(n, k) { .name = (n) }
#define SINGLE_DEPTH_NESTING 1
#define fs_reclaim_acquire(g) do { } while (0)
#define fs_reclaim_release(g) do { } while (0)

/* sequence counts */
typedef struct { unsigned int sequence; } seqcount_t;
typedef seqcount_t seqcount_spinlock_t;
typedef seqcount_t seqcount_mutex_t;
typedef seqcount_t seqcount_ww_mutex_t;
typedef seqcount_t seqcount_raw_spinlock_t;
typedef struct { seqcount_t seqcount; spinlock_t lock; } seqlock_t;
#define SEQCNT_ZERO(n) { 0 }
#define seqcount_init(s) ((s)->sequence = 0)
#define seqcount_spinlock_init(s, l) seqcount_init(s)
#define seqcount_mutex_init(s, l) seqcount_init(s)
#define seqcount_ww_mutex_init(s, l) seqcount_init(s)
#define seqcount_raw_spinlock_init(s, l) seqcount_init(s)
#define read_seqcount_begin(s) ({ unsigned int _q; while ((_q = READ_ONCE((s)->sequence)) & 1) cpu_relax(); smp_rmb(); _q; })
#define raw_read_seqcount_begin(s) read_seqcount_begin(s)
#define raw_read_seqcount(s) READ_ONCE((s)->sequence)
#define read_seqcount_retry(s, q) ({ smp_rmb(); READ_ONCE((s)->sequence) != (q); })
#define __read_seqcount_retry(s, q) read_seqcount_retry(s, q)
#define write_seqcount_begin(s) do { (s)->sequence++; smp_wmb(); } while (0)
#define write_seqcount_end(s) do { smp_wmb(); (s)->sequence++; } while (0)
#define raw_write_seqcount_begin(s) write_seqcount_begin(s)
#define raw_write_seqcount_end(s) write_seqcount_end(s)
#define write_seqcount_invalidate(s) do { (s)->sequence += 2; } while (0)
#define seqlock_init(l) do { seqcount_init(&(l)->seqcount); spin_lock_init(&(l)->lock); } while (0)
#define DEFINE_SEQLOCK(n) seqlock_t n = { { 0 }, __SPIN_LOCK_UNLOCKED(n) }
#define read_seqbegin(l) read_seqcount_begin(&(l)->seqcount)
#define read_seqretry(l, q) read_seqcount_retry(&(l)->seqcount, q)
#define write_seqlock(l) do { spin_lock(&(l)->lock); write_seqcount_begin(&(l)->seqcount); } while (0)
#define write_sequnlock(l) do { write_seqcount_end(&(l)->seqcount); spin_unlock(&(l)->lock); } while (0)
#define write_seqlock_irqsave(l, f) do { spin_lock_irqsave(&(l)->lock, f); write_seqcount_begin(&(l)->seqcount); } while (0)
#define write_sequnlock_irqrestore(l, f) do { write_seqcount_end(&(l)->seqcount); spin_unlock_irqrestore(&(l)->lock, f); } while (0)
#define write_seqlock_irq(l) do { spin_lock_irq(&(l)->lock); write_seqcount_begin(&(l)->seqcount); } while (0)
#define write_sequnlock_irq(l) do { write_seqcount_end(&(l)->seqcount); spin_unlock_irq(&(l)->lock); } while (0)

/* RCU on one CPU without preemption: readers never overlap a grace period */
struct rcu_head { struct rcu_head *next; void (*func)(struct rcu_head *); };
#define rcu_head_init(h) do { } while (0)
#define rcu_read_lock() barrier()
#define rcu_read_unlock() barrier()
#define rcu_read_lock_held() 1
#define rcu_read_lock_bh() barrier()
#define rcu_read_unlock_bh() barrier()
#define rcu_read_lock_sched() barrier()
#define rcu_read_unlock_sched() barrier()
#define rcu_dereference(p) READ_ONCE(p)
#define rcu_dereference_raw(p) READ_ONCE(p)
#define rcu_dereference_check(p, c) READ_ONCE(p)
#define rcu_dereference_protected(p, c) (p)
#define rcu_dereference_bh(p) READ_ONCE(p)
#define rcu_access_pointer(p) READ_ONCE(p)
#define rcu_assign_pointer(p, v) do { smp_wmb(); WRITE_ONCE(p, v); } while (0)
#define RCU_INIT_POINTER(p, v) ((p) = (v))
#define RCU_POINTER_INITIALIZER(p, v) .p = (v)
#define rcu_replace_pointer(p, v, c) ({ __typeof__(p) _o = (p); rcu_assign_pointer(p, v); _o; })
#define unrcu_pointer(p) (p)
#define synchronize_rcu() barrier()
#define synchronize_rcu_expedited() barrier()
#define rcu_barrier() barrier()
#define call_rcu(h, f) (f)(h)
#define kfree_rcu(p, f) kfree(p)
#define kfree_rcu_mightsleep(p) kfree(p)
#define kvfree_rcu(p, ...) kvfree(p)
#define rcu_pointer_handoff(p) (p)
#define RCU_LOCKDEP_WARN(c, s) do { } while (0)
#define list_for_each_entry_rcu(p, h, m, ...) list_for_each_entry(p, h, m)
#define list_add_rcu(n, h) list_add(n, h)
#define list_add_tail_rcu(n, h) list_add_tail(n, h)
/* as Linux: a reader standing on the removed entry still finds its next */
static inline void list_del_rcu(struct list_head *e)
{
	e->next->prev = e->prev;
	e->prev->next = e->next;
	e->prev = NULL;
}
#define list_first_or_null_rcu(p, t, m) list_first_entry_or_null(p, t, m)
struct srcu_struct { int dummy; };
#define DEFINE_STATIC_SRCU(n) static struct srcu_struct n
#define init_srcu_struct(s) 0
#define cleanup_srcu_struct(s) do { } while (0)
#define srcu_read_lock(s) 0
#define srcu_read_unlock(s, i) do { (void)(i); } while (0)
#define synchronize_srcu(s) barrier()
#define srcu_dereference(p, s) READ_ONCE(p)

/* ---- wound/wait mutexes (one thread at a time: no wounds, no waits) -------- */

struct ww_class { const char *name; atomic_long_t stamp; };
struct ww_acquire_ctx { struct ww_class *ww_class; unsigned long stamp; unsigned int acquired; };
struct ww_mutex { struct mutex base; struct ww_acquire_ctx *ctx; };
#define DEFINE_WW_CLASS(n) struct ww_class n = { .name = #n }
#define DEFINE_WD_CLASS(n) DEFINE_WW_CLASS(n)
#define DEFINE_WW_MUTEX(m, c) struct ww_mutex m = { .base = { __SPIN_LOCK_UNLOCKED(m), NULL }, .ctx = NULL }
static inline void ww_mutex_init(struct ww_mutex *l, struct ww_class *c) { (void)c; mutex_init(&l->base); l->ctx = NULL; }
static inline void ww_mutex_destroy(struct ww_mutex *l) { (void)l; }
static inline bool ww_mutex_is_locked(struct ww_mutex *l) { return mutex_is_locked(&l->base); }
static inline void ww_acquire_init(struct ww_acquire_ctx *c, struct ww_class *wc)
{
	c->ww_class = wc;
	c->stamp = (unsigned long)atomic_long_inc_return(&wc->stamp);
	c->acquired = 0;
}
static inline void ww_acquire_done(struct ww_acquire_ctx *c) { (void)c; }
static inline void ww_acquire_fini(struct ww_acquire_ctx *c) { (void)c; }
int lkpi_ww_mutex_lock(struct ww_mutex *l, struct ww_acquire_ctx *c);
#define ww_mutex_lock(l, c) lkpi_ww_mutex_lock(l, c)
#define ww_mutex_lock_interruptible(l, c) lkpi_ww_mutex_lock(l, c)
#define ww_mutex_lock_slow(l, c) ((void)lkpi_ww_mutex_lock(l, c))
#define ww_mutex_lock_slow_interruptible(l, c) lkpi_ww_mutex_lock(l, c)
int ww_mutex_trylock(struct ww_mutex *l, struct ww_acquire_ctx *c);
void ww_mutex_unlock(struct ww_mutex *l);

/* ---- scoped guards (include/linux/cleanup.h) -------------------------------- */

#define __cleanup(f) __attribute__((cleanup(f)))
#define DEFINE_CLASS(_name, _type, _exit, _init, _init_args...) \
typedef _type class_##_name##_t; \
static inline void class_##_name##_destructor(_type *p) { _type _T = *p; _exit; } \
static inline _type class_##_name##_constructor(_init_args) { _type t = _init; return t; }
#define EXTEND_CLASS(_name, ext, _init, _init_args...) \
typedef class_##_name##_t class_##_name##ext##_t; \
static inline void class_##_name##ext##_destructor(class_##_name##_t *p) { class_##_name##_destructor(p); } \
static inline class_##_name##_t class_##_name##ext##_constructor(_init_args) { class_##_name##_t t = _init; return t; }
#define CLASS(_name, var) class_##_name##_t var __cleanup(class_##_name##_destructor) = class_##_name##_constructor
#define __DEFINE_CLASS_IS_CONDITIONAL(_name, _is_cond) static __maybe_unused const bool class_##_name##_is_conditional = _is_cond
#define __guard_ptr(_name) class_##_name##_lock_ptr
#define __is_cond_ptr(_name) class_##_name##_is_conditional
#define DEFINE_GUARD(_name, _type, _lock, _unlock) \
	__DEFINE_CLASS_IS_CONDITIONAL(_name, false); \
	DEFINE_CLASS(_name, _type, if (_T) { _unlock; }, ({ _lock; _T; }), _type _T); \
	static inline void *class_##_name##_lock_ptr(class_##_name##_t *_T) { return (void *)(unsigned long)*_T; }
/* (an optional last argument says when _RET, what the lock call returned, is good) */
#define __lkpi_guard_first(a, ...) a
#define DEFINE_GUARD_COND(_name, _ext, _condlock, ...) \
	__DEFINE_CLASS_IS_CONDITIONAL(_name##_ext, true); \
	EXTEND_CLASS(_name, _ext, ({ void *_t = _T; if (_T) { __typeof__(_condlock) _RET = (_condlock); \
		     if (!(__lkpi_guard_first(__VA_ARGS__ __VA_OPT__(,) _RET))) _t = NULL; } _t; }), class_##_name##_t _T) \
	static inline void *class_##_name##_ext##_lock_ptr(class_##_name##_t *_T) { return class_##_name##_lock_ptr(_T); }
#define __UNIQUE_ID(p) __PASTE(__UNIQUE_ID_##p, __COUNTER__)
#define __PASTE(a, b) ___PASTE(a, b)
#define ___PASTE(a, b) a##b
#define guard(_name) CLASS(_name, __UNIQUE_ID(guard))
#define ACQUIRE(_name, _var) CLASS(_name, _var)
#define ACQUIRE_ERR(_name, _var) (__guard_ptr(_name)(_var) ? 0 : -EINTR)
#define __scoped_guard(_name, _label, args...) \
	for (CLASS(_name, scope)(args); __guard_ptr(_name)(&scope) || !__is_cond_ptr(_name); \
	     ({ goto _label; })) \
		if (0) { \
_label: \
			break; \
		} else
#define scoped_guard(_name, args...) __scoped_guard(_name, __UNIQUE_ID(label), args)
#define scoped_cond_guard(_name, _fail, args...) \
	for (CLASS(_name, scope)(args); true; ({ goto __UNIQUE_ID(label); })) \
		if (!__guard_ptr(_name)(&scope)) { _fail; } else
typedef struct { void *lock; } lkpi_lock_guard_t;
#define __DEFINE_UNLOCK_GUARD(_name, _type, _unlock, ...) \
typedef struct { _type *lock; __VA_ARGS__; } class_##_name##_t; \
static inline void class_##_name##_destructor(class_##_name##_t *_T) { if (_T->lock) { _unlock; } } \
static inline void *class_##_name##_lock_ptr(class_##_name##_t *_T) { return (void *)_T->lock; }
#define __DEFINE_LOCK_GUARD_1(_name, _type, _lock) \
static inline class_##_name##_t class_##_name##_constructor(_type *l) \
{ class_##_name##_t _t = { .lock = l }, *_T = &_t; _lock; return _t; }
#define __DEFINE_LOCK_GUARD_0(_name, _lock) \
static inline class_##_name##_t class_##_name##_constructor(void) \
{ class_##_name##_t _t = { .lock = (void *)1 }, *_T __maybe_unused = &_t; _lock; return _t; }
#define DEFINE_LOCK_GUARD_1(_name, _type, _lock, _unlock, ...) \
__DEFINE_CLASS_IS_CONDITIONAL(_name, false); \
__DEFINE_UNLOCK_GUARD(_name, _type, _unlock, __VA_ARGS__) \
__DEFINE_LOCK_GUARD_1(_name, _type, _lock)
#define DEFINE_LOCK_GUARD_0(_name, _lock, _unlock, ...) \
__DEFINE_CLASS_IS_CONDITIONAL(_name, false); \
__DEFINE_UNLOCK_GUARD(_name, void, _unlock, __VA_ARGS__) \
__DEFINE_LOCK_GUARD_0(_name, _lock)

DEFINE_GUARD(mutex, struct mutex *, mutex_lock(_T), mutex_unlock(_T))
DEFINE_GUARD_COND(mutex, _try, mutex_trylock(_T))
DEFINE_GUARD_COND(mutex, _intr, mutex_lock_interruptible(_T) == 0)
DEFINE_LOCK_GUARD_1(spinlock, spinlock_t, spin_lock(_T->lock), spin_unlock(_T->lock))
DEFINE_LOCK_GUARD_1(spinlock_irq, spinlock_t, spin_lock_irq(_T->lock), spin_unlock_irq(_T->lock))
DEFINE_LOCK_GUARD_1(spinlock_irqsave, spinlock_t, spin_lock_irqsave(_T->lock, _T->flags),
		    spin_unlock_irqrestore(_T->lock, _T->flags), unsigned long flags)
DEFINE_LOCK_GUARD_1(raw_spinlock_irqsave, raw_spinlock_t, raw_spin_lock_irqsave(_T->lock, _T->flags),
		    raw_spin_unlock_irqrestore(_T->lock, _T->flags), unsigned long flags)
DEFINE_LOCK_GUARD_0(rcu, rcu_read_lock(), rcu_read_unlock())
DEFINE_LOCK_GUARD_0(preempt, preempt_disable(), preempt_enable())
DEFINE_LOCK_GUARD_0(irq, local_irq_disable(), local_irq_enable())
DEFINE_GUARD(rwsem_read, struct rw_semaphore *, down_read(_T), up_read(_T))
DEFINE_GUARD(rwsem_write, struct rw_semaphore *, down_write(_T), up_write(_T))

/* ---- IDR, IDA and the XArray subset ----------------------------------------
 * An XArray here is a sorted array of (index, entry) pairs: DRM keeps a few
 * hundred objects at most. IDR and IDA are built on it as in Linux. */

struct lkpi_xa_slot { unsigned long index; void *entry; };
struct xarray {
	spinlock_t xa_lock;
	unsigned int xa_flags;
	unsigned int count, size;
	struct lkpi_xa_slot *slots;
	unsigned long next;                      /* xa_alloc_cyclic */
};
struct xa_limit { u32 max, min; };
#define XA_LIMIT(_min, _max) (struct xa_limit) { .min = (_min), .max = (_max) }
#define xa_limit_32b XA_LIMIT(0, UINT_MAX)
#define xa_limit_31b XA_LIMIT(0, INT_MAX)
#define xa_limit_16b XA_LIMIT(0, USHRT_MAX)
#define XA_FLAGS_LOCK_IRQ 1u
#define XA_FLAGS_LOCK_BH 2u
#define XA_FLAGS_TRACK_FREE 4u
#define XA_FLAGS_ZERO_BUSY 8u
#define XA_FLAGS_ALLOC_WRAPPED 16u
#define XA_FLAGS_ALLOC (XA_FLAGS_TRACK_FREE)
#define XA_FLAGS_ALLOC1 (XA_FLAGS_TRACK_FREE | XA_FLAGS_ZERO_BUSY)
/* marks (xa_find filters): LKPI keeps none; XA_PRESENT is any entry,
 * XA_FREE_MARK the free indices of an allocating array */
typedef unsigned int xa_mark_t;
#define XA_MARK_0 0U
#define XA_MARK_1 1U
#define XA_MARK_2 2U
#define XA_PRESENT 8U
#define XA_FREE_MARK XA_MARK_0
#define XA_ZERO_ENTRY ((void *)0x406)
#define XA_ERROR(e) ((void *)(((unsigned long)(e) << 2) | 2UL))
#define XA_STATE(n, a, i) struct { struct xarray *xa; unsigned long xa_index; } n = { a, i }
#define XARRAY_INIT(n, f) { .xa_lock = __SPIN_LOCK_UNLOCKED(n.xa_lock), .xa_flags = (f) }
#define DEFINE_XARRAY_FLAGS(n, f) struct xarray n = XARRAY_INIT(n, f)
#define DEFINE_XARRAY(n) DEFINE_XARRAY_FLAGS(n, 0)
#define DEFINE_XARRAY_ALLOC(n) DEFINE_XARRAY_FLAGS(n, XA_FLAGS_ALLOC)
#define DEFINE_XARRAY_ALLOC1(n) DEFINE_XARRAY_FLAGS(n, XA_FLAGS_ALLOC1)
static inline bool xa_is_err(const void *e) { return ((unsigned long)e & 3) == 2 && (long)e > -(MAX_ERRNO << 2) - 2 && (long)e < 0; }
static inline int xa_err(void *e) { return xa_is_err(e) ? (long)e >> 2 : 0; }
static inline bool xa_is_value(const void *e) { return (unsigned long)e & 1; }
static inline void *xa_mk_value(unsigned long v) { return (void *)((v << 1) | 1); }
static inline unsigned long xa_to_value(const void *e) { return (unsigned long)e >> 1; }
static inline bool xa_is_zero(const void *e) { return e == XA_ZERO_ENTRY; }
#define xa_lock(xa) spin_lock(&(xa)->xa_lock)
#define xa_unlock(xa) spin_unlock(&(xa)->xa_lock)
#define xa_lock_irq(xa) spin_lock_irq(&(xa)->xa_lock)
#define xa_unlock_irq(xa) spin_unlock_irq(&(xa)->xa_lock)
#define xa_lock_irqsave(xa, f) spin_lock_irqsave(&(xa)->xa_lock, f)
#define xa_unlock_irqrestore(xa, f) spin_unlock_irqrestore(&(xa)->xa_lock, f)
#define xa_lock_bh(xa) xa_lock(xa)
#define xa_unlock_bh(xa) xa_unlock(xa)
void xa_init_flags(struct xarray *xa, gfp_t flags);
#define xa_init(xa) xa_init_flags(xa, 0)
void xa_destroy(struct xarray *xa);
static inline bool xa_empty(const struct xarray *xa) { return xa->count == 0; }
void *xa_load(struct xarray *xa, unsigned long index);
void *xa_store(struct xarray *xa, unsigned long index, void *entry, gfp_t gfp);
void *xa_erase(struct xarray *xa, unsigned long index);
void *xa_cmpxchg(struct xarray *xa, unsigned long index, void *old, void *entry, gfp_t gfp);
int xa_insert(struct xarray *xa, unsigned long index, void *entry, gfp_t gfp);
int xa_alloc(struct xarray *xa, u32 *id, void *entry, struct xa_limit limit, gfp_t gfp);
int xa_alloc_cyclic(struct xarray *xa, u32 *id, void *entry, struct xa_limit limit, u32 *next, gfp_t gfp);
int xa_reserve(struct xarray *xa, unsigned long index, gfp_t gfp);
void *xa_find(struct xarray *xa, unsigned long *index, unsigned long max, unsigned int filter);
void *xa_find_after(struct xarray *xa, unsigned long *index, unsigned long max, unsigned int filter);
#define __xa_store xa_store
#define __xa_erase xa_erase
#define __xa_alloc xa_alloc
#define __xa_alloc_cyclic xa_alloc_cyclic
#define __xa_insert xa_insert
#define __xa_cmpxchg xa_cmpxchg
#define xa_store_irq xa_store
#define xa_erase_irq xa_erase
#define xa_insert_irq xa_insert
#define xa_alloc_irq xa_alloc
#define xa_store_bh xa_store
#define xa_erase_bh xa_erase
#define xa_release(xa, i) xa_cmpxchg(xa, i, XA_ZERO_ENTRY, NULL, 0)
#define XA_PRESENT_FILTER 0
#define xa_for_each_range(xa, index, entry, start, last) \
	for (index = start, entry = xa_find(xa, &index, last, XA_PRESENT_FILTER); entry; \
	     entry = xa_find_after(xa, &index, last, XA_PRESENT_FILTER))
#define xa_for_each_start(xa, index, entry, start) xa_for_each_range(xa, index, entry, start, ULONG_MAX)
#define xa_for_each(xa, index, entry) xa_for_each_start(xa, index, entry, 0)
#define xa_for_each_marked(xa, index, entry, filter) xa_for_each(xa, index, entry)
#define xa_set_mark(xa, i, m) do { } while (0)
#define xa_clear_mark(xa, i, m) do { } while (0)
#define xa_get_mark(xa, i, m) false

struct idr { struct xarray idr_rt; unsigned int idr_base; unsigned int idr_next; };
#define IDR_INIT_BASE(n, base) { .idr_rt = XARRAY_INIT(n.idr_rt, XA_FLAGS_ALLOC), .idr_base = (base), .idr_next = 0 }
#define IDR_INIT(n) IDR_INIT_BASE(n, 0)
#define DEFINE_IDR(n) struct idr n = IDR_INIT(n)
static inline void idr_init_base(struct idr *idr, int base) { xa_init_flags(&idr->idr_rt, XA_FLAGS_ALLOC); idr->idr_base = base; idr->idr_next = 0; }
static inline void idr_init(struct idr *idr) { idr_init_base(idr, 0); }
#define idr_destroy(idr) xa_destroy(&(idr)->idr_rt)
int idr_alloc(struct idr *idr, void *ptr, int start, int end, gfp_t gfp);
int idr_alloc_cyclic(struct idr *idr, void *ptr, int start, int end, gfp_t gfp);
int idr_alloc_u32(struct idr *idr, void *ptr, u32 *id, unsigned long max, gfp_t gfp);
#define idr_find(idr, id) xa_load(&(idr)->idr_rt, (unsigned long)(id))
#define idr_remove(idr, id) xa_erase(&(idr)->idr_rt, (unsigned long)(id))
void *idr_replace(struct idr *idr, void *ptr, unsigned long id);
#define idr_is_empty(idr) xa_empty(&(idr)->idr_rt)
#define idr_preload(gfp) do { } while (0)
#define idr_preload_end() do { } while (0)
void *idr_get_next(struct idr *idr, int *nextid);
void *idr_get_next_ul(struct idr *idr, unsigned long *nextid);
int idr_for_each(const struct idr *idr, int (*fn)(int id, void *p, void *data), void *data);
#define idr_for_each_entry(idr, entry, id) \
	for (id = 0; ((entry) = idr_get_next(idr, &(id))) != NULL; id += 1U)
#define idr_for_each_entry_ul(idr, entry, tmp, id) \
	for (tmp = 0, id = 0; ((entry) = idr_get_next_ul(idr, &(id))) != NULL; id += 1)
#define idr_for_each_entry_continue(idr, entry, id) \
	for ((entry) = idr_get_next((idr), &(id)); entry; ++id, (entry) = idr_get_next((idr), &(id)))

struct ida { struct xarray xa; };
#define IDA_INIT(n) { .xa = XARRAY_INIT(n.xa, XA_FLAGS_ALLOC) }
#define DEFINE_IDA(n) struct ida n = IDA_INIT(n)
static inline void ida_init(struct ida *ida) { xa_init_flags(&ida->xa, XA_FLAGS_ALLOC); }
#define ida_destroy(ida) xa_destroy(&(ida)->xa)
int ida_alloc_range(struct ida *ida, unsigned int min, unsigned int max, gfp_t gfp);
#define ida_alloc(ida, gfp) ida_alloc_range(ida, 0, ~0U, gfp)
#define ida_alloc_min(ida, min, gfp) ida_alloc_range(ida, min, ~0U, gfp)
#define ida_alloc_max(ida, max, gfp) ida_alloc_range(ida, 0, max, gfp)
#define ida_free(ida, id) ((void)xa_erase(&(ida)->xa, (unsigned long)(id)))
#define ida_is_empty(ida) xa_empty(&(ida)->xa)
#define ida_simple_get(ida, s, e, gfp) ida_alloc_range(ida, s, (e) ? (e) - 1 : ~0U, gfp)
#define ida_simple_remove(ida, id) ida_free(ida, id)

/* ---- lists beyond LKPI.H (include/linux/list.h) ---------------------------- */

#define list_last_entry(p, t, m) list_entry((p)->prev, t, m)
#define list_first_entry_or_null(p, t, m) ({ struct list_head *_h = (p), *_n = READ_ONCE(_h->next); \
	_n != _h ? list_entry(_n, t, m) : NULL; })
#define list_last_entry_or_null(p, t, m) ({ struct list_head *_h = (p), *_n = READ_ONCE(_h->prev); \
	_n != _h ? list_entry(_n, t, m) : NULL; })
#define list_next_entry(p, m) list_entry((p)->m.next, __typeof__(*(p)), m)
#define list_prev_entry(p, m) list_entry((p)->m.prev, __typeof__(*(p)), m)
#define list_entry_is_head(p, h, m) (&(p)->m == (h))
#define list_next_entry_circular(p, h, m) \
	(list_is_last(&(p)->m, h) ? list_first_entry(h, __typeof__(*(p)), m) : list_next_entry(p, m))
#define list_prev_entry_circular(p, h, m) \
	(list_is_first(&(p)->m, h) ? list_last_entry(h, __typeof__(*(p)), m) : list_prev_entry(p, m))
#define list_for_each_prev(p, h) for (p = (h)->prev; p != (h); p = p->prev)
#define list_for_each_prev_safe(p, n, h) for (p = (h)->prev, n = p->prev; p != (h); p = n, n = p->prev)
#define list_for_each_continue(p, h) for (p = p->next; p != (h); p = p->next)
#define list_for_each_entry_reverse(p, h, m) \
	for (p = list_last_entry(h, __typeof__(*p), m); !list_entry_is_head(p, h, m); p = list_prev_entry(p, m))
#define list_prepare_entry(p, h, m) ((p) ? : list_entry(h, __typeof__(*p), m))
#define list_for_each_entry_continue(p, h, m) \
	for (p = list_next_entry(p, m); !list_entry_is_head(p, h, m); p = list_next_entry(p, m))
#define list_for_each_entry_continue_reverse(p, h, m) \
	for (p = list_prev_entry(p, m); !list_entry_is_head(p, h, m); p = list_prev_entry(p, m))
#define list_for_each_entry_from(p, h, m) for (; !list_entry_is_head(p, h, m); p = list_next_entry(p, m))
#define list_for_each_entry_from_reverse(p, h, m) for (; !list_entry_is_head(p, h, m); p = list_prev_entry(p, m))
#define list_for_each_entry_safe_continue(p, n, h, m) \
	for (p = list_next_entry(p, m), n = list_next_entry(p, m); !list_entry_is_head(p, h, m); \
	     p = n, n = list_next_entry(n, m))
#define list_for_each_entry_safe_from(p, n, h, m) \
	for (n = list_next_entry(p, m); !list_entry_is_head(p, h, m); p = n, n = list_next_entry(n, m))
#define list_for_each_entry_safe_reverse(p, n, h, m) \
	for (p = list_last_entry(h, __typeof__(*p), m), n = list_prev_entry(p, m); \
	     !list_entry_is_head(p, h, m); p = n, n = list_prev_entry(n, m))
#define list_safe_reset_next(p, n, m) (n = list_next_entry(p, m))
static inline int list_is_head(const struct list_head *l, const struct list_head *h) { return l == h; }
static inline int list_is_first(const struct list_head *l, const struct list_head *h) { return l->prev == h; }
static inline int list_is_last(const struct list_head *l, const struct list_head *h) { return l->next == h; }
static inline int list_is_singular(const struct list_head *h) { return !list_empty(h) && h->next == h->prev; }
static inline int list_empty_careful(const struct list_head *h) { return h->next == h && h->prev == h; }
static inline void __list_del(struct list_head *p, struct list_head *n) { n->prev = p; WRITE_ONCE(p->next, n); }
static inline void __list_del_entry(struct list_head *e) { __list_del(e->prev, e->next); }
#define list_del_init_careful(e) list_del_init(e)
static inline void list_move(struct list_head *l, struct list_head *h) { __list_del_entry(l); list_add(l, h); }
static inline void list_move_tail(struct list_head *l, struct list_head *h) { __list_del_entry(l); list_add_tail(l, h); }
static inline void list_bulk_move_tail(struct list_head *h, struct list_head *first, struct list_head *last)
{
	first->prev->next = last->next;
	last->next->prev = first->prev;
	h->prev->next = first;
	first->prev = h->prev;
	last->next = h;
	h->prev = last;
}
static inline void list_replace(struct list_head *o, struct list_head *n)
{ n->next = o->next; n->next->prev = n; n->prev = o->prev; n->prev->next = n; }
static inline void list_replace_init(struct list_head *o, struct list_head *n) { list_replace(o, n); INIT_LIST_HEAD(o); }
static inline void list_swap(struct list_head *e1, struct list_head *e2)
{
	struct list_head *pos = e2->prev;

	list_del(e2);
	list_replace(e1, e2);
	if (pos == e1)
		pos = e2;
	list_add(e1, pos);
}
static inline void list_rotate_left(struct list_head *h) { if (!list_empty(h)) list_move_tail(h->next, h); }
static inline void list_rotate_to_front(struct list_head *l, struct list_head *h) { list_move_tail(h, l); }
static inline void __list_splice(const struct list_head *l, struct list_head *p, struct list_head *n)
{
	struct list_head *first = l->next, *last = l->prev;

	first->prev = p;
	p->next = first;
	last->next = n;
	n->prev = last;
}
static inline void list_splice(const struct list_head *l, struct list_head *h) { if (!list_empty(l)) __list_splice(l, h, h->next); }
static inline void list_splice_tail(struct list_head *l, struct list_head *h) { if (!list_empty(l)) __list_splice(l, h->prev, h); }
static inline void list_splice_init(struct list_head *l, struct list_head *h)
{ if (!list_empty(l)) { __list_splice(l, h, h->next); INIT_LIST_HEAD(l); } }
static inline void list_splice_tail_init(struct list_head *l, struct list_head *h)
{ if (!list_empty(l)) { __list_splice(l, h->prev, h); INIT_LIST_HEAD(l); } }
static inline void __list_cut_position(struct list_head *l, struct list_head *h, struct list_head *e)
{
	struct list_head *nf = e->next;

	l->next = h->next;
	l->next->prev = l;
	l->prev = e;
	e->next = l;
	h->next = nf;
	nf->prev = h;
}
static inline void list_cut_position(struct list_head *l, struct list_head *h, struct list_head *e)
{
	if (list_empty(h) || (list_is_singular(h) && (h->next != e && h != e)))
		return;
	if (e == h)
		INIT_LIST_HEAD(l);
	else
		__list_cut_position(l, h, e);
}
static inline void list_cut_before(struct list_head *l, struct list_head *h, struct list_head *e)
{
	if (h->next == e) {
		INIT_LIST_HEAD(l);
		return;
	}
	l->next = h->next;
	l->next->prev = l;
	l->prev = e->prev;
	l->prev->next = l;
	h->next = e;
	e->prev = h;
}
static inline size_t list_count_nodes(struct list_head *h)
{
	struct list_head *p;
	size_t n = 0;

	list_for_each(p, h)
		n++;
	return n;
}
#define HLIST_HEAD_INIT { .first = NULL }
#define HLIST_HEAD(n) struct hlist_head n = { .first = NULL }
#define INIT_HLIST_HEAD(p) ((p)->first = NULL)
static inline void INIT_HLIST_NODE(struct hlist_node *h) { h->next = NULL; h->pprev = NULL; }
static inline int hlist_unhashed(const struct hlist_node *h) { return !h->pprev; }
static inline int hlist_empty(const struct hlist_head *h) { return !READ_ONCE(h->first); }
static inline void __hlist_del(struct hlist_node *n)
{
	struct hlist_node *next = n->next, **pprev = n->pprev;

	WRITE_ONCE(*pprev, next);
	if (next)
		next->pprev = pprev;
}
static inline void hlist_del(struct hlist_node *n) { __hlist_del(n); n->next = NULL; n->pprev = NULL; }
static inline void hlist_del_init(struct hlist_node *n) { if (!hlist_unhashed(n)) { __hlist_del(n); INIT_HLIST_NODE(n); } }
static inline void hlist_add_head(struct hlist_node *n, struct hlist_head *h)
{
	struct hlist_node *first = h->first;

	n->next = first;
	if (first)
		first->pprev = &n->next;
	h->first = n;
	n->pprev = &h->first;
}
static inline void hlist_add_before(struct hlist_node *n, struct hlist_node *next)
{ n->pprev = next->pprev; n->next = next; next->pprev = &n->next; *(n->pprev) = n; }
static inline void hlist_add_behind(struct hlist_node *n, struct hlist_node *prev)
{ n->next = prev->next; prev->next = n; n->pprev = &prev->next; if (n->next) n->next->pprev = &n->next; }
#define hlist_entry(p, t, m) container_of(p, t, m)
#define hlist_entry_safe(p, t, m) ({ __typeof__(p) ____p = (p); ____p ? hlist_entry(____p, t, m) : NULL; })
#define hlist_for_each(p, h) for (p = (h)->first; p; p = p->next)
#define hlist_for_each_safe(p, n, h) for (p = (h)->first; p && ({ n = p->next; 1; }); p = n)
#define hlist_for_each_entry(p, h, m) \
	for (p = hlist_entry_safe((h)->first, __typeof__(*(p)), m); p; p = hlist_entry_safe((p)->m.next, __typeof__(*(p)), m))
#define hlist_for_each_entry_safe(p, n, h, m) \
	for (p = hlist_entry_safe((h)->first, __typeof__(*p), m); p && ({ n = p->m.next; 1; }); \
	     p = hlist_entry_safe(n, __typeof__(*p), m))
#define hlist_add_head_rcu(n, h) hlist_add_head(n, h)
#define hlist_del_rcu(n) do { __hlist_del(n); (n)->pprev = NULL; } while (0)   /* next stays */
#define hlist_del_init_rcu(n) hlist_del_init(n)
#define hlist_for_each_entry_rcu(p, h, m, ...) hlist_for_each_entry(p, h, m)
#define list_for_each_entry_srcu(p, h, m, c) list_for_each_entry(p, h, m)
#define list_replace_rcu(o, n) list_replace(o, n)
#define list_splice_init_rcu(l, h, s) list_splice_init(l, h)

/* ---- lock-less lists (include/linux/llist.h; one CPU: plain updates) -------- */

struct llist_head { struct llist_node *first; };
struct llist_node { struct llist_node *next; };
#define LLIST_HEAD_INIT(n) { NULL }
#define LLIST_HEAD(n) struct llist_head n = LLIST_HEAD_INIT(n)
static inline void init_llist_head(struct llist_head *l) { l->first = NULL; }
static inline void init_llist_node(struct llist_node *n) { n->next = n; }
static inline bool llist_on_list(const struct llist_node *n) { return n->next != n; }
#define llist_entry(p, t, m) container_of(p, t, m)
#define member_address_is_nonnull(p, m) ((uintptr_t)(p) + offsetof(__typeof__(*(p)), m) != 0)
#define llist_for_each(p, n) for ((p) = (n); p; (p) = (p)->next)
#define llist_for_each_safe(p, n, node) for ((p) = (node); (p) && ((n) = (p)->next, true); (p) = (n))
#define llist_for_each_entry(p, node, m) \
	for ((p) = llist_entry((node), __typeof__(*(p)), m); member_address_is_nonnull(p, m); \
	     (p) = llist_entry((p)->m.next, __typeof__(*(p)), m))
#define llist_for_each_entry_safe(p, n, node, m) \
	for (p = llist_entry((node), __typeof__(*p), m); member_address_is_nonnull(p, m) && \
	     (n = llist_entry(p->m.next, __typeof__(*n), m), true); p = n)
static inline bool llist_empty(const struct llist_head *h) { return READ_ONCE(h->first) == NULL; }
static inline struct llist_node *llist_next(struct llist_node *n) { return n->next; }
static inline bool llist_add_batch(struct llist_node *nf, struct llist_node *nl, struct llist_head *h)
{
	unsigned long f = lkpi_irq_save();
	struct llist_node *first = h->first;

	nl->next = first;
	h->first = nf;
	lkpi_irq_restore(f);
	return first == NULL;
}
#define __llist_add_batch llist_add_batch
static inline bool llist_add(struct llist_node *n, struct llist_head *h) { return llist_add_batch(n, n, h); }
#define __llist_add llist_add
static inline struct llist_node *llist_del_all(struct llist_head *h)
{
	unsigned long f = lkpi_irq_save();
	struct llist_node *n = h->first;

	h->first = NULL;
	lkpi_irq_restore(f);
	return n;
}
#define __llist_del_all llist_del_all
static inline struct llist_node *llist_del_first(struct llist_head *h)
{
	unsigned long f = lkpi_irq_save();
	struct llist_node *n = h->first;

	if (n)
		h->first = n->next;
	lkpi_irq_restore(f);
	return n;
}
static inline struct llist_node *llist_del_first_init(struct llist_head *h)
{
	struct llist_node *n = llist_del_first(h);

	if (n)
		init_llist_node(n);
	return n;
}
static inline struct llist_node *llist_reverse_order(struct llist_node *h)
{
	struct llist_node *n = NULL;

	while (h) {
		struct llist_node *t = h;

		h = h->next;
		t->next = n;
		n = t;
	}
	return n;
}

/* ---- tracepoints: no tracing, the trace_* calls compile to nothing --------- */

#define PARAMS(args...) args
#define TP_PROTO(args...) args
#define TP_ARGS(args...) args
#define TP_CONDITION(args...) args
#define TP_STRUCT__entry(args...)
#define TP_fast_assign(args...)
#define TP_printk(fmt, args...)
#define TRACE_EVENT(name, proto, args, tstruct, assign, print) \
	static inline void trace_##name(proto) { } \
	static inline bool trace_##name##_enabled(void) { return false; }
#define TRACE_EVENT_CONDITION(name, proto, args, cond, tstruct, assign, print) \
	TRACE_EVENT(name, PARAMS(proto), PARAMS(args), tstruct, assign, print)
#define DECLARE_EVENT_CLASS(name, proto, args, tstruct, assign, print)
#define DEFINE_EVENT(template, name, proto, args) \
	static inline void trace_##name(proto) { } \
	static inline bool trace_##name##_enabled(void) { return false; }
#define DEFINE_EVENT_PRINT(template, name, proto, args, print) DEFINE_EVENT(template, name, PARAMS(proto), PARAMS(args))
#define DEFINE_EVENT_CONDITION(template, name, proto, args, cond) DEFINE_EVENT(template, name, PARAMS(proto), PARAMS(args))
#define DECLARE_TRACE(name, proto, args) DEFINE_EVENT(, name, PARAMS(proto), PARAMS(args))
#define TRACE_DEFINE_ENUM(e)
#define TRACE_DEFINE_SIZEOF(t)
#define __field(t, n)
#define __array(t, n, s)
#define __string(n, s)
#define __assign_str(n, ...) do { } while (0)
#define __get_str(n) ""
#define __entry ((void *)0)
#define __print_flags(...) ""
#define __print_symbolic(...) ""
#define trace_seq_printf(...) do { } while (0)
#define EXPORT_TRACEPOINT_SYMBOL(n)
#define EXPORT_TRACEPOINT_SYMBOL_GPL(n)

/* ---- time ------------------------------------------------------------------- */

#define KTIME_MAX ((s64)~((u64)1 << 63))
#define KTIME_SEC_MAX (KTIME_MAX / NSEC_PER_SEC)
#define ktime_set(s, ns) ((ktime_t)(s) * NSEC_PER_SEC + (ns))
#define ns_to_ktime(ns) ((ktime_t)(ns))
#define ms_to_ktime(ms) ((ktime_t)(ms) * 1000000LL)
#define us_to_ktime(us) ((ktime_t)(us) * 1000LL)
#define ktime_to_ns(k) ((s64)(k))
#define ktime_to_ms(k) ((s64)(k) / 1000000LL)
#define ktime_add(a, b) ((a) + (b))
#define ktime_sub(a, b) ((a) - (b))
#define ktime_add_ns(k, n) ((k) + (n))
#define ktime_sub_ns(k, n) ((k) - (n))
#define ktime_add_us(k, u) ((k) + (u) * 1000LL)
#define ktime_add_ms(k, m) ((k) + (m) * 1000000LL)
#define ktime_compare(a, b) ((a) < (b) ? -1 : (a) > (b) ? 1 : 0)
#define ktime_after(a, b) ((a) > (b))
#define ktime_before(a, b) ((a) < (b))
#define ktime_to_timespec64(k) ({ struct timespec64 _t; _t.tv_sec = (k) / NSEC_PER_SEC; _t.tv_nsec = (k) % NSEC_PER_SEC; _t; })
#define ktime_get_raw() ktime_get()
#define ktime_get_mono_fast_ns() ktime_get_ns()
#define ktime_get_raw_ns() ktime_get_ns()
#define ktime_get_real() ktime_get()
#define ktime_get_real_ns() ktime_get_ns()
#define ktime_get_boottime() ktime_get()
#define ktime_get_real_seconds() ((time64_t)(ktime_get_ns() / NSEC_PER_SEC))
#define ktime_get_seconds() ((time64_t)(ktime_get_ns() / NSEC_PER_SEC))
#define ktime_mono_to_real(k) (k)
#define ktime_divns(k, d) ((s64)(k) / (s64)(d))
#define ktime_to_us(k) ((s64)(k) / 1000LL)
struct timespec64 { time64_t tv_sec; long tv_nsec; };
#define timespec64_to_ns(t) ((s64)(t)->tv_sec * NSEC_PER_SEC + (t)->tv_nsec)
#define ns_to_timespec64(ns) ktime_to_timespec64(ns)
#define nsecs_to_jiffies(n) ((unsigned long)((n) / 1000000))
#define nsecs_to_jiffies64(n) ((u64)((n) / 1000000))
#define jiffies_to_nsecs(j) ((u64)(j) * 1000000)
#define jiffies_to_usecs(j) ((unsigned int)(j) * 1000)
#define jiffies_to_ktime(j) ((ktime_t)(j) * 1000000LL)
#define get_jiffies_64() ((u64)jiffies)
#define jiffies_64 ((u64)jiffies)
#define MAX_SCHEDULE_TIMEOUT LONG_MAX
#define MAX_JIFFY_OFFSET ((LONG_MAX >> 1) - 1)
#define round_jiffies_up(j) (j)
#define round_jiffies_up_relative(j) (j)
#define round_jiffies(j) (j)
#define round_jiffies_relative(j) (j)
#define time_in_range(a, b, c) (time_after_eq(a, b) && time_before_eq(a, c))
#define time_is_after_jiffies(a) time_before(jiffies, a)
#define time_is_before_jiffies(a) time_after(jiffies, a)
#define time_after64(a, b) ((s64)((b) - (a)) < 0)
#define time_before64(a, b) time_after64(b, a)
#define NSEC_PER_MSEC 1000000L
#define USEC_PER_NSEC_DIV 1000
#define PSEC_PER_SEC 1000000000000LL
#define FSEC_PER_SEC 1000000000000000LL

/* high-resolution timers: a GWOS timer on the next millisecond tick */
enum hrtimer_restart { HRTIMER_NORESTART, HRTIMER_RESTART };
enum hrtimer_mode {
	HRTIMER_MODE_ABS = 0, HRTIMER_MODE_REL = 1, HRTIMER_MODE_PINNED = 2, HRTIMER_MODE_SOFT = 4,
	HRTIMER_MODE_HARD = 8, HRTIMER_MODE_ABS_PINNED = 2, HRTIMER_MODE_REL_PINNED = 3,
	HRTIMER_MODE_ABS_SOFT = 4, HRTIMER_MODE_REL_SOFT = 5, HRTIMER_MODE_ABS_HARD = 8,
	HRTIMER_MODE_REL_HARD = 9, HRTIMER_MODE_REL_PINNED_HARD = 11
};
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_BOOTTIME 7
struct timerqueue_node { ktime_t expires; };
struct hrtimer {
	enum hrtimer_restart (*function)(struct hrtimer *);
	struct timerqueue_node node;
	int active;
	struct hrtimer *next;           /* LKPI's list of armed timers */
};
/* armed high-resolution timers run when LKPI waits (msleep, wait_event,
 * completions): a periodic timer rearms itself, which a deferred call that
 * runs at once could not do */
void lkpi_hrtimer_poll(void);
struct hrtimer_sleeper { struct hrtimer timer; void *task; };
void hrtimer_setup(struct hrtimer *t, enum hrtimer_restart (*fn)(struct hrtimer *), int clock, enum hrtimer_mode mode);
#define hrtimer_init(t, c, m) hrtimer_setup(t, NULL, c, m)
void hrtimer_start_range_ns(struct hrtimer *t, ktime_t tim, u64 slack, enum hrtimer_mode mode);
#define hrtimer_start(t, tim, mode) hrtimer_start_range_ns(t, tim, 0, mode)
int hrtimer_cancel(struct hrtimer *t);
#define hrtimer_try_to_cancel(t) hrtimer_cancel(t)
u64 hrtimer_forward(struct hrtimer *t, ktime_t now, ktime_t interval);
#define hrtimer_forward_now(t, i) hrtimer_forward(t, ktime_get(), i)
#define hrtimer_get_expires(t) ((t)->node.expires)
#define hrtimer_set_expires(t, e) ((t)->node.expires = (e))
#define hrtimer_get_expires_ns(t) ((t)->node.expires)
#define hrtimer_active(t) ((t)->active)
#define hrtimer_is_queued(t) ((t)->active)
#define hrtimer_callback_running(t) 0
#define hrtimer_get_remaining(t) ((t)->node.expires - ktime_get())
#define hrtimer_cb_get_time(t) ktime_get()
#define hrtimer_setup_sleeper_on_stack(s, c, m) hrtimer_setup(&(s)->timer, NULL, c, m)
#define destroy_hrtimer_on_stack(t) do { } while (0)
#define schedule_hrtimeout(e, m) (udelay(*(e) > 0 ? (unsigned long)(*(e) / 1000) : 0), 0)
#define schedule_hrtimeout_range(e, s, m) schedule_hrtimeout(e, m)
#define usleep_range_state(lo, hi, st) lkpi_usleep(lo)
#define ssleep(s) msleep((s) * 1000)

/* ---- the current task ------------------------------------------------------- */

struct pid;
struct mm_struct;
struct task_struct {
	char comm[TASK_COMM_LEN];
	pid_t pid, tgid;
	unsigned int flags;
	int exit_code;
	struct mm_struct *mm;
	struct task_struct *group_leader;
	void *gw;
	int woken;                      /* a wake-up since the task last set a sleeping state */
};
extern struct task_struct lkpi_task;
struct task_struct *lkpi_current(void);
#define current (lkpi_current())
#define get_current() (lkpi_current())
#define task_pid_nr(t) ((t)->pid)
#define task_tgid_nr(t) ((t)->tgid)
#define task_pid(t) ((struct pid *)NULL)
#define task_tgid(t) ((struct pid *)NULL)
#define pid_nr(p) 0
#define pid_vnr(p) 0
#define get_pid(p) (p)
#define put_pid(p) do { } while (0)
#define get_task_pid(t, x) ((struct pid *)NULL)
#define pid_task(p, x) (&lkpi_task)
#define get_pid_task(p, x) (&lkpi_task)
#define get_task_comm(buf, t) strscpy(buf, (t)->comm, sizeof(buf))
#define get_task_struct(t) (t)
#define put_task_struct(t) do { } while (0)
#define task_is_running(t) 1
#define signal_pending(t) 0
#define fatal_signal_pending(t) 0
#define signal_pending_state(s, t) 0
/* sleeping as Linux: a task sets a sleeping state, checks its condition,
 * then schedule_timeout() returns early once something wakes it */
#define set_current_state(s) do { if ((s) != TASK_RUNNING) current->woken = 0; } while (0)
#define __set_current_state(s) set_current_state(s)
#define TASK_RUNNING 0
#define TASK_INTERRUPTIBLE 1
#define TASK_UNINTERRUPTIBLE 2
#define TASK_KILLABLE 0x100
#define TASK_NORMAL 3
#define PF_KTHREAD 0x00200000
#define PF_MEMALLOC 0x00000800
long lkpi_schedule_timeout(long t);
#define schedule_timeout(t) lkpi_schedule_timeout(t)
#define schedule_timeout_uninterruptible(t) (current->woken = 0, schedule_timeout(t))
#define schedule_timeout_interruptible(t) (current->woken = 0, schedule_timeout(t))
#define schedule_timeout_killable(t) (current->woken = 0, schedule_timeout(t))
#define io_schedule() do { } while (0)
#define io_schedule_timeout(t) schedule_timeout(t)
#define yield() lkpi_yield()
#define sched_set_fifo(t) do { } while (0)
#define sched_set_fifo_low(t) do { } while (0)
#define sched_set_normal(t, n) do { } while (0)
#define memalloc_noreclaim_save() 0u
#define memalloc_noreclaim_restore(f) do { } while (0)
#define memalloc_nofs_save() 0u
#define memalloc_nofs_restore(f) do { } while (0)
#define memalloc_noio_save() 0u
#define memalloc_noio_restore(f) do { } while (0)
#define current_uid() ((kuid_t){ 0 })
#define current_euid() ((kuid_t){ 0 })
#define from_kuid(ns, u) ((u).val)
#define from_kuid_munged(ns, u) ((u).val)
#define make_kuid(ns, u) ((kuid_t){ u })
#define uid_eq(a, b) ((a).val == (b).val)
#define GLOBAL_ROOT_UID ((kuid_t){ 0 })
#define in_group_p(g) 1
#define task_session(t) ((struct pid *)NULL)
#define rlimit(r) (~0UL)

/* ---- misc ------------------------------------------------------------------- */

#define EXPORT_SYMBOL_FOR_TESTS_ONLY(s)
#define EXPORT_SYMBOL_IF_KUNIT(s)
#define VISIBLE_IF_KUNIT static
#define EXPORT_SYMBOL_FOR_MODULES(s, m)
#define EXPORT_SYMBOL_NS(s, ns)
#define MODULE_SOFTDEP(s)
#define MODULE_VERSION(v)
#define module_param_cb(n, o, a, p)
#define param_check_int(n, p)
#define __param_check(n, p, t)
#define kernel_param_lock(m) do { } while (0)
#define kernel_param_unlock(m) do { } while (0)
#define lkpi_noop(...) do { } while (0)
#define trace_printk(...) do { } while (0)
#define tracing_off() do { } while (0)
#define ftrace_dump(m) do { } while (0)
#define add_taint(f, l) do { } while (0)
#define TAINT_WARN 9
#define LOCKDEP_STILL_OK 0
#define panic(...) lkpi_bug(__FILE__, __LINE__)
#define BUG_ON_ONCE(c) BUG_ON(c)
#define WARN_ON_SMP(c) WARN_ON(c)
#define VM_BUG_ON(c) BUG_ON(c)
#define VM_WARN_ON(c) WARN_ON(c)
#define VM_WARN_ON_ONCE(c) ((void)sizeof(!(c)))   /* as Linux without CONFIG_DEBUG_VM */
#define BUILD_BUG() do { } while (0)
#define BUILD_BUG_ON_MSG(c, m) BUILD_BUG_ON(c)
#define BUILD_BUG_ON_NOT_POWER_OF_2(n) BUILD_BUG_ON((n) == 0 || (((n) & ((n) - 1)) != 0))
#define compiletime_assert(c, m) BUILD_BUG_ON(!(c))
#define DO_ONCE_LITE(f, ...) do { static bool _d; if (!_d) { _d = true; f(__VA_ARGS__); } } while (0)
#define DO_ONCE_LITE_IF(c, f, ...) ({ bool _c = !!(c); if (_c) DO_ONCE_LITE(f, ##__VA_ARGS__); _c; })
#define __ONCE_LITE_IF(c) ({ static bool _a; bool _c = !!(c); bool _r = false; if (_c && !_a) { _a = true; _r = true; } _r; })
#define printk_ratelimit() 1
#define __ratelimit(r) 1
struct ratelimit_state { int interval, burst; };
#define DEFINE_RATELIMIT_STATE(n, i, b) struct ratelimit_state n = { i, b }
#define ratelimit_state_init(r, i, b) do { (r)->interval = (i); (r)->burst = (b); } while (0)
#define ratelimit_set_flags(r, f) do { } while (0)
#define DEFAULT_RATELIMIT_INTERVAL 5000
#define DEFAULT_RATELIMIT_BURST 10
#define printk_deferred(...) printk(__VA_ARGS__)
#define vprintk(f, a) lkpi_vprintk(f, a)
int lkpi_vprintk(const char *fmt, va_list ap);
#define print_hex_dump(...) do { } while (0)
#define print_hex_dump_debug(...) do { } while (0)
#define print_hex_dump_bytes(...) do { } while (0)
#define hex_dump_to_buffer(...) 0
#define DUMP_PREFIX_NONE 0
#define DUMP_PREFIX_ADDRESS 1
#define DUMP_PREFIX_OFFSET 2
#define dev_vprintk_emit(l, d, f, a) lkpi_vprintk(f, a)
#define dev_printk_emit(l, d, f, ...) printk(f, ##__VA_ARGS__)
#define _dev_printk(l, d, f, ...) dev_printk(l, d, f, ##__VA_ARGS__)
#define dev_warn_ratelimited dev_warn
#define dev_err_ratelimited dev_err
#define dev_info_ratelimited dev_info
#define dev_dbg_ratelimited dev_dbg
#define pr_info_ratelimited pr_info
#define pr_notice_once pr_notice
#define pr_debug_once pr_debug
#define pr_debug_ratelimited pr_debug
#define dynamic_pr_debug pr_debug
#define DEFINE_DYNAMIC_DEBUG_METADATA(...)
#define DYNAMIC_DEBUG_BRANCH(d) 0
#define DECLARE_DYNDBG_CLASSMAP(...)
#define DYNDBG_CLASSMAP_DEFINE(...)
#define DYNDBG_CLASSMAP_USE(...)
#define DEFINE_STATIC_KEY_FALSE(k) struct static_key_false k = { 0 }
#define DEFINE_STATIC_KEY_TRUE(k) struct static_key_true k = { 1 }
#define DECLARE_STATIC_KEY_FALSE(k) extern struct static_key_false k
struct static_key_false { int enabled; };
struct static_key_true { int enabled; };
#define static_branch_likely(k) ((k)->enabled)
#define static_branch_unlikely(k) ((k)->enabled)
#define static_branch_enable(k) ((k)->enabled = 1)
#define static_branch_disable(k) ((k)->enabled = 0)
#define static_key_enabled(k) ((k)->enabled)

#endif /* GPUWIN_LKPIKRN_H */
