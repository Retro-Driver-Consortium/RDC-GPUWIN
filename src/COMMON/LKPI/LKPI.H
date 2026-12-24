/*
 * GPUWIN LKPI - Linux kernel programming interface subset.
 *
 * Forced into every imported Linux source file (-include LKPI.H). The Linux
 * header names those files include are empty stubs (tools/MKSTUBS.PY), so
 * this header and its parts provide every definition they use. The
 * implementations live in LKPI*.C and call the GWOS backend of the target
 * Windows family.
 *
 * Parts of the macro definitions follow the include/linux headers of Linux 7.3.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPI_H
#define GPUWIN_LKPI_H

#include "LKPICFG.H"

/* ---- compiler -------------------------------------------------------------- */

#define __KERNEL__ 1
#define __LITTLE_ENDIAN 1234
#define __LITTLE_ENDIAN_BITFIELD 1
#define __iomem
#define __user
#define __force
#define __rcu
#define __bitwise
#define __must_check
#define __init
#define __exit
#define __initdata
#define __initconst
#define __exitdata
#define __ref
#define __devinit
#define __devexit
#define __read_mostly
#define __cold
#define __printf(a, b) __attribute__((format(printf, a, b)))
#define __maybe_unused __attribute__((unused))
#define __always_unused __attribute__((unused))
#define __used __attribute__((used))
#define __packed __attribute__((packed))
#define __aligned(x) __attribute__((aligned(x)))
#define __always_inline inline __attribute__((always_inline))
#define noinline __attribute__((noinline))
#define __noreturn __attribute__((noreturn))
#define __weak __attribute__((weak))
#define __section(s) __attribute__((section(s)))
#define __counted_by(m)
#define __nonstring
#define fallthrough __attribute__((fallthrough))
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define barrier() __asm__ __volatile__("" ::: "memory")
#define mb() __sync_synchronize()
#define rmb() __sync_synchronize()
#define wmb() __sync_synchronize()
#define smp_mb() mb()
#define smp_rmb() rmb()
#define smp_wmb() wmb()
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, v) (*(volatile __typeof__(x) *)&(x) = (v))
#define __stringify_1(x) #x
#define __stringify(x) __stringify_1(x)
#define __same_type(a, b) __builtin_types_compatible_p(__typeof__(a), __typeof__(b))
#define BUILD_BUG_ON(c) ((void)sizeof(char[1 - 2 * !!(c)]))
#define BUILD_BUG_ON_ZERO(e) ((int)(sizeof(struct { int : (-!!(e)); })))
#define static_assert(e, ...) _Static_assert(e, #e)
#define __must_be_array(a) 0

/* Kconfig helpers (include/linux/kconfig.h) */
#define __ARG_PLACEHOLDER_1 0,
#define __take_second_arg(__ignored, val, ...) val
#define __is_defined(x) ___is_defined(x)
#define ___is_defined(val) ____is_defined(__ARG_PLACEHOLDER_##val)
#define ____is_defined(arg1_or_junk) __take_second_arg(arg1_or_junk 1, 0)
#define IS_BUILTIN(option) __is_defined(option)
#define IS_MODULE(option) __is_defined(option##_MODULE)
#define IS_ENABLED(option) (IS_BUILTIN(option) || IS_MODULE(option))
#define IS_REACHABLE(option) IS_ENABLED(option)

/* ---- types ------------------------------------------------------------------- */

typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
typedef __INTPTR_TYPE__ intptr_t;
typedef __UINTPTR_TYPE__ uintptr_t;
typedef signed char s8;
typedef unsigned char u8;
typedef signed short s16;
typedef unsigned short u16;
typedef signed int s32;
typedef unsigned int u32;
typedef signed long long s64;
typedef unsigned long long u64;
typedef s8 __s8;
typedef u8 __u8;
typedef s16 __s16;
typedef u16 __u16;
typedef s32 __s32;
typedef u32 __u32;
typedef s64 __s64;
typedef u64 __u64;
typedef u16 __le16;
typedef u32 __le32;
typedef u64 __le64;
typedef u16 __be16;
typedef u32 __be32;
typedef u64 __be64;
typedef s8 int8_t;
typedef u8 uint8_t;
typedef s16 int16_t;
typedef u16 uint16_t;
typedef s32 int32_t;
typedef u32 uint32_t;
typedef s64 int64_t;
typedef u64 uint64_t;
typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef unsigned char unchar;
typedef unsigned short ushort;
typedef unsigned int uint;
typedef unsigned long ulong;
typedef _Bool bool;
#define true 1
#define false 0
typedef long ssize_t;
typedef long long loff_t;
typedef long off_t;
typedef u64 phys_addr_t;
typedef u64 resource_size_t;
typedef u64 dma_addr_t;
typedef unsigned int gfp_t;
typedef int pid_t;
typedef long time64_t;
typedef unsigned short umode_t;
typedef struct { int counter; } atomic_t;
typedef struct { int refs; } refcount_t;
typedef struct pm_message { int event; } pm_message_t;
#define NULL ((void *)0)
#define offsetof(t, m) __builtin_offsetof(t, m)
#if defined(__x86_64__)
#define BITS_PER_LONG 64
#else
#define BITS_PER_LONG 32
#endif
#define BITS_PER_BYTE 8
#define U8_MAX 0xff
#define U16_MAX 0xffff
#define U32_MAX 0xffffffffu
#define S32_MAX 0x7fffffff
#define INT_MAX 0x7fffffff
#define INT_MIN (-INT_MAX - 1)
#define UINT_MAX 0xffffffffu
#define LONG_MAX ((long)(~0UL >> 1))
#define ULONG_MAX (~0UL)
#define USHRT_MAX 0xffff

typedef __builtin_va_list va_list;
#define va_start(v, l) __builtin_va_start(v, l)
#define va_end(v) __builtin_va_end(v)
#define va_arg(v, t) __builtin_va_arg(v, t)
#define va_copy(d, s) __builtin_va_copy(d, s)

/* ioctl numbers (asm-generic/ioctl.h) */
#define _IOC_NRBITS 8
#define _IOC_TYPEBITS 8
#define _IOC_SIZEBITS 14
#define _IOC_NRSHIFT 0
#define _IOC_TYPESHIFT (_IOC_NRSHIFT + _IOC_NRBITS)
#define _IOC_SIZESHIFT (_IOC_TYPESHIFT + _IOC_TYPEBITS)
#define _IOC_DIRSHIFT (_IOC_SIZESHIFT + _IOC_SIZEBITS)
#define _IOC_NONE 0U
#define _IOC_WRITE 1U
#define _IOC_READ 2U
#define _IOC(dir, type, nr, size) \
	(((dir) << _IOC_DIRSHIFT) | ((type) << _IOC_TYPESHIFT) | ((nr) << _IOC_NRSHIFT) | ((size) << _IOC_SIZESHIFT))
