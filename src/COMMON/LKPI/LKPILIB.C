/*
 * GPUWIN LKPI - library functions: strings, formatting, memory, time,
 * locking and the small kernel services the ported drivers call.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "../GWOS/GWOS.H"

struct module lkpi_this_module = { "gpuwin" };

/* ---- strings ------------------------------------------------------------------ */

/* the string instructions, in the processor's word size: screens are copied
 * with these (the source must not reach over the destination from below) */
#if defined(__x86_64__)
#define LKPI_WORD 8u
#define LKPI_MOVS "rep movsq"
#define LKPI_STOS "rep stosq"
#else
#define LKPI_WORD 4u
#define LKPI_MOVS "rep movsl"
#define LKPI_STOS "rep stosl"
#endif

static inline void lkpi_movsb(u8 **d, const u8 **s, size_t n)
{
	__asm__ __volatile__("cld; rep movsb" : "+D"(*d), "+S"(*s), "+c"(n) : : "memory", "cc");
}

static inline void lkpi_stosb(u8 **d, int c, size_t n)
{
	__asm__ __volatile__("cld; rep stosb" : "+D"(*d), "+c"(n) : "a"(c) : "memory", "cc");
}

void *memset(void *s, int c, size_t n)
{
	u8 *p = s;

	if (n >= 32) {
		size_t h = -(size_t)p & (LKPI_WORD - 1), w;
		size_t v = (size_t)(c & 0xff) * (~(size_t)0 / 255);

		lkpi_stosb(&p, c, h);
		n -= h;
		w = n / LKPI_WORD;
		n %= LKPI_WORD;
		__asm__ __volatile__(LKPI_STOS : "+D"(p), "+c"(w) : "a"(v) : "memory", "cc");
	}
	lkpi_stosb(&p, c, n);
	return s;
}

void *memcpy(void *d, const void *s, size_t n)
{
	u8 *dp = d;
	const u8 *sp = s;

	if (n >= 32) {
		size_t h = -(size_t)dp & (LKPI_WORD - 1), w;

		lkpi_movsb(&dp, &sp, h);
		n -= h;
		w = n / LKPI_WORD;
		n %= LKPI_WORD;
		__asm__ __volatile__(LKPI_MOVS : "+D"(dp), "+S"(sp), "+c"(w) : : "memory", "cc");
	}
	lkpi_movsb(&dp, &sp, n);
	return d;
}

void *memmove(void *d, const void *s, size_t n)
{
	u8 *dp = d;
	const u8 *sp = s;

	if (dp <= sp || dp >= sp + n)
		return memcpy(d, s, n);
	while (n >= 4) {
		n -= 4;
		*(volatile u32 *)(dp + n) = *(const volatile u32 *)(sp + n);
	}
	while (n--)
		((volatile u8 *)dp)[n] = sp[n];
	return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *x = a, *y = b;

	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

size_t strlen(const char *s)
{
	const char *p = s;

	while (*p)
		p++;
	return p - s;
}

size_t strnlen(const char *s, size_t n)
{
	size_t i = 0;

	while (i < n && s[i])
		i++;
	return i;
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++) {
		if (*a != *b)
			return (unsigned char)*a - (unsigned char)*b;
		if (!*a)
			break;
	}
	return 0;
}

int strcasecmp(const char *a, const char *b)
{
	while (*a && tolower(*a) == tolower(*b))
		a++, b++;
	return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++) {
		int c = tolower((unsigned char)*a) - tolower((unsigned char)*b);

		if (c || !*a)
			return c;
	}
	return 0;
}

char *strcpy(char *d, const char *s)
{
	char *r = d;

	while ((*d++ = *s++))
		;
	return r;
}

char *strncpy(char *d, const char *s, size_t n)
{
	size_t i = 0;

	for (; i < n && s[i]; i++)
		d[i] = s[i];
	for (; i < n; i++)
		d[i] = 0;
	return d;
}

size_t strlcpy(char *d, const char *s, size_t n)
{
	size_t len = strlen(s);

	if (n) {
		size_t c = len >= n ? n - 1 : len;

		memcpy(d, s, c);
		d[c] = 0;
	}
	return len;
}

size_t strlcat(char *d, const char *s, size_t n)
{
	size_t dl = strlen(d), sl = strlen(s);

	if (dl < n) {
		size_t c = sl < n - dl - 1 ? sl : n - dl - 1;

		memcpy(d + dl, s, c);
		d[dl + c] = 0;
	}
	return dl + sl;
}

