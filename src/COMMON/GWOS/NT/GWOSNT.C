/*
 * GPUWIN GWOS - Windows NT backend (NT 3.1 to XP x64 miniports).
 *
 * The miniport loads on every NT version from 3.1 to XP x64, so only
 * VIDEOPRT.SYS and NTOSKRNL.EXE functions that NT 3.1 has are imported
 * (tools/CHKIMP.PY checks the i386 image); no HAL imports (NT 3.5 moved
 * the spin locks to HAL.DLL). PCI configuration space is read through
 * mechanism #1 (ports CF8/CFC) with interrupts off.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <ntdef.h>
#include <ddk/miniport.h>
#include <ddk/video.h>
#include "../GWOS.H"
#include "GWOSNT.H"
#include "../GWFW.H"

struct gwnt_fw { char name[64]; void *data; gw_size size; };
static struct gwnt_fw gwnt_fws[32];

/* NTOSKRNL.EXE */
NTSYSAPI PVOID NTAPI ExAllocatePool(ULONG pool_type, SIZE_T bytes);
NTSYSAPI VOID NTAPI ExFreePool(PVOID p);
NTSYSAPI PVOID NTAPI MmMapIoSpace(PHYSICAL_ADDRESS pa, SIZE_T bytes, ULONG cache_type);
NTSYSAPI VOID NTAPI MmUnmapIoSpace(PVOID va, SIZE_T bytes);
NTSYSAPI PHYSICAL_ADDRESS NTAPI MmGetPhysicalAddress(PVOID va);
NTSYSAPI PVOID NTAPI MmAllocateContiguousMemory(SIZE_T bytes, PHYSICAL_ADDRESS highest);
NTSYSAPI VOID NTAPI MmFreeContiguousMemory(PVOID va);
NTSYSAPI ULONG __cdecl DbgPrint(PCSTR format, ...);
#define GWNT_NONPAGED_POOL 0
#define GWNT_MM_NON_CACHED 0

#define GWNT_TAG 0x4e57475a  /* 'GWNZ' */
#define GWNT_MAPS 64

struct gwnt_map { void *va; gw_size size; };
static struct gwnt_map gwnt_maps[GWNT_MAPS];
static int gwnt_debug;
static gw_u32 gwnt_tsc_khz;             /* 0: no time stamp counter */
static gw_u64 gwnt_soft_ns;             /* clock without a TSC (386/486) */

struct gwnt_owned { unsigned bus, dev, fn; int irq; };
static struct gwnt_owned gwnt_own[GWNT_MAX_OWNED];
static int gwnt_nown;

struct gwnt_isr { gwos_isr isr; void *ctx; int used; };
static struct gwnt_isr gwnt_isrs[8];

