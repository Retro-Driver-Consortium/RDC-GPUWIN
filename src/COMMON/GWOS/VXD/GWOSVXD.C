/*
 * GPUWIN GWOS - VxD backend: Windows 3.0/3.1/3.11 386 enhanced mode and
 * Windows 95/98/ME (GPUWIN.386).
 *
 * The C code runs as a flat blob inside the VxD; VMM services come from a
 * table of cdecl wrappers in the VxD's assembly (GWVXD.ASM), so this file
 * needs no VMM headers. PCI configuration space through mechanism #1 with
 * interrupts off, delays from the time stamp counter (calibrated against
 * the refresh toggle of port 61h, which every PC/AT has) or the toggle
 * itself on CPUs without one.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../GWOS.H"
#include "GWOSVXD.H"
#include "../GWFW.H"

static const struct gwvxd_svc *svc;
static gw_u32 vxd_tsc_khz;      /* 0: no time stamp counter */
static gw_u64 vxd_soft_ns;
static int vxd_debug;

struct vxd_owned { unsigned bus, dev, fn; };
static struct vxd_owned vxd_own[8];
static int vxd_nown;

static inline void outl_(gw_u32 v, gw_u16 p) { __asm__ __volatile__("outl %0, %w1" : : "a"(v), "Nd"(p)); }
static inline gw_u32 inl_(gw_u16 p) { gw_u32 v; __asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline gw_u8 inb_(gw_u16 p) { gw_u8 v; __asm__ __volatile__("inb %w1, %b0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outb_(gw_u8 v, gw_u16 p) { __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"(p)); }

static gw_u64 rdtsc_(void)
{
	gw_u32 lo, hi;

	__asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
	return ((gw_u64)hi << 32) | lo;
}

static int have_tsc(void)
{
	gw_size f0, f1;
	gw_u32 a, b, c, d;

	__asm__ __volatile__("pushf; pop %0; mov %0, %1; xor $0x200000, %1; push %1; popf; pushf; pop %1; push %0; popf"
			     : "=&r"(f0), "=&r"(f1));
	if (!((f0 ^ f1) & 0x200000))
		return 0;
	__asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
	return (d >> 4) & 1;
}

/* wait us microseconds (at most 50000) with channel 2 of the timer chip, the
 * speaker's: one-shot, its output seen in bit 5 of port 61h. (The refresh
 * bit of port 61h would do on a PC, but virtual machines toggle it with
 * every read.) */
static void pit_wait(gw_u32 us)
{
	gw_u32 n = us * 1193 / 1000 + 1, guard = 0;
	gw_u8 old = inb_(0x61);

	outb_((old & ~2) | 1, 0x61);    /* gate on, speaker off */
	outb_(0xb0, 0x43);              /* channel 2, low and high byte, mode 0 */
	outb_(n & 0xff, 0x42);
	outb_((n >> 8) & 0xff, 0x42);
	while (!(inb_(0x61) & 0x20) && ++guard < 1000000u)
		;
	outb_(old, 0x61);
}

void gwvxd_init(const struct gwvxd_svc *s, int debug)
{
	svc = s;
	vxd_debug = debug;
	if (!vxd_tsc_khz && have_tsc()) {
		int i;

		/* the shortest of three: an interruption makes one longer */
		for (i = 0; i < 3; i++) {
			gw_size fl = gwos_irq_save();
			gw_u64 t0 = rdtsc_();
			gw_u32 khz;

			pit_wait(10000);
			khz = (gw_u32)((rdtsc_() - t0) / 10);
			gwos_irq_restore(fl);
			if (!i || khz < vxd_tsc_khz)
				vxd_tsc_khz = khz;
		}
		if (!vxd_tsc_khz)
			vxd_tsc_khz = 1;
	}
}

void gwvxd_own_add(unsigned bus, unsigned dev, unsigned fn)
{
	if (vxd_nown < 8) {
		vxd_own[vxd_nown].bus = bus;
		vxd_own[vxd_nown].dev = dev;
		vxd_own[vxd_nown].fn = fn;
		vxd_nown++;
	}
}

int snprintf(char *buf, unsigned int size, const char *fmt, ...);    /* LKPI */

#define vxd_logf(...) do { char b_[96]; snprintf(b_, sizeof(b_), __VA_ARGS__); gwos_log(b_); } while (0)

/* ---- memory ---------------------------------------------------------------------- */

/* The VMM's heap aligns to 4 bytes, the drivers need 16 (LKPI's kfree takes
 * no other block): room is added, and the VMM's address kept in front of the
 * block. Blocks of 64 KB and more are pages (vh_alloc of GWVXD.ASM) and go
 * through as they are; a small block never starts on a page, which tells the
 * two apart. A block of less than a page does not cross into the next one:
 * the drivers hand such buffers to the GPU by their physical address, and the
 * heap's pages do not lie in a row there. */
#define VXD_PAGES 0x10000u
#define VXD_INPAGE 4080u

static unsigned char *vxd_place(unsigned char *raw, gw_size size)
{
	unsigned char *p = (unsigned char *)(((gw_size)raw + 4 + 15) & ~(gw_size)15);

	if (!((gw_size)p & 0xfff))
		p += 16;
	if (size && size <= VXD_INPAGE && ((gw_size)p & 0xfff) + size > 0x1000)
		p = (unsigned char *)((((gw_size)p + 0xfff) & ~(gw_size)0xfff) + 16);
	return p;
}

void *gwos_alloc(gw_size size)
{
	unsigned char *raw, *p;

	if (size >= VXD_PAGES) {
		p = svc->alloc(size);   /* zero-filled */
	} else {
		raw = svc->alloc(size + 36);
		if (raw && vxd_place(raw, size) > raw + 36) {
			svc->free(raw);         /* it crosses: with room to move it */
			raw = svc->alloc(2 * size + 52);
		}
		if (raw) {
			p = vxd_place(raw, size);
			((void **)p)[-1] = raw;
		} else {
			p = 0;
		}
	}
	if (!p && vxd_debug)
		vxd_logf("GPUWIN.386: no heap for %u bytes\n", (unsigned)size);
	return p;
}

void gwos_free(void *p)
{
	if (p)
		svc->free((gw_size)p & 0xfff ? ((void **)p)[-1] : p);
}

void *gwos_alloc_contig(gw_size size, gw_u64 *phys)
{
	gw_u32 pa = 0;
	void *p = svc->alloc_contig ? svc->alloc_contig(size, &pa) : 0;

	*phys = pa;
	if (!p && vxd_debug)
		vxd_logf("GPUWIN.386: no contiguous pages for %u bytes\n", (unsigned)size);
	return p;
}

void gwos_free_contig(void *p, gw_size size)
{
	(void)p;
	(void)size;     /* VMM page allocations stay (rare: DMA buffers) */
}

void *gwos_map_phys(gw_u64 phys, gw_size size, int write_combine)
{
	(void)write_combine;
	if (phys >> 32)
		return 0;
	{
		void *v = svc->map((gw_u32)phys, size);        /* _MapPhysToLinear: permanent */

		if (!v && vxd_debug)
			vxd_logf("GPUWIN.386: cannot map %x, %u bytes\n", (unsigned)phys, (unsigned)size);
		return v;
	}
}

void gwos_unmap_phys(void *virt, gw_size size)
{
	(void)virt;
	(void)size;
}

gw_u64 gwos_virt_to_phys(const void *virt)
{
	return svc->lin_to_phys ? svc->lin_to_phys(virt) : 0;
}

/* ---- PCI ---------------------------------------------------------------------------- */

int gwos_pci_read(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 *val)
{
	gw_u32 addr = 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xfc);
	gw_size fl = gwos_irq_save();
	gw_u32 v;

	outl_(addr, 0xcf8);
	v = inl_(0xcfc) >> ((off & 3) * 8);
	gwos_irq_restore(fl);
	*val = size == 1 ? v & 0xff : size == 2 ? v & 0xffff : v;
	return 0;
}