#define _IO(type, nr) _IOC(_IOC_NONE, (type), (nr), 0)
#define _IOR(type, nr, t) _IOC(_IOC_READ, (type), (nr), sizeof(t))
#define _IOW(type, nr, t) _IOC(_IOC_WRITE, (type), (nr), sizeof(t))
#define _IOWR(type, nr, t) _IOC(_IOC_READ | _IOC_WRITE, (type), (nr), sizeof(t))

/* ---- general helpers ---------------------------------------------------------- */

#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a < _b ? _a : _b; })
#define max(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a : _b; })
#define min3(a, b, c) min(min(a, b), c)
#define max3(a, b, c) max(max(a, b), c)
#define min_t(t, a, b) ({ t _a = (a); t _b = (b); _a < _b ? _a : _b; })
#define max_t(t, a, b) ({ t _a = (a); t _b = (b); _a > _b ? _a : _b; })
#define clamp(v, lo, hi) min(max(v, lo), hi)
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define clamp_val(v, lo, hi) clamp_t(__typeof__(v), v, lo, hi)
#define swap(a, b) do { __typeof__(a) _t = (a); (a) = (b); (b) = _t; } while (0)
#define abs(x) ({ __typeof__(x) _x = (x); _x < 0 ? -_x : _x; })
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define DIV_ROUND_CLOSEST(x, d) (((x) + ((d) / 2)) / (d))
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define rounddown(x, y) ((x) - ((x) % (y)))
#define round_up(x, y) ((((x) - 1) | ((__typeof__(x))((y) - 1))) + 1)
#define round_down(x, y) ((x) & ~((__typeof__(x))((y) - 1)))
#define ALIGN(x, a) (((x) + (a) - 1) & ~((__typeof__(x))(a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((__typeof__(x))(a) - 1))
#define PTR_ALIGN(p, a) ((__typeof__(p))ALIGN((unsigned long)(p), (a)))
#define PTR_ALIGN_DOWN(p, a) ((__typeof__(p))ALIGN_DOWN((unsigned long)(p), (a)))
#define BITS_TO_BYTES(n) DIV_ROUND_UP(n, BITS_PER_BYTE)
#define BYTES_TO_BITS(n) ((n) * BITS_PER_BYTE)
#define IS_ALIGNED(x, a) (((x) & ((__typeof__(x))(a) - 1)) == 0)
#define BIT(n) (1UL << (n))
#define BIT_ULL(n) (1ULL << (n))
#define GENMASK(h, l) (((~0UL) << (l)) & (~0UL >> (BITS_PER_LONG - 1 - (h))))
#define GENMASK_ULL(h, l) (((~0ULL) << (l)) & (~0ULL >> (63 - (h))))
#define lower_32_bits(n) ((u32)(n))
#define upper_32_bits(n) ((u32)(((n) >> 16) >> 16))
#define do_div(n, base) ({ u32 _b = (base); u32 _r = (u32)((n) % _b); (n) /= _b; _r; })
#define div_u64(a, b) ((u64)(a) / (u32)(b))
#define div64_u64(a, b) ((u64)(a) / (u64)(b))
#define div_s64(a, b) ((s64)(a) / (s32)(b))
#define mult_frac(x, n, d) (((x) / (d)) * (n) + (((x) % (d)) * (n)) / (d))
#define hweight8(w) __builtin_popcount((u8)(w))
#define hweight32(w) __builtin_popcount((u32)(w))

static inline int fls(unsigned int x) { return x ? 32 - __builtin_clz(x) : 0; }
static inline int ffs(unsigned int x) { return __builtin_ffs((int)x); }
static inline unsigned long __ffs(unsigned long x) { return __builtin_ctzl(x); }
static inline unsigned long __fls(unsigned long x) { return BITS_PER_LONG - 1 - __builtin_clzl(x); }
static inline int ilog2_u32(u32 x) { return fls(x) - 1; }
/* a constant for a constant argument (array sizes, bit-field widths) */
#define ilog2(n) (__builtin_constant_p(n) ? ((n) < 2 ? 0 : 63 - __builtin_clzll((unsigned long long)(n))) : \
		  ilog2_u32((u32)(n)))
#define is_power_of_2(n) ((n) != 0 && (((n) & ((n) - 1)) == 0))

u64 lkpi_div64(u64 n, u64 d);
unsigned long int_sqrt(unsigned long x);

/* ---- errors ------------------------------------------------------------------------ */

#define EPERM 1
#define ENOENT 2
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define ENOSYS 38
#define ENODATA 61
#define ETIME 62
#define EOVERFLOW 75
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define EPROBE_DEFER 517
#define ENOTSUPP 524
#define ENOIOCTLCMD 515
#define MAX_ERRNO 4095
#define IS_ERR_VALUE(x) unlikely((unsigned long)(void *)(x) >= (unsigned long)-MAX_ERRNO)
static inline void *ERR_PTR(long e) { return (void *)e; }
static inline long PTR_ERR(const void *p) { return (long)p; }
static inline bool IS_ERR(const void *p) { return IS_ERR_VALUE((unsigned long)p); }
static inline bool IS_ERR_OR_NULL(const void *p) { return !p || IS_ERR(p); }
#define PTR_ERR_OR_ZERO(p) (IS_ERR(p) ? PTR_ERR(p) : 0)

/* ---- logging ----------------------------------------------------------------------- */

#define KERN_SOH "\001"
#define KERN_EMERG KERN_SOH "0"
#define KERN_ALERT KERN_SOH "1"
#define KERN_CRIT KERN_SOH "2"
#define KERN_ERR KERN_SOH "3"
#define KERN_WARNING KERN_SOH "4"
#define KERN_NOTICE KERN_SOH "5"
#define KERN_INFO KERN_SOH "6"
#define KERN_DEBUG KERN_SOH "7"
#define KERN_CONT KERN_SOH "c"
#define KERN_DEFAULT ""

