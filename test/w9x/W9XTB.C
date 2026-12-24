/*
 * GPUWIN Windows 3.x/9x test bench: loads the real GPUWIN.386 (LE) in the
 * bare-metal test kernel, gives it the VMM services it calls (INT 20h:
 * Map_Flat, _HeapAllocate, _HeapFree, _MapPhysToLinear) and calls its
 * protected-mode API as GPUWIN.DRV does. It checks the VxD (assembly and
 * C) on the QEMU GPU models without a Windows installation.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../../src/COMMON/GWOS/GWOS.H"
#include "../../src/COMMON/W9X/GWVXDAPI.H"

typedef gw_u32 u32;
typedef gw_u16 u16;
typedef gw_u8 u8;

void gwos_bm_init(void *mbi);
void gwos_bm_exit(int code) __attribute__((noreturn));
void vmm_int20(void);
u32 vxd_call(void *proc, u32 eax, u32 ebx, void *ebp);

extern u8 _binary_gpuwin_386_start[], _binary_gpuwin_386_end[];

static int passed, failed;

static void out(const char *s)
{
	gwos_log(s);
}

static char *num(char *o, u32 v, int base)
{
	char t[12];
	int n = 0;

	do {
		t[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	while (n)
		*o++ = t[--n];
	return o;
}

static void outf(const char *f, ...)
{
	char b[200], *o = b;
	__builtin_va_list ap;

	__builtin_va_start(ap, f);
	for (; *f && o < b + 180; f++) {
		if (*f != '%') {
			*o++ = *f;
			continue;
		}
		f++;
		if (*f == 'u')
			o = num(o, __builtin_va_arg(ap, u32), 10);
		else if (*f == 'x')
			o = num(o, __builtin_va_arg(ap, u32), 16);
		else if (*f == 's') {
			const char *s = __builtin_va_arg(ap, const char *);

			while (*s && o < b + 180)
				*o++ = *s++;
		}
	}
	*o = 0;
	__builtin_va_end(ap);
	out(b);
}

static void check(int ok, const char *what)
{
	if (ok)
		passed++;
	else
		failed++;
	outf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

/* ---- VMM ---------------------------------------------------------------------------- */

struct vmm_regs { u32 ebp, edi, esi, ebx, edx, ecx, eax, eip, cs, eflags; };

/* ---- files: GPUWIN.FW is the bare-metal firmware package (a multiboot
 * module, RUN.PY's GW_FW). Get_VMM_Version answers 3.10 for the first
 * open and 4.00 after it, so one run takes both of the VxD's routes:
 * MS-DOS through Exec_VxD_Int, then IFSMgr's ring-0 file I/O */
void gwos_bm_fw(void **pkg, gw_size *size);
static const char exec_path[] = "C:\\WINDOWS\\SYSTEM\\VMM32.VXD";
static int n_open;
static u32 fpos;
static int fw_ok;

static void set_cf(struct vmm_regs *r, int cf)
{
	r->eflags = cf ? (r->eflags | 1) : (r->eflags & ~1u);
}

static int fw_name_ok(const char *p)
{
	static const char want[] = "C:\\WINDOWS\\SYSTEM\\GPUWIN.FW";
	int i;

	for (i = 0; want[i] && p[i] == want[i]; i++)
		;
	return !want[i] && !p[i];
}

/* read n bytes at pos of the package; the count read */
static u32 fw_read(u32 pos, void *buf, u32 n)
{
	void *pkg;
	gw_size size;
	u32 i;

	gwos_bm_fw(&pkg, &size);
	if (!pkg || pos >= size)
		return 0;
	if (n > size - pos)
		n = (u32)(size - pos);
	for (i = 0; i < n; i++)
		((u8 *)buf)[i] = ((const u8 *)pkg)[pos + i];
	return n;
}