ssize_t sized_strscpy(char *d, const char *s, size_t n)
{
	size_t len = strnlen(s, n);

	if (!n)
		return -E2BIG;
	if (len == n) {
		memcpy(d, s, n - 1);
		d[n - 1] = 0;
		return -E2BIG;
	}
	memcpy(d, s, len + 1);
	return len;
}

char *strcat(char *d, const char *s)
{
	strcpy(d + strlen(d), s);
	return d;
}

char *strchr(const char *s, int c)
{
	for (; *s; s++)
		if (*s == (char)c)
			return (char *)s;
	return c ? NULL : (char *)s;
}

char *strrchr(const char *s, int c)
{
	const char *r = NULL;

	do {
		if (*s == (char)c)
			r = s;
	} while (*s++);
	return (char *)r;
}

char *strstr(const char *h, const char *n)
{
	size_t l = strlen(n);

	if (!l)
		return (char *)h;
	for (; *h; h++)
		if (!strncmp(h, n, l))
			return (char *)h;
	return NULL;
}

char *strsep(char **s, const char *ct)
{
	char *b = *s, *e;

	if (!b)
		return NULL;
	for (e = b; *e; e++) {
		if (strchr(ct, *e)) {
			*e = 0;
			*s = e + 1;
			return b;
		}
	}
	*s = NULL;
	return b;
}

char *skip_spaces(const char *s)
{
	while (isspace(*s))
		s++;
	return (char *)s;
}

unsigned long simple_strtoul(const char *cp, char **endp, unsigned int base)
{
	unsigned long r = 0;

	if (!base) {
		base = 10;
		if (cp[0] == '0') {
			base = 8;
			if ((cp[1] | 32) == 'x' && isxdigit(cp[2])) {
				cp += 2;
				base = 16;
			}
		}
	} else if (base == 16 && cp[0] == '0' && (cp[1] | 32) == 'x') {
		cp += 2;
	}
	for (;; cp++) {
		unsigned int v;

		if (isdigit(*cp))
			v = *cp - '0';
		else if (isxdigit(*cp))
			v = (*cp | 32) - 'a' + 10;
		else
			break;
		if (v >= base)
			break;
		r = r * base + v;
	}
	if (endp)
		*endp = (char *)cp;
	return r;
}

long simple_strtol(const char *cp, char **endp, unsigned int base)
{
	if (*cp == '-')
		return -(long)simple_strtoul(cp + 1, endp, base);
	return simple_strtoul(cp, endp, base);
}

int kstrtoul(const char *s, unsigned int base, unsigned long *res)
{
	char *e;

	*res = simple_strtoul(s, &e, base);
	if (e == s || (*e && *e != '\n'))
		return -EINVAL;
	return 0;
}

int kstrtouint(const char *s, unsigned int base, unsigned int *res)
{
	unsigned long v;
	int r = kstrtoul(s, base, &v);

	*res = (unsigned int)v;
	return r;
}

int kstrtoint(const char *s, unsigned int base, int *res)
{
	char *e;

	*res = (int)simple_strtol(s, &e, base);
	if (e == s || (*e && *e != '\n'))
		return -EINVAL;
	return 0;
}

int kstrtobool(const char *s, bool *res)
{
	if (!s)
		return -EINVAL;
	switch (s[0] | 32) {
	case 'y': case '1': case 't':
		*res = true;
		return 0;
	case 'n': case '0': case 'f':
		*res = false;
		return 0;
	case 'o':
		if ((s[1] | 32) == 'n') { *res = true; return 0; }
		if ((s[1] | 32) == 'f') { *res = false; return 0; }
	}
	return -EINVAL;
}

/* ---- formatting --------------------------------------------------------------- */

struct lkpi_buf { char *p; size_t left; size_t total; };

static void lkpi_put(struct lkpi_buf *b, char c)
{
	if (b->left > 1) {
		*b->p++ = c;
		b->left--;
	}
	b->total++;
}