int gwos_pci_write(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 val)
{
	gw_u32 addr = 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xfc);
	gw_u32 sh = (off & 3) * 8, v;
	gw_size fl = gwos_irq_save();

	outl_(addr, 0xcf8);
	if (size == 4) {
		v = val;
	} else {
		gw_u32 mask = (size == 1 ? 0xffu : 0xffffu) << sh;

		v = (inl_(0xcfc) & ~mask) | ((val << sh) & mask);
	}
	outl_(addr, 0xcf8);
	outl_(v, 0xcfc);
	gwos_irq_restore(fl);
	return 0;
}

int gwos_pci_owned(unsigned bus, unsigned dev, unsigned fn)
{
	int i;

	for (i = 0; i < vxd_nown; i++)
		if (vxd_own[i].bus == bus && vxd_own[i].dev == dev && vxd_own[i].fn == fn)
			return 1;
	return 0;
}

int gwos_pci_irq(unsigned bus, unsigned dev, unsigned fn)
{
	(void)bus;
	(void)dev;
	(void)fn;
	return -1;      /* no interrupts yet (VPICD) */
}

/* ---- time ---------------------------------------------------------------------------- */

void gwos_udelay(gw_u32 us)
{
	if (vxd_tsc_khz) {
		gw_u64 end = rdtsc_() + (gw_u64)us * vxd_tsc_khz / 1000;

		while (rdtsc_() < end)
			__asm__ __volatile__("pause");
	} else {
		gw_u32 left = us;

		for (; left > 50000; left -= 50000)
			pit_wait(50000);
		pit_wait(left);
		vxd_soft_ns += (gw_u64)us * 1000;
	}
}