static void ifsmgr_fileio(struct vmm_regs *r)
{
	void *pkg;
	gw_size size;

	switch (r->eax & 0xff00) {
	case 0xd500:    /* R0_OPENCREATFILE: ESI = path */
		gwos_bm_fw(&pkg, &size);
		if (!pkg || !fw_name_ok((const char *)r->esi)) {
			r->eax = 2;
			set_cf(r, 1);
			return;
		}
		r->eax = 0x1234;
		fw_ok++;
		break;
	case 0xd600:    /* R0_READFILE: EBX handle, ECX count, EDX position, ESI buffer */
		r->eax = fw_read(r->edx, (void *)r->esi, r->ecx);
		break;
	case 0xd700:    /* R0_CLOSEFILE */
		break;
	default:
		outf("IFSMgr_Ring0_FileIO %x not emulated\n", r->eax);
		set_cf(r, 1);
		return;
	}
	set_cf(r, 0);
}

/* Exec_VxD_Int 21h: open, seek, read, close; flat pointers */
static void dos_int21(struct vmm_regs *r)
{
	void *pkg;
	gw_size size;

	switch ((r->eax >> 8) & 0xff) {
	case 0x3d:
		gwos_bm_fw(&pkg, &size);
		if (!pkg || !fw_name_ok((const char *)r->edx)) {
			r->eax = (r->eax & ~0xffffu) | 2;
			set_cf(r, 1);
			return;
		}
		r->eax = (r->eax & ~0xffffu) | 5;
		fpos = 0;
		fw_ok++;
		break;
	case 0x42:
		fpos = ((r->ecx & 0xffff) << 16) | (r->edx & 0xffff);
		r->eax = (r->eax & ~0xffffu) | (fpos & 0xffff);
		r->edx = (r->edx & ~0xffffu) | (fpos >> 16);
		break;
	case 0x3f: {
		u32 n = fw_read(fpos, (void *)r->edx, r->ecx & 0xffff);

		fpos += n;
		r->eax = (r->eax & ~0xffffu) | n;
		break;
	}
	case 0x3e:
		break;
	default:
		outf("Exec_VxD_Int 21h function %x not emulated\n", (r->eax >> 8) & 0xff);
		set_cf(r, 1);
		return;
	}
	set_cf(r, 0);
}

/* Client_Reg_Struc */
struct crs {
	u32 edi, esi, ebp, res0, ebx, edx, ecx, eax, error, eip;
	u16 cs, r1;
	u32 eflags, esp;
	u16 ss, r2, es, r3, ds, r4, fs, r5, gs, r6;
};

#define MBOX_SEL 0x0117
static u8 *mbox_base;
static u32 n_svc[0x100];

static int pop_arg;     /* the service pops its stack argument (Exec_VxD_Int) */

static void vmm_service_(u32 svc, u32 *args, struct vmm_regs *r);

/* VMMINT.S: the bytes the service takes off the caller's stack */
u32 vmm_service(u32 svc, u32 *args, struct vmm_regs *r)
{
	pop_arg = 0;
	vmm_service_(svc, args, r);
	return pop_arg ? 4 : 0;
}

