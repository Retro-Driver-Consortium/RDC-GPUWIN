/*
 * GPUWIN GWOS - bare-metal backend for QEMU tests.
 *
 * Runs in 32-bit protected mode with paging off (identity mapping), as a
 * multiboot kernel. Memory comes from a heap with free lists by block size
 * (freed blocks are used again for the same size), the log goes
 * to the QEMU debug console (port E9h), interrupts stay disabled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../GWOS.H"
#include "../GWFW.H"

/* the heap: the RAM from the end of the kernel image to the top the
 * multiboot loader reports */
extern unsigned char _end[];
static unsigned char *bm_heap;
static gw_size bm_heap_size;
#define BM_HEAP_SIZE bm_heap_size
static gw_size bm_heap_used;
static gw_u64 bm_tsc_khz = 1000000;

static inline void bm_outb(gw_u8 v, gw_u16 p) { __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"(p)); }
static inline gw_u8 bm_inb(gw_u16 p) { gw_u8 v; __asm__ __volatile__("inb %w1, %b0" : "=a"(v) : "Nd"(p)); return v; }
static inline void bm_outl(gw_u32 v, gw_u16 p) { __asm__ __volatile__("outl %0, %w1" : : "a"(v), "Nd"(p)); }
static inline gw_u32 bm_inl(gw_u16 p) { gw_u32 v; __asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline gw_u64 bm_rdtsc(void) { gw_u32 lo, hi; __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi)); return ((gw_u64)hi << 32) | lo; }

/* ---- memory ------------------------------------------------------------------------- */

/* a block: a 16-byte header (size asked, size taken, a mark), then the data;
 * free blocks of up to 64 KB wait in a list per 16-byte size, larger ones
 * in one list (first fit) */
#define BM_SMALL_MAX 65536u
#define BM_HDR 16u
#define BM_LIVE ((gw_size)0x6a11ce5u)
#define BM_FREED ((gw_size)0xf7eeb10cu)

struct bm_free {
	struct bm_free *next;
};

static struct bm_free *bm_small[BM_SMALL_MAX / 16 + 1];
static struct bm_free *bm_big;

void gwos_log(const char *text);

/* a block's guard: 8 bytes of BM_GUARD after the data, checked at free;
 * a freed block is filled with BM_DEAD and checked when it is used again,
 * so that writes past a block or after its free are reported with their
 * block */
#define BM_GUARD 0xa5u
#define BM_DEAD 0xddu
#define BM_TAIL 8u

static void bm_report(const char *what, const void *p, gw_size size, const void *caller)
{
	static const char hex[] = "0123456789abcdef";
	char b[120], *o = b;
	const char *w = "BM: ";
	unsigned long v[3];
	int k, n;

	v[0] = (unsigned long)p;
	v[1] = (unsigned long)size;
	v[2] = (unsigned long)caller;
	while (*w)
		*o++ = *w++;
	while (*what)
		*o++ = *what++;
	for (n = 0; n < 3; n++) {
		*o++ = ' ';
		for (k = 28; k >= 0; k -= 4)
			*o++ = hex[(v[n] >> k) & 15];
	}
	*o++ = '\n';
	*o = 0;
	gwos_log(b);
}

/* every block ever cut from the heap, newest first (h[3] links them): a
 * block keeps its place and size for good, so the walk sees all of them */
static gw_size *bm_all;
static unsigned bm_count;

/* the guards of every live block and the first bytes of every free one;
 * a kmalloc block shows its caller (LKPI keeps its low 32 bits at data + 12) */