int lkpi_printk(const char *fmt, ...) __printf(1, 2);
extern int lkpi_debug;   /* the front end's debug level (2: DRM debug output) */
extern int lkpi_quiet;   /* > 0: drop driver messages while probing modes */
#define printk(...) lkpi_printk(__VA_ARGS__)
#define no_printk(...) ({ 0; })
#ifndef pr_fmt
#define pr_fmt(fmt) fmt
#endif
#define pr_emerg(fmt, ...) printk(KERN_EMERG pr_fmt(fmt), ##__VA_ARGS__)
#define pr_crit(fmt, ...) printk(KERN_CRIT pr_fmt(fmt), ##__VA_ARGS__)
#define pr_err(fmt, ...) printk(KERN_ERR pr_fmt(fmt), ##__VA_ARGS__)
#define pr_warn(fmt, ...) printk(KERN_WARNING pr_fmt(fmt), ##__VA_ARGS__)
#define pr_warning pr_warn
#define pr_notice(fmt, ...) printk(KERN_NOTICE pr_fmt(fmt), ##__VA_ARGS__)
#define pr_info(fmt, ...) printk(KERN_INFO pr_fmt(fmt), ##__VA_ARGS__)
#define pr_cont(fmt, ...) printk(KERN_CONT fmt, ##__VA_ARGS__)
#ifdef LKPI_DEBUG
#define pr_debug(fmt, ...) printk(KERN_DEBUG pr_fmt(fmt), ##__VA_ARGS__)
#else
#define pr_debug(fmt, ...) no_printk(fmt, ##__VA_ARGS__)
#endif
#define pr_info_once pr_info
#define pr_warn_once pr_warn
#define pr_err_once pr_err
#define pr_err_ratelimited pr_err
#define pr_warn_ratelimited pr_warn
#define printk_once printk

struct device;
const char *lkpi_dev_name(const struct device *dev);
#define dev_name(d) lkpi_dev_name(d)
int lkpi_dev_printk(const char *lvl, const struct device *d, const char *fmt, ...) __printf(3, 4);
#define dev_printk(lvl, d, fmt, ...) lkpi_dev_printk(lvl, d, fmt, ##__VA_ARGS__)
#define dev_err(d, fmt, ...) dev_printk(KERN_ERR, d, fmt, ##__VA_ARGS__)
#define dev_crit(d, fmt, ...) dev_printk(KERN_CRIT, d, fmt, ##__VA_ARGS__)
#define dev_emerg(d, fmt, ...) dev_printk(KERN_EMERG, d, fmt, ##__VA_ARGS__)
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define dev_warn(d, fmt, ...) dev_printk(KERN_WARNING, d, fmt, ##__VA_ARGS__)
#define dev_notice(d, fmt, ...) dev_printk(KERN_NOTICE, d, fmt, ##__VA_ARGS__)
#define dev_info(d, fmt, ...) dev_printk(KERN_INFO, d, fmt, ##__VA_ARGS__)
#ifdef LKPI_DEBUG
#define dev_dbg(d, fmt, ...) dev_printk(KERN_DEBUG, d, fmt, ##__VA_ARGS__)
#else
#define dev_dbg(d, fmt, ...) no_printk(fmt, ##__VA_ARGS__)
#endif
#define dev_err_once dev_err
#define dev_warn_once dev_warn
#define dev_info_once dev_info
#define dev_err_probe(d, err, fmt, ...) ({ dev_err(d, fmt, ##__VA_ARGS__); (err); })

void lkpi_bug(const char *file, int line) __noreturn;
#define BUG() lkpi_bug(__FILE__, __LINE__)
#define BUG_ON(c) do { if (unlikely(c)) BUG(); } while (0)
#define WARN_ON(c) ({ int _c = !!(c); if (unlikely(_c)) printk(KERN_WARNING "WARNING at %s:%d\n", __FILE__, __LINE__); unlikely(_c); })
#define WARN_ON_ONCE(c) WARN_ON(c)
#define WARN(c, fmt, ...) ({ int _c = !!(c); if (unlikely(_c)) printk(KERN_WARNING fmt, ##__VA_ARGS__); unlikely(_c); })
#define WARN_ONCE WARN
#define dump_stack() do { } while (0)

/* ---- strings ---------------------------------------------------------------------- */

void *memset(void *s, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t n);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strcasecmp(const char *a, const char *b);
int strncasecmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
size_t strlcpy(char *d, const char *s, size_t n);
size_t strlcat(char *d, const char *s, size_t n);
ssize_t sized_strscpy(char *d, const char *s, size_t n);
#define lkpi_strscpy2(d, s) sized_strscpy(d, s, sizeof(d))
#define lkpi_strscpy3(d, s, n) sized_strscpy(d, s, n)
#define lkpi_pick3(a, b, c, x, ...) x
#define strscpy(...) lkpi_pick3(__VA_ARGS__, lkpi_strscpy3, lkpi_strscpy2, none)(__VA_ARGS__)
char *strcat(char *d, const char *s);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *h, const char *n);
char *strsep(char **s, const char *ct);
char *skip_spaces(const char *s);
unsigned long simple_strtoul(const char *cp, char **endp, unsigned int base);
long simple_strtol(const char *cp, char **endp, unsigned int base);
int kstrtoul(const char *s, unsigned int base, unsigned long *res);
int kstrtouint(const char *s, unsigned int base, unsigned int *res);
int kstrtoint(const char *s, unsigned int base, int *res);
int kstrtobool(const char *s, bool *res);
int vsnprintf(char *buf, size_t size, const char *fmt, va_list args);
int snprintf(char *buf, size_t size, const char *fmt, ...) __printf(3, 4);
int scnprintf(char *buf, size_t size, const char *fmt, ...) __printf(3, 4);
int sprintf(char *buf, const char *fmt, ...) __printf(2, 3);
int sscanf(const char *buf, const char *fmt, ...);
char *kasprintf(gfp_t gfp, const char *fmt, ...) __printf(2, 3);
#define strscpy_pad(...) strscpy(__VA_ARGS__)
static inline const char *str_yes_no(bool v) { return v ? "yes" : "no"; }
static inline const char *str_on_off(bool v) { return v ? "on" : "off"; }
static inline const char *str_enabled_disabled(bool v) { return v ? "enabled" : "disabled"; }
static inline const char *str_enable_disable(bool v) { return v ? "enable" : "disable"; }
static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
static inline int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static inline int isalpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
static inline int isalnum(int c) { return isalpha(c) || isdigit(c); }
static inline int isprint(int c) { return c >= 0x20 && c < 0x7f; }
static inline int isupper(int c) { return c >= 'A' && c <= 'Z'; }
static inline int islower(int c) { return c >= 'a' && c <= 'z'; }
static inline int tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static inline int toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

/* ---- memory --------------------------------------------------------------------- */

#define GFP_KERNEL 0x01u
#define GFP_ATOMIC 0x02u
#define GFP_NOWAIT 0x02u
#define GFP_DMA32 0x04u
#define GFP_USER 0x01u
#define __GFP_ZERO 0x100u
#define __GFP_NOWARN 0
#define __GFP_RETRY_MAYFAIL 0
#define PAGE_SHIFT 12
#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define PAGE_ALIGN(x) ALIGN(x, PAGE_SIZE)