static void lkpi_num(struct lkpi_buf *b, unsigned long long v, int base, int neg,
		     int width, int prec, int zero, int left, int upper, int plus, int space, int alt)
{
	char tmp[24];
	const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	int n = 0, len;
	char sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;

	do {
		tmp[n++] = dig[v % base];
		v /= base;
	} while (v);
	len = n > prec ? n : prec;
	if (sign)
		len++;
	if (alt && base == 16)
		len += 2;
	if (!left && !zero)
		while (width-- > len)
			lkpi_put(b, ' ');
	if (sign)
		lkpi_put(b, sign);
	if (alt && base == 16) {
		lkpi_put(b, '0');
		lkpi_put(b, upper ? 'X' : 'x');
	}
	if (!left && zero)
		while (width-- > len)
			lkpi_put(b, '0');
	while (prec-- > n)
		lkpi_put(b, '0');
	while (n)
		lkpi_put(b, tmp[--n]);
	while (left && width-- > len)
		lkpi_put(b, ' ');
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
	struct lkpi_buf b = { buf, size, 0 };

	for (; *fmt; fmt++) {
		int width = 0, prec = -1, zero = 0, left = 0, plus = 0, space = 0, alt = 0;
		int lng = 0, sz = 0;
		unsigned long long v;
		const char *s;

		if (*fmt != '%') {
			lkpi_put(&b, *fmt);
			continue;
		}
		for (;;) {
			fmt++;
			if (*fmt == '0') zero = 1;
			else if (*fmt == '-') left = 1;
			else if (*fmt == '+') plus = 1;
			else if (*fmt == ' ') space = 1;
			else if (*fmt == '#') alt = 1;
			else break;
		}
		if (*fmt == '*') {
			width = va_arg(ap, int);
			fmt++;
		}
		while (isdigit(*fmt))
			width = width * 10 + *fmt++ - '0';
		if (*fmt == '.') {
			fmt++;
			prec = 0;
			if (*fmt == '*') {
				prec = va_arg(ap, int);
				fmt++;
			}
			while (isdigit(*fmt))
				prec = prec * 10 + *fmt++ - '0';
		}
		while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' || *fmt == 't' || *fmt == 'L') {
			if (*fmt == 'l' || *fmt == 'L')
				lng++;
			if (*fmt == 'z' || *fmt == 't')
				sz = 1;
			fmt++;
		}
		switch (*fmt) {
		case 'd':
		case 'i': {
			long long sv = lng >= 2 ? va_arg(ap, long long) :
				       lng || sz ? (long long)va_arg(ap, long) : va_arg(ap, int);

			lkpi_num(&b, sv < 0 ? -(unsigned long long)sv : (unsigned long long)sv, 10, sv < 0,
				 width, prec < 0 ? 1 : prec, zero, left, 0, plus, space, 0);
			break;
		}
		case 'u':
		case 'x':
		case 'X':
		case 'o':
			v = lng >= 2 ? va_arg(ap, unsigned long long) :
			    lng || sz ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
			lkpi_num(&b, v, *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16, 0, width,
				 prec < 0 ? 1 : prec, zero, left, *fmt == 'X', 0, 0, alt);
			break;
		case 'p': {
			const void *pv = va_arg(ap, void *);
			char ext = fmt[1];

			v = (unsigned long)pv;
			if (ext == 'V' && pv) {
				/* struct va_format: a nested format */
				const struct va_format *vf = pv;
				char tmp[384];
				va_list aq;
				const char *t;

				va_copy(aq, *vf->va);
				vsnprintf(tmp, sizeof(tmp), vf->fmt, aq);
				va_end(aq);
				for (t = tmp; *t; t++)
					lkpi_put(&b, *t);
				fmt++;
				break;
			}
			if (ext == 'e') {
				/* error pointer: its number */
				lkpi_num(&b, -(long)v, 10, (long)v < 0, 0, 1, 0, 0, 0, 0, 0, 0);
				fmt++;
				break;
			}
			if (ext == '4' && fmt[2] == 'c' && fmt[3] == 'c' && pv) {
				u32 cc = *(const u32 *)pv;
				int k;

				for (k = 0; k < 4; k++) {
					char ch = (char)(cc >> (8 * k));

					lkpi_put(&b, ch >= 32 && ch < 127 ? ch : '.');
				}
				fmt += 3;
				break;
			}
			if (ext == 'h' && pv) {
				/* %*ph: width bytes in hex */
				const u8 *hp = pv;
				int k, nb = width > 0 ? width : 1;

				for (k = 0; k < nb && k < 64; k++) {
					if (k)
						lkpi_put(&b, ' ');
					lkpi_num(&b, hp[k], 16, 0, 2, 1, 1, 0, 0, 0, 0, 0);
				}
				fmt++;
				while (fmt[1] == 'N' || fmt[1] == 'C' || fmt[1] == 'D')
					fmt++;
				break;
			}
			if (ext == 'a' && pv) {
				/* %pa, %pad: the address the pointer points to */
				u64 a64 = fmt[2] == 'd' ? *(const dma_addr_t *)pv : *(const phys_addr_t *)pv;

				lkpi_put(&b, '0');
				lkpi_put(&b, 'x');
				lkpi_num(&b, a64, 16, 0, 0, 1, 0, 0, 0, 0, 0, 0);
				fmt++;
				if (fmt[1] == 'd' || fmt[1] == 'p')
					fmt++;
				break;
			}
			while (isalnum(fmt[1]))
				fmt++;  /* other %pX extensions print as plain pointers */
			lkpi_num(&b, v, 16, 0, 2 * (int)sizeof(void *), 1, 1, 0, 0, 0, 0, 0);
			break;
		}
		case 'c':
			lkpi_put(&b, (char)va_arg(ap, int));
			break;
		case 's': {
			int n;

			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			n = (int)strnlen(s, prec < 0 ? (size_t)-1 : (size_t)prec);
			while (!left && width-- > n)
				lkpi_put(&b, ' ');
			while (n--)
				lkpi_put(&b, *s++);
			while (left && width-- > (int)strnlen(s, 0))
				lkpi_put(&b, ' ');
			break;
		}
		case '%':
			lkpi_put(&b, '%');
			break;
		default:
			lkpi_put(&b, '%');
			lkpi_put(&b, *fmt);
			break;
		}
	}
	if (size)
		*b.p = 0;
	return (int)b.total;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return r;
}

int scnprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	if (!size)
		return 0;
	return r >= (int)size ? (int)size - 1 : r;
}

int sprintf(char *buf, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprintf(buf, 1 << 20, fmt, ap);
	va_end(ap);
	return r;
}

char *kasprintf(gfp_t gfp, const char *fmt, ...)
{
	va_list ap;
	char *p;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	p = kmalloc(n + 1, gfp);
	if (p) {
		va_start(ap, fmt);
		vsnprintf(p, n + 1, fmt, ap);
		va_end(ap);
	}
	return p;
}

/* minimal sscanf: %d %u %x %s %c and literals */
int sscanf(const char *buf, const char *fmt, ...)
{
	va_list ap;
	int n = 0;

	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		if (isspace(*fmt)) {
			buf = skip_spaces(buf);
			continue;
		}
		if (*fmt != '%') {
			if (*buf != *fmt)
				break;
			buf++;
			continue;
		}
		fmt++;
		while (*fmt == 'l' || *fmt == 'h')
			fmt++;
		buf = skip_spaces(buf);
		if (*fmt == 'd' || *fmt == 'u' || *fmt == 'x' || *fmt == 'i') {
			char *e;
			long v = *fmt == 'x' ? (long)simple_strtoul(buf, &e, 16) : simple_strtol(buf, &e, 10);

			if (e == buf)
				break;
			*va_arg(ap, int *) = (int)v;
			buf = e;
			n++;
		} else if (*fmt == 's') {
			char *d = va_arg(ap, char *);

			while (*buf && !isspace(*buf))
				*d++ = *buf++;
			*d = 0;
			n++;
		} else if (*fmt == 'c') {
			*va_arg(ap, char *) = *buf++;
			n++;
		} else {
			break;
		}
	}
	va_end(ap);
	return n;
}

int lkpi_quiet;
int lkpi_debug;

int lkpi_printk(const char *fmt, ...)
{
	char line[512];
	const char *f = fmt;
	va_list ap;
	int r;

	if (lkpi_quiet && !(f[0] == '\001' && f[1] <= '3'))
		return 0;
	if (lkpi_quiet)
		return 0;
	if (f[0] == '\001' && f[1])
		f += 2;
	va_start(ap, fmt);
	r = vsnprintf(line, sizeof(line), f, ap);
	va_end(ap);
	gwos_log(line);
	return r;
}

const char *lkpi_dev_name(const struct device *dev)
{
	if (!dev)
		return "(no device)";
	return dev->init_name ? dev->init_name : dev->name;
}