static void bm_heap_check(void)
{
	static int reported;
	gw_size *h, i, n;

	for (h = bm_all; h && reported < 24; h = (gw_size *)h[3]) {
		unsigned char *b = (unsigned char *)h;

		if (h[2] == BM_LIVE) {
			for (i = BM_HDR + h[0]; i < h[1]; i++)
				if (b[i] != BM_GUARD) {
					bm_report("heap: written past the end (block, size, kmalloc caller)", b + BM_HDR,
						  h[0], (void *)(unsigned long)*(gw_u32 *)(b + BM_HDR + 12));
					reported++;
					break;
				}
		} else if (h[2] == BM_FREED) {
			n = h[1];
			for (i = BM_HDR + sizeof(void *); i < n; i++)
				if (b[i] != BM_DEAD) {
					bm_report("heap: written after free (block, offset, -)", b + BM_HDR, i - BM_HDR, 0);
					reported++;
					break;
				}
		} else {
			bm_report("heap: header overwritten (block, size, mark)", b + BM_HDR, h[0], (void *)h[2]);
			bm_report("heap: ... its words 1, 3", b + BM_HDR, h[1], (void *)h[3]);
			reported++;
		}
	}
}

static void *bm_zero(unsigned char *p, gw_size size)
{
	gw_size i;

	for (i = 0; i < size; i++)
		p[i] = 0;
	return p;
}

void *gwos_alloc(gw_size size)
{
	gw_size need = (size + BM_HDR + BM_TAIL + 15) & ~(gw_size)15, i;
	struct bm_free **pp, *f = 0;
	gw_size *h;

	if (need <= BM_SMALL_MAX) {
		f = bm_small[need / 16];
		if (f)
			bm_small[need / 16] = f->next;
	} else {
		for (pp = &bm_big; *pp; pp = &(*pp)->next) {
			gw_size have = ((gw_size *)((unsigned char *)*pp - BM_HDR))[1];

			if (have >= need && have <= need + need / 4) {
				f = *pp;
				*pp = f->next;
				need = have;
				break;
			}
		}
	}
	if (f) {
		h = (gw_size *)((unsigned char *)f - BM_HDR);
		for (i = BM_HDR + sizeof(void *); i < h[1]; i++)
			if (((unsigned char *)h)[i] != BM_DEAD) {
				bm_report("write after free (block, offset, caller)", (unsigned char *)h + BM_HDR,
					  i - BM_HDR, __builtin_return_address(0));
				break;
			}
	} else {
		if (bm_heap_used + need > BM_HEAP_SIZE)
			return 0;
		h = (gw_size *)(bm_heap + bm_heap_used);
		bm_heap_used += need;
		h[3] = (gw_size)bm_all;
		bm_all = h;
	}
	h[0] = size;
	h[1] = need;
	h[2] = BM_LIVE;
	for (i = BM_HDR + size; i < h[1]; i++)
		((unsigned char *)h)[i] = BM_GUARD;
	if (!(++bm_count & 63))
		bm_heap_check();
	return bm_zero((unsigned char *)h + BM_HDR, size);
}

void gwos_free(void *p)
{
	gw_size *h;
	struct bm_free *f;

	/* only blocks of gwos_alloc, once (anything else is left alone) */
	if (!p || (unsigned char *)p < bm_heap + BM_HDR || (unsigned char *)p >= bm_heap + bm_heap_used)
		return;
	h = (gw_size *)((unsigned char *)p - BM_HDR);
	if (h[2] != BM_LIVE || (h[1] & 15) || (unsigned char *)h + h[1] > bm_heap + bm_heap_used) {
		bm_report(h[2] == BM_FREED ? "freed twice (block, -, caller)" : "not a block (block, -, caller)",
			  p, 0, __builtin_return_address(0));
		return;
	}
	{
		gw_size i;

		for (i = BM_HDR + h[0]; i < h[1]; i++)
			if (((unsigned char *)h)[i] != BM_GUARD) {
				bm_report("write past the end (block, size, caller)", p, h[0],
					  __builtin_return_address(0));
				break;
			}
		for (i = BM_HDR; i < h[1]; i++)
			((unsigned char *)h)[i] = BM_DEAD;
	}
	f = (struct bm_free *)h;
	if (h[1] <= BM_SMALL_MAX) {
		gw_size i = h[1] / 16;

		h[2] = BM_FREED;
		f = (struct bm_free *)((unsigned char *)h + BM_HDR);  /* the link after the header */
		f->next = bm_small[i];
		bm_small[i] = f;
	} else {
		h[2] = BM_FREED;
		f = (struct bm_free *)((unsigned char *)h + BM_HDR);
		f->next = bm_big;
		bm_big = f;
	}
}