void *kmalloc(size_t size, gfp_t flags);
void *kzalloc(size_t size, gfp_t flags);
void *kcalloc(size_t n, size_t size, gfp_t flags);
void *krealloc(const void *p, size_t size, gfp_t flags);
size_t ksize(const void *p);
#define ZERO_SIZE_PTR ((void *)16)
#define ZERO_OR_NULL_PTR(x) ((unsigned long)(x) <= (unsigned long)ZERO_SIZE_PTR)
void kfree(const void *p);
void *kmemdup(const void *p, size_t size, gfp_t flags);
char *kstrdup(const char *s, gfp_t flags);
#define kmalloc_array(n, s, f) kcalloc(n, s, (f) & ~__GFP_ZERO)
/* include/linux/slab.h: a variable or a type, and optional GFP flags */
#define lkpi_gfp_pick(a, b, ...) b
#define default_gfp(...) lkpi_gfp_pick(, ##__VA_ARGS__, GFP_KERNEL)
#define __alloc_objs(KMALLOC, GFP, TYPE, COUNT) \
	((TYPE *)KMALLOC(size_mul(sizeof(TYPE), COUNT), GFP))
#define struct_size_t(TYPE, FAM, n) (sizeof(TYPE) + (n) * sizeof(((TYPE *)0)->FAM[0]))
#define __set_flex_counter(c, n) do { } while (0)
#define __alloc_flex(KMALLOC, GFP, TYPE, FAM, COUNT) \
	((TYPE *)KMALLOC(struct_size_t(TYPE, FAM, (size_t)(COUNT)), GFP))
#define kmalloc_obj(P, ...) __alloc_objs(kmalloc, default_gfp(__VA_ARGS__), __typeof__(P), 1)
#define kzalloc_obj(P, ...) __alloc_objs(kzalloc, default_gfp(__VA_ARGS__), __typeof__(P), 1)
#define kmalloc_objs(P, n, ...) __alloc_objs(kmalloc, default_gfp(__VA_ARGS__), __typeof__(P), n)
#define kzalloc_objs(P, n, ...) __alloc_objs(kzalloc, default_gfp(__VA_ARGS__), __typeof__(P), n)
#define kmalloc_flex(P, m, n, ...) __alloc_flex(kmalloc, default_gfp(__VA_ARGS__), __typeof__(P), m, n)
#define kzalloc_flex(P, m, n, ...) __alloc_flex(kzalloc, default_gfp(__VA_ARGS__), __typeof__(P), m, n)
#define kvmalloc_obj(P, ...) __alloc_objs(kvmalloc, default_gfp(__VA_ARGS__), __typeof__(P), 1)
#define kvzalloc_obj(P, ...) __alloc_objs(kvmalloc, default_gfp(__VA_ARGS__), __typeof__(P), 1)
#define kvmalloc_objs(P, n, ...) __alloc_objs(kvmalloc, default_gfp(__VA_ARGS__), __typeof__(P), n)
#define kvzalloc_objs(P, n, ...) __alloc_objs(kvmalloc, default_gfp(__VA_ARGS__), __typeof__(P), n)
#define kvmalloc_flex(P, m, n, ...) __alloc_flex(kvmalloc, default_gfp(__VA_ARGS__), __typeof__(P), m, n)
#define kvzalloc_flex(P, m, n, ...) __alloc_flex(kvmalloc, default_gfp(__VA_ARGS__), __typeof__(P), m, n)
#define struct_size(p, m, n) (sizeof(*(p)) + (n) * sizeof((p)->m[0]))
#define array_size(a, b) ((a) * (b))
/* scope-based cleanup (include/linux/cleanup.h) */
#define __free(name) __attribute__((cleanup(__free_##name)))
#define DEFINE_FREE(name, type, free) \
	static inline void __free_##name(void *p) { type _T = *(type *)p; free; }
#define no_free_ptr(p) ({ __typeof__(p) _p = (p); (p) = NULL; _p; })
#define return_ptr(p) return no_free_ptr(p)
static inline void __free_kfree(void *p) { void *_T = *(void **)p; if (!IS_ERR_OR_NULL(_T)) kfree(_T); }
void vfree(const void *p);
static inline void __free_vfree(void *p) { void *_T = *(void **)p; if (_T) vfree(_T); }
/* zeroed as kmalloc; more than a page: listed, so that is_vmalloc_addr knows
 * it (its pages need not lie in a row in physical memory) */
void *kvmalloc(size_t size, gfp_t flags);
int lkpi_is_vmalloc(const void *p);
#define kvzalloc(s, f) kvmalloc(s, f)
#define kvfree(p) kfree(p)
#define kfree_sensitive(p) kfree(p)
void *vmalloc(unsigned long size);
void *vzalloc(unsigned long size);
void vfree(const void *p);

/* ---- atomics and bit operations ---------------------------------------------- */

#define ATOMIC_INIT(i) { (i) }
static inline int atomic_read(const atomic_t *v) { return READ_ONCE(v->counter); }
static inline void atomic_set(atomic_t *v, int i) { WRITE_ONCE(v->counter, i); }
static inline void atomic_inc(atomic_t *v) { __sync_fetch_and_add(&v->counter, 1); }
static inline void atomic_dec(atomic_t *v) { __sync_fetch_and_sub(&v->counter, 1); }
static inline int atomic_inc_return(atomic_t *v) { return __sync_add_and_fetch(&v->counter, 1); }
static inline int atomic_dec_return(atomic_t *v) { return __sync_sub_and_fetch(&v->counter, 1); }
static inline bool atomic_dec_and_test(atomic_t *v) { return atomic_dec_return(v) == 0; }
static inline void atomic_add(int i, atomic_t *v) { __sync_fetch_and_add(&v->counter, i); }
static inline void atomic_sub(int i, atomic_t *v) { __sync_fetch_and_sub(&v->counter, i); }
static inline int atomic_xchg(atomic_t *v, int n) { return __sync_lock_test_and_set(&v->counter, n); }
static inline int atomic_cmpxchg(atomic_t *v, int o, int n) { return __sync_val_compare_and_swap(&v->counter, o, n); }
static inline void refcount_set(refcount_t *r, int n) { r->refs = n; }
static inline void refcount_inc(refcount_t *r) { __sync_fetch_and_add(&r->refs, 1); }
static inline bool refcount_dec_and_test(refcount_t *r) { return __sync_sub_and_fetch(&r->refs, 1) == 0; }
static inline unsigned int refcount_read(const refcount_t *r) { return READ_ONCE(r->refs); }

