/*
 * GWDOS - the 32-bit side of the DOS host of GPUWIN's GPU drivers.
 *
 * Windows 1.x and 2.x (and Windows 3.x in real mode) run in real mode: no
 * VxD, no protected-mode API. GWDOS.COM, loaded before Windows, keeps the
 * same GPU driver image that GPUWIN.386 uses on Windows 3.x (<BASE>.BIN,
 * tools/MKGWBIN.PY) in extended memory and switches the processor to 32-bit
 * protected mode (flat, no paging, interrupts off) for each call. This file
 * is what the image needs there: memory, files (through MS-DOS while GWDOS
 * installs), the log; and what a real-mode display driver needs: video
 * memory above 1 MB read and written for it (GWV_PUT, GWV_GET), from a copy
 * in extended memory where reading the card would be slow.
 *
 * GWDOS.ASM calls the jump table at the start (GWDOSE.S, cdecl):
 *   +0  int gwd_init(struct gwd_param *p)    adapters found, < 0: failed
 *   +5  void gwd_call(struct gwd_regs *r)    one API call (GWVXDAPI.H)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <stdarg.h>
#include "../GWOS/GWOS.H"
#include "../GWOS/VXD/GWOSVXD.H"
#include "../W9X/GWVXDAPI.H"
#include "GWDOS.H"

/* Client_Reg_Struc as the image's gwv_api reads it (GWVXDC.C) */
struct gwv_crs {
	gw_u32 edi, esi, ebp, res0, ebx, edx, ecx, eax, error, eip;
	gw_u16 cs, r1;
	gw_u32 eflags, esp;
	gw_u16 ss, r2, es, r3, ds, r4, fs, r5, gs, r6;
};

static struct gwd_param par, *gp = &par; /* a copy: GWDOS.COM's own goes away */
static int gwd_files;                   /* MS-DOS can be called (installation only) */
static gw_u8 *img;                      /* the driver image */
static int gwd_nad;
static gw_u8 *mbox;                     /* the caller's mailbox */
static gw_u32 mbox_size;