/* page-aligned blocks: freed ones are used again for the same size */
#define BM_CONTIG_FREE 256
static struct { unsigned char *p; gw_size size; } bm_contig_free[BM_CONTIG_FREE];

void *gwos_alloc_contig(gw_size size, gw_u64 *phys)
{
	gw_size off;
	unsigned char *p = 0;
	int i;

	size = (size + 4095) & ~(gw_size)4095;
	for (i = 0; i < BM_CONTIG_FREE; i++)
		if (bm_contig_free[i].p && bm_contig_free[i].size == size) {
			p = bm_contig_free[i].p;
			bm_contig_free[i].p = 0;
			break;
		}
	if (!p) {
		off = (bm_heap_used + 4095) & ~(gw_size)4095;
		if (off + size > BM_HEAP_SIZE)
			return 0;
		p = bm_heap + off;
		bm_heap_used = off + size;
	}
	*phys = (gw_u64)(unsigned long)p;
	return bm_zero(p, size);
}

void gwos_free_contig(void *p, gw_size size)
{
	int i;

	size = (size + 4095) & ~(gw_size)4095;
	for (i = 0; p && i < BM_CONTIG_FREE; i++)
		if (!bm_contig_free[i].p) {
			bm_contig_free[i].p = p;
			bm_contig_free[i].size = size;
			return;
		}
}

void *gwos_map_phys(gw_u64 phys, gw_size size, int write_combine)
{
	(void)size;
	(void)write_combine;
	return (void *)(unsigned long)phys;
}

void gwos_unmap_phys(void *virt, gw_size size)
{
	(void)virt;
	(void)size;
}

gw_u64 gwos_virt_to_phys(const void *virt)
{
	return (gw_u64)(unsigned long)virt;
}

/* ---- PCI (configuration mechanism #1) -------------------------------------------------- */

int gwos_pci_read(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 *val)
{
	gw_u32 addr = 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xfc);
	gw_u32 v;

	bm_outl(addr, 0xcf8);
	v = bm_inl(0xcfc) >> ((off & 3) * 8);
	if (size == 1)
		v &= 0xff;
	else if (size == 2)
		v &= 0xffff;
	*val = v;
	return 0;
}

int gwos_pci_write(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 val)
{
	gw_u32 addr = 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xfc);
	gw_u32 v, sh = (off & 3) * 8;

	bm_outl(addr, 0xcf8);
	if (size == 4) {
		v = val;
	} else {
		gw_u32 mask = (size == 1 ? 0xffu : 0xffffu) << sh;

		v = (bm_inl(0xcfc) & ~mask) | ((val << sh) & mask);
	}
	bm_outl(addr, 0xcf8);
	bm_outl(v, 0xcfc);
	return 0;
}

int gwos_pci_owned(unsigned bus, unsigned dev, unsigned fn)
{
	gw_u32 cls;

	/* the test kernel owns every display controller */
	gwos_pci_read(bus, dev, fn, 0x0b, 1, &cls);
	return cls == 0x03;
}

int gwos_pci_irq(unsigned bus, unsigned dev, unsigned fn)
{
	(void)bus;
	(void)dev;
	(void)fn;
	return -1;
}

/* ---- time ------------------------------------------------------------------------------- */