static void vmm_service_(u32 svc, u32 *args, struct vmm_regs *r)
{
	u32 dev = svc >> 16, n = svc & 0xffff;

	if (dev == 0x40 && n == 0x32) {
		ifsmgr_fileio(r);
		return;
	}
	if (dev != 1) {
		outf("VxD called device %x service %x\n", dev, n);
		r->eax = 0;
		return;
	}
	if (n < 0x100)
		n_svc[n]++;
	switch (n) {
	case 0x1C: {    /* Map_Flat: AH = offset of the segment, AL = of the offset */
		const struct crs *c = (const struct crs *)r->ebp;
		u16 sel = *(const u16 *)((const u8 *)c + ((r->eax >> 8) & 0xff));
		u16 off = *(const u16 *)((const u8 *)c + (r->eax & 0xff));

		r->eax = sel == MBOX_SEL ? (u32)mbox_base + off : 0xffffffffu;
		break;
	}
	case 0x4F:      /* _HeapAllocate(size, flags) */
		r->eax = (u32)gwos_alloc(args[0]);
		break;
	case 0x53: {    /* _PageAllocate(nPages, pType, VM, AlignMask, minPhys, maxPhys, PhysAddr, flags) */
		gw_u64 pa = 0;
		void *p = (args[7] & 4) ? gwos_alloc_contig(args[0] << 12, &pa) : gwos_alloc(args[0] << 12);

		if (p && (args[7] & 4) && args[6])
			*(u32 *)args[6] = (u32)pa;
		r->eax = p ? (u32)p : 0;        /* the handle */
		r->edx = (u32)p;                /* the linear address */
		break;
	}
	case 0x55:      /* _PageFree(handle, flags): the handle is the address here */
		gwos_free((void *)args[0]);
		r->eax = 1;
		break;
	case 0x51:      /* _HeapFree(p, flags) */
		gwos_free((void *)args[0]);
		r->eax = 1;
		break;
	case 0x61: {    /* _CopyPageTable(LinPgNum, nPages, PageBuf, flags): flat here */
		u32 i;

		for (i = 0; i < args[1]; i++)
			((u32 *)args[2])[i] = ((args[0] + i) << 12) | 7;
		r->eax = 1;
		break;
	}
	case 0x00:      /* Get_VMM_Version: 3.10, then 4.00 */
		r->eax = (r->eax & ~0xffffu) | (n_svc[0xb6] <= 1 ? 0x030a : 0x0400);
		break;
	case 0x8F:      /* Exec_VxD_Int: the interrupt number was pushed (popped here) */
		pop_arg = 1;
		if (args[0] == 0x21)
			dos_int21(r);
		else
			set_cf(r, 1);
		break;
	case 0xB6:      /* Get_Exec_Path: EDX the path, ECX up to its last backslash */
		r->edx = (u32)exec_path;
		r->ecx = sizeof(exec_path) - 1 - 9;
		break;
	case 0x6C:      /* _MapPhysToLinear(phys, size, flags) */
		r->eax = (u32)gwos_map_phys(args[0], args[1], 0);
		break;
	default:
		outf("VMM service %x not emulated\n", n);
		r->eax = 0;
	}
}

static struct { u16 lo, sel; u8 zero, type; u16 hi; } idt[256] __attribute__((aligned(8)));

static void idt_setup(void)
{
	struct __attribute__((packed)) { u16 limit; u32 base; } d;
	u16 cs;
	u32 h = (u32)vmm_int20;

	__asm__ __volatile__("mov %%cs, %0" : "=r"(cs));
	idt[0x20].lo = h & 0xffff;
	idt[0x20].hi = h >> 16;
	idt[0x20].sel = cs;
	idt[0x20].type = 0x8e;          /* 32-bit interrupt gate, present */
	d.limit = sizeof(idt) - 1;
	d.base = (u32)idt;
	__asm__ __volatile__("lidt %0" : : "m"(d));
	/* the PICs still deliver at the BIOS's vectors (IRQ 0 at 8, the
	 * double fault's): all lines masked, as the drivers poll here and
	 * enable interrupts (sti) in spin_unlock_irq */
	__asm__ __volatile__("outb %%al, $0x21\n\toutb %%al, $0xa1" : : "a"(0xff));
}

/* ---- LE loader ------------------------------------------------------------------------ */