void gwos_msleep(gw_u32 ms)
{
	gwos_udelay(ms * 1000);
}

gw_u64 gwos_time_ns(void)
{
	if (vxd_tsc_khz) {
		gw_u64 t = rdtsc_();

		return t / vxd_tsc_khz * 1000000ULL + t % vxd_tsc_khz * 1000000ULL / vxd_tsc_khz;
	}
	vxd_soft_ns += 1000;
	return vxd_soft_ns;
}

/* ---- interrupts -------------------------------------------------------------------- */

void *gwos_irq_connect(int irq, gwos_isr isr, void *ctx, int shared)
{
	static int token;

	(void)irq;
	(void)isr;
	(void)ctx;
	(void)shared;
	return &token;  /* not connected: the drivers poll */
}

int gwos_irq_polled(void)
{
	return 1;      /* the VxD does not hook the interrupt */
}

void gwos_irq_disconnect(void *handle)
{
	(void)handle;
}

gw_size gwos_irq_save(void)
{
	gw_size f;

	__asm__ __volatile__("pushf; pop %0; cli" : "=r"(f) : : "memory");
	return f;
}

void gwos_irq_restore(gw_size f)
{
	if (f & 0x200)
		__asm__ __volatile__("sti" : : : "memory");
}

/* ---- log, files, deferred work ---------------------------------------------------- */

void gwos_log(const char *text)
{
	if (!vxd_debug)
		return;
	if (svc && svc->dbg)
		svc->dbg(text);
	else
		while (*text)
			outb_(*text++, 0xe9);
}

/* firmware: the blob of that name in GPUWIN.FW (tools/MKFW.PY), read
 * from the Windows system directory */
int gwos_load_file(const char *name, void **data, gw_size *size)
{
	unsigned char head[16], ent[64];
	gw_u32 h, n, i, len;
	int j, ret = -1;

	*data = 0;
	*size = 0;
	if (!svc || !svc->file_open)
		return -1;
	h = svc->file_open(GW_BASE_NAME ".FW");
	if (h == 0xffffffffu)
		return -1;
	if (svc->file_read(h, 0, head, 16) || head[0] != 'G' || head[1] != 'W' || head[2] != 'F' ||
	    head[3] != 'W' || gwfw_le32(head + 4) != 1)
		goto out;
	n = gwfw_le32(head + 8);
	for (i = 0; i < n; i++) {
		if (svc->file_read(h, 16 + i * 64, ent, 64))
			break;
		for (j = 0; j < 56 && ent[j] && ent[j] == (unsigned char)name[j]; j++)
			;
		if (j == 56 || ent[j] != (unsigned char)name[j])
			continue;
		len = gwfw_le32(ent + 60);
		*data = svc->alloc(len ? len : 1);
		if (*data && !svc->file_read(h, gwfw_le32(ent + 56), *data, len)) {
			*size = len;
			ret = 0;
		} else if (*data) {
			svc->free(*data);
			*data = 0;
		}
		break;
	}
out:
	svc->file_close(h);
	if (vxd_debug)
		vxd_logf("GPUWIN: firmware %s %s GPUWIN.FW\n", name, ret ? "not in" : "from");
	return ret;
}