void lkpi_bug(const char *file, int line)
{
	lkpi_printk("GPUWIN: BUG at %s:%d\n", file, line);
	for (;;)
		cpu_relax();
}

/* ---- arithmetic ------------------------------------------------------------------ */

u64 lkpi_div64(u64 n, u64 d)
{
	return n / d;
}

unsigned long int_sqrt(unsigned long x)
{
	unsigned long b, m, y = 0;

	if (x <= 1)
		return x;
	m = 1UL << (BITS_PER_LONG - 2);
	while (m > x)
		m >>= 2;
	while (m) {
		b = y + m;
		y >>= 1;
		if (x >= b) {
			x -= b;
			y += m;
		}
		m >>= 2;
	}
	return y;
}

/* ---- memory ----------------------------------------------------------------------- */

/* a 16-byte header before each block keeps its size for krealloc and ksize,
 * and a mark that kfree checks: a block not from kmalloc, or freed twice, is
 * reported with its caller and left alone (the Windows pools stop the
 * system on a bad free) */
#define LKPI_KHDR 16
#define LKPI_KMARK 0x4c414d4bu	/* "KMAL" */
#define LKPI_KVMARK 0x4c414d56u	/* "VMAL": kvmalloc, on the list lkpi_vranges */
#define LKPI_KDEAD 0x44414544u	/* "DEAD" */

static void *lkpi_kvalloc(size_t size, gfp_t flags, u32 caller);

/* Drivers hand small blocks to the GPU by one address (sg_init_one, dma_map_single):
 * in Linux up to a page of kmalloc's memory is one piece of physical memory. The heap of
 * Windows 3.x and 9x puts blocks across page borders, and the pages lie anywhere. */
static bool lkpi_split(const u8 *p, size_t size)
{
	const u8 *q = PTR_ALIGN(p + 1, PAGE_SIZE);

	return size && size <= PAGE_SIZE && q < p + size && gwos_virt_to_phys(q) != gwos_virt_to_phys(p) + (q - p);
}

void *kmalloc(size_t size, gfp_t flags)
{
	u8 *p;

	(void)flags;
	if (size > (size_t)-1 - LKPI_KHDR)
		return NULL;
	p = gwos_alloc(size + LKPI_KHDR);
	if (!p)
		return NULL;
	if (lkpi_split(p + LKPI_KHDR, size)) {
		gwos_free(p);
		return lkpi_kvalloc(size, flags, (u32)(unsigned long)__builtin_return_address(0));
	}
	/* 0: the size (4 or 8 bytes), 8: the mark, 12: the caller's address
	 * (its low 32 bits on 64-bit builds), for heap reports */
	*(size_t *)p = size;
	*(u32 *)(p + 8) = LKPI_KMARK;
	*(u32 *)(p + 12) = (u32)(unsigned long)__builtin_return_address(0);
	return p + LKPI_KHDR;
}

size_t ksize(const void *p)
{
	return p ? *(const size_t *)((const u8 *)p - LKPI_KHDR) : 0;
}

void *krealloc(const void *p, size_t size, gfp_t flags)
{
	size_t old = ksize(p);
	void *n;

	if (!size) {
		kfree(p);
		return ZERO_SIZE_PTR;
	}
	if (p && size <= old)
		return (void *)p;
	n = kmalloc(size, flags);
	if (n && p) {
		memcpy(n, p, old);
		kfree(p);
	}
	return n;
}

void *kzalloc(size_t size, gfp_t flags)
{
	return kmalloc(size, flags);  /* gwos_alloc returns zeroed memory */
}

void *kcalloc(size_t n, size_t size, gfp_t flags)
{
	if (size && n > (size_t)-1 / size)
		return NULL;
	return kmalloc(n * size, flags);
}

/* kvmalloc and vmalloc blocks of more than a page start on a page, and a
 * driver that asks is_vmalloc_addr before it hands one to the GPU lists its
 * pages one by one */
struct lkpi_vrange { struct lkpi_vrange *next; const u8 *p; size_t size; void *raw; };
static struct lkpi_vrange *lkpi_vranges;

void *kvmalloc(size_t size, gfp_t flags)
{
	if (size <= PAGE_SIZE)
		return kmalloc(size, flags);
	return lkpi_kvalloc(size, flags, (u32)(unsigned long)__builtin_return_address(0));
}