static inline void outb_(gw_u8 v, gw_u16 p) { __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"(p)); }
static inline void outl_(gw_u32 v, gw_u16 p) { __asm__ __volatile__("outl %0, %w1" : : "a"(v), "Nd"(p)); }
static inline gw_u32 inl_(gw_u16 p) { gw_u32 v; __asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"(p)); return v; }

void *memcpy(void *d, const void *s, gw_size n)
{
	void *r = d;
	gw_u32 k = n >> 2;

	__asm__ __volatile__("cld; rep movsl; mov %3, %0; rep movsb"
			     : "+&c"(k), "+&D"(d), "+&S"(s) : "r"(n & 3) : "memory");
	return r;
}

void *memset(void *d, int c, gw_size n)
{
	void *r = d;
	gw_u32 k = n >> 2, v = (gw_u8)c * 0x01010101u;

	__asm__ __volatile__("cld; rep stosl; mov %2, %0; rep stosb"
			     : "+&c"(k), "+&D"(d) : "r"(n & 3), "a"(v) : "memory");
	return r;
}

static void move_down(void *d, const void *s, gw_u32 n)     /* overlapping, d above s */
{
	gw_u8 *p = (gw_u8 *)d + n;
	const gw_u8 *q = (const gw_u8 *)s + n;

	while (n--)
		*--p = *--q;
}

static int slen(const char *s)
{
	int n = 0;

	while (s[n])
		n++;
	return n;
}

/* ---- text: %s %u %x (with a width), %c ------------------------------------------ */

static int fmt_(char *o, int max, const char *f, va_list ap)
{
	int n = 0;

	while (*f && n < max - 1) {
		char t[12], pad = ' ';
		int w = 0, k = 0;
		gw_u32 v, base = 10;

		if (*f != '%') {
			o[n++] = *f++;
			continue;
		}
		f++;
		if (*f == '0')
			pad = '0';
		while (*f >= '0' && *f <= '9')
			w = w * 10 + *f++ - '0';
		if (*f == 's') {
			const char *s = va_arg(ap, const char *);

			while (*s && n < max - 1) {
				o[n++] = *s++;
				w--;
			}
			while (w-- > 0 && n < max - 1)
				o[n++] = ' ';
			f++;
			continue;
		}
		if (*f == 'c') {
			o[n++] = (char)va_arg(ap, int);
			f++;
			continue;
		}
		if (*f == 'x')
			base = 16;
		v = va_arg(ap, gw_u32);
		do {
			t[k++] = "0123456789abcdef"[v % base];
			v /= base;
		} while (v);
		for (; w > k && n < max - 1; w--)
			o[n++] = pad;
		while (k && n < max - 1)
			o[n++] = t[--k];
		f++;
	}
	o[n] = 0;
	return n;
}

/* the log: kept in extended memory (GWDOS /L prints it), port E9h too */
#define LOG_SIZE 65536u
static char *logb;
static gw_u32 log_head;

static void svc_dbg(const char *s)
{
	while (*s) {
		if (gp->flags & GWD_F_E9)
			outb_((gw_u8)*s, 0xe9);
		if (logb)
			logb[log_head++ % LOG_SIZE] = *s;
		s++;
	}
}

static void logf_(const char *f, ...)
{
	char b[200];
	va_list ap;

	va_start(ap, f);
	fmt_(b, sizeof(b), f, ap);
	va_end(ap);
	svc_dbg(b);
}

/* ---- MS-DOS ---------------------------------------------------------------------- */

/* INT 21h in real mode; the carry flag of its answer */
static int dos(gw_u32 ax, gw_u32 bx, gw_u32 cx, gw_u32 dx, gw_u32 ds)
{
	struct gwd_rm *q = (struct gwd_rm *)gp->rm;

	q->ax = (gw_u16)ax;
	q->bx = (gw_u16)bx;
	q->cx = (gw_u16)cx;
	q->dx = (gw_u16)dx;
	q->ds = (gw_u16)ds;
	((void (*)(void))gp->rmint)();
	return q->flags & 1;
}
#define RMQ ((struct gwd_rm *)gp->rm)

static void say(const char *f, ...)
{
	char *b = (char *)gp->buf;
	va_list ap;
	int n;

	if (!gwd_files)
		return;
	va_start(ap, f);
	n = fmt_(b, 400, f, ap);
	va_end(ap);
	dos(0x4000, 1, n, 0, gp->buf_seg);
}

static gw_u32 svc_open(const char *name)
{
	char *b = (char *)gp->buf;
	int n = slen(gp->dir);

	if (!gwd_files)
		return 0xffffffffu;
	memcpy(b, gp->dir, n);
	memcpy(b + n, name, slen(name) + 1);
	if (dos(0x3d00, 0, 0, 0, gp->buf_seg)) {
		logf_("GWDOS: %s: DOS error %u\n", b, RMQ->ax);
		return 0xffffffffu;
	}
	return RMQ->ax;
}

static int svc_read(gw_u32 h, gw_u32 off, void *buf, gw_u32 len)
{
	gw_u8 *d = buf;

	if (!gwd_files || dos(0x4200, h, off >> 16, off & 0xffff, gp->buf_seg))
		return -1;
	while (len) {
		gw_u32 n = len < gp->buf_size ? len : gp->buf_size;

		if (dos(0x3f00, h, n, 0, gp->buf_seg) || !RMQ->ax)
			return -1;
		n = RMQ->ax;
		memcpy(d, (void *)gp->buf, n);
		d += n;
		len -= n;
	}
	return 0;
}

static void svc_close(gw_u32 h)
{
	if (gwd_files)
		dos(0x3e00, h, 0, 0, gp->buf_seg);
}

static gw_u32 file_size(gw_u32 h)
{
	if (dos(0x4202, h, 0, 0, gp->buf_seg))
		return 0;
	return ((gw_u32)RMQ->dx << 16) | RMQ->ax;
}

/* ---- memory ------------------------------------------------------------------------ */

/* one address-ordered list of all blocks, free neighbours joined; a block
 * starts with 16 bytes, its data is 16-byte aligned. Blocks of up to 1 KB
 * wait after their use in a list per size: the drivers ask for them often */
struct blk {
	struct blk *next, *prev;        /* neighbours by address */
	gw_u32 size;                    /* of the data */
	gw_u32 used;                    /* BLK_USED, BLK_QUICK or BLK_FREE */
};
#define BLK_FREE 0u
#define BLK_USED 0x55534544u
#define BLK_QUICK 0x51554943u
#define QUICK_MAX 1024u
static struct blk *heap, *rover;
static struct blk *quick[QUICK_MAX / 16 + 1];
static gw_u32 heap_free, heap_low;

static void heap_init(gw_u32 lo, gw_u32 hi)
{
	lo = (lo + 15) & ~15u;
	hi &= ~15u;
	heap = rover = (struct blk *)lo;
	heap->next = heap->prev = 0;
	heap->size = hi - lo - sizeof(struct blk);
	heap->used = BLK_FREE;
	heap_free = heap_low = heap->size;
}

/* cut the block b after size bytes when the rest is worth it */
static void blk_split(struct blk *b, gw_u32 size)
{
	struct blk *r;

	if (b->size < size + sizeof(struct blk) + 32)
		return;
	r = (struct blk *)((gw_u8 *)(b + 1) + size);
	r->size = b->size - size - sizeof(struct blk);
	r->used = BLK_FREE;
	r->next = b->next;
	r->prev = b;
	if (r->next)
		r->next->prev = r;
	b->next = r;
	b->size = size;
}

static void *blk_take(struct blk *b)
{
	b->used = BLK_USED;
	heap_free = heap_free > b->size + sizeof(struct blk) ? heap_free - b->size - sizeof(struct blk) : 0;
	if (heap_free < heap_low)
		heap_low = heap_free;
	return memset(b + 1, 0, b->size);
}

static void *svc_alloc(gw_u32 size)
{
	struct blk *b, *start;

	size = size ? (size + 15) & ~15u : 16;
	if (size <= QUICK_MAX && (b = quick[size / 16]) != 0) {
		quick[size / 16] = *(struct blk **)(b + 1);
		b->used = BLK_USED;
		return memset(b + 1, 0, b->size);
	}
	start = b = rover;
	do {
		if (b->used == BLK_FREE && b->size >= size) {
			blk_split(b, size);
			rover = b->next ? b->next : heap;
			return blk_take(b);
		}
		b = b->next ? b->next : heap;
	} while (b != start);
	logf_("GWDOS: no memory for %u bytes (%u free)\n", size, heap_free);
	return 0;
}

static void svc_free(void *p)
{
	struct blk *b = (struct blk *)p - 1;

	if (!p)
		return;
	if (b->used != BLK_USED) {
		logf_("GWDOS: free of %x, not a block in use\n", (gw_u32)p);
		return;
	}
	if (b->size <= QUICK_MAX) {
		*(struct blk **)p = quick[b->size / 16];
		quick[b->size / 16] = b;
		b->used = BLK_QUICK;
		return;
	}
	b->used = BLK_FREE;
	heap_free += b->size + sizeof(struct blk);
	if (b->next && b->next->used == BLK_FREE) {
		struct blk *n = b->next;

		if (rover == n)
			rover = b;
		b->size += n->size + sizeof(struct blk);
		b->next = n->next;
		if (b->next)
			b->next->prev = b;
	}
	if (b->prev && b->prev->used == BLK_FREE) {
		struct blk *n = b->prev;

		if (rover == b)
			rover = n;
		n->size += b->size + sizeof(struct blk);
		n->next = b->next;
		if (n->next)
			n->next->prev = n;
	}
}

/* page aligned (paging is off: every block is contiguous) */
static void *svc_contig(gw_u32 size, gw_u32 *phys)
{
	struct blk *b;

	size = (size + 4095) & ~4095u;
	for (b = heap; b; b = b->next) {
		gw_u32 lo = (gw_u32)(b + 1), at = (lo + 4095) & ~4095u;

		if (b->used != BLK_FREE)
			continue;
		if (at != lo && at - lo < sizeof(struct blk) + 32)
			at += 4096;             /* room for a block before it */
		if (b->size < size + (at - lo))
			continue;
		if (at != lo) {
			blk_split(b, at - lo - sizeof(struct blk));
			b = b->next;
		}
		blk_split(b, size);
		*phys = (gw_u32)(b + 1);
		return blk_take(b);
	}
	*phys = 0;
	logf_("GWDOS: no memory for %u contiguous bytes\n", size);
	return 0;
}

static void *svc_map(gw_u32 phys, gw_u32 size)
{
	(void)size;
	return (void *)phys;
}

static gw_u64 svc_phys(const void *lin)
{
	return (gw_u32)lin;
}

static const struct gwvxd_svc svc = {
	svc_alloc, svc_free, svc_map, svc_dbg, svc_contig, svc_phys, svc_open, svc_read, svc_close,
};

/* ---- the driver image ---------------------------------------------------------------- */

static gw_u32 pci_rd(unsigned bus, unsigned dev, unsigned fn, unsigned off)
{
	outl_(0x80000000u | bus << 16 | dev << 11 | fn << 8 | off, 0xcf8);
	return inl_(0xcfc);
}

static const char *base_of(gw_u32 ven)
{
	switch (ven) {
	case 0x1002: return "GWAMD";
	case 0x8086: return "GWINTEL";
	case 0x10de: case 0x12d2: return "GWNV";
	case 0x1234: case 0x4321: case 0x1013: case 0x1b36: case 0x1af4: case 0x15ad: case 0x80ee: return "GWVIRT";
	case 0x5333: case 0x102b: case 0x121a: case 0x1023: case 0x102c: case 0x1039: case 0x18ca: case 0x1106:
	case 0x10c8: case 0x3d3d: case 0x104a: case 0x126f: case 0x1a03: case 0xedd8: return "GWOTHER";
	}
	return 0;
}

/* the packages for the display adapters: the one that has the VGA first */
static gw_u32 ad_id[8];                 /* PCI IDs: device << 16 | vendor */
static int ad_n;

static int adapters(const char **name, int max)
{
	unsigned bus, dev, fn, pass;
	int n = 0, i;

	for (pass = 0; pass < 2; pass++)
		for (bus = 0; bus < 256; bus++)
			for (dev = 0; dev < 32; dev++)
				for (fn = 0; fn < 8; fn++) {
					gw_u32 id = pci_rd(bus, dev, fn, 0), cmd;
					const char *b;

					if ((id & 0xffff) == 0xffff || !(id & 0xffff)) {
						if (!fn)
							break;
						continue;
					}
					cmd = pci_rd(bus, dev, fn, 4);
					if (pci_rd(bus, dev, fn, 8) >> 24 == 3 && (cmd & 1) == !pass &&
					    (b = base_of(id & 0xffff)) != 0) {
						for (i = 0; i < n && name[i] != b; i++)
							;
						if (i == n && n < max)
							name[n++] = b;
						/* Cirrus Logic: QEMU's or a real card */
						if (b[2] == 'V' && (id & 0xffff) == 0x1013 && n < max)
							name[n++] = "GWOTHER";
						if (ad_n < 8)
							ad_id[ad_n++] = id;
					}
					if (!fn && !(pci_rd(bus, dev, fn, 12) & 0x800000))
						break;
				}
	return n;
}

/* does the driver file have one of the adapters (its PCI IDs come after the
 * data; none: it is the only file of its vendor) */
static int file_ids(gw_u32 h, const gw_u32 *hdr)
{
	gw_u32 *ids, i;
	int j, ok = !hdr[6];

	ids = ok ? 0 : svc_alloc(hdr[6] * 4);
	if (ids && !svc_read(h, 32 + hdr[5] * 4 + hdr[4], ids, hdr[6] * 4))
		for (i = 0; i < hdr[6] && !ok; i++)
			for (j = 0; j < ad_n; j++)
				if (ids[i] == ad_id[j])
					ok = 1;
	svc_free(ids);
	return ok;
}

/* <base>.BIN, or the one of <base>1.BIN, <base>2.BIN, ... with the adapter;
 * 0: none, -1: a file, but not for this adapter */
static int load_image(const char *base)
{
	char name[16];
	gw_u32 hdr[8], h, *rel, i, bad = 0, pa;
	int n, part, any = 0;

	for (part = 0; ; part++) {
		if (part == 10)
			return any ? -1 : 0;
		n = slen(base);
		memcpy(name, base, n);
		if (part)
			name[n++] = '0' + part;
		memcpy(name + n, ".BIN", 5);
		h = svc_open(name);
		if (h == 0xffffffffu) {
			if (part)
				return any ? -1 : 0;
			continue;
		}
		any = 1;
		if (svc_read(h, 0, hdr, 32) || hdr[0] != 0x4C425747u || hdr[1] != 0x0031424Fu ||
		    file_size(h) < 32 + hdr[5] * 4 + hdr[4] + hdr[6] * 4)
			say("%s is not a GPUWIN driver image.\r\n", name);
		else if (file_ids(h, hdr))
			break;
		svc_close(h);
	}
	img = svc_contig(hdr[3], &pa);
	rel = svc_alloc(hdr[5] * 4 + 4);
	if (!img || !rel) {
		say("Not enough extended memory for %s (%u KB).\r\n", name, hdr[3] >> 10);
		svc_close(h);
		return 0;
	}
	if (svc_read(h, 32, rel, hdr[5] * 4) || svc_read(h, 32 + hdr[5] * 4, img, hdr[4])) {
		say("%s could not be read.\r\n", name);
		svc_close(h);
		return 0;
	}
	svc_close(h);
	for (i = 0; i < hdr[5]; i++)
		if (rel[i] + 4 <= hdr[3])
			*(gw_u32 *)(img + rel[i]) += (gw_u32)img - hdr[2];
		else
			bad = 1;
	svc_free(rel);
	logf_("GWDOS: %s at %x, %u KB, %u relocations\n", name, (gw_u32)img, hdr[3] >> 10, hdr[5]);
	return !bad;
}

/* the image's gwv_api with a mailbox of ours; AX of the answer */
static gw_u32 api(gw_u32 fn, gw_u32 bx, gw_u32 cx, gw_u32 dx, void *mb, gw_u32 size, struct gwv_crs *out)
{
	struct gwv_crs c;

	memset(&c, 0, sizeof(c));
	c.eax = fn;
	c.ebx = bx;
	c.ecx = cx;
	c.edx = dx;
	((void (*)(struct gwv_crs *, void *, gw_u32))(img + 5))(&c, mb, size);
	if (out)
		*out = c;
	return c.eax & 0xffff;
}

/* ---- the screen of the current mode ------------------------------------------------- */

struct screen {
	int on;                         /* a mode is set */
	gw_u32 a;                       /* its adapter */
	gw_u8 *fb;                      /* its first visible byte */
	gw_u32 pitch, w, h, Bpp, size;
	gw_u8 *copy;                    /* the screen in extended memory (reads) */
	int flush;                      /* shown after GWV_FLUSH (a DRM shadow buffer) */
	gw_u32 l, t, r, b;              /* ... drawn since the last one */
};
static struct screen scr;

static void screen_off(void)
{
	svc_free(scr.copy);
	memset(&scr, 0, sizeof(scr));
}

/* old: the mode before (its picture stays when the size does: another refresh rate) */
static void screen_on(gw_u32 a, const GWV_CUR_T *c, struct screen *old)
{
	int keep;
	GWV_INFO_T *in;

	screen_off();
	in = svc_alloc(sizeof(*in));
	if (!in || api(GWV_INFO, a, 0, 0, in, sizeof(*in), 0)) {
		svc_free(in);
		return;
	}
	scr.a = a;
	scr.flush = (in->caps & GWV_CAP_FLUSH) != 0;
	scr.fb = (gw_u8 *)(in->fb_phys ? in->fb_phys : in->fb_virt);
	if (in->fb_phys_hi)
		scr.fb = 0;
	svc_free(in);
	scr.pitch = c->pitch;
	scr.w = c->mode.w;
	scr.h = c->mode.h;
	scr.Bpp = (c->mode.bpp + 7) / 8;
	scr.size = scr.pitch * scr.h;
	if (!scr.fb)
		return;                 /* out of reach: GWV_PUT fails, the driver goes back to the BIOS */
	scr.fb += c->offset;
	keep = old->on && old->a == a && old->pitch == scr.pitch && old->w == scr.w && old->h == scr.h &&
	       old->Bpp == scr.Bpp;
	if (keep && old->copy) {
		scr.copy = old->copy;
		old->copy = 0;
		memcpy(scr.fb, scr.copy, scr.size);
	} else if (!(keep && scr.flush && old->fb == scr.fb)) {
		memset(scr.fb, 0, scr.size);
	}
	svc_free(old->copy);
	old->copy = 0;
	/*
	 * The video BIOS has not seen this mode set. Its mode number must be a
	 * graphics mode's all the same: the keyboard driver of Windows 2.x gives
	 * every key to the BIOS (MS-DOS programs) while 40:49 has a text mode.
	 */
	*(volatile gw_u8 *)0x449 = 0x12;
	if (!scr.flush && !scr.copy)    /* a buffer in system memory is read as fast */
		scr.copy = svc_alloc(scr.size);
	scr.on = 1;
	scr.l = scr.t = 0;
	scr.r = scr.w;
	scr.b = scr.h;
}

static void dirty(gw_u32 l, gw_u32 t, gw_u32 r, gw_u32 b)
{
	if (!scr.flush)
		return;
	if (scr.l >= scr.r) {
		scr.l = l;
		scr.t = t;
		scr.r = r;
		scr.b = b;
		return;
	}
	if (l < scr.l)
		scr.l = l;
	if (t < scr.t)
		scr.t = t;
	if (r > scr.r)
		scr.r = r;
	if (b > scr.b)
		scr.b = b;
}

static void flush(void)
{
	GWV_COPY_T c;

	if (!scr.on || !scr.flush || scr.l >= scr.r)
		return;
	memset(&c, 0, sizeof(c));
	c.dx = (short)scr.l;
	c.dy = (short)scr.t;
	c.w = (short)(scr.r - scr.l);
	c.h = (short)(scr.b - scr.t);
	api(GWV_FLUSH, scr.a, 0, 0, &c, sizeof(c), 0);
	scr.l = scr.r = 0;
}

static gw_u32 put_get(gw_u32 off, gw_u32 len, void *buf, int put)
{
	if (!scr.on || off > scr.size || len > scr.size - off)
		return GWV_E_FAILED;
	if (!put) {
		memcpy(buf, (scr.copy ? scr.copy : scr.fb) + off, len);
		return 0;
	}
	memcpy(scr.fb + off, buf, len);
	if (scr.copy)
		memcpy(scr.copy + off, buf, len);
	if (scr.flush && len) {
		gw_u32 y = off / scr.pitch, y1 = (off + len - 1) / scr.pitch;
		gw_u32 x = (off % scr.pitch) / scr.Bpp;

		if (y1 != y)
			dirty(0, y, scr.w, y1 + 1);
		else
			dirty(x, y, x + (len + scr.Bpp - 1) / scr.Bpp, y + 1);
	}
	return 0;
}

/* what the GPU drew on the screen, in the copy as well */
static void copy_fill(const GWV_FILL_T *f)
{
	int x = f->x, y = f->y, w = f->w, h = f->h, i;
	gw_u8 *p, *first;

	if (!scr.copy)
		return;
	if (x < 0)
		w += x, x = 0;
	if (y < 0)
		h += y, y = 0;
	if (x + w > (int)scr.w)
		w = (int)scr.w - x;
	if (y + h > (int)scr.h)
		h = (int)scr.h - y;
	if (w <= 0 || h <= 0)
		return;
	first = p = scr.copy + y * scr.pitch + x * scr.Bpp;
	for (i = 0; i < w * (int)scr.Bpp; i++)
		p[i] = (gw_u8)(f->color >> (i % (int)scr.Bpp * 8));
	for (i = 1; i < h; i++)
		memcpy(first + i * scr.pitch, first, w * scr.Bpp);
}

static void copy_copy(const GWV_COPY_T *c)
{
	int i;

	if (!scr.copy || c->w <= 0 || c->h <= 0 || c->dx < 0 || c->dy < 0 || c->sx < 0 || c->sy < 0 ||
	    c->dx + c->w > (int)scr.w || c->sx + c->w > (int)scr.w || c->dy + c->h > (int)scr.h ||
	    c->sy + c->h > (int)scr.h)
		return;
	for (i = 0; i < c->h; i++) {
		int k = c->dy > c->sy ? c->h - 1 - i : i;
		gw_u8 *d = scr.copy + (c->dy + k) * scr.pitch + c->dx * scr.Bpp;
		gw_u8 *s = scr.copy + (c->sy + k) * scr.pitch + c->sx * scr.Bpp;

		if (d > s && d < s + c->w * scr.Bpp)
			move_down(d, s, c->w * scr.Bpp);
		else
			memcpy(d, s, c->w * scr.Bpp);
	}
}

/* text: 1 = fg, 0 = bg, or left alone for GWV_MONO_TRANSPARENT */
static void copy_mono(const GWV_MONO_T *m)
{
	const gw_u8 *bits = (const gw_u8 *)(m + 1);
	int x, y;
	gw_u32 k;

	if (!scr.copy)
		return;
	for (y = 0; y < m->h; y++) {
		if (m->y + y < 0 || m->y + y >= (int)scr.h)
			continue;
		for (x = 0; x < m->w; x++) {
			int on = bits[y * m->stride + (x >> 3)] >> (7 - (x & 7)) & 1;
			gw_u32 v = on ? m->fg : m->bg;
			gw_u8 *p;

			if ((!on && m->bg == GWV_MONO_TRANSPARENT) || m->x + x < 0 || m->x + x >= (int)scr.w)
				continue;
			p = scr.copy + (m->y + y) * scr.pitch + (m->x + x) * scr.Bpp;
			for (k = 0; k < scr.Bpp; k++)
				p[k] = (gw_u8)(v >> (k * 8));
		}
	}
}

/* the GPU drew here: shown with the next flush */
static void dirty_rect(int x, int y, int w, int h)
{
	int r = x + w, b = y + h;

	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	if (r > (int)scr.w)
		r = (int)scr.w;
	if (b > (int)scr.h)
		b = (int)scr.h;
	if (x < r && y < b)
		dirty(x, y, r, b);
}

/* ---- the API ----------------------------------------------------------------------- */

void gwd_call(struct gwd_regs *r)
{
	gw_u32 fn = r->eax & 0xffff, a = r->ebx & 0xffff, cx = r->ecx & 0xffff, dx = r->edx & 0xffff, st, i;
	struct gwv_crs c;
	struct screen old;

	switch (fn) {
	case GWV_SETBUF:
		mbox = (gw_u8 *)r->edi;
		mbox_size = cx;
		r->eax = 0;
		return;
	case GWV_PUT:
	case GWV_GET:
		r->eax = put_get(dx << 16 | a, cx, (void *)r->edi, fn == GWV_PUT);
		return;
	case GWV_GETLOG:                /* ES:DI, CX: from DX:BX on -> CX bytes, DX:BX the end */
		i = dx << 16 | a;
		if (log_head > LOG_SIZE && i < log_head - LOG_SIZE)
			i = log_head - LOG_SIZE;
		for (st = 0; logb && st < cx && i < log_head; st++, i++)
			((char *)r->edi)[st] = logb[i % LOG_SIZE];
		r->ecx = st;
		r->ebx = i & 0xffff;
		r->edx = i >> 16;
		r->eax = 0;
		return;
	case GWV_INIT:                  /* started when GWDOS was loaded */
		r->ebx = gwd_nad;
		r->eax = 0;
		return;
	case GWV_LOAD:
		r->eax = GWV_E_FUNC;
		return;
	}
	if (fn == GWV_RESTORE)
		screen_off();
	memset(&old, 0, sizeof(old));
	if (fn == GWV_SETMODE) {
		old = scr;
		scr.copy = 0;
	}
	st = api(fn, a, cx, dx, mbox, mbox_size, &c);
	r->eax = st;
	r->ebx = c.ebx & 0xffff;
	r->edx = c.edx & 0xffff;
	r->esi = c.esi & 0xffff;
	if (st) {
		if (fn == GWV_SETMODE)
			svc_free(old.copy);
		return;
	}
	switch (fn) {
	case GWV_SETMODE:
		screen_on(a, (const GWV_CUR_T *)mbox, &old);
		if (!scr.on) {
			api(GWV_RESTORE, a, 0, 0, 0, 0, 0);
			r->eax = GWV_E_FAILED;
		}
		flush();
		break;
	case GWV_FILL:
		for (i = 0; i < cx; i++)
			copy_fill((const GWV_FILL_T *)mbox + i);
		for (i = 0; i < cx; i++) {
			const GWV_FILL_T *f = (const GWV_FILL_T *)mbox + i;

			dirty_rect(f->x, f->y, f->w, f->h);
		}
		break;
	case GWV_COPY:
		for (i = 0; i < cx; i++)
			copy_copy((const GWV_COPY_T *)mbox + i);
		for (i = 0; i < cx; i++) {
			const GWV_COPY_T *p = (const GWV_COPY_T *)mbox + i;

			dirty_rect(p->dx, p->dy, p->w, p->h);
		}
		break;
	case GWV_MONO: {
		const GWV_MONO_T *m = (const GWV_MONO_T *)mbox;

		copy_mono(m);
		dirty_rect(m->x, m->y, m->w, m->h);
		break;
	}
	case GWV_SYNC:
		flush();
		break;
	}
}

/* ---- installation -------------------------------------------------------------------- */

static gw_u32 num(const char **s)
{
	gw_u32 v = 0;

	while (**s >= '0' && **s <= '9')
		v = v * 10 + *(*s)++ - '0';
	return v;
}

/* GWDOS /M: the modes, one line for each size and depth with its refresh rates */
static void list_modes(void)
{
	GWV_MODE_T *m = svc_alloc(sizeof(*m) * 3200);
	struct gwv_crs c;
	int n, i, k, first;

	if (!m)
		return;
	if (!api(GWV_MODES, 0, 0, 0, m, sizeof(*m) * 3200, &c)) {
		n = (int)(c.edx & 0xffff);
		for (i = 0; i < n; i++) {
			for (k = 0; k < i; k++)
				if (m[k].w == m[i].w && m[k].h == m[i].h && m[k].bpp == m[i].bpp)
					break;
			if (k < i)
				continue;
			say("%5ux%ux%u:", m[i].w, m[i].h, m[i].bpp);
			for (k = i, first = 1; k < n; k++)
				if (m[k].w == m[i].w && m[k].h == m[i].h && m[k].bpp == m[i].bpp) {
					say("%s%u", first ? " " : ", ", m[k].hz);
					first = 0;
				}
			say(" Hz\r\n");
		}
		say("%u modes.\r\n", n);
	}
	svc_free(m);
}

static gw_u32 px(gw_u32 r, gw_u32 g, gw_u32 b, gw_u32 bpp)
{
	switch (bpp) {
	case 8: return (r & 0xe0) | (g & 0xe0) >> 3 | b >> 6;
	case 15: return r >> 3 << 10 | g >> 3 << 5 | b >> 3;
	case 16: return r >> 3 << 11 | g >> 2 << 5 | b >> 3;
	}
	return r << 16 | g << 8 | b;
}

/* GWDOS /T:1024x768x16@75: the mode with a test picture drawn through
 * GWV_PUT as a real-mode driver does, until a key; then text again */
static void test_mode(const char *s)
{
	struct screen none;
	union { GWV_SETMODE_T q; GWV_CUR_T c; } u;
	GWV_CUR_T cur;
	gw_u8 *row;
	gw_u32 x, y, i;

	memset(&u, 0, sizeof(u));
	u.q.w = (unsigned short)num(&s);
	if (*s)
		s++;
	u.q.h = (unsigned short)num(&s);
	if (*s)
		s++;
	u.q.bpp = (unsigned short)num(&s);
	if (*s)
		s++;
	u.q.hz = (unsigned short)num(&s);
	if (!u.q.hz)
		u.q.hz = 60;
	say("Test mode %ux%ux%u at %u Hz; press a key to go back.\r\n", u.q.w, u.q.h, u.q.bpp, u.q.hz);
	if (api(GWV_SETMODE, 0, 0, 0, &u, sizeof(u), 0)) {
		say("The driver did not set this mode.\r\n");
		return;
	}
	cur = u.c;
	memset(&none, 0, sizeof(none));
	screen_on(0, &cur, &none);
	if (scr.on) {
		if (cur.mode.bpp == 8) {
			gw_u8 *pal = svc_alloc(768);

			for (i = 0; pal && i < 256; i++) {
				pal[i * 3] = (gw_u8)((i >> 5) * 255 / 7);
				pal[i * 3 + 1] = (gw_u8)(((i >> 2) & 7) * 255 / 7);
				pal[i * 3 + 2] = (gw_u8)((i & 3) * 85);
			}
			if (pal)
				api(GWV_PALETTE, 0, 0, 256, pal, 768, 0);
			svc_free(pal);
		}
		row = svc_alloc(scr.pitch);
		for (y = 0; row && y < scr.h; y++) {
			for (x = 0; x < scr.w; x++) {
				gw_u32 bar = x * 8 / scr.w, v;

				if (y < 2 || y >= scr.h - 2 || x < 2 || x >= scr.w - 2)
					v = px(255, 255, 255, cur.mode.bpp);    /* the edges of the mode */
				else if (y < scr.h / 2)
					v = px(bar & 1 ? 0 : 255, bar & 2 ? 0 : 255, bar & 4 ? 0 : 255, cur.mode.bpp);
				else
					v = px(x * 255 / scr.w, x * 255 / scr.w, x * 255 / scr.w, cur.mode.bpp);
				for (i = 0; i < scr.Bpp; i++)
					row[x * scr.Bpp + i] = (gw_u8)(v >> (i * 8));
			}
			put_get(y * scr.pitch, scr.w * scr.Bpp, row, 1);
		}
		svc_free(row);
		flush();
		logf_("GWDOS: test mode %ux%ux%u %u.%02u Hz, pitch %u\n", scr.w, scr.h, cur.mode.bpp,
		      cur.mode.hz_x100 / 100, cur.mode.hz_x100 % 100, scr.pitch);
	}
	dos(0x0800, 0, 0, 0, gp->buf_seg);      /* a key */
	screen_off();
	api(GWV_RESTORE, 0, 0, 0, 0, 0, 0);
	((struct gwd_rm *)gp->rm)->mode3 = 1;   /* GWDOS.ASM: INT 10h, 80x25 text */
}

/* the DRM drivers set the monitor's own mode as they start: text again, the
 * mode and the lines the BIOS has noted (80x25, or 80x50 with the 8x8 font) */
static void text_again(void)
{
	volatile const gw_u8 *bda = (volatile const gw_u8 *)0x400;
	gw_u32 mode = bda[0x49], rows = bda[0x84];

	if (mode > 3 && mode != 7)
		mode = 3;
	RMQ->mode3 = 2;
	dos(mode, 0, 0, 0, gp->buf_seg);
	if (rows == 49) {
		RMQ->mode3 = 2;
		dos(0x1112, 0, 0, 0, gp->buf_seg);
	}
}

int gwd_init(struct gwd_param *p)
{
	const char *names[4];
	GWV_INFO_T *in;
	struct gwv_crs c;
	int n, i, k, r;

	par = *p;
	gwd_files = 1;
	heap_init(p->base + p->image_size, p->base + p->size);
	logb = svc_alloc(LOG_SIZE);
	logf_("GWDOS: extended memory %x, %u KB\n", p->base, p->size >> 10);
	n = adapters(names, 4);
	if (!n) {
		say("No display adapter with a GPUWIN driver (Intel, AMD/ATI, NVIDIA, virtual, S3, Matrox, 3dfx, Trident, Cirrus...).\r\n");
		return -1;
	}
	for (i = 0, r = 0; i < n && (k = load_image(names[i])) != 1; i++)
		r |= k;
	if (i == n && load_image("GPUWIN") != 1) {
		if (r)
			say("No GPUWIN driver for this adapter (%04x:%04x) yet.\r\n", ad_id[0] & 0xffff, ad_id[0] >> 16);
		else
			say("The GPU drivers (%s.BIN or %s1.BIN...) are not next to GWDOS.COM.\r\n", names[0], names[0]);
		return -1;
	}
	((int (*)(const struct gwvxd_svc *, int))img)(&svc, 1);
	if (api(GWV_INIT, 0, 0, 0, 0, 0, &c) || !(c.ebx & 0xffff)) {
		say("The GPU driver found no adapter it knows.\r\n");
		return -1;
	}
	gwd_nad = (int)(c.ebx & 0xffff);
	text_again();
	in = svc_alloc(sizeof(*in));
	for (i = 0; in && i < gwd_nad; i++) {
		if (api(GWV_INFO, i, 0, 0, in, sizeof(*in), 0))
			continue;
		say("RDC-GPUWIN %s (%s, %04x:%04x), %u KB\r\n", in->name, in->driver, in->vendor, in->device,
		    in->vram_kb ? in->vram_kb : in->fb_size >> 10);
		if (in->edid_len >= 128) {
			const unsigned char *d = in->edid + 54;

			say("Monitor: %u x %u native\r\n", d[2] | (d[4] & 0xf0) << 4, d[5] | (d[7] & 0xf0) << 4);
		}
	}
	svc_free(in);
	if (p->flags & GWD_F_LIST)
		list_modes();
	if (p->test[0])
		test_mode(p->test);
	logf_("GWDOS: %u KB free, %u KB at the least\n", heap_free >> 10, heap_low >> 10);
	gwd_files = 0;                  /* from now on DOS may be busy when we are called */
	return gwd_nad;
}