static inline void gwnt_outl(gw_u32 v, gw_u16 p) { __asm__ __volatile__("outl %0, %w1" : : "a"(v), "Nd"(p)); }
static inline gw_u32 gwnt_inl(gw_u16 p) { gw_u32 v; __asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void gwnt_outb(gw_u8 v, gw_u16 p) { __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"(p)); }

static gw_u64 gwnt_rdtsc(void)
{
	gw_u32 lo, hi;

	__asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
	return ((gw_u64)hi << 32) | lo;
}

static int gwnt_have_tsc(void)
{
#ifdef _X86_
	gw_size f0, f1;
	gw_u32 a, b, c, d;

	/* CPUID: the ID flag can be changed */
	__asm__ __volatile__("pushf; pop %0; mov %0, %1; xor $0x200000, %1; push %1; popf; pushf; pop %1; push %0; popf"
			     : "=&r"(f0), "=&r"(f1));
	if (!((f0 ^ f1) & 0x200000))
		return 0;
	__asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
	return (d >> 4) & 1;
#else
	return 1;
#endif
}

void gwnt_init(int debug)
{
	gwnt_debug = debug;
	if (!gwnt_tsc_khz && gwnt_have_tsc()) {
		gw_u64 t0 = gwnt_rdtsc(), t1;

		VideoPortStallExecution(50);   /* warm up */
		t0 = gwnt_rdtsc();
		gwos_udelay(10000);
		t1 = gwnt_rdtsc();
		gwnt_tsc_khz = (gw_u32)((t1 - t0) / 10);
		if (!gwnt_tsc_khz)
			gwnt_tsc_khz = 1;
	}
}

void gwnt_own_add(unsigned bus, unsigned dev, unsigned fn, int irq)
{
	int i;

	for (i = 0; i < gwnt_nown; i++)
		if (gwnt_own[i].bus == bus && gwnt_own[i].dev == dev && gwnt_own[i].fn == fn) {
			gwnt_own[i].irq = irq;
			return;
		}
	if (gwnt_nown < GWNT_MAX_OWNED) {
		gwnt_own[gwnt_nown].bus = bus;
		gwnt_own[gwnt_nown].dev = dev;
		gwnt_own[gwnt_nown].fn = fn;
		gwnt_own[gwnt_nown].irq = irq;
		gwnt_nown++;
	}
}

/* ---- interrupt routes: INTx through the video port, MSI and MSI-X through msi4nt -- */

struct gwnt_intx { unsigned bus, dev, fn; gwos_kick kick; void *ctx; int used; };
static struct gwnt_intx gwnt_intx[GWNT_MAX_OWNED];
static int gwnt_intx_ok;                /* the video port connects the adapter's line */
static int gwnt_max_route = GW_IRQ_MSIX;

void gwnt_intx_available(int yes)
{
	gwnt_intx_ok = yes;
}

void gwnt_set_max_route(int route)
{
	gwnt_max_route = route < GW_IRQ_POLL ? GW_IRQ_POLL : route > GW_IRQ_MSIX ? GW_IRQ_MSIX : route;
}

int gwos_irq_max_route(void)
{
	return gwnt_max_route;
}

int gwos_msi_connect(unsigned bus, unsigned dev, unsigned fn, int msix, gwos_kick kick, void *ctx,
		     void **handle)
{
	return gwnt_msi_connect(bus, dev, fn, msix, kick, ctx, handle);
}

void gwos_msi_disconnect(void *handle)
{
	gwnt_msi_disconnect(handle);
}

int gwos_intx_connect(unsigned bus, unsigned dev, unsigned fn, int line, gwos_kick kick, void *ctx,
		      void **handle)
{
	int i;

	(void)line;
	if (!gwnt_intx_ok)
		return -1;
	for (i = 0; i < GWNT_MAX_OWNED; i++)
		if (!gwnt_intx[i].used) {
			gwnt_intx[i].bus = bus;
			gwnt_intx[i].dev = dev;
			gwnt_intx[i].fn = fn;
			gwnt_intx[i].kick = kick;
			gwnt_intx[i].ctx = ctx;
			gwnt_intx[i].used = 1;
			*handle = &gwnt_intx[i];
			return 0;
		}
	return -1;
}

void gwos_intx_disconnect(void *handle)
{
	struct gwnt_intx *x = handle;

	if (x)
		x->used = 0;
}

/*
 * From the miniport's HwInterrupt, at the line's level: a PCI 2.3 function whose
 * Interrupt Status is set and whose INTx is not disabled interrupted. Its INTx is
 * disabled (which deasserts the line) and the service runs its handler, which unmasks
 * it again.
 */
int gwnt_interrupt(void)
{
	int i, handled = 0;

	for (i = 0; i < 8; i++)
		if (gwnt_isrs[i].used && gwnt_isrs[i].isr(gwnt_isrs[i].ctx))
			handled = 1;
	for (i = 0; i < GWNT_MAX_OWNED; i++) {
		struct gwnt_intx *x = &gwnt_intx[i];
		gw_u32 cs;

		if (!x->used || gwos_pci_read(x->bus, x->dev, x->fn, 4, 4, &cs))
			continue;
		if (!(cs & 0x00080000) || (cs & 0x0400))      /* status bit 3, command bit 10 */
			continue;
		gwos_pci_write(x->bus, x->dev, x->fn, 4, 2, (cs & 0xffff) | 0x0400);
		x->kick(x->ctx);
		handled = 1;
	}
	return handled;
}

void gwnt_log_status(const char *what, unsigned long status, unsigned long value)
{
	char b[160], *o = b, *e = b + sizeof(b) - 24;
	static const char hex[] = "0123456789abcdef";
	int k;

	{
		const char *p = "GPUWIN: ";

		while (*p)
			*o++ = *p++;
	}
	while (*what && o < e)
		*o++ = *what++;
	*o++ = ':';
	*o++ = ' ';
	for (k = 28; k >= 0; k -= 4)
		*o++ = hex[(status >> k) & 15];
	*o++ = ' ';
	*o++ = '(';
	for (k = 28; k >= 0; k -= 4)
		*o++ = hex[(value >> k) & 15];
	*o++ = ')';
	*o++ = '\n';
	*o = 0;
	gwos_log(b);
}

/* ---- memory ------------------------------------------------------------------- */

#define GWNT_POOL_MARK ((gw_size)0x4c4f4f50u)	/* "POOL" */

void *gwos_alloc(gw_size size)
{
	gw_size *p = ExAllocatePool(GWNT_NONPAGED_POOL, size + 2 * sizeof(gw_size));
	unsigned char *b;
	gw_size i;

	if (!p)
		return 0;
	p[0] = size;
	p[1] = GWNT_POOL_MARK;
	b = (unsigned char *)(p + 2);
	for (i = 0; i < size; i++)
		b[i] = 0;
	return b;
}

/* a block that is not gwos_alloc's, or is freed twice, is reported with
 * its caller and kept: the pool would stop the system */
void gwos_free(void *p)
{
	gw_size *h;

	if (!p)
		return;
	h = (gw_size *)p - 2;
	if (((gw_size)p & 7) || h[1] != GWNT_POOL_MARK) {
		gwnt_log_status("bad gwos_free (block, caller)", (unsigned long)(gw_size)p,
				(unsigned long)(gw_size)__builtin_return_address(0));
		return;
	}
	h[1] = 0;
	ExFreePool(h);
}

void *gwos_alloc_contig(gw_size size, gw_u64 *phys)
{
	PHYSICAL_ADDRESS hi;
	void *p;
	gw_size i;

	hi.QuadPart = 0xffffffffULL;
	p = MmAllocateContiguousMemory(size, hi);
	if (!p)
		return 0;
	for (i = 0; i < size; i++)
		((unsigned char *)p)[i] = 0;
	*phys = MmGetPhysicalAddress(p).QuadPart;
	return p;
}

void gwos_free_contig(void *p, gw_size size)
{
	(void)size;
	if (p)
		MmFreeContiguousMemory(p);
}

void *gwos_map_phys(gw_u64 phys, gw_size size, int write_combine)
{
	PHYSICAL_ADDRESS pa;
	void *va;
	int i;

	(void)write_combine;
	pa.QuadPart = phys;
	va = MmMapIoSpace(pa, size, GWNT_MM_NON_CACHED);
	if (va)
		for (i = 0; i < GWNT_MAPS; i++)
			if (!gwnt_maps[i].va) {
				gwnt_maps[i].va = va;
				gwnt_maps[i].size = size;
				break;
			}
	return va;
}

void gwos_unmap_phys(void *virt, gw_size size)
{
	int i;

	for (i = 0; i < GWNT_MAPS; i++)
		if (gwnt_maps[i].va == virt) {
			MmUnmapIoSpace(virt, size ? size : gwnt_maps[i].size);
			gwnt_maps[i].va = 0;
			return;
		}
}

gw_u64 gwos_virt_to_phys(const void *virt)
{
	return MmGetPhysicalAddress((PVOID)virt).QuadPart;
}

/* ---- PCI ----------------------------------------------------------------------- */

int gwos_pci_read(unsigned bus, unsigned dev, unsigned fn, unsigned off, unsigned size, gw_u32 *val)
{
	gw_u32 addr = 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (off & 0xfc);
	gw_size fl = gwos_irq_save();
	gw_u32 v;

	gwnt_outl(addr, 0xcf8);
	v = gwnt_inl(0xcfc) >> ((off & 3) * 8);
	gwos_irq_restore(fl);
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
	gw_u32 sh = (off & 3) * 8, v;
	gw_size fl = gwos_irq_save();

	gwnt_outl(addr, 0xcf8);
	if (size == 4) {
		v = val;
	} else {
		gw_u32 mask = (size == 1 ? 0xffu : 0xffffu) << sh;

		v = (gwnt_inl(0xcfc) & ~mask) | ((val << sh) & mask);
	}
	gwnt_outl(addr, 0xcf8);
	gwnt_outl(v, 0xcfc);
	gwos_irq_restore(fl);
	return 0;
}

int gwos_pci_owned(unsigned bus, unsigned dev, unsigned fn)
{
	int i;

	for (i = 0; i < gwnt_nown; i++)
		if (gwnt_own[i].bus == bus && gwnt_own[i].dev == dev && gwnt_own[i].fn == fn)
			return 1;
	return 0;
}

int gwos_pci_irq(unsigned bus, unsigned dev, unsigned fn)
{
	int i;

	for (i = 0; i < gwnt_nown; i++)
		if (gwnt_own[i].bus == bus && gwnt_own[i].dev == dev && gwnt_own[i].fn == fn)
			return gwnt_own[i].irq;
	return -1;
}

/* ---- time ------------------------------------------------------------------------ */

void gwos_udelay(gw_u32 us)
{
	while (us) {
		gw_u32 n = us > 50 ? 50 : us;

		VideoPortStallExecution(n);
		gwnt_soft_ns += n * 1000ULL;
		us -= n;
	}
}

void gwos_msleep(gw_u32 ms)
{
	gwos_udelay(ms * 1000);
}

gw_u64 gwos_time_ns(void)
{
	if (gwnt_tsc_khz)
	{
		gw_u64 t = gwnt_rdtsc();

		return t / gwnt_tsc_khz * 1000000ULL + t % gwnt_tsc_khz * 1000000ULL / gwnt_tsc_khz;
	}
	/* no TSC: time passes in gwos_udelay, and 1 us at each look so that
	 * polling loops with a time-out end */
	gwnt_soft_ns += 1000;
	return gwnt_soft_ns;
}

/* ---- interrupts ------------------------------------------------------------------ */

void *gwos_irq_connect(int irq, gwos_isr isr, void *ctx, int shared)
{
	int i;

	(void)irq;
	(void)shared;
	for (i = 0; i < 8; i++)
		if (!gwnt_isrs[i].used) {
			gwnt_isrs[i].isr = isr;
			gwnt_isrs[i].ctx = ctx;
			gwnt_isrs[i].used = 1;
			return &gwnt_isrs[i];
		}
	return 0;
}

int gwos_irq_polled(void)
{
	/* the drivers' handlers take LKPI locks and lists that the code they would
	 * interrupt holds (LKPI has no interrupt levels): they run in the service, the
	 * interrupt routes only kick it (GWNTSVC.C) */
	return 1;
}

void gwos_irq_disconnect(void *handle)
{
	struct gwnt_isr *h = handle;

	if (h)
		h->used = 0;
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

/* the log is also kept for %SystemRoot%\GPUWIN.LOG (gwnt_log_flush): a
 * 64 KB ring that any level may add to, written out at passive level */
#define GWNT_LOGBUF 65536u
static char gwnt_logbuf[GWNT_LOGBUF];
static volatile LONG gwnt_log_head, gwnt_log_busy;
static LONG gwnt_log_done;
static gw_u32 gwnt_log_size;

static void gwnt_log_add(const char *text)
{
	if (__atomic_exchange_n(&gwnt_log_busy, 1, __ATOMIC_ACQUIRE))
		return;                         /* a line from another processor at the same time: dropped */
	while (*text) {
		gwnt_logbuf[gwnt_log_head % GWNT_LOGBUF] = *text++;
		gwnt_log_head++;
	}
	__atomic_store_n(&gwnt_log_busy, 0, __ATOMIC_RELEASE);
}

void gwos_log(const char *text)
{
	gwnt_log_add(text);
	DbgPrint("%s", text);
#ifdef GWNT_E9
	/* test builds: QEMU's debug console from the first line on */
	if (1)
#else
	if (gwnt_debug)
#endif
		while (*text)
			gwnt_outb(*text++, 0xe9);
}

/* ---- the firmware package: %SystemRoot%\System32\GPUWIN.FW ---------------------------
 * (tools/MKFW.PY). The table first, then the one blob asked for, into paged
 * pool: request_firmware runs at passive level (the drivers' probe and
 * start-up), and nothing else of the package is kept. */

struct gwnt_objattr { ULONG Length; HANDLE RootDirectory; UNICODE_STRING *ObjectName; ULONG Attributes;
		      PVOID SecurityDescriptor; PVOID SecurityQualityOfService; };
struct gwnt_iosb { union { LONG Status; PVOID Pointer; } u; ULONG_PTR Information; };
NTSYSAPI LONG NTAPI ZwCreateFile(HANDLE *h, ULONG access, struct gwnt_objattr *oa, struct gwnt_iosb *iosb,
				 LARGE_INTEGER *alloc, ULONG attributes, ULONG share, ULONG disposition,
				 ULONG options, PVOID ea, ULONG ea_length);
NTSYSAPI LONG NTAPI ZwReadFile(HANDLE h, HANDLE event, PVOID apc, PVOID apc_context, struct gwnt_iosb *iosb,
			       PVOID buffer, ULONG length, LARGE_INTEGER *offset, PULONG key);
NTSYSAPI LONG NTAPI ZwClose(HANDLE h);
#define GWNT_PAGED_POOL 1
NTSYSAPI LONG NTAPI ZwWriteFile(HANDLE h, HANDLE event, PVOID apc, PVOID apc_context, struct gwnt_iosb *iosb,
				PVOID buffer, ULONG length, LARGE_INTEGER *offset, PULONG key);

/* the log's new lines to %SystemRoot%\GPUWIN.LOG (passive level only); the
 * file starts again at each boot and stops at 1 MB */
void gwnt_log_flush(void)
{
	static WCHAR path[] = L"\\SystemRoot\\" GW_BASE_NAME ".LOG";
	UNICODE_STRING us;
	struct gwnt_objattr oa;
	struct gwnt_iosb iosb;
	LARGE_INTEGER end;
	HANDLE h;
	LONG head = gwnt_log_head, from = gwnt_log_done;

	if (head == from || gwnt_log_size > (1u << 20))
		return;
	if (head - from > (LONG)GWNT_LOGBUF)
		from = head - (LONG)GWNT_LOGBUF;
	us.Buffer = path;
	us.Length = sizeof(path) - sizeof(WCHAR);
	us.MaximumLength = sizeof(path);
	oa.Length = sizeof(oa);
	oa.RootDirectory = 0;
	oa.ObjectName = &us;
	oa.Attributes = 0x40;                   /* OBJ_CASE_INSENSITIVE */
	oa.SecurityDescriptor = 0;
	oa.SecurityQualityOfService = 0;
	/* GENERIC_WRITE | SYNCHRONIZE, share read; FILE_OVERWRITE_IF the first
	 * time, then FILE_OPEN_IF; synchronous, not a directory */
	if (ZwCreateFile(&h, 0x40100000, &oa, &iosb, 0, 0x80, 1, gwnt_log_size ? 3 : 5, 0x60, 0, 0) < 0)
		return;                         /* the file system is not ready yet: later */
	while (from != head) {
		ULONG at = (ULONG)from % GWNT_LOGBUF, n = (ULONG)(head - from);

		if (at + n > GWNT_LOGBUF)
			n = GWNT_LOGBUF - at;
		end.QuadPart = gwnt_log_size;
		if (ZwWriteFile(h, 0, 0, 0, &iosb, gwnt_logbuf + at, n, &end, 0) < 0)
			break;
		gwnt_log_size += n;
		from += (LONG)n;
	}
	gwnt_log_done = from;
	ZwClose(h);
}

static int gwnt_fw_read(HANDLE h, gw_u32 off, void *buf, gw_u32 len)
{
	struct gwnt_iosb iosb;
	LARGE_INTEGER pos;

	pos.QuadPart = off;
	return ZwReadFile(h, 0, 0, 0, &iosb, buf, len, &pos, 0) < 0 || iosb.Information != len ? -1 : 0;
}

static int gwnt_fw_load(const char *name, void **data, gw_size *size)
{
	static WCHAR path[] = L"\\SystemRoot\\System32\\" GW_BASE_NAME ".FW";
	UNICODE_STRING us;
	struct gwnt_objattr oa;
	struct gwnt_iosb iosb;
	unsigned char head[16], ent[64];
	HANDLE h;
	gw_u32 n, i;
	int j, ret = -1;

	us.Buffer = path;
	us.Length = sizeof(path) - sizeof(WCHAR);
	us.MaximumLength = sizeof(path);
	oa.Length = sizeof(oa);
	oa.RootDirectory = 0;
	oa.ObjectName = &us;
	oa.Attributes = 0x40;                   /* OBJ_CASE_INSENSITIVE */
	oa.SecurityDescriptor = 0;
	oa.SecurityQualityOfService = 0;
	/* GENERIC_READ | SYNCHRONIZE, FILE_SHARE_READ, FILE_OPEN,
	 * FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE */
	if (ZwCreateFile(&h, 0x80100000, &oa, &iosb, 0, 0x80, 1, 1, 0x60, 0, 0) < 0)
		return -1;
	if (gwnt_fw_read(h, 0, head, 16) || head[0] != 'G' || head[1] != 'W' || head[2] != 'F' || head[3] != 'W')
		goto out;
	n = gwfw_le32(head + 8);
	for (i = 0; i < n && ret; i++) {
		if (gwnt_fw_read(h, 16 + i * 64, ent, 64))
			break;
		for (j = 0; j < 56 && ent[j] && ent[j] == (unsigned char)name[j]; j++)
			;
		if (j == 56 || ent[j] != (unsigned char)name[j])
			continue;
		*size = gwfw_le32(ent + 60);
		*data = ExAllocatePool(GWNT_PAGED_POOL, *size ? *size : 1);
		if (*data && !gwnt_fw_read(h, gwfw_le32(ent + 56), *data, (gw_u32)*size)) {
			ret = 0;
		} else if (*data) {
			ExFreePool(*data);
			*data = 0;
		}
		break;
	}
out:
	ZwClose(h);
	return ret;
}

int gwos_load_file(const char *name, void **data, gw_size *size)
{
	/* the firmware the miniport was handed (gwnt_firmware_add), else the
	 * package beside the system's files */
	if (!gwnt_firmware_find(name, data, size))
		return 0;
	return gwnt_fw_load(name, data, size);
}

void gwos_free_file(void *data)
{
	int i;

	for (i = 0; i < 32; i++)
		if (gwnt_fws[i].data == data)
			return;                 /* the cache lives until the driver unloads */
	if (data)
		ExFreePool(data);
}

void gwos_defer(void (*fn)(void *), void *ctx, gw_u32 delay_ms)
{
	gwos_msleep(delay_ms);
	fn(ctx);
}

/* ---- firmware cache --------------------------------------------------------------- */


void gwnt_firmware_add(const char *name, void *data, gw_size size)
{
	int i, j;

	for (i = 0; i < 32; i++)
		if (!gwnt_fws[i].data) {
			for (j = 0; j < 63 && name[j]; j++)
				gwnt_fws[i].name[j] = name[j];
			gwnt_fws[i].name[j] = 0;
			gwnt_fws[i].data = data;
			gwnt_fws[i].size = size;
			return;
		}
}

int gwnt_firmware_find(const char *name, void **data, gw_size *size)
{
	int i, j;

	for (i = 0; i < 32; i++) {
		if (!gwnt_fws[i].data)
			continue;
		for (j = 0; name[j] && gwnt_fws[i].name[j] == name[j]; j++)
			;
		if (!name[j] && !gwnt_fws[i].name[j]) {
			*data = gwnt_fws[i].data;
			*size = gwnt_fws[i].size;
			return 0;
		}
	}
	*data = 0;
	*size = 0;
	return -1;
}