static void *lkpi_kvalloc(size_t size, gfp_t flags, u32 caller)
{
	struct lkpi_vrange *v;
	u8 *p, *raw;

	if (size > (size_t)-1 - PAGE_SIZE - LKPI_KHDR)
		return NULL;
	v = gwos_alloc(sizeof(*v));     /* (not kmalloc, which may come here itself) */
	raw = v ? gwos_alloc(size + PAGE_SIZE + LKPI_KHDR) : NULL;
	if (!raw) {
		if (v)
			gwos_free(v);
		return NULL;
	}
	/* kmalloc's header before the page, for ksize and kfree */
	p = PTR_ALIGN(raw + LKPI_KHDR, PAGE_SIZE);
	*(size_t *)(p - LKPI_KHDR) = size;
	*(u32 *)(p - LKPI_KHDR + 8) = LKPI_KVMARK;
	*(u32 *)(p - LKPI_KHDR + 12) = caller;
	v->p = p;
	v->size = size;
	v->raw = raw;
	v->next = lkpi_vranges;
	lkpi_vranges = v;
	return p;
}

int lkpi_is_vmalloc(const void *p)
{
	const struct lkpi_vrange *v;

	for (v = lkpi_vranges; v; v = v->next)
		if ((const u8 *)p >= v->p && (const u8 *)p < v->p + v->size)
			return 1;
	return 0;
}

/* off the list: what the OS gave */
static void *lkpi_vrange_drop(const void *p)
{
	struct lkpi_vrange **pp, *v;

	for (pp = &lkpi_vranges; (v = *pp) != NULL; pp = &v->next)
		if (v->p == p) {
			void *raw = v->raw;

			*pp = v->next;
			gwos_free(v);
			return raw;
		}
	return NULL;
}

void kfree(const void *p)
{
	u32 *mark;

	if (!p || p == ZERO_SIZE_PTR)
		return;
	mark = (u32 *)((u8 *)p - LKPI_KHDR + 8);
	if (!((unsigned long)p & 7) && *mark == LKPI_KVMARK) {
		*mark = LKPI_KDEAD;
		gwos_free(lkpi_vrange_drop(p));
		return;
	} else if (((unsigned long)p & 7) || *mark != LKPI_KMARK) {
		printk("LKPI: kfree(%p) %s, from %p\n", p,
		       ((unsigned long)p & 7) || *mark != LKPI_KDEAD ? "not from kmalloc" : "twice",
		       __builtin_return_address(0));
		return;
	}
	*mark = LKPI_KDEAD;
	gwos_free((u8 *)p - LKPI_KHDR);
}

void *kmemdup(const void *p, size_t size, gfp_t flags)
{
	void *r = kmalloc(size, flags);

	if (r)
		memcpy(r, p, size);
	return r;
}

char *kstrdup(const char *s, gfp_t flags)
{
	return s ? kmemdup(s, strlen(s) + 1, flags) : NULL;
}

void *vmalloc(unsigned long size)
{
	return kvmalloc(size, GFP_KERNEL);
}

void *vzalloc(unsigned long size)
{
	return kvmalloc(size, GFP_KERNEL);
}

void vfree(const void *p)
{
	kfree(p);
}

/* device memory: 32-bit accesses, on addresses that are a multiple of 4 on
 * the device's side; bytes only at the ends */
void memset_io(volatile void *d, int c, size_t n)
{
	u8 *p = (u8 *)d;
	size_t h = min_t(size_t, -(size_t)p & 3, n), w;

	lkpi_stosb(&p, c, h);
	n -= h;
	w = n / 4;
	__asm__ __volatile__("rep stosl" : "+D"(p), "+c"(w) : "a"((u32)(c & 0xff) * 0x01010101u) : "memory", "cc");
	lkpi_stosb(&p, c, n & 3);
}

void memcpy_toio(volatile void *d, const void *s, size_t n)
{
	u8 *dp = (u8 *)d;
	const u8 *sp = s;
	size_t h = min_t(size_t, -(size_t)dp & 3, n), w;

	lkpi_movsb(&dp, &sp, h);
	n -= h;
	w = n / 4;
	__asm__ __volatile__("rep movsl" : "+D"(dp), "+S"(sp), "+c"(w) : : "memory", "cc");
	lkpi_movsb(&dp, &sp, n & 3);
}