#define BIT_WORD(nr) ((nr) / BITS_PER_LONG)
#define BIT_MASK(nr) (1UL << ((nr) % BITS_PER_LONG))
#define BITS_TO_LONGS(n) DIV_ROUND_UP(n, BITS_PER_LONG)
#define DECLARE_BITMAP(name, bits) unsigned long name[BITS_TO_LONGS(bits)]
static inline void set_bit(long nr, volatile unsigned long *a) { __sync_fetch_and_or(&a[BIT_WORD(nr)], BIT_MASK(nr)); }
static inline void clear_bit(long nr, volatile unsigned long *a) { __sync_fetch_and_and(&a[BIT_WORD(nr)], ~BIT_MASK(nr)); }
static inline bool test_bit(long nr, const volatile unsigned long *a) { return (a[BIT_WORD(nr)] & BIT_MASK(nr)) != 0; }
static inline bool test_and_set_bit(long nr, volatile unsigned long *a) { return (__sync_fetch_and_or(&a[BIT_WORD(nr)], BIT_MASK(nr)) & BIT_MASK(nr)) != 0; }
static inline bool test_and_clear_bit(long nr, volatile unsigned long *a) { return (__sync_fetch_and_and(&a[BIT_WORD(nr)], ~BIT_MASK(nr)) & BIT_MASK(nr)) != 0; }
#define __set_bit set_bit
#define __clear_bit clear_bit
static inline u8 bitrev8(u8 b)
{
	b = (b & 0xf0) >> 4 | (b & 0x0f) << 4;
	b = (b & 0xcc) >> 2 | (b & 0x33) << 2;
	return (b & 0xaa) >> 1 | (b & 0x55) << 1;
}
static inline u16 bitrev16(u16 x) { return (bitrev8(x & 0xff) << 8) | bitrev8(x >> 8); }
static inline u32 bitrev32(u32 x) { return ((u32)bitrev16(x & 0xffff) << 16) | bitrev16(x >> 16); }

/* ---- byte order and unaligned access ------------------------------------------- */