static void bm_calibrate(void)
{
	gw_u64 t0, t1;

	/* PIT channel 2, gate on, mode 0, 11932 ticks = 10 ms */
	bm_outb((bm_inb(0x61) & ~0x02) | 0x01, 0x61);
	bm_outb(0xb0, 0x43);
	bm_outb(11932 & 0xff, 0x42);
	bm_outb(11932 >> 8, 0x42);
	t0 = bm_rdtsc();
	while (!(bm_inb(0x61) & 0x20))
		;
	t1 = bm_rdtsc();
	bm_tsc_khz = (t1 - t0) / 10;
	if (!bm_tsc_khz)
		bm_tsc_khz = 1000000;
}

void gwos_udelay(gw_u32 us)
{
	gw_u64 end = bm_rdtsc() + (gw_u64)us * bm_tsc_khz / 1000;

	while (bm_rdtsc() < end)
		__asm__ __volatile__("pause");
}

void gwos_msleep(gw_u32 ms)
{
	gwos_udelay(ms * 1000);
}

gw_u64 gwos_time_ns(void)
{
	return bm_rdtsc() * 1000000ULL / bm_tsc_khz;
}

/* ---- interrupts (stay disabled in the test kernel) ---------------------------------------- */

static int bm_irq_dummy;

void *gwos_irq_connect(int irq, gwos_isr isr, void *ctx, int shared)
{
	(void)irq;
	(void)isr;
	(void)ctx;
	(void)shared;
	return &bm_irq_dummy;
}

int gwos_irq_polled(void)
{
	return 1;      /* the bare-metal bench runs with interrupts off */
}

void gwos_irq_disconnect(void *handle)
{
	(void)handle;
}

gw_size gwos_irq_save(void)
{
	return 0;
}

void gwos_irq_restore(gw_size flags)
{
	(void)flags;
}

/* ---- log, files, deferred work --------------------------------------------------------------- */

void gwos_log(const char *text)
{
	while (*text)
		bm_outb(*text++, 0xe9);
}

/* the firmware package: the first multiboot module (QEMU -initrd) */
static void *bm_fw;
static gw_size bm_fw_size;

/* the package itself (the NT bench's ZwReadFile reads GPUWIN.FW from it) */
void gwos_bm_fw(void **pkg, gw_size *size)
{
	*pkg = bm_fw;
	*size = bm_fw_size;
}

int gwos_load_file(const char *name, void **data, gw_size *size)
{
	*data = 0;
	*size = 0;
	return gwfw_find(bm_fw, bm_fw_size, name, data, size);
}

void gwos_free_file(void *data)
{
	(void)data;
}

void gwos_defer(void (*fn)(void *), void *ctx, gw_u32 delay_ms)
{
	gwos_msleep(delay_ms);
	fn(ctx);
}

void gwos_bm_init(void *mbi)
{
	const gw_u32 *mb = mbi;
	gw_size top = 48u << 20;

	bm_heap = (unsigned char *)(((gw_size)_end + 4095) & ~(gw_size)4095);
	if (mb && (mb[0] & 8) && mb[5]) {
		/* modules (mods_count, mods_addr): start, end, string, - */
		const gw_u32 *mod = (const gw_u32 *)(gw_size)mb[6];

		bm_fw = (void *)(gw_size)mod[0];
		bm_fw_size = mod[1] - mod[0];
		/* the heap after the module (QEMU puts it after the kernel) */
		if ((gw_size)bm_heap < mod[1])
			bm_heap = (unsigned char *)(((gw_size)mod[1] + 4095) & ~(gw_size)4095);
	}
	if (mb && (mb[0] & 1))
		top = 0x100000 + (gw_size)mb[2] * 1024;    /* mem_upper: KB above 1 MB */
	bm_heap_size = top > (gw_size)bm_heap + (1u << 20) ? top - (gw_size)bm_heap : 0;
	bm_calibrate();
}

void gwos_bm_exit(int code)
{
	bm_outb((gw_u8)code, 0xf4);   /* isa-debug-exit */
	for (;;)
		__asm__ __volatile__("cli; hlt");
}