void memcpy_fromio(void *d, const volatile void *s, size_t n)
{
	u8 *dp = d;
	const u8 *sp = (const u8 *)s;
	size_t h = min_t(size_t, -(size_t)sp & 3, n), w;

	lkpi_movsb(&dp, &sp, h);
	n -= h;
	w = n / 4;
	__asm__ __volatile__("rep movsl" : "+D"(dp), "+S"(sp), "+c"(w) : : "memory", "cc");
	lkpi_movsb(&dp, &sp, n & 3);
}

/* ioremaps are listed, so that a mapping's physical address can be found
 * (lkpi_iomem_to_phys: GWKMS hands front-ends the physical address of a
 * DRM buffer in a PCI aperture) */
#define LKPI_IOMAPS 64
static struct { u8 *virt; phys_addr_t phys; size_t size; } lkpi_iomaps[LKPI_IOMAPS];

void *ioremap(phys_addr_t phys, size_t size)
{
	void *v = gwos_map_phys(phys, size, 0);
	int i;

	for (i = 0; v && i < LKPI_IOMAPS; i++)
		if (!lkpi_iomaps[i].virt) {
			lkpi_iomaps[i].virt = v;
			lkpi_iomaps[i].phys = phys;
			lkpi_iomaps[i].size = size;
			break;
		}
	return v;
}

void iounmap(volatile void *addr)
{
	int i;

	for (i = 0; i < LKPI_IOMAPS; i++)
		if (lkpi_iomaps[i].virt == (u8 *)addr)
			lkpi_iomaps[i].virt = NULL;
	gwos_unmap_phys((void *)addr, 0);
}

phys_addr_t lkpi_iomem_to_phys(const volatile void *addr)
{
	int i;

	for (i = 0; i < LKPI_IOMAPS; i++)
		if (lkpi_iomaps[i].virt && (const u8 *)addr >= lkpi_iomaps[i].virt &&
		    (const u8 *)addr < lkpi_iomaps[i].virt + lkpi_iomaps[i].size)
			return lkpi_iomaps[i].phys + ((const u8 *)addr - lkpi_iomaps[i].virt);
	return 0;
}

phys_addr_t virt_to_phys(volatile void *addr)
{
	return gwos_virt_to_phys((const void *)addr);
}

void *phys_to_virt(phys_addr_t addr)
{
	return gwos_map_phys(addr, PAGE_SIZE, 0);
}

/* ---- time -------------------------------------------------------------------------- */

unsigned long lkpi_jiffies(void)
{
	return (unsigned long)(gwos_time_ns() / 1000000ULL);
}

u64 ktime_get_ns(void)
{
	return gwos_time_ns();
}

void udelay(unsigned long us)
{
	gwos_udelay(us);
}

void ndelay(unsigned long ns)
{
	gwos_udelay((ns + 999) / 1000);
}

void mdelay(unsigned long ms)
{
	while (ms--)
		gwos_udelay(1000);
}


/* ---- locking ----------------------------------------------------------------------- */

void lkpi_spin_lock(spinlock_t *l)
{
	while (__sync_lock_test_and_set(&l->locked, 1))
		while (l->locked)
			cpu_relax();
}

void lkpi_spin_unlock(spinlock_t *l)
{
	__sync_lock_release(&l->locked);
}

#if defined(__i386__) && !defined(__GCC_HAVE_SYNC_COMPARE_AND_SWAP_8)
/* the 486 has no CMPXCHG8B: GCC calls this for 64-bit compare and swap
 * (GPUWIN runs on one processor at a time, interrupts held off is enough) */
unsigned long long __sync_val_compare_and_swap_8(volatile void *p, unsigned long long o,
						 unsigned long long n)
{
	volatile unsigned long long *v = p;
	unsigned long f = gwos_irq_save();
	unsigned long long old = *v;

	if (old == o)
		*v = n;
	gwos_irq_restore(f);
	return old;
}
#endif

unsigned long lkpi_irq_save(void)
{
	return gwos_irq_save();
}

void lkpi_irq_restore(unsigned long f)
{
	gwos_irq_restore(f);
}

void mutex_init(struct mutex *m)
{
	spin_lock_init(&m->lock);
	m->owner = NULL;
}

/* ---- DMI: GPUWIN does not apply laptop-specific quirks from DMI tables ---------------- */

int dmi_check_system(const struct dmi_system_id *list)
{
	(void)list;
	return 0;
}

const char *dmi_get_system_info(int field)
{
	(void)field;
	return NULL;
}