#define cpu_to_le16(x) ((u16)(x))
#define cpu_to_le32(x) ((u32)(x))
#define cpu_to_le64(x) ((u64)(x))
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define le64_to_cpu(x) ((u64)(x))
#define swab16(x) __builtin_bswap16(x)
#define swab32(x) __builtin_bswap32(x)
#define swab64(x) __builtin_bswap64(x)
#define cpu_to_be16(x) swab16(x)
#define cpu_to_be32(x) swab32(x)
#define be16_to_cpu(x) swab16(x)
#define be32_to_cpu(x) swab32(x)
#define cpu_to_be64(x) swab64(x)
#define be64_to_cpu(x) swab64(x)
/* processor sets: one processor runs the Linux code (virtio's affinity hooks) */
struct cpumask { unsigned long bits[1]; };
typedef struct cpumask *cpumask_var_t;
#define alloc_cpumask_var(m, g) ((*(m) = kzalloc(sizeof(struct cpumask), (g))) != NULL)
#define zalloc_cpumask_var(m, g) alloc_cpumask_var(m, g)
#define free_cpumask_var(m) kfree(m)
#define cpumask_copy(d, s) (*(d) = *(s))
#define irq_update_affinity_hint(i, m) 0
#define irq_set_affinity_and_hint(i, m) 0
static inline u16 get_unaligned_le16(const void *p) { const u8 *b = p; return b[0] | b[1] << 8; }
static inline u32 get_unaligned_le32(const void *p) { const u8 *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24; }
static inline u16 get_unaligned_be16(const void *p) { const u8 *b = p; return b[1] | b[0] << 8; }
static inline u32 get_unaligned_be32(const void *p) { const u8 *b = p; return b[3] | b[2] << 8 | b[1] << 16 | (u32)b[0] << 24; }
static inline void put_unaligned_le16(u16 v, void *p) { u8 *b = p; b[0] = v; b[1] = v >> 8; }
static inline void put_unaligned_le32(u32 v, void *p) { u8 *b = p; b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
#define get_unaligned(p) (*(p))
#define put_unaligned(v, p) (*(p) = (v))

/* ---- port and memory-mapped I/O ---------------------------------------------- */

static inline u8 inb(unsigned short p) { u8 v; __asm__ __volatile__("inb %w1, %b0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(unsigned short p) { u16 v; __asm__ __volatile__("inw %w1, %w0" : "=a"(v) : "Nd"(p)); return v; }
static inline u32 inl(unsigned short p) { u32 v; __asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outb(u8 v, unsigned short p) { __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"(p)); }
static inline void outw(u16 v, unsigned short p) { __asm__ __volatile__("outw %w0, %w1" : : "a"(v), "Nd"(p)); }
static inline void outl(u32 v, unsigned short p) { __asm__ __volatile__("outl %0, %w1" : : "a"(v), "Nd"(p)); }
#define inb_p inb
#define outb_p outb

static inline u8 readb(const volatile void *a) { return *(const volatile u8 *)a; }
static inline u16 readw(const volatile void *a) { return *(const volatile u16 *)a; }
static inline u32 readl(const volatile void *a) { return *(const volatile u32 *)a; }
static inline u64 readq(const volatile void *a) { return *(const volatile u64 *)a; }
static inline void writeb(u8 v, volatile void *a) { *(volatile u8 *)a = v; }
static inline void writew(u16 v, volatile void *a) { *(volatile u16 *)a = v; }
static inline void writel(u32 v, volatile void *a) { *(volatile u32 *)a = v; }
static inline void writeq(u64 v, volatile void *a) { *(volatile u64 *)a = v; }
#define __raw_readb readb
#define __raw_readw readw
#define __raw_readl readl
#define __raw_writeb writeb
#define __raw_writew writew
#define __raw_writel writel
#define readb_relaxed readb
#define readw_relaxed readw
#define readl_relaxed readl
#define writeb_relaxed writeb
#define writew_relaxed writew
#define writel_relaxed writel
/* pci_iomap of an I/O port BAR gives a port cookie, as on Linux x86: the
 * port plus PIO_OFFSET, below PIO_RESERVED; ioread and iowrite tell the
 * two apart */
#define PIO_OFFSET 0x10000UL
#define PIO_RESERVED 0x40000UL
#define GW_IO_PORT(a) ((unsigned long)(a) >= PIO_OFFSET && (unsigned long)(a) < PIO_RESERVED)
static inline u8 ioread8(const volatile void *a)
{ return GW_IO_PORT(a) ? inb((unsigned short)((unsigned long)a - PIO_OFFSET)) : readb(a); }
static inline u16 ioread16(const volatile void *a)
{ return GW_IO_PORT(a) ? inw((unsigned short)((unsigned long)a - PIO_OFFSET)) : readw(a); }
static inline u32 ioread32(const volatile void *a)
{ return GW_IO_PORT(a) ? inl((unsigned short)((unsigned long)a - PIO_OFFSET)) : readl(a); }
static inline void iowrite8(u8 v, volatile void *a)
{ if (GW_IO_PORT(a)) outb(v, (unsigned short)((unsigned long)a - PIO_OFFSET)); else writeb(v, a); }
static inline void iowrite16(u16 v, volatile void *a)
{ if (GW_IO_PORT(a)) outw(v, (unsigned short)((unsigned long)a - PIO_OFFSET)); else writew(v, a); }
static inline void iowrite32(u32 v, volatile void *a)
{ if (GW_IO_PORT(a)) outl(v, (unsigned short)((unsigned long)a - PIO_OFFSET)); else writel(v, a); }
#define in_le32(a) readl(a)
#define out_le32(a, v) writel(v, a)
void memset_io(volatile void *d, int c, size_t n);
void memcpy_toio(volatile void *d, const void *s, size_t n);
void memcpy_fromio(void *d, const volatile void *s, size_t n);
void *ioremap(phys_addr_t phys, size_t size);
#define ioremap_wc ioremap
#define ioremap_uc ioremap
#define ioremap_wt ioremap
#define ioremap_cache ioremap
void iounmap(volatile void *addr);
phys_addr_t lkpi_iomem_to_phys(const volatile void *addr);   /* 0: not an ioremap */
static inline int arch_phys_wc_add(unsigned long base, unsigned long size) { (void)base; (void)size; return 0; }
static inline void arch_phys_wc_del(int h) { (void)h; }
static inline int arch_io_reserve_memtype_wc(resource_size_t s, resource_size_t n) { (void)s; (void)n; return 0; }
static inline void arch_io_free_memtype_wc(resource_size_t s, resource_size_t n) { (void)s; (void)n; }
phys_addr_t virt_to_phys(volatile void *addr);
void *phys_to_virt(phys_addr_t addr);

/* ---- time ------------------------------------------------------------------------------ */

#define HZ 1000
unsigned long lkpi_jiffies(void);
/* read from the clock each time: code that waits on jiffies in a loop
   (with nothing else running to advance them) must see time pass */
#define jiffies (lkpi_jiffies())
void udelay(unsigned long us);
void ndelay(unsigned long ns);
void mdelay(unsigned long ms);
void msleep(unsigned int ms);
/* usleep_range sleeps: the other tasks, timers and polled interrupts run
 * (a driver polling a notifier that an interrupt's work writes) */
void lkpi_usleep(unsigned long us);
#define usleep_range(lo, hi) lkpi_usleep(lo)
#define fsleep(us) lkpi_usleep(us)
#define msleep_interruptible(ms) (msleep(ms), 0)
#define msecs_to_jiffies(ms) ((unsigned long)(ms))
#define usecs_to_jiffies(us) (((unsigned long)(us) + 999) / 1000)
#define jiffies_to_msecs(j) ((unsigned int)(j))
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)
#define time_before_eq(a, b) time_after_eq(b, a)
u64 ktime_get_ns(void);
typedef s64 ktime_t;
static inline ktime_t ktime_get(void) { return (ktime_t)ktime_get_ns(); }
static inline s64 ktime_to_us(ktime_t t) { return t / 1000; }
static inline s64 ktime_us_delta(ktime_t later, ktime_t earlier) { return (later - earlier) / 1000; }
static inline s64 ktime_ms_delta(ktime_t later, ktime_t earlier) { return (later - earlier) / 1000000; }
#ifndef USEC_PER_SEC
#define MSEC_PER_SEC 1000L
#define USEC_PER_MSEC 1000L
#define USEC_PER_SEC 1000000L
#define NSEC_PER_USEC 1000L
#define NSEC_PER_SEC 1000000000L
#endif
/* no kernel oops is ever in progress here */
#define oops_in_progress 0
/* no watchdog here */
static inline void touch_softlockup_watchdog(void) { }
static inline void cpu_relax(void) { __asm__ __volatile__("pause" ::: "memory"); }
#define might_sleep() do { } while (0)
#define cond_resched() do { } while (0)
void lkpi_yield(void);
/* fn(arg) on the operating system thread's own stack (LKPISCH.C) */
void lkpi_on_os_stack(void (*fn)(void *), void *arg);
static inline void schedule(void) { lkpi_yield(); }

/* ---- locking ------------------------------------------------------------------------- */

struct list_head { struct list_head *next, *prev; };
typedef struct raw_spinlock { volatile int locked; unsigned long flags; } spinlock_t;
typedef spinlock_t raw_spinlock_t;
void lkpi_spin_lock(spinlock_t *l);
void lkpi_spin_unlock(spinlock_t *l);
unsigned long lkpi_irq_save(void);
void lkpi_irq_restore(unsigned long f);
#define __SPIN_LOCK_UNLOCKED(n) { 0, 0 }
#define DEFINE_SPINLOCK(n) spinlock_t n = __SPIN_LOCK_UNLOCKED(n)
#define spin_lock_init(l) do { (l)->locked = 0; } while (0)
#define spin_lock(l) lkpi_spin_lock(l)
#define spin_unlock(l) lkpi_spin_unlock(l)
#define spin_lock_irq(l) do { (l)->flags = lkpi_irq_save(); lkpi_spin_lock(l); } while (0)
#define spin_unlock_irq(l) do { lkpi_spin_unlock(l); lkpi_irq_restore((l)->flags); } while (0)
#define spin_lock_irqsave(l, f) do { (f) = lkpi_irq_save(); lkpi_spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, f) do { lkpi_spin_unlock(l); lkpi_irq_restore(f); } while (0)
#define spin_lock_bh spin_lock
#define spin_unlock_bh spin_unlock
#define raw_spin_lock_init spin_lock_init
#define raw_spin_lock_irqsave spin_lock_irqsave
#define raw_spin_unlock_irqrestore spin_unlock_irqrestore
#define local_irq_save(f) do { (f) = lkpi_irq_save(); } while (0)
#define local_irq_restore(f) lkpi_irq_restore(f)
#define local_irq_disable() ((void)lkpi_irq_save())
/* gwos_irq_restore enables interrupts for a saved flags word with IF (bit 9) set */
#define local_irq_enable() lkpi_irq_restore(0x200)

struct mutex { spinlock_t lock; void *owner; };
#define DEFINE_MUTEX(n) struct mutex n = { __SPIN_LOCK_UNLOCKED(n), NULL }
void mutex_init(struct mutex *m);
void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);
int mutex_trylock(struct mutex *m);
#define mutex_lock_interruptible(m) (mutex_lock(m), 0)
#define mutex_destroy(m) do { } while (0)
#define mutex_is_locked(m) ((m)->lock.locked != 0)

struct rw_semaphore { struct mutex m; };
#define init_rwsem(s) mutex_init(&(s)->m)
#define down_read(s) mutex_lock(&(s)->m)
#define up_read(s) mutex_unlock(&(s)->m)
#define down_write(s) mutex_lock(&(s)->m)
#define up_write(s) mutex_unlock(&(s)->m)

/* a wait queue: polled conditions (seq) and entries with wake functions
 * (LKPIEXT.H), as dma-fence and i915's software fences use them */
typedef struct wait_queue_head { spinlock_t lock; volatile int seq; struct list_head head; } wait_queue_head_t;
#define DECLARE_WAIT_QUEUE_HEAD(n) wait_queue_head_t n = { __SPIN_LOCK_UNLOCKED(n), 0, { &(n).head, &(n).head } }
#define init_waitqueue_head(q) do { spin_lock_init(&(q)->lock); (q)->seq = 0; \
	(q)->head.next = (q)->head.prev = &(q)->head; } while (0)
void lkpi_wake_up(wait_queue_head_t *q, unsigned int mode, int nr, void *key);
#define wake_up(q) lkpi_wake_up(q, 3, 1, NULL)
#define wake_up_all(q) lkpi_wake_up(q, 3, 0, NULL)
#define wake_up_interruptible wake_up
#define wake_up_interruptible_all wake_up
long lkpi_wait_poll(int (*cond)(void *), void *arg, long timeout_jiffies);
/* waiting lets armed high-resolution timers run (LKPIKRN.C) */
void lkpi_hrtimer_poll(void);
void lkpi_irq_poll(void);
int lkpi_irq_route_of(unsigned bus, unsigned dev, unsigned fn);  /* GW_IRQ_* */
void lkpi_irq_route_lost(int route);
void lkpi_yield(void);
#define lkpi_relax() do { lkpi_yield(); cpu_relax(); } while (0)
#define wait_event_timeout(q, cond, t) ({ \
	unsigned long _end = lkpi_jiffies() + (t); long _r = 1; \
	while (!(cond)) { if (time_after(lkpi_jiffies(), _end)) { _r = 0; break; } lkpi_relax(); } \
	_r ? (long)(_end - lkpi_jiffies()) + 1 : 0; })