/* ---- interrupt routes: the bench polls; nothing is delivered ---- */

int gwos_msi_connect(unsigned bus, unsigned dev, unsigned fn, int msix, gwos_kick kick, void *ctx,
		     void **handle)
{
	(void)bus; (void)dev; (void)fn; (void)msix; (void)kick; (void)ctx; (void)handle;
	return -1;
}

void gwos_msi_disconnect(void *handle)
{
	(void)handle;
}

int gwos_intx_connect(unsigned bus, unsigned dev, unsigned fn, int line, gwos_kick kick, void *ctx,
		      void **handle)
{
	(void)bus; (void)dev; (void)fn; (void)line; (void)kick; (void)ctx; (void)handle;
	return -1;
}

void gwos_intx_disconnect(void *handle)
{
	(void)handle;
}

int gwos_irq_max_route(void)
{
	return GW_IRQ_POLL;
}

void gwos_service_kick(void)
{
}

gw_u32 gwos_service_poll(gw_u32 period_us)
{
	(void)period_us;
	return 0;       /* the handlers run whenever LKPI waits */
}

/* Pages from here and there in a row: paging goes on with the first such
 * mapping, every address its own (4 MB pages) but for a window below 2 GB,
 * above any memory the bench runs with, whose tables this fills */
#define BM_WIN		0x70000000u
#define BM_WIN_PAGES	0x10000u        /* 256 MB */
static gw_u32 bm_pd[1024] __attribute__((aligned(4096)));
static gw_u32 bm_pt[BM_WIN_PAGES] __attribute__((aligned(4096)));
static unsigned bm_win_next;

static int bm_paging_on(void)
{
	static int on;
	gw_u32 a, b, c, d, r;
	unsigned i;

	if (on)
		return on > 0;
	on = -1;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
	if (!(d & 8))
		return 0;                       /* no 4 MB pages */
	for (i = 0; i < 1024; i++)
		bm_pd[i] = i >= BM_WIN >> 22 && i < (BM_WIN >> 22) + BM_WIN_PAGES / 1024 ?
			   (gw_u32)&bm_pt[(i - (BM_WIN >> 22)) * 1024] | 3 : i << 22 | 0x83;
	__asm__ volatile("mov %%cr4, %0; or $0x10, %0; mov %0, %%cr4" : "=r"(r));
	__asm__ volatile("mov %0, %%cr3" : : "r"(bm_pd));
	__asm__ volatile("mov %%cr0, %0; or $0x80000000, %0; mov %0, %%cr0; jmp 1f; 1:" : "=r"(r));
	on = 1;
	return 1;
}

void *gwos_map_pages(const gw_u64 *phys, unsigned n, int cached)
{
	unsigned i, at, run = 0, seen;

	(void)cached;
	if (!n || n >= BM_WIN_PAGES || !bm_paging_on())
		return 0;
	/* n free pages and an unmapped one after them, from where the last ended */
	for (seen = 0, at = bm_win_next; seen < 2 * BM_WIN_PAGES; seen++, at++) {
		if (at >= BM_WIN_PAGES)
			at = run = 0;
		run = bm_pt[at] ? 0 : run + 1;
		if (run == n + 1)
			break;
	}
	if (run != n + 1)
		return 0;
	at -= n;
	for (i = 0; i < n; i++) {
		if (phys[i] >> 32) {
			while (i--)
				bm_pt[at + i] = 0;
			return 0;
		}
		bm_pt[at + i] = (gw_u32)phys[i] | 3;
	}
	bm_win_next = at + n;
	return (void *)(BM_WIN + (at << 12));
}

void gwos_unmap_pages(void *virt, unsigned n)
{
	unsigned i;

	for (i = 0; i < n; i++) {
		bm_pt[(((gw_u32)virt - BM_WIN) >> 12) + i] = 0;
		__asm__ volatile("invlpg (%0)" : : "r"((char *)virt + (i << 12)) : "memory");
	}
}