static u8 *le_load(const u8 *f)
{
	u32 le = *(const u32 *)(f + 0x3c), npages, pgsize, lastpg, datapages, fpt, frt, obj;
	const u8 *h = f + le;
	u32 vsize, i;
	u8 *img;

	if (h[0] != 'L' || h[1] != 'E')
		return 0;
	npages = *(const u32 *)(h + 0x14);
	pgsize = *(const u32 *)(h + 0x28);
	lastpg = *(const u32 *)(h + 0x2c);
	obj = *(const u32 *)(h + 0x40);
	fpt = *(const u32 *)(h + 0x68);
	frt = *(const u32 *)(h + 0x6c);
	datapages = *(const u32 *)(h + 0x80);
	vsize = *(const u32 *)(h + obj);
	img = gwos_alloc(vsize + pgsize);
	img = (u8 *)(((u32)img + pgsize - 1) & ~(pgsize - 1));
	for (i = 0; i < npages; i++) {
		u32 n = i == npages - 1 ? lastpg : pgsize, k;

		for (k = 0; k < n; k++)
			img[i * pgsize + k] = f[datapages + i * pgsize + k];
	}
	/* fixups: 32-bit offsets into object 1 */
	for (i = 0; i < npages; i++) {
		u32 a = *(const u32 *)(h + fpt + i * 4), b = *(const u32 *)(h + fpt + i * 4 + 4);
		const u8 *r = h + frt + a, *end = h + frt + b;

		while (r < end) {
			u8 src = r[0], flags = r[1];
			short soff = *(const short *)(r + 2);
			u32 target;

			if (src != 7 || r[4] != 1) {
				outf("LE fixup %x/%x not supported\n", src, flags);
				return 0;
			}
			if (flags & 0x10) {
				target = *(const u32 *)(r + 5);
				r += 9;
			} else {
				target = *(const u16 *)(r + 5);
				r += 7;
			}
			if ((int)i * (int)pgsize + soff >= 0 && soff + 4 <= (int)pgsize)
				*(u32 *)(img + i * pgsize + soff) = (u32)img + target;
			else if (soff < 0)
				;       /* the second half of a fixup across a page boundary */
			else
				*(u32 *)(img + i * pgsize + soff) = (u32)img + target;
		}
	}
	outf("GPUWIN.386 loaded at %x (%u bytes)\n", (u32)img, vsize);
	return img;
}

/* ---- the display driver's side --------------------------------------------------------- */

struct ddb {
	u32 next;
	u16 sdk, id;
	u8 major, minor;
	u16 flags;
	char name[8];
	u32 order, control, v86_api, pm_api;
};

static struct ddb *ddb;
static struct crs cl;
static u8 *mbox;

static u16 api(u16 fn, u16 bx, u16 cx, u16 dx)
{
	cl.eax = fn;
	cl.ebx = bx;
	cl.ecx = cx;
	cl.edx = dx;
	cl.es = MBOX_SEL;
	cl.edi = 0;
	vxd_call((void *)ddb->pm_api, 0, 0x1000 /* system VM */, &cl);
	return (u16)cl.eax;
}

static GWV_CUR_T cur;
static u8 *fb;

static int set_mode(u16 w, u16 h, u16 bpp, u16 hz)
{
	GWV_SETMODE_T *m = (GWV_SETMODE_T *)mbox;

	m->w = w;
	m->h = h;
	m->bpp = bpp;
	m->hz = hz;
	if (api(GWV_SETMODE, 0, 0, 0))
		return 0;
	cur = *(GWV_CUR_T *)mbox;
	outf("MODE %ux%u-%u@%u: pitch %u, %u.%u Hz\n", w, h, bpp, hz, cur.pitch, cur.mode.hz_x100 / 100,
	     cur.mode.hz_x100 % 100);
	return 1;
}

static u32 px32(int x, int y)
{
	return *(u32 *)(fb + cur.offset + y * cur.pitch + x * 4);
}

static void shot(const char *name)
{
	outf("SHOT %s\n", name);
	gwos_msleep(1500);
}