#define wait_event_interruptible_timeout wait_event_timeout
#define wait_event(q, cond) do { while (!(cond)) lkpi_relax(); } while (0)
#define wait_event_interruptible(q, cond) ({ wait_event(q, cond); 0; })

struct completion { volatile unsigned int done; };
#define init_completion(c) ((c)->done = 0)
#define reinit_completion(c) ((c)->done = 0)
static inline void complete(struct completion *c) { c->done++; }   /* a function: ->complete() members */
#define complete_all(c) ((c)->done = 0x7fffffff)
#define wait_for_completion(c) do { while (!(c)->done) lkpi_relax(); (c)->done--; } while (0)
#define wait_for_completion_timeout(c, t) ({ unsigned long _end = lkpi_jiffies() + (t); unsigned long _r = 0; \
	for (;;) { if ((c)->done) { (c)->done--; _r = (unsigned long)(_end - lkpi_jiffies()) + 1; break; } \
		   if (time_after(lkpi_jiffies(), _end)) break; lkpi_relax(); } _r; })
#define wait_for_completion_interruptible(c) ({ wait_for_completion(c); 0; })
#define wait_for_completion_killable(c) ({ wait_for_completion(c); 0; })
#define wait_for_completion_interruptible_timeout(c, t) ((long)wait_for_completion_timeout(c, t))
#define wait_for_completion_killable_timeout(c, t) ((long)wait_for_completion_timeout(c, t))
#define try_wait_for_completion(c) ({ bool _d = (c)->done != 0; if (_d) (c)->done--; _d; })
#define completion_done(c) ((c)->done != 0)
#define DECLARE_COMPLETION(n) struct completion n = { 0 }
#define DECLARE_COMPLETION_ONSTACK(n) DECLARE_COMPLETION(n)

/* ---- lists ----------------------------------------------------------------------------- */

struct hlist_node { struct hlist_node *next, **pprev; };
struct hlist_head { struct hlist_node *first; };
#define LIST_HEAD_INIT(n) { &(n), &(n) }
#define LIST_HEAD(n) struct list_head n = LIST_HEAD_INIT(n)
static inline void INIT_LIST_HEAD(struct list_head *l) { l->next = l; l->prev = l; }
static inline void __list_add(struct list_head *n, struct list_head *p, struct list_head *x)
{ x->prev = n; n->next = x; n->prev = p; p->next = n; }
static inline void list_add(struct list_head *n, struct list_head *h) { __list_add(n, h, h->next); }
static inline void list_add_tail(struct list_head *n, struct list_head *h) { __list_add(n, h->prev, h); }
static inline void list_del(struct list_head *e) { e->next->prev = e->prev; e->prev->next = e->next; e->next = e->prev = NULL; }
static inline void list_del_init(struct list_head *e) { e->next->prev = e->prev; e->prev->next = e->next; INIT_LIST_HEAD(e); }
static inline int list_empty(const struct list_head *h) { return h->next == h; }
#define list_entry(p, t, m) container_of(p, t, m)
#define list_first_entry(p, t, m) list_entry((p)->next, t, m)
#define list_for_each(p, h) for (p = (h)->next; p != (h); p = p->next)
#define list_for_each_safe(p, n, h) for (p = (h)->next, n = p->next; p != (h); p = n, n = p->next)
#define list_for_each_entry(p, h, m) \
	for (p = list_entry((h)->next, __typeof__(*p), m); &p->m != (h); p = list_entry(p->m.next, __typeof__(*p), m))
#define list_for_each_entry_safe(p, n, h, m) \
	for (p = list_entry((h)->next, __typeof__(*p), m), n = list_entry(p->m.next, __typeof__(*p), m); \
	     &p->m != (h); p = n, n = list_entry(n->m.next, __typeof__(*n), m))

/* ---- work, notifiers, misc kernel services ---------------------------------------- */

struct work_struct;
typedef void (*work_func_t)(struct work_struct *);
/* work runs in LKPI's worker tasks, timers where a task waits (LKPISCH.C) */
struct workqueue_struct;
struct work_struct {
	work_func_t func;
	struct list_head entry;
	volatile int pending;           /* queued, or its timer armed */
	int queued;
	struct workqueue_struct *wq;
};
struct timer_list { void (*function)(struct timer_list *); unsigned long expires; void *gw; struct timer_list *tnext; };
struct delayed_work { struct work_struct work; struct timer_list timer; };
#define INIT_WORK(w, f) do { (w)->func = (f); (w)->pending = 0; (w)->queued = 0; \
			     (w)->wq = NULL; INIT_LIST_HEAD(&(w)->entry); } while (0)
#define INIT_DELAYED_WORK(w, f) do { INIT_WORK(&(w)->work, f); (w)->timer.gw = NULL; \
				     (w)->timer.tnext = NULL; (w)->timer.function = NULL; } while (0)