void gwos_free_file(void *data)
{
	if (data && svc)
		svc->free(data);
}

void gwos_defer(void (*fn)(void *), void *ctx, gw_u32 delay_ms)
{
	gwos_msleep(delay_ms);
	fn(ctx);
}

/* ---- interrupt routes: not yet routed on Windows 3.x/9x (polled) ---- */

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

/* not yet on Windows 3.x/9x (_PageReserve and _PageCommitPhys per page) */
/* Pages from here and there as one piece of address space. The VMM of
 * Windows 3.x has no service for that (Windows 95's _PageCommitPhys came
 * later), but _MapPhysToLinear gives address space with page tables: it is
 * asked for n pages of an unused physical range, and the entries it made are
 * then pointed at the pages of the list. Such mappings are permanent, so a
 * range that is given back is kept for the next caller. */
#define VXD_RANGES 256
#define VXD_PTS 64
static struct { gw_u8 *lin; gw_u32 n; int used; } vxd_range[VXD_RANGES];
static struct { gw_u32 phys; gw_u32 *lin; } vxd_pt[VXD_PTS];
static gw_u32 vxd_nopage = 0xB0000000u;         /* counts up: every range asks for other addresses */

static gw_u32 cr3_get(void)
{
	gw_u32 v;

	__asm__ __volatile__("mov %%cr3, %0" : "=r"(v));
	return v & ~0xfffu;
}

/* a page directory or page table, by its physical address */
static gw_u32 *vxd_table(gw_u32 phys)
{
	int i;

	for (i = 0; i < VXD_PTS; i++) {
		if (vxd_pt[i].lin && vxd_pt[i].phys == phys)
			return vxd_pt[i].lin;
		if (!vxd_pt[i].lin) {
			vxd_pt[i].lin = svc->map(phys, 0x1000);
			vxd_pt[i].phys = phys;
			return vxd_pt[i].lin;
		}
	}
	return 0;
}

static gw_u32 *vxd_pte(gw_u32 lin)
{
	gw_u32 *t = vxd_table(cr3_get());

	if (!t || (t[lin >> 22] & 0x81) != 1)
		return 0;                       /* not there, or a 4 MB page */
	t = vxd_table(t[lin >> 22] & ~0xfffu);
	return t ? &t[(lin >> 12) & 0x3ff] : 0;
}

void *gwos_map_pages(const gw_u64 *phys, unsigned n, int cached)
{
	unsigned i, best = VXD_RANGES, empty = VXD_RANGES;
	gw_u8 *lin;

	for (i = 0; i < VXD_RANGES; i++) {
		if (!vxd_range[i].lin) {
			if (empty == VXD_RANGES)
				empty = i;
		} else if (!vxd_range[i].used && vxd_range[i].n >= n &&
			   (best == VXD_RANGES || vxd_range[i].n < vxd_range[best].n)) {
			best = i;
		}
	}
	/* one that is much too large is left for a larger mapping */
	if (best != VXD_RANGES && empty != VXD_RANGES && vxd_range[best].n > 2 * n + 16)
		best = VXD_RANGES;
	if (best == VXD_RANGES) {
		if (empty == VXD_RANGES)
			return 0;
		lin = svc->map(vxd_nopage, n << 12);
		if (!lin)
			return 0;
		vxd_nopage += (n + 1) << 12;
		best = empty;
		vxd_range[best].lin = lin;
		vxd_range[best].n = n;
	}
	lin = vxd_range[best].lin;
	for (i = 0; i < n; i++) {
		gw_u32 *e = vxd_pte((gw_u32)lin + (i << 12));

		if (!e || phys[i] >> 32) {
			if (vxd_debug)
				vxd_logf("GPUWIN.386: page %u of %u not mapped\n", i, n);
			return 0;
		}
		*e = ((gw_u32)phys[i] & ~0xfffu) | (cached ? 7 : 0x1f);
	}
	__asm__ __volatile__("mov %%cr3, %0; mov %0, %%cr3" : "=r"(i));
	vxd_range[best].used = 1;
	return lin;
}

void gwos_unmap_pages(void *virt, unsigned n)
{
	int i;

	(void)n;
	for (i = 0; i < VXD_RANGES; i++)
		if (vxd_range[i].lin == virt)
			vxd_range[i].used = 0;
}