void bm_main(u32 magic, void *mbi)
{
	static u8 mailbox[65536];
	GWV_INFO_T info;
	u16 r, nad, total, got;

	(void)magic;
	gwos_bm_init(mbi);
	idt_setup();
	mbox = mbox_base = mailbox;
	{
		u8 *img = le_load(_binary_gpuwin_386_start);

		check(img != 0, "LE load");
		if (!img)
			gwos_bm_exit(1);
		ddb = (struct ddb *)img;
	}
	check(ddb->id == GWV_DEVICE_ID && ddb->name[0] == 'G' && ddb->pm_api, "DDB: GPUWIN, device 3C47h, PM API");
	vxd_call((void *)ddb->control, 1 /* Device_Init */, 0x1000, 0);
	vxd_call((void *)ddb->control, 3 /* Sys_VM_Init */, 0x1000, 0);

	r = api(GWV_SETBUF, 0, sizeof(mailbox) - 1, 0);
	check(r == 0 && n_svc[0x1c] == 1, "GWV_SETBUF (Map_Flat)");
	api(GWV_GETVER, 0, 0, 0);
	check((u16)cl.ebx == GWV_VERSION, "GWV_GETVER");
	r = api(GWV_INIT, 0, 0, 0);
	nad = (u16)cl.ebx;
	outf("GWV_INIT: %u adapter(s), heap allocations %u, mappings %u\n", nad, n_svc[0x4f], n_svc[0x6c]);
	check(r == 0 && nad == 1, "GWV_INIT starts the driver");
	r = api(GWV_INFO, 0, 0, 0);
	info = *(GWV_INFO_T *)mbox;
	outf("%s (%s) %x:%x, frame buffer %x, %u KB, caps %x, cursor %ux%u\n", info.name, info.driver, info.vendor,
	     info.device, info.fb_phys, info.fb_size >> 10, info.caps, info.cursor_w, info.cursor_h);
	check(r == 0 && (info.vendor == 0x1002 || info.vendor == 0x10de || info.vendor == 0x12d2 ||
			 info.vendor == 0x8086) &&
	      (!(info.caps & GWV_CAP_CURSOR) || (info.cursor_w >= 32 && info.cursor_w == info.cursor_h)), "GWV_INFO");
	r = api(GWV_MODES, 0, 0, 0);
	total = (u16)cl.esi;
	got = (u16)cl.edx;
	outf("GWV_MODES: %u modes, %u in the first page\n", total, got);
	check(r == 0 && total > 1000 && got == total, "GWV_MODES");
	{
		u32 i, at85 = 0, max640 = 0;

		for (i = 0; i < total; i += got) {
			GWV_MODE_T *m = (GWV_MODE_T *)mbox;
			u32 k;

			api(GWV_MODES, 0, (u16)i, 0);
			got = (u16)cl.edx;
			for (k = 0; k < got; k++) {
				if (m[k].hz == 85)
					at85++;
				if (m[k].w == 640 && m[k].h == 480 && m[k].hz > max640)
					max640 = m[k].hz;
			}
			if (!got)
				break;
		}
		outf("%u modes at 85 Hz, 640x480 up to %u Hz\n", at85, max640);
		check(at85 > 50 && max640 >= 120, "refresh rates");
	}

	fb = gwos_map_phys(info.fb_phys, info.fb_size, 1);
	check(set_mode(1024, 768, 32, 85) && cur.mode.hz_x100 > 8400, "GWV_SETMODE 1024x768-32@85");
	{
		GWV_FILL_T *f = (GWV_FILL_T *)mbox;
		GWV_COPY_T *c = (GWV_COPY_T *)mbox;

		f[0].x = 0; f[0].y = 0; f[0].w = 1024; f[0].h = 768; f[0].color = 0x000000;
		f[1].x = 100; f[1].y = 100; f[1].w = 300; f[1].h = 200; f[1].color = 0x00a04020;
		check(api(GWV_FILL, 0, 2, 0) == 0, "GWV_FILL");
		c[0].dx = 500; c[0].dy = 100; c[0].sx = 100; c[0].sy = 100; c[0].w = 300; c[0].h = 200;
		check(api(GWV_COPY, 0, 1, 0) == 0, "GWV_COPY");
		check(px32(150, 150) == 0xa04020 && px32(550, 150) == 0xa04020 && px32(450, 150) == 0, "fill and copy");
	}
	{
		GWV_MONO_T *m = (GWV_MONO_T *)mbox;
		u8 *bits = (u8 *)(m + 1);
		int y;

		m->x = 100; m->y = 400; m->w = 16; m->h = 8; m->fg = 0xffff00; m->bg = 0x0000ff; m->stride = 2;
		for (y = 0; y < 8; y++) {
			bits[y * 2] = 0xf0;
			bits[y * 2 + 1] = 0x0f;
		}
		check(api(GWV_MONO, 0, 0, 0) == 0 && px32(100, 400) == 0xffff00 && px32(104, 400) == 0x0000ff,
		      "GWV_MONO");
	}
	{
		GWV_CURSOR_T *cu = (GWV_CURSOR_T *)mbox;
		u8 *and_m = (u8 *)(cu + 1), *xor_m = and_m + 4 * 32;
		int y;

		cu->w = 32;
		cu->h = 32;
		for (y = 0; y < 32; y++) {
			and_m[y * 4] = and_m[y * 4 + 1] = y < 16 ? 0x00 : 0xff;
			and_m[y * 4 + 2] = and_m[y * 4 + 3] = 0xff;
			xor_m[y * 4] = xor_m[y * 4 + 1] = y < 16 ? 0xff : 0x00;
			xor_m[y * 4 + 2] = xor_m[y * 4 + 3] = 0;
		}
		outf("EXPECT 150 150 160 64 32\n");
		outf("EXPECT 550 250 160 64 32\n");
		outf("EXPECT 102 402 255 255 0\n");
		if (info.caps & GWV_CAP_CURSOR) {
			check(api(GWV_CURSOR, 0, 0, 0) == 0, "GWV_CURSOR");
			api(GWV_CURMOVE, 0, 600, 500);
			api(GWV_CURSHOW, 0, 1, 0);
			outf("EXPECT 605 505 255 255 255\n");
			shot("w9x-1024x768-32_85");
			api(GWV_CURMOVE, 0, (u16)-8, 500);
			outf("EXPECT 4 505 255 255 255\n");
			outf("EXPECT 12 505 0 0 0\n");
			shot("w9x-cursor-left-edge");
			api(GWV_CURSHOW, 0, 0, 0);
		} else {
			/* no hardware cursor: the display driver draws its own */
			check(api(GWV_CURSOR, 0, 0, 0) != 0, "GWV_CURSOR refused without a hardware cursor");
			shot("w9x-1024x768-32_85");
		}
	}
	{
		u8 *rgb = mbox;

		check(set_mode(800, 600, 8, 75), "GWV_SETMODE 800x600-8@75");
		rgb[0] = 0; rgb[1] = 0; rgb[2] = 0;
		rgb[3] = 30; rgb[4] = 60; rgb[5] = 90;
		check(api(GWV_PALETTE, 0, 0, 2) == 0, "GWV_PALETTE");
		{
			GWV_FILL_T *f = (GWV_FILL_T *)mbox;

			f[0].x = 0; f[0].y = 0; f[0].w = 800; f[0].h = 600; f[0].color = 1;
			api(GWV_FILL, 0, 1, 0);
		}
		outf("EXPECT 400 300 30 60 90\n");
		shot("w9x-800x600-8_75");
	}
	check(api(GWV_RESTORE, 0, 0, 0) == 0, "GWV_RESTORE");
	outf("EXPECTSIZE 720 400\n");
	shot("w9x-restore-text");
	{
		const char *t = "GPUWIN.DRV: log line through the VxD\n";
		int i;

		for (i = 0; t[i]; i++)
			mbox[i] = t[i];
		mbox[i] = 0;
		check(api(GWV_LOG, 0, 0, 0) == 0, "GWV_LOG");
	}
	check(api(0x7f, 0, 0, 0) == GWV_E_FUNC, "unknown function refused");
	outf("RESULT pass=%u fail=%u\n", passed, failed);
	gwos_bm_exit(failed ? 1 : 0x10);
}