extern struct workqueue_struct *system_wq;
bool queue_work(struct workqueue_struct *wq, struct work_struct *w);
bool queue_delayed_work(struct workqueue_struct *wq, struct delayed_work *w, unsigned long delay);
bool mod_delayed_work(struct workqueue_struct *wq, struct delayed_work *w, unsigned long delay);
#define schedule_work(w) queue_work(system_wq, w)
#define schedule_delayed_work(w, d) queue_delayed_work(system_wq, w, d)
bool cancel_work(struct work_struct *w);
bool cancel_work_sync(struct work_struct *w);
bool cancel_delayed_work(struct delayed_work *w);
bool cancel_delayed_work_sync(struct delayed_work *w);
bool flush_work(struct work_struct *w);
bool flush_delayed_work(struct delayed_work *w);
#define flush_scheduled_work() flush_workqueue(system_wq)
struct work_struct *current_work(void);
void lkpi_yield(void);
void lkpi_sched_drain(void);
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
void timer_setup(struct timer_list *t, void (*fn)(struct timer_list *), unsigned int flags);
int mod_timer(struct timer_list *t, unsigned long expires);
void add_timer(struct timer_list *t);
int timer_delete(struct timer_list *t);
int timer_delete_sync(struct timer_list *t);
#define del_timer_sync timer_delete_sync
#define from_timer(var, t, field) container_of(t, __typeof__(*var), field)
#define timer_container_of from_timer

struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); struct notifier_block *next; int priority; };
#define NOTIFY_DONE 0
#define NOTIFY_OK 1
#define SYS_DOWN 1
#define SYS_HALT 2
#define SYS_POWER_OFF 3
#define SYS_RESTART SYS_DOWN
static inline int register_reboot_notifier(struct notifier_block *nb) { (void)nb; return 0; }
static inline int unregister_reboot_notifier(struct notifier_block *nb) { (void)nb; return 0; }

struct module { const char *name; };
extern struct module lkpi_this_module;
#define THIS_MODULE (&lkpi_this_module)
#define KBUILD_MODNAME "gpuwin"
#define MODULE_LICENSE(x)
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_DEVICE_TABLE(t, n)
#define MODULE_PARM_DESC(n, d)
#define MODULE_FIRMWARE(x)
#define MODULE_ALIAS(x)
#define MODULE_IMPORT_NS(x)
#define MODULE_INFO(t, i)
#define EXPORT_SYMBOL(s)
#define EXPORT_SYMBOL_GPL(s)
#define EXPORT_SYMBOL_NS_GPL(s, n)
#define module_param(n, t, p)
#define module_param_named(n, v, t, p)
#define module_param_array(n, t, c, p)
#define module_param_string(n, s, l, p)
#define module_param_unsafe(n, t, p)
#define core_param(n, v, t, p)
#define __setup(s, f)
#define early_param(s, f)
#define try_module_get(m) 1
#define module_put(m) do { } while (0)
#define request_module(...) (-ENOSYS)
#define capable(c) 1
#define CAP_SYS_ADMIN 21
#define CAP_SYS_RAWIO 17

typedef int (*lkpi_initcall_t)(void);
typedef void (*lkpi_exitcall_t)(void);
struct lkpi_initcall { lkpi_initcall_t init; lkpi_exitcall_t exit; const char *name; };
/* module_init/module_exit entries: one table, in section order (GWCORE.C) */
#ifdef _WIN32
#define LKPI_INIT_SECTION ".lkpi_in$b"
#else
#define LKPI_INIT_SECTION ".lkpi_init"
#endif
/* the entries form an array: their alignment is set so that the compiler
 * does not pad them (x86-64 GCC aligns 24-byte objects to 16) */
#define LKPI_INITCALL_ALIGN __attribute__((aligned(__alignof__(struct lkpi_initcall))))
#define module_init(fn) \
	static const struct lkpi_initcall __lkpi_ic_##fn __used LKPI_INITCALL_ALIGN __section(LKPI_INIT_SECTION) = \
		{ fn, NULL, #fn }
#define module_exit(fn) \
	static const struct lkpi_initcall __lkpi_xc_##fn __used LKPI_INITCALL_ALIGN __section(LKPI_INIT_SECTION) = \
		{ NULL, fn, #fn }
#define module_driver(__driver, __register, __unregister, ...) \
	static int __init __driver##_init(void) { return __register(&(__driver), ##__VA_ARGS__); } \
	module_init(__driver##_init); \
	static void __exit __driver##_exit(void) { __unregister(&(__driver), ##__VA_ARGS__); } \
	module_exit(__driver##_exit)
#define postcore_initcall module_init
#define core_initcall module_init
#define arch_initcall module_init
#define rootfs_initcall module_init
#define device_initcall module_init
#define subsys_initcall module_init
#define fs_initcall module_init
#define late_initcall module_init

/* user memory (all buffers are kernel buffers in GPUWIN) */
#define copy_from_user(d, s, n) (memcpy(d, (const void *)(s), n), 0UL)
#define copy_to_user(d, s, n) (memcpy((void *)(d), s, n), 0UL)
#define get_user(x, p) ({ (x) = *(p); 0; })
#define put_user(x, p) ({ *(p) = (x); 0; })
#define access_ok(p, n) 1
#define memdup_user(p, n) kmemdup((const void *)(p), n, GFP_KERNEL)
#define memory_read_from_buffer(t, c, p, f, a) lkpi_simple_read(t, c, p, f, a)

/* console, DMI, aperture, sysfb: nothing to coordinate with on Windows */
#define console_lock() do { } while (0)
#define console_unlock() do { } while (0)
#define console_trylock() 1
struct dmi_strmatch { unsigned char slot; char substr[79]; };
struct dmi_system_id { int (*callback)(const struct dmi_system_id *); const char *ident; struct dmi_strmatch matches[4]; void *driver_data; };
#define DMI_MATCH(a, b) { (a), b }
enum dmi_field { DMI_NONE, DMI_BIOS_VENDOR, DMI_BIOS_VERSION, DMI_BIOS_DATE, DMI_SYS_VENDOR, DMI_PRODUCT_NAME,
       DMI_PRODUCT_VERSION, DMI_PRODUCT_SERIAL, DMI_PRODUCT_UUID, DMI_PRODUCT_SKU, DMI_PRODUCT_FAMILY,
       DMI_BOARD_VENDOR, DMI_BOARD_NAME, DMI_BOARD_VERSION };
int dmi_check_system(const struct dmi_system_id *list);
struct dmi_header { u8 type; u8 length; u16 handle; } __attribute__((packed));
#define dmi_walk(fn, priv) (-ENXIO)
#define dmi_match(f, s) false
const char *dmi_get_system_info(int field);

#include "LKPIKRN.H"
#include "LKPIDEV.H"
#include "LKPIMM.H"
#include "LKPIEXT.H"
#include "LKPIFBX.H"
#include "LKPIOTH.H"

#endif /* GPUWIN_LKPI_H */
