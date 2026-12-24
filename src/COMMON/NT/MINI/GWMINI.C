/*
 * GPUWIN.SYS - video miniport for Windows NT 3.1, 3.5, 3.51, 4.0, 2000,
 * XP and XP x64 (i386 and amd64).
 *
 * The ported Linux drivers run in this miniport through GWCORE; this file
 * only speaks the NT video port interface. One image serves every NT
 * version: VideoPortInitialize is tried with the Windows 2000 structure
 * (Plug and Play) first, then with the NT 4.0, 3.5 and 3.1 sizes, as the
 * WINVBE miniport does.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <ntdef.h>
#include <ddk/miniport.h>
#include <ddk/dderror.h>
#include <ddk/video.h>
#include <devioctl.h>
#include <ntddvdeo.h>
#include <stdarg.h>
#include "../../GWOS/GWOS.H"
#include "../../GWOS/NT/GWOSNT.H"
#include "../../SND/GWSND.H"
#include "../../CORE/GWCORE.H"
#include "../GWNTIO.H"


#define GW_MAX_NT_MODES GWCORE_MAX_MODES
#define MONITOR_UID 0x47570001UL
#define GW_MAX_DX 8

typedef struct {
	int level;                      /* 31, 35, 40 or 50 (Windows 2000 and later) */
	int adapter;                    /* GWCORE adapter number */
	ULONG bus, dev, fn;
	GWNT_OPTIONS opt;
	struct gwcore_info gi;
	struct gwcore_mode *modes;
	ULONG nmodes;
	int mode_set;
	ULONG cur;
	struct gwcore_cur cc;
	PVOID fb_map;                   /* frame buffer mapped for the display driver */
	PVOID fb_mdl;                   /* ... a system-memory one in CSRSS (NT 3.x): its MDL */
	LONG dirty_l, dirty_t, dirty_r, dirty_b;   /* GW_CAP_FLUSH: drawn, not yet shown */
	gw_u64 flushed_ns;              /* ... last shown */
	ULONG adapter_power, monitor_power;
	/* pointer */
	int ptr_shape, ptr_on;
	LONG ptr_x, ptr_y;
	GWNT_LAYOUT layout;             /* several monitors */
	VIDEO_ACCESS_RANGE ranges[8];
	ULONG nranges;
} GWDX;

static GWDX *gw_dxs[GW_MAX_DX];      /* the adapters, for the service */
static void gw_log(GWDX *dx, const char *f, ...);

/* GW_CAP_FLUSH: the rectangle drawn shown, at most once a refresh (the service
 * thread shows what is left); the core lock is held */
static void gw_flush_due(GWDX *dx, int from_service)
{
	gw_u64 now, frame;
	unsigned hz;
	LONG w, h;

	if (dx->dirty_l >= dx->dirty_r || !dx->mode_set || dx->adapter < 0)
		return;
	hz = dx->cc.mode.hz ? dx->cc.mode.hz : 60;
	frame = 1000000000ULL / hz;
	now = gwos_time_ns();
	if (now - dx->flushed_ns < frame) {
		if (!from_service)
			gwos_service_kick();     /* the service shows it (within its period) */
		return;
	}
	w = dx->dirty_r - dx->dirty_l;
	h = dx->dirty_b - dx->dirty_t;
#ifdef GWNT_E9
	gw_log(dx, "flush %u,%u %ux%u (%s)\n", (ULONG)dx->dirty_l, (ULONG)dx->dirty_t, (ULONG)w, (ULONG)h, from_service ? "service" : "StartIO");
#endif
	if (dx->dirty_l >= 0 && dx->dirty_t >= 0 && w > 0 && h > 0)
		gwcore_flush(dx->adapter, (unsigned)dx->dirty_l, (unsigned)dx->dirty_t, (unsigned)w, (unsigned)h);
#ifdef GWNT_E9
	gw_log(dx, "flush done, %u us\n", (ULONG)((gwos_time_ns() - now) / 1000));
#endif
	dx->dirty_l = dx->dirty_t = dx->dirty_r = dx->dirty_b = 0;
	dx->flushed_ns = now;
}

static void gw_dirty_add(GWDX *dx, LONG l, LONG t, LONG r, LONG b)
{
	if (dx->dirty_l >= dx->dirty_r) {
		dx->dirty_l = l; dx->dirty_t = t; dx->dirty_r = r; dx->dirty_b = b;
		return;
	}
	if (l < dx->dirty_l) dx->dirty_l = l;
	if (t < dx->dirty_t) dx->dirty_t = t;
	if (r > dx->dirty_r) dx->dirty_r = r;
	if (b > dx->dirty_b) dx->dirty_b = b;
}

/* gwcore_collect: what the driver's own fills and copies drew */
static int gw_collect(int a, unsigned x, unsigned y, unsigned w, unsigned h)
{
	int i;

	for (i = 0; i < GW_MAX_DX; i++)
		if (gw_dxs[i] && gw_dxs[i]->adapter == a && gw_dxs[i]->mode_set) {
			gw_dirty_add(gw_dxs[i], (LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h));
			gwos_service_kick();
			return 1;
		}
	return 0;
}

static VIDEO_ACCESS_RANGE vga_ranges[] = {
	{ { { 0x3B0, 0 } }, 0x0C, 1, 1, 1, 0 },
	{ { { 0x3C0, 0 } }, 0x20, 1, 1, 1, 0 },
	{ { { 0xA0000, 0 } }, 0x20000, 0, 1, 1, 0 },
};

/* ---- small helpers (no C library in a miniport) ------------------------------------ */

static void gw_memset(void *d, int c, ULONG n)
{
	UCHAR *p = d;

	while (n--)
		*p++ = (UCHAR)c;
}

static void gw_memcpy(void *d, const void *s, ULONG n)
{
	UCHAR *p = d;
	const UCHAR *q = s;

	while (n--)
		*p++ = *q++;
}

static char *gw_num(char *o, char *end, ULONG v, int base)
{
	char t[12];
	int n = 0;

	do {
		t[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v && n < 12);
	while (n && o < end)
		*o++ = t[--n];
	return o;
}

static void gw_log(GWDX *dx, const char *f, ...)
{
	char b[160], *o = b, *end = b + sizeof(b) - 1;
	va_list ap;

#ifndef GWNT_E9
	if (dx && !dx->opt.debug)
		return;
#else
	(void)dx;               /* test builds: every line */
#endif
	va_start(ap, f);
	o = b;
	{
		const char *pre = "GPUWIN.SYS: ";

		while (*pre)
			*o++ = *pre++;
	}
	for (; *f && o < end; f++) {
		if (*f != '%') {
			*o++ = *f;
			continue;
		}
		f++;
		if (*f == 'u')
			o = gw_num(o, end, va_arg(ap, ULONG), 10);
		else if (*f == 'x')
			o = gw_num(o, end, va_arg(ap, ULONG), 16);
		else if (*f == 's') {
			const char *s = va_arg(ap, const char *);

			while (s && *s && o < end)
				*o++ = *s++;
		} else if (*f)
			*o++ = *f;
		else
			break;
	}
	*o = 0;
	va_end(ap);
	gwos_log(b);
}

static VP_STATUS NTAPI gw_reg_cb(PVOID hw, PVOID ctx, PWSTR name, PVOID data, ULONG len)
{
	(void)hw;
	(void)name;
	if (len >= sizeof(ULONG))
		*(ULONG *)ctx = *(ULONG *)data;
	return NO_ERROR;
}

static VP_STATUS NTAPI gw_reg_lut_cb(PVOID hw, PVOID ctx, PWSTR name, PVOID data, ULONG len)
{
	(void)hw;
	(void)name;
	if (len != 768)
		return ERROR_INVALID_PARAMETER;
	gw_memcpy(ctx, data, 768);
	return NO_ERROR;
}

static ULONG gw_reg_dword(GWDX *dx, PWSTR name, ULONG def)
{
	ULONG v = def;

	if (VideoPortGetRegistryParameters(dx, name, FALSE, gw_reg_cb, &v) != NO_ERROR)
		return def;
	return v;
}

static void gw_reg_set_dword(GWDX *dx, PWSTR name, ULONG v)
{
	VideoPortSetRegistryParameters(dx, name, &v, sizeof(v));
}

/* ---- PCI ----------------------------------------------------------------------------- */

static ULONG gw_cfg(ULONG bus, ULONG dev, ULONG fn, ULONG off)
{
	gw_u32 v = 0xffffffff;

	gwos_pci_read(bus, dev, fn, off, 4, &v);
	return v;
}

/* NT 3.x and 4.0 have no Plug and Play: GPUWIN takes every display
 * controller, and FindAdapter is called once per adapter a driver runs */
static void gw_own_all_display(void)
{
	ULONG bus, dev, fn;

	for (bus = 0; bus < 256; bus++)
		for (dev = 0; dev < 32; dev++)
			for (fn = 0; fn < 8; fn++) {
				ULONG id = gw_cfg(bus, dev, fn, 0), cls, hdr;

				if ((id & 0xffff) == 0xffff || !(id & 0xffff)) {
					if (!fn)
						break;
					continue;
				}
				cls = gw_cfg(bus, dev, fn, 8) >> 24;
				hdr = (gw_cfg(bus, dev, fn, 0x0c) >> 16) & 0xff;
				if (cls == 0x03)
					gwnt_own_add(bus, dev, fn, -1);
				if (!fn && !(hdr & 0x80))
					break;
			}
}

/* memory and I/O ranges of the adapter's BARs, for VideoPortVerifyAccessRanges */
static void gw_bar_ranges(GWDX *dx)
{
	ULONG i, n = 0;

	for (i = 0; i < 3; i++)
		dx->ranges[n++] = vga_ranges[i];
	for (i = 0; i < 6 && n < 8; i++) {
		ULONG off = 0x10 + i * 4, bar = gw_cfg(dx->bus, dx->dev, dx->fn, off), sz;
		gw_size fl;

		if (!bar)
			continue;
		fl = gwos_irq_save();
		gwos_pci_write(dx->bus, dx->dev, dx->fn, off, 4, 0xffffffff);
		sz = gw_cfg(dx->bus, dx->dev, dx->fn, off);
		gwos_pci_write(dx->bus, dx->dev, dx->fn, off, 4, bar);
		gwos_irq_restore(fl);
		if (bar & 1) {
			sz = ~(sz & ~3UL) + 1;
			sz &= 0xffff;
			dx->ranges[n].RangeStart.QuadPart = bar & ~3UL;
			dx->ranges[n].RangeInIoSpace = 1;
		} else {
			sz = ~(sz & ~15UL) + 1;
			dx->ranges[n].RangeStart.QuadPart = bar & ~15UL;
			dx->ranges[n].RangeInIoSpace = 0;
			if ((bar & 6) == 4)
				i++;   /* 64-bit BAR */
		}
		if (!sz)
			continue;
		dx->ranges[n].RangeLength = sz;
		dx->ranges[n].RangeVisible = 0;
		dx->ranges[n].RangeShareable = 1;
		dx->ranges[n].RangePassive = 0;
		n++;
	}
	dx->nranges = n;
}

/* ---- modes ---------------------------------------------------------------------------- */

static int gw_std_rate(unsigned hz)
{
	static const unsigned short std[] = { 60, 70, 72, 75, 85, 100, 120, 144, 165, 240 };
	unsigned i;

	for (i = 0; i < sizeof(std) / sizeof(std[0]); i++)
		if (std[i] == hz)
			return 1;
	return 0;
}

static int gw_std_res(unsigned w, unsigned h)
{
	static const unsigned short std[][2] = {
		{ 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 },
		{ 1280, 960 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 },
		{ 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2048, 1536 }, { 2560, 1440 }, { 2560, 1600 },
		{ 3840, 2160 },
	};
	unsigned i;

	for (i = 0; i < sizeof(std) / sizeof(std[0]); i++)
		if (std[i][0] == w && std[i][1] == h)
			return 1;
	return 0;
}

/*
 * Gpuwin.ModeCache: the core's mode list from an earlier start, kept with
 * gwcore_modes_key (driver build, frame buffer, displays). Testing every mode
 * with the hardware driver takes seconds (amdgpu's Display Core: about 10 s
 * on a 2006 machine); with the same key the list is taken as it was.
 */
#define GW_MC_MAGIC 0x434d5747u          /* "GWMC" */
struct gw_mc_hdr {
	ULONG magic, key, n;
};

struct gw_mc_ctx {
	struct gwcore_mode *out;
	ULONG key;
	int n;
};

static VP_STATUS NTAPI gw_reg_mc_cb(PVOID hw, PVOID ctx, PWSTR name, PVOID data, ULONG len)
{
	struct gw_mc_ctx *c = ctx;
	const struct gw_mc_hdr *h = data;

	(void)hw;
	(void)name;
	if (len < sizeof(*h) || h->magic != GW_MC_MAGIC || h->key != c->key || !h->n ||
	    h->n > GWCORE_MAX_MODES || len != sizeof(*h) + h->n * sizeof(struct gwcore_mode))
		return ERROR_INVALID_PARAMETER;
	gw_memcpy(c->out, h + 1, h->n * sizeof(struct gwcore_mode));
	c->n = (int)h->n;
	return NO_ERROR;
}

static int gw_modes_cached(GWDX *dx, struct gwcore_mode *all)
{
	struct gw_mc_ctx c;
	struct gw_mc_hdr *h;
	ULONG size;
	int n;

	c.out = all;
	c.key = gwcore_modes_key(dx->adapter, dx->opt.all_rates);
	c.n = 0;
	if (c.key && VideoPortGetRegistryParameters(dx, L"Gpuwin.ModeCache", FALSE, gw_reg_mc_cb, &c) == NO_ERROR &&
	    c.n > 0) {
		gwnt_log_status("modes from Gpuwin.ModeCache (count, key)", (ULONG)c.n, c.key);
		return c.n;
	}
	n = gwcore_modes(dx->adapter, dx->opt.all_rates, all, GWCORE_MAX_MODES);
	if (n <= 0 || !c.key)
		return n;
	size = sizeof(*h) + (ULONG)n * sizeof(struct gwcore_mode);
	h = gwos_alloc(size);
	if (h) {
		h->magic = GW_MC_MAGIC;
		h->key = c.key;
		h->n = (ULONG)n;
		gw_memcpy(h + 1, all, (ULONG)n * sizeof(struct gwcore_mode));
		VideoPortSetRegistryParameters(dx, L"Gpuwin.ModeCache", h, size);
		gwos_free(h);
	}
	return n;
}

static void gw_load_modes(GWDX *dx)
{
	struct gwcore_mode *all;
	int n, i;

	if (dx->modes)
		return;
	all = gwos_alloc(sizeof(*all) * GWCORE_MAX_MODES);
	dx->modes = gwos_alloc(sizeof(*all) * GW_MAX_NT_MODES);
	if (!all || !dx->modes) {
		gwos_free(all);
		return;
	}
	n = gw_modes_cached(dx, all);
	dx->nmodes = 0;
	for (i = 0; i < n && dx->nmodes < GW_MAX_NT_MODES; i++) {
		const struct gwcore_mode *m = &all[i];
		int j, top = 1;

		/* the NT desktop needs 640x480; 4 bpp is VGA.SYS's */
		if (m->w < 640 || m->h < 480 || m->bpp < 8)
			continue;
		/*
		 * NT has one "16 bits per pel" for both 5:5:5 and 5:6:5, and the display applet
		 * and DefaultSettings.BitsPerPel take the first match: 5:5:5 only where the
		 * adapter has no 5:6:5 twin.
		 */
		if (m->bpp == 15) {
			for (j = 0; j < n; j++)
				if (all[j].bpp == 16 && all[j].w == m->w && all[j].h == m->h && all[j].hz == m->hz)
					break;
			if (j < n)
				continue;
		}
		/*
		 * The display applets of NT 3.x and 4.0 keep a short mode table (NT 3.51's
		 * resolution slider stops early with a full list): there, without
		 * Gpuwin.AllRates, the usual resolutions, the usual rates and each mode's
		 * highest rate.
		 */
		if (dx->level < 50 && !dx->opt.all_rates && m->layout == GW_LAYOUT_SAME && !gw_std_res(m->w, m->h))
			continue;
		if (dx->level < 50 && !dx->opt.all_rates && !gw_std_rate(m->hz)) {
			for (j = 0; j < n; j++)
				if (all[j].w == m->w && all[j].h == m->h && all[j].bpp == m->bpp && all[j].hz > m->hz)
					top = 0;
			if (!top)
				continue;
		}
		dx->modes[dx->nmodes++] = *m;
	}
	gwos_free(all);
	gw_log(dx, "%u modes\n", dx->nmodes);
}

static ULONG gw_bytespp(ULONG bpp)
{
	return (bpp + 7) / 8;
}

static void gw_fill_info(GWDX *dx, VIDEO_MODE_INFORMATION *v, ULONG i, int current)
{
	const struct gwcore_mode *m = &dx->modes[i];
	ULONG stride = current ? dx->cc.pitch : m->w * gw_bytespp(m->bpp);

	gw_memset(v, 0, sizeof(*v));
	v->Length = sizeof(*v);
	v->ModeIndex = i;
	v->VisScreenWidth = m->w;
	v->VisScreenHeight = m->h;
	v->ScreenStride = stride;
	v->NumberOfPlanes = 1;
	v->BitsPerPlane = m->bpp == 15 ? 16 : m->bpp;
	v->Frequency = m->hz;
	v->XMillimeter = 320;
	v->YMillimeter = 240;
	v->NumberRedBits = v->NumberGreenBits = v->NumberBlueBits = 8;
	switch (m->bpp) {
	case 15:
		v->RedMask = 0x7c00;
		v->GreenMask = 0x03e0;
		v->BlueMask = 0x001f;
		break;
	case 16:
		v->RedMask = 0xf800;
		v->GreenMask = 0x07e0;
		v->BlueMask = 0x001f;
		break;
	case 24:
	case 32:
		v->RedMask = 0xff0000;
		v->GreenMask = 0x00ff00;
		v->BlueMask = 0x0000ff;
		break;
	}
	v->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
	if (m->bpp == 8)
		v->AttributeFlags |= VIDEO_MODE_PALETTE_DRIVEN | VIDEO_MODE_MANAGED_PALETTE;
	v->VideoMemoryBitmapWidth = stride / gw_bytespp(m->bpp);
	v->VideoMemoryBitmapHeight = stride ? dx->gi.fb_size / stride : m->h;
}

static int gw_set_mode(GWDX *dx, ULONG i)
{
	struct gwcore_info gi;
	const struct gwcore_mode *m;
	int r;

	if (i >= dx->nmodes)
		return 0;
	m = &dx->modes[i];
	r = gwcore_set_mode(dx->adapter, m->w, m->h, m->bpp, m->hz, &dx->cc);
	/* always in the log: the first thing to look at when a screen stays dark */
	gw_log(NULL, "set mode %u: %ux%u-%u@%u: %x\n", i, m->w, m->h, m->bpp, m->hz, (ULONG)r);
	if (r)
		return 0;
	dx->mode_set = 1;
	dx->cur = i;
	dx->ptr_on = 0;
	/* what the GPU draws is known with the mode (i810fb and intelfb start
	 * their 2D engine with it, others do without at some depths) */
	gi.size = sizeof(gi);
	if (!gwcore_info(dx->adapter, &gi))
		dx->gi.caps = gi.caps;
	return 1;
}

/* ---- pointer -------------------------------------------------------------------------- */

static VP_STATUS gw_pointer_attr(GWDX *dx, VIDEO_POINTER_ATTRIBUTES *pa, ULONG len)
{
	ULONG bpr, need;

	if (!(dx->gi.caps & GW_CAP_CURSOR) || !dx->opt.hw_cursor)
		return ERROR_INVALID_FUNCTION;
	if (!(pa->Flags & VIDEO_MODE_MONO_POINTER) || pa->Width > dx->gi.cursor_w || pa->Height > dx->gi.cursor_h)
		return ERROR_INVALID_PARAMETER;
	bpr = pa->WidthInBytes;
	need = FIELD_OFFSET(VIDEO_POINTER_ATTRIBUTES, Pixels) + bpr * pa->Height * 2;
	if (len < need || bpr * 8 < pa->Width)
		return ERROR_INSUFFICIENT_BUFFER;
	/* the AND mask, then the XOR mask, Height lines each */
	if (bpr == (pa->Width + 7) / 8) {
		if (gwcore_cursor_shape(dx->adapter, pa->Width, pa->Height, 0, 0, pa->Pixels,
					pa->Pixels + bpr * pa->Height))
			return ERROR_INVALID_PARAMETER;
	} else {
		/* rows padded by the display driver: repack */
		ULONG w8 = (pa->Width + 7) / 8, y;
		UCHAR *buf = gwos_alloc(w8 * pa->Height * 2);
		int r;

		if (!buf)
			return ERROR_NOT_ENOUGH_MEMORY;
		for (y = 0; y < pa->Height * 2; y++)
			gw_memcpy(buf + y * w8, pa->Pixels + y * bpr, w8);
		r = gwcore_cursor_shape(dx->adapter, pa->Width, pa->Height, 0, 0, buf, buf + w8 * pa->Height);
		gwos_free(buf);
		if (r)
			return ERROR_INVALID_PARAMETER;
	}
	dx->ptr_shape = 1;
	dx->ptr_x = pa->Column;
	dx->ptr_y = pa->Row;
	gwcore_cursor_move(dx->adapter, pa->Column, pa->Row);
	dx->ptr_on = pa->Enable ? 1 : 0;
	gwcore_cursor_show(dx->adapter, dx->ptr_on);
	return NO_ERROR;
}

/* ---- requests ------------------------------------------------------------------------ */

/* a DRM buffer in system memory (GW_CAP_FLUSH: bochs, virtio, cirrus...): the
 * display driver draws into the kernel address on NT 4.0 and later; on NT 3.x
 * it runs in CSRSS, which gets the pages mapped */
static VP_STATUS gw_map_sysfb(GWDX *dx, VIDEO_REQUEST_PACKET *rp, ULONG *info)
{
	VIDEO_MEMORY_INFORMATION *mi = rp->OutputBuffer;
	ULONG len = dx->gi.fb_size;
	PVOID va = dx->gi.fb_virt;

	gw_log(dx, "system-memory frame buffer %x (%x bytes): pages at %x %x\n", (ULONG)(ULONG_PTR)va, len,
	       (ULONG)gwos_virt_to_phys(va), (ULONG)gwos_virt_to_phys((PUCHAR)va + 4096));
	if (dx->level < 40) {
		if (dx->fb_mdl)
			gwnt_unmap_user(dx->fb_map, dx->fb_mdl);
		dx->fb_mdl = NULL;
		va = gwnt_map_user(dx->gi.fb_virt, len, &dx->fb_mdl);
		if (!va)
			return ERROR_NOT_ENOUGH_MEMORY;
	}
	mi->VideoRamBase = va;
	mi->VideoRamLength = len;
	mi->FrameBufferBase = (PUCHAR)va + dx->cc.offset;
	mi->FrameBufferLength = dx->cc.pitch * dx->cc.mode.h;
	dx->fb_map = va;
	dx->dirty_l = dx->dirty_t = dx->dirty_r = dx->dirty_b = 0;
	*info = sizeof(VIDEO_MEMORY_INFORMATION);
	return NO_ERROR;
}

static VP_STATUS gw_map_fb(GWDX *dx, VIDEO_REQUEST_PACKET *rp, ULONG *info)
{
	VIDEO_MEMORY_INFORMATION *mi = rp->OutputBuffer;
	PHYSICAL_ADDRESS pa;
	ULONG len, io, vis;
	PVOID va;
	VP_STATUS st;

	if (rp->InputBufferLength < sizeof(VIDEO_MEMORY) || rp->OutputBufferLength < sizeof(VIDEO_MEMORY_INFORMATION))
		return ERROR_INSUFFICIENT_BUFFER;
	if (!dx->mode_set)
		return ERROR_INVALID_FUNCTION;
	if (!dx->gi.fb_phys && dx->gi.fb_virt)
		return gw_map_sysfb(dx, rp, info);
	pa.QuadPart = dx->gi.fb_phys;
	vis = (dx->cc.offset + dx->cc.pitch * dx->cc.mode.h + 0xfff) & ~0xfffUL;
	/* NT 4.0 and later: all video memory for off-screen surfaces (at most
	 * 32 MB of address space); NT 3.x: the visible part */
	len = dx->gi.fb_size > (32UL << 20) ? 32UL << 20 : dx->gi.fb_size;
	if (dx->level < 40 || len < vis)
		len = vis;
	for (;;) {
		ULONG l = len;

		io = dx->level >= 40 ? VIDEO_MEMORY_SPACE_P6CACHE : 0;
		va = ((VIDEO_MEMORY *)rp->InputBuffer)->RequestedVirtualAddress;
		st = VideoPortMapMemory(dx, pa, &l, &io, &va);
		if (st != NO_ERROR && io) {
			io = 0;
			l = len;
			va = ((VIDEO_MEMORY *)rp->InputBuffer)->RequestedVirtualAddress;
			st = VideoPortMapMemory(dx, pa, &l, &io, &va);
		}
		if (st == NO_ERROR || len == vis) {
			len = l;
			break;
		}
		len = len / 2 > vis ? len / 2 : vis;
	}
	if (st != NO_ERROR)
		return st;
	mi->VideoRamBase = va;
	mi->VideoRamLength = len;
	mi->FrameBufferBase = (PUCHAR)va + dx->cc.offset;
	mi->FrameBufferLength = dx->cc.pitch * dx->cc.mode.h;
	dx->fb_map = va;
	*info = sizeof(VIDEO_MEMORY_INFORMATION);
	return NO_ERROR;
}

static void gw_get_info(GWDX *dx, GWNT_INFO *o)
{
	gw_memset(o, 0, sizeof(*o));
	o->version = GWNT_INFO_VERSION;
	o->caps = dx->gi.caps;
	o->vendor = dx->gi.vendor;
	o->device = dx->gi.device;
	o->subvendor = dx->gi.subvendor;
	o->subdevice = dx->gi.subdevice;
	o->revision = dx->gi.revision;
	o->bus = dx->gi.bus;
	o->slot = dx->gi.slot;
	o->func = dx->gi.func;
	gw_memcpy(o->name, dx->gi.name, sizeof(o->name));
	gw_memcpy(o->driver, dx->gi.driver, sizeof(o->driver));
	o->fb_size = dx->gi.fb_size;
	o->cursor_w = dx->gi.cursor_w;
	o->cursor_h = dx->gi.cursor_h;
	o->edid_len = dx->gi.edid_len;
	gw_memcpy(o->edid, dx->gi.edid, sizeof(o->edid));
	o->nmodes = dx->nmodes;
	o->cur_mode = dx->mode_set ? dx->cur : ~0U;
	o->cur_pitch = dx->cc.pitch;
	o->cur_hz_x100 = dx->cc.mode.hz_x100;
	o->cur_pixclock_khz = dx->cc.mode.pixclock_khz;
	o->vram_kb = dx->gi.vram_kb;
	o->irq_used = dx->gi.irq_route;
}

static BOOLEAN gw_start_io_locked(PVOID hw, PVIDEO_REQUEST_PACKET rp)
{
	GWDX *dx = hw;
	VP_STATUS st = ERROR_INVALID_FUNCTION;
	ULONG info = 0;
	PVOID in = rp->InputBuffer, out = rp->OutputBuffer;
	ULONG inl = rp->InputBufferLength, outl = rp->OutputBufferLength;

	switch (rp->IoControlCode) {
	case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES:
		gw_load_modes(dx);
		if (outl < sizeof(VIDEO_NUM_MODES)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		((VIDEO_NUM_MODES *)out)->NumModes = dx->nmodes;
		((VIDEO_NUM_MODES *)out)->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
		info = sizeof(VIDEO_NUM_MODES);
		st = NO_ERROR;
		break;
	case IOCTL_VIDEO_QUERY_AVAIL_MODES: {
		ULONG i;

		gw_load_modes(dx);
		if (outl < dx->nmodes * sizeof(VIDEO_MODE_INFORMATION)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		for (i = 0; i < dx->nmodes; i++)
			gw_fill_info(dx, (VIDEO_MODE_INFORMATION *)out + i, i, 0);
		info = dx->nmodes * sizeof(VIDEO_MODE_INFORMATION);
		st = NO_ERROR;
		break;
	}
#ifndef IOCTL_VIDEO_GET_CHILD_STATE
#define IOCTL_VIDEO_GET_CHILD_STATE 0x230480
#endif
	case IOCTL_VIDEO_GET_CHILD_STATE:
		/* Windows 2000 asks whether the monitor (gw_get_child) is on before
		 * it gives the adapter a desktop: always, the driver drives it */
		if (outl < sizeof(ULONG)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		*(ULONG *)out = 1;      /* VIDEO_CHILD_ACTIVE */
		info = sizeof(ULONG);
		st = NO_ERROR;
		break;
	case IOCTL_VIDEO_QUERY_CURRENT_MODE:
		if (!dx->mode_set)
			break;
		if (outl < sizeof(VIDEO_MODE_INFORMATION)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		gw_fill_info(dx, out, dx->cur, 1);
		info = sizeof(VIDEO_MODE_INFORMATION);
		st = NO_ERROR;
		break;
	case IOCTL_VIDEO_SET_CURRENT_MODE:
		if (inl < sizeof(VIDEO_MODE)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		gw_load_modes(dx);
		st = gw_set_mode(dx, ((VIDEO_MODE *)in)->RequestedMode & 0x0fffffff) ? NO_ERROR : ERROR_INVALID_PARAMETER;
		break;
	case IOCTL_VIDEO_RESET_DEVICE: {
		VIDEO_X86_BIOS_ARGUMENTS ba;

		/* the firmware's state, then mode 3 from the video BIOS, so that
		 * VGA.SYS (full-screen consoles) and the shutdown screen work */
		gwcore_restore(dx->adapter);
		gw_memset(&ba, 0, sizeof(ba));
		ba.Eax = 0x0003;
		VideoPortInt10(dx, &ba);
		dx->mode_set = 0;
		st = NO_ERROR;
		break;
	}
	case IOCTL_VIDEO_MAP_VIDEO_MEMORY:
		st = gw_map_fb(dx, rp, &info);
		break;
	case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY:
		if (inl < sizeof(VIDEO_MEMORY)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		if (!dx->gi.fb_phys && dx->gi.fb_virt) {
			/* a system-memory frame buffer: nothing mapped, or CSRSS's view (NT 3.x) */
			if (dx->fb_mdl && ((VIDEO_MEMORY *)in)->RequestedVirtualAddress == dx->fb_map)
				gwnt_unmap_user(dx->fb_map, dx->fb_mdl);
			dx->fb_mdl = NULL;
			st = NO_ERROR;
		} else
			st = VideoPortUnmapMemory(dx, ((VIDEO_MEMORY *)in)->RequestedVirtualAddress, 0);
		dx->fb_map = NULL;
		break;
	case IOCTL_VIDEO_SHARE_VIDEO_MEMORY: {
		VIDEO_SHARE_MEMORY *sm = in;
		VIDEO_SHARE_MEMORY_INFORMATION *si = out;
		PHYSICAL_ADDRESS pa;
		ULONG len, io, total;
		PVOID va;

		if (inl < sizeof(VIDEO_SHARE_MEMORY) || outl < sizeof(VIDEO_SHARE_MEMORY_INFORMATION)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		if (!dx->mode_set || dx->level < 40 || !dx->gi.fb_phys)
			break;   /* (a system-memory frame buffer: DirectDraw is not offered) */
		total = dx->gi.fb_size > (32UL << 20) ? 32UL << 20 : dx->gi.fb_size;
		if (sm->ViewOffset > total || sm->ViewSize > total - sm->ViewOffset) {
			st = ERROR_INVALID_PARAMETER;
			break;
		}
		pa.QuadPart = dx->gi.fb_phys;
		len = sm->ViewOffset + sm->ViewSize;
		va = sm->ProcessHandle;
		io = VIDEO_MEMORY_SPACE_USER_MODE | VIDEO_MEMORY_SPACE_P6CACHE;
		st = VideoPortMapMemory(dx, pa, &len, &io, &va);
		if (st != NO_ERROR) {
			io = VIDEO_MEMORY_SPACE_USER_MODE;
			len = sm->ViewOffset + sm->ViewSize;
			va = sm->ProcessHandle;
			st = VideoPortMapMemory(dx, pa, &len, &io, &va);
		}
		if (st != NO_ERROR)
			break;
		si->SharedViewOffset = sm->ViewOffset;
		si->VirtualAddress = (PUCHAR)va + sm->ViewOffset;
		si->SharedViewSize = sm->ViewSize;
		info = sizeof(VIDEO_SHARE_MEMORY_INFORMATION);
		break;
	}
	case IOCTL_VIDEO_UNSHARE_VIDEO_MEMORY: {
		VIDEO_SHARE_MEMORY *sm = in;

		if (inl < sizeof(VIDEO_SHARE_MEMORY)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		st = VideoPortUnmapMemory(dx, sm->RequestedVirtualAddress, sm->ProcessHandle);
		break;
	}
	case IOCTL_VIDEO_SET_COLOR_REGISTERS: {
		VIDEO_CLUT *c = in;
		UCHAR rgb[256 * 3];
		ULONG i, n;

		if (inl < FIELD_OFFSET(VIDEO_CLUT, LookupTable) ||
		    inl < FIELD_OFFSET(VIDEO_CLUT, LookupTable) + c->NumEntries * sizeof(ULONG) ||
		    c->FirstEntry + c->NumEntries > 256) {
			st = ERROR_INVALID_PARAMETER;
			break;
		}
		n = c->NumEntries;
		for (i = 0; i < n; i++) {
			rgb[i * 3] = c->LookupTable[i].RgbArray.Red;
			rgb[i * 3 + 1] = c->LookupTable[i].RgbArray.Green;
			rgb[i * 3 + 2] = c->LookupTable[i].RgbArray.Blue;
		}
		st = gwcore_set_palette(dx->adapter, c->FirstEntry, n, rgb) ? ERROR_INVALID_PARAMETER : NO_ERROR;
		break;
	}
	case IOCTL_VIDEO_QUERY_POINTER_CAPABILITIES: {
		VIDEO_POINTER_CAPABILITIES *pc = out;

		if (outl < sizeof(*pc)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		gw_memset(pc, 0, sizeof(*pc));
		if ((dx->gi.caps & GW_CAP_CURSOR) && dx->opt.hw_cursor) {
			pc->Flags = VIDEO_MODE_ASYNC_POINTER | VIDEO_MODE_MONO_POINTER;
			pc->MaxWidth = dx->gi.cursor_w;
			pc->MaxHeight = dx->gi.cursor_h;
		}
		pc->HWPtrBitmapStart = (ULONG)-1;
		pc->HWPtrBitmapEnd = (ULONG)-1;
		info = sizeof(*pc);
		st = NO_ERROR;
		break;
	}
	case IOCTL_VIDEO_SET_POINTER_ATTR:
		if (inl < FIELD_OFFSET(VIDEO_POINTER_ATTRIBUTES, Pixels)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		st = gw_pointer_attr(dx, in, inl);
		break;
	case IOCTL_VIDEO_SET_POINTER_POSITION:
		if (inl < sizeof(VIDEO_POINTER_POSITION)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		if (!dx->ptr_shape)
			break;
		dx->ptr_x = ((VIDEO_POINTER_POSITION *)in)->Column;
		dx->ptr_y = ((VIDEO_POINTER_POSITION *)in)->Row;
		gwcore_cursor_move(dx->adapter, dx->ptr_x, dx->ptr_y);
		st = NO_ERROR;
		break;
	case IOCTL_VIDEO_QUERY_POINTER_POSITION:
		if (outl < sizeof(VIDEO_POINTER_POSITION)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		((VIDEO_POINTER_POSITION *)out)->Column = (SHORT)dx->ptr_x;
		((VIDEO_POINTER_POSITION *)out)->Row = (SHORT)dx->ptr_y;
		info = sizeof(VIDEO_POINTER_POSITION);
		st = NO_ERROR;
		break;
	case IOCTL_VIDEO_ENABLE_POINTER:
	case IOCTL_VIDEO_DISABLE_POINTER:
		if (!dx->ptr_shape)
			break;
		dx->ptr_on = rp->IoControlCode == IOCTL_VIDEO_ENABLE_POINTER;
		gwcore_cursor_show(dx->adapter, dx->ptr_on);
		st = NO_ERROR;
		break;
	case IOCTL_GW_GET_INFO:
		if (outl < sizeof(GWNT_INFO)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		gw_load_modes(dx);
		gw_get_info(dx, out);
		info = sizeof(GWNT_INFO);
		st = NO_ERROR;
		break;
	case IOCTL_GW_DEBUG: {
		char b[200];
		ULONG n = inl < sizeof(b) - 1 ? inl : sizeof(b) - 1;

		if (dx->opt.debug && in) {
			gw_memcpy(b, in, n);
			b[n] = 0;
			gwos_log("GPUWIN.DLL: ");
			gwos_log(b);
		}
		st = NO_ERROR;
		break;
	}
	case IOCTL_GW_SET_START: {
		ULONG off, bpp;

		if (inl < sizeof(ULONG) || !dx->mode_set || !dx->cc.pitch) {
			st = ERROR_INVALID_PARAMETER;
			break;
		}
		off = *(ULONG *)in;
		bpp = gw_bytespp(dx->cc.mode.bpp);
		st = gwcore_pan(dx->adapter, (off % dx->cc.pitch) / bpp, off / dx->cc.pitch) ? ERROR_INVALID_PARAMETER :
		     NO_ERROR;
		break;
	}
	case IOCTL_GW_GET_DISPLAYS: {
		GWNT_DISPLAYS *o = out;
		static struct gwcore_display d[8];
		int i, n;

		if (outl < sizeof(*o)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		gw_memset(o, 0, sizeof(*o));
		n = gwcore_displays(dx->adapter, d, 8);
		o->size = sizeof(*o);
		o->n = n > 0 ? (unsigned)n : 0;
		o->layout = dx->layout;
		for (i = 0; i < n; i++) {
			GWNT_DISPLAY *p = &o->d[i];

			gw_memcpy(p->connector, d[i].connector, sizeof(p->connector));
			p->on = d[i].on;
			p->x = d[i].x;
			p->y = d[i].y;
			p->w = d[i].w;
			p->h = d[i].h;
			p->hz_x100 = d[i].hz_x100;
			p->width_mm = d[i].width_mm;
			p->height_mm = d[i].height_mm;
			p->edid_len = d[i].edid_len;
			gw_memcpy(p->edid, d[i].edid, sizeof(p->edid));
		}
		info = sizeof(*o);
		st = NO_ERROR;
		break;
	}
	case IOCTL_GW_SET_LAYOUT: {
		const GWNT_LAYOUT *l = in;

		if (inl < sizeof(*l)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		if (gwcore_set_layout(dx->adapter, (int)l->layout, (int)(l->which & 0x7f))) {
			st = ERROR_INVALID_PARAMETER;
			break;
		}
		dx->layout = *l;
		dx->layout.which &= 0x7f;
		gw_reg_set_dword(dx, GW_REG_LAYOUT, l->layout | dx->layout.which << 8);
		/* the screen again in the size GDI draws in; when that one does not fit
		 * (a desktop over both, now on one), GDI sets another right after */
		if (dx->mode_set && !(l->which & GWNT_WHICH_LATER)) {
			gw_set_mode(dx, dx->cur);
			gwcore_flush(dx->adapter, 0, 0, dx->cc.mode.w, dx->cc.mode.h);
		}
		st = NO_ERROR;
		break;
	}
	case IOCTL_GW_GET_OPTIONS:
		if (outl < sizeof(GWNT_OPTIONS)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		*(GWNT_OPTIONS *)out = dx->opt;
		info = sizeof(GWNT_OPTIONS);
		st = NO_ERROR;
		break;
	case IOCTL_GW_FILL: {
		const GWNT_FILL *f = in;
		ULONG i, n = inl / sizeof(GWNT_FILL);

		if (!dx->mode_set || !dx->opt.accel || !(dx->gi.caps & GW_CAP_FILL))
			break;
		for (i = 0; i < n; i++)
			if (gwcore_fill(dx->adapter, f[i].x, f[i].y, f[i].w, f[i].h, f[i].color, 13))
				break;
		gwcore_sync(dx->adapter);   /* GDI draws on the CPU next */
		st = i == n ? NO_ERROR : ERROR_INVALID_PARAMETER;
		break;
	}
	case IOCTL_GW_COPY: {
		const GWNT_COPY *c = in;
		ULONG i, n = inl / sizeof(GWNT_COPY);

		if (!dx->mode_set || !dx->opt.accel || !(dx->gi.caps & GW_CAP_COPY))
			break;
		for (i = 0; i < n; i++)
			if (gwcore_copy(dx->adapter, c[i].dx, c[i].dy, c[i].sx, c[i].sy, c[i].w, c[i].h))
				break;
		gwcore_sync(dx->adapter);
		st = i == n ? NO_ERROR : ERROR_INVALID_PARAMETER;
		break;
	}
	case IOCTL_GW_MONO: {
		const GWNT_MONO *m = in;

		if (!dx->mode_set || !dx->opt.accel || !(dx->gi.caps & GW_CAP_MONO))
			break;
		if (inl < sizeof(*m) || m->h < 0 || m->w < 0 || (ULONG)m->w > m->stride * 8 ||
		    inl - sizeof(*m) < m->stride * (ULONG)m->h) {
			st = ERROR_INVALID_PARAMETER;
			break;
		}
		st = gwcore_mono(dx->adapter, m->x, m->y, m->w, m->h, (const unsigned char *)(m + 1), m->stride,
				 m->fg, m->bg) ? ERROR_INVALID_PARAMETER : NO_ERROR;
		gwcore_sync(dx->adapter);
		break;
	}
	case IOCTL_GW_FLUSH: {
		const GWNT_RECT *rc = in;

		if (inl < sizeof(GWNT_RECT)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		if (rc->l < rc->r && rc->t < rc->b) {
			gw_dirty_add(dx, rc->l, rc->t, rc->r, rc->b);
			gw_flush_due(dx, 0);
		}
		st = NO_ERROR;
		break;
	}
	case IOCTL_GW_SET_GAMMA: {
		const unsigned char *t = in;
		static unsigned char rgb[768];
		int i;

		if (inl < sizeof(rgb)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		for (i = 0; i < 256; i++) {
			rgb[i * 3] = t[i];
			rgb[i * 3 + 1] = t[256 + i];
			rgb[i * 3 + 2] = t[512 + i];
		}
		st = gwcore_set_gamma(dx->adapter, rgb) ? ERROR_INVALID_FUNCTION : NO_ERROR;
		break;
	}
	case IOCTL_GW_SYNC:
		gwcore_sync(dx->adapter);
		st = NO_ERROR;
		break;
	case IOCTL_GW_PAN:
		if (inl < 2 * sizeof(ULONG)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		st = gwcore_pan(dx->adapter, ((ULONG *)in)[0], ((ULONG *)in)[1]) ? ERROR_INVALID_PARAMETER : NO_ERROR;
		break;
	case IOCTL_GW_BLANK:
		if (inl < sizeof(ULONG)) {
			st = ERROR_INSUFFICIENT_BUFFER;
			break;
		}
		st = gwcore_blank(dx->adapter, *(ULONG *)in) ? ERROR_INVALID_PARAMETER : NO_ERROR;
		break;
	default:
		gw_log(NULL, "unknown request %x\n", rp->IoControlCode);
		break;
	}
	rp->StatusBlock->Status = st;
	rp->StatusBlock->Information = info;
	return TRUE;
}

/* ---- interrupt ------------------------------------------------------------------------ */

/* every request runs with the core locked: the service (GWNTSVC.C) runs beside it */
static BOOLEAN NTAPI gw_start_io(PVOID hw, PVIDEO_REQUEST_PACKET rp)
{
	BOOLEAN r;

	GWDX *dx = hw;

#ifdef GWNT_E9
	if (1)
#else
	if (dx->opt.debug >= 3)
#endif
		gw_log(dx, "StartIO %x\n", rp->IoControlCode);
	gwnt_lock();
	r = gw_start_io_locked(hw, rp);
	gwnt_unlock();
#ifdef GWNT_E9
	if (1)
#else
	if (dx->opt.debug >= 3)
#endif
		gw_log(dx, "StartIO %x done %x\n", rp->IoControlCode, rp->StatusBlock->Status);
	return r;
}

/* the service: interrupts the routes reported, polled handlers, timers, queued work,
 * and the drawing of system-memory frame buffers, shown once a refresh */
static void gw_service(void)
{
	int i;

	gwcore_service();
	gwsnd_tick();
	for (i = 0; i < GW_MAX_DX; i++)
		if (gw_dxs[i])
			gw_flush_due(gw_dxs[i], 1);
}

static BOOLEAN NTAPI gw_interrupt(PVOID hw)
{
	(void)hw;
	return gwnt_interrupt() ? TRUE : FALSE;
}

/* ---- start --------------------------------------------------------------------------- */

static void gw_options(GWDX *dx)
{
	GWNT_OPTIONS *o = &dx->opt;
	ULONG v, c, i;

	o->size = sizeof(*o);
	o->debug = gw_reg_dword(dx, GW_REG_DEBUG, 0);
	o->all_rates = gw_reg_dword(dx, GW_REG_ALLRATES, 0);
	o->hw_cursor = gw_reg_dword(dx, GW_REG_HWCURSOR, 1);
	o->accel = gw_reg_dword(dx, GW_REG_ACCEL, 1);
	o->irq_route = gw_reg_dword(dx, GW_REG_IRQROUTE, GW_IRQ_MSIX);
	o->poll_us = gw_reg_dword(dx, GW_REG_POLLUS, 1000);
	if (o->poll_us < 100)
		o->poll_us = 100;
	if (o->poll_us > 20000)
		o->poll_us = 20000;
	gwnt_set_max_route((int)o->irq_route);
	gwnt_set_poll_us(o->poll_us);
	v = gw_reg_dword(dx, GW_REG_ROTATE, 0);
	o->rotate = v == 90 || v == 180 || v == 270 ? v : 0;
	/* auto: no shadow frame buffer, the GPU draws into the screen */
	o->shadow = gw_reg_dword(dx, GW_REG_SHADOW, 0) == 1;
	v = gw_reg_dword(dx, GW_REG_GAMMA, 100);
	o->gamma = v >= 30 && v <= 300 ? v : 100;
	v = gw_reg_dword(dx, GW_REG_BRIGHT, 1000);
	o->bright = v >= 900 && v <= 1100 ? (int)v - 1000 : 0;
	v = gw_reg_dword(dx, GW_REG_CONTRAST, 100);
	o->contrast = v >= 20 && v <= 300 ? v : 100;
	v = gw_reg_dword(dx, GW_REG_SCALE, 0);
	o->scale = v <= 2 ? v : 0;
	for (c = 0; c < 3; c++)
		for (i = 0; i < 256; i++)
			o->lut[c][i] = (UCHAR)i;
	o->lut_on = 0;
	if (VideoPortGetRegistryParameters(dx, GW_REG_LUT, FALSE, gw_reg_lut_cb, o->lut) == NO_ERROR)
		for (c = 0; c < 3; c++)
			for (i = 0; i < 256; i++)
				if (o->lut[c][i] != i)
					o->lut_on = 1;
}

typedef VP_STATUS (NTAPI *GW_GET_RANGES)(PVOID, ULONG, PIO_RESOURCE_DESCRIPTOR, ULONG, PVIDEO_ACCESS_RANGE,
					 PVOID, PVOID, PULONG);

static ULONG gw_legacy_next;
static int gw_legacy_scanned;
static int gw_legacy_irq = 1;          /* this VideoPortInitialize has HwInterrupt */

/* Plug and Play without VideoPortGetAccessRanges by name (the videoprt of
 * ReactOS resolves only some exports through VideoPortGetProcAddress): the
 * device object is taken to be the next display function on its bus that
 * no earlier FindAdapter call took */
static ULONG gw_pnp_taken[8];
static ULONG gw_pnp_ntaken;

static int gw_pnp_next_display(ULONG bus, PULONG slot)
{
	ULONG dev, fn, i;

	for (dev = 0; dev < 32; dev++)
		for (fn = 0; fn < 8; fn++) {
			ULONG id = gw_cfg(bus, dev, fn, 0), key = bus << 8 | dev << 3 | fn, hdr;

			if ((id & 0xffff) == 0xffff || !(id & 0xffff)) {
				if (!fn)
					break;
				continue;
			}
			hdr = (gw_cfg(bus, dev, fn, 0x0c) >> 16) & 0xff;
			if (gw_cfg(bus, dev, fn, 8) >> 24 == 0x03) {
				for (i = 0; i < gw_pnp_ntaken && gw_pnp_taken[i] != key; i++)
					;
				if (i == gw_pnp_ntaken && gw_pnp_ntaken < 8) {
					gw_pnp_taken[gw_pnp_ntaken++] = key;
					*slot = dev | fn << 5;
					return 1;
				}
			}
			if (!fn && !(hdr & 0x80))
				break;
		}
	return 0;
}

/* the Display applet's "Adapter Information": HardwareInformation.* (strings as REG_BINARY
 * UNICODE with the terminator, memory as a DWORD) */
static void gw_hw_str(GWDX *dx, PWSTR name, const char *a, const char *b)
{
	WCHAR w[128];
	ULONG n = 0;

	while (a && *a && n < 120)
		w[n++] = (UCHAR)*a++;
	while (b && *b && n < 126)
		w[n++] = (UCHAR)*b++;
	w[n++] = 0;
	VideoPortSetRegistryParameters(dx, name, w, n * sizeof(WCHAR));
}

static void gw_hw_info(GWDX *dx)
{
	ULONG mem = dx->gi.fb_size;

	gw_hw_str(dx, L"HardwareInformation.ChipType", dx->gi.name, NULL);
	gw_hw_str(dx, L"HardwareInformation.DacType", "Integrated RAMDAC", NULL);
	gw_hw_str(dx, L"HardwareInformation.AdapterString", "RDC-GPUWIN ", dx->gi.name);
	gw_hw_str(dx, L"HardwareInformation.BiosString", "Linux driver ", dx->gi.driver);
	VideoPortSetRegistryParameters(dx, L"HardwareInformation.MemorySize", &mem, sizeof(mem));
}

static VP_STATUS gw_find_adapter_locked(PVOID hw, PVOID ctx, PWSTR arg, PVIDEO_PORT_CONFIG_INFO ci, PUCHAR again)
{
	GWDX *dx = hw;
	int irq_line = -1, i;

	(void)arg;
	*again = FALSE;
	dx->level = ctx ? *(int *)ctx : 50;     /* Windows 2000 and later: no HwContext */
	dx->adapter = -1;
	dx->adapter_power = dx->monitor_power = VideoPowerOn;
	gw_options(dx);
	gwnt_init(dx->opt.debug);
	gwcore_set_debug((int)dx->opt.debug);
	gw_log(dx, "FindAdapter level %u\n", (ULONG)dx->level);

	if (dx->level >= 50) {
		/* Plug and Play: the PCI function this device object is for */
		GW_GET_RANGES get_ranges = NULL;
		VIDEO_ACCESS_RANGE r[8];
		ULONG slot = 0;

		if (ci->Length > (ULONG)FIELD_OFFSET(VIDEO_PORT_CONFIG_INFO, VideoPortGetProcAddress) &&
		    ci->VideoPortGetProcAddress)
			get_ranges = (GW_GET_RANGES)ci->VideoPortGetProcAddress(dx, (PUCHAR)"VideoPortGetAccessRanges");
		if (!get_ranges || get_ranges(dx, 0, NULL, 8, r, NULL, NULL, &slot) != NO_ERROR) {
			gw_log(dx, "no VideoPortGetAccessRanges: scanning bus %u\n", ci->SystemIoBusNumber);
			if (!gw_pnp_next_display(ci->SystemIoBusNumber, &slot))
				return ERROR_DEV_NOT_EXIST;
		}
		dx->bus = ci->SystemIoBusNumber;
		dx->dev = slot & 0x1f;
		dx->fn = (slot >> 5) & 7;
		if (ci->BusInterruptLevel)
			irq_line = (int)ci->BusInterruptLevel;
		gwnt_own_add(dx->bus, dx->dev, dx->fn, irq_line);
		/* the video port connects the line when the device has one (HwInterrupt) */
		gwnt_intx_available(irq_line > 0);
		gwcore_collect = gw_collect;
		gwcore_init();
		dx->adapter = gwcore_find(dx->bus, dx->dev, dx->fn);
		if (dx->adapter < 0) {
			gw_log(dx, "no GPUWIN driver for %x:%x.%x\n", dx->bus, dx->dev, dx->fn);
			return ERROR_DEV_NOT_EXIST;
		}
	} else {
		if (!gw_legacy_scanned) {
			gw_legacy_scanned = 1;
			gw_own_all_display();
			/* the video port connects the line the miniport reports (below) */
			gwnt_intx_available(gw_legacy_irq);
			gwcore_collect = gw_collect;
			gwcore_init();
		}
		if (gw_legacy_next >= (ULONG)gwcore_count())
			return ERROR_DEV_NOT_EXIST;
		dx->adapter = (int)gw_legacy_next++;
		*again = gw_legacy_next < (ULONG)gwcore_count();
	}
	gwnt_drm_add(dx->adapter);
	{
		/* several monitors as the user left them; one that is gone now: the same on all */
		ULONG v = gw_reg_dword(dx, GW_REG_LAYOUT, GW_LAYOUT_SAME);

		dx->layout.layout = v & 0xff;
		dx->layout.which = (v >> 8) & 0xff;
		if (dx->layout.layout > GW_LAYOUT_ONLY ||
		    gwcore_set_layout(dx->adapter, (int)dx->layout.layout, (int)dx->layout.which)) {
			dx->layout.layout = GW_LAYOUT_SAME;
			dx->layout.which = 0;
			gwcore_set_layout(dx->adapter, GW_LAYOUT_SAME, 0);
		}
	}
	for (i = 0; i < GW_MAX_DX; i++)
		if (!gw_dxs[i] || gw_dxs[i] == dx) {
			gw_dxs[i] = dx;
			break;
		}
	dx->gi.size = sizeof(dx->gi);
	gwcore_info(dx->adapter, &dx->gi);
	dx->bus = dx->gi.bus;
	dx->dev = dx->gi.slot;
	dx->fn = dx->gi.func;
	/* adapters of virtual machines (QEMU, VMware, VirtualBox, virtio, Hyper-V) */
	dx->opt.emulator = dx->gi.vendor == 0x1234 || dx->gi.vendor == 0x15ad || dx->gi.vendor == 0x80ee ||
			   dx->gi.vendor == 0x1af4 || dx->gi.vendor == 0x1b36 || dx->gi.vendor == 0x1414;
	gw_log(dx, "adapter %u: %s (%s) %x:%x\n", (ULONG)dx->adapter, dx->gi.name, dx->gi.driver,
	       (ULONG)dx->gi.vendor, (ULONG)dx->gi.device);
	gw_hw_info(dx);

	if (dx->level < 50) {
		/* claim the adapter's ranges and, when its interrupt took the INTx route,
		 * its line (MSI, MSI-X and polling need none from the video port) */
		gw_bar_ranges(dx);
		if (VideoPortVerifyAccessRanges(dx, dx->nranges, dx->ranges) != NO_ERROR)
			gw_log(dx, "access ranges not claimed\n");
		if (dx->gi.irq_route == GW_IRQ_INTX) {
			ULONG line = gw_cfg(dx->bus, dx->dev, dx->fn, 0x3c) & 0xff;

			if (line && line < 16) {
				ci->BusInterruptLevel = line;
				ci->BusInterruptVector = line;
				ci->InterruptMode = LevelSensitive;
			}
		}
	}
	ci->VdmPhysicalVideoMemoryAddress.QuadPart = 0xA0000;
	ci->VdmPhysicalVideoMemoryLength = 0x20000;
	ci->HardwareStateSize = 0;
	gw_log(dx, "FindAdapter done, %u ranges\n", (ULONG)dx->nranges);
	return NO_ERROR;
}

static VP_STATUS NTAPI gw_find_adapter_(PVOID hw, PVOID ctx, PWSTR arg, PVIDEO_PORT_CONFIG_INFO ci, PUCHAR again)
{
	VP_STATUS st;

	gwnt_boot_picture_off();
	gwnt_lock();
	st = gw_find_adapter_locked(hw, ctx, arg, ci, again);
	gwnt_unlock();
	gwnt_log_flush();
	if (st == NO_ERROR)
		gwnt_svc_start(gw_service);
	return st;
}

/* The mode Windows starts the desktop in (DefaultSettings.* in the device key) must
 * be one the driver offers: a display driver that sets another mode leaves GDI and
 * USER with different screens (Windows XP after the VGA driver asks 800x600x4 and
 * fails inside win32k). Same size at 32, 16 or 8 bpp, else 800x600 or 640x480. */
static int gw_has_mode(GWDX *dx, ULONG w, ULONG h, ULONG bpp, ULONG hz)
{
	ULONG i;

	for (i = 0; i < dx->nmodes; i++)
		if (dx->modes[i].w == w && dx->modes[i].h == h && (dx->modes[i].bpp == bpp ||
		    (bpp == 16 && dx->modes[i].bpp == 15)) && (!hz || dx->modes[i].hz == hz))
			return 1;
	return 0;
}

static void gw_fix_default_mode(GWDX *dx)
{
	static const ULONG sizes[][2] = { { 0, 0 }, { 1024, 768 }, { 800, 600 }, { 640, 480 } };
	static const ULONG bpps[] = { 32, 16, 8 };
	ULONG w = gw_reg_dword(dx, L"DefaultSettings.XResolution", 0);
	ULONG h = gw_reg_dword(dx, L"DefaultSettings.YResolution", 0);
	ULONG bpp = gw_reg_dword(dx, L"DefaultSettings.BitsPerPel", 0);
	ULONG hz = gw_reg_dword(dx, L"DefaultSettings.VRefresh", 0);
	ULONG i, j;

	if (!dx->nmodes || !w || !h)
		return;                 /* nothing stored: the display driver picks */
	if (bpp == 15)
		bpp = 16;
	if (gw_has_mode(dx, w, h, bpp, 0)) {
		if (hz > 1 && !gw_has_mode(dx, w, h, bpp, hz)) {
			hz = 60;
			VideoPortSetRegistryParameters(dx, L"DefaultSettings.VRefresh", &hz, sizeof(hz));
		}
		return;
	}
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		for (j = 0; j < sizeof(bpps) / sizeof(bpps[0]); j++) {
			ULONG nw = i ? sizes[i][0] : w, nh = i ? sizes[i][1] : h, nb = bpps[j], nr = 60;

			if (!gw_has_mode(dx, nw, nh, nb, 0))
				continue;
			if (!gw_has_mode(dx, nw, nh, nb, 60))
				nr = 1;         /* the adapter's default rate */
			gw_log(dx, "DefaultSettings %ux%ux%u not offered: %ux%ux%u\n", w, h, bpp, nw, nh, nb);
			VideoPortSetRegistryParameters(dx, L"DefaultSettings.XResolution", &nw, sizeof(nw));
			VideoPortSetRegistryParameters(dx, L"DefaultSettings.YResolution", &nh, sizeof(nh));
			VideoPortSetRegistryParameters(dx, L"DefaultSettings.BitsPerPel", &nb, sizeof(nb));
			VideoPortSetRegistryParameters(dx, L"DefaultSettings.VRefresh", &nr, sizeof(nr));
			return;
		}
}

static BOOLEAN NTAPI gw_initialize(PVOID hw)
{
	GWDX *dx = hw;
	gw_u64 t0 = gwos_time_ns();

	gwnt_lock();
	gw_load_modes(dx);
	gwnt_unlock();
	gw_fix_default_mode(dx);
	gwnt_log_status("Initialize: modes, ms", (ULONG)dx->nmodes, (ULONG)((gwos_time_ns() - t0) / 1000000));
	gw_log(dx, "Initialize: %u modes\n", (ULONG)dx->nmodes);
	return TRUE;
}

/* ---- power (Windows 2000 and later) ------------------------------------------------- */

static VP_STATUS NTAPI gw_get_power(PVOID hw, ULONG id, PVIDEO_POWER_MANAGEMENT pm)
{
	ULONG st = pm->PowerState;

	gw_log(hw, "GetPower %x %u\n", id, st);
	if (id == DISPLAY_ADAPTER_HW_ID)
		return st == VideoPowerOn || st == VideoPowerHibernate || st == VideoPowerShutdown ?
		       NO_ERROR : ERROR_INVALID_FUNCTION;
	if (id == MONITOR_UID)
		return NO_ERROR;
	return ERROR_INVALID_PARAMETER;
}

static VP_STATUS NTAPI gw_set_power(PVOID hw, ULONG id, PVIDEO_POWER_MANAGEMENT pm)
{
	GWDX *dx = hw;
	ULONG st = pm->PowerState;

	gw_log(dx, "SetPower %x %u\n", id, st);
	if (id == DISPLAY_ADAPTER_HW_ID) {
		if (st != VideoPowerOn && dx->adapter_power == VideoPowerOn)
			dx->mode_set = 0;   /* the display driver sets the mode again */
		dx->adapter_power = st;
		return NO_ERROR;
	}
	if (id == MONITOR_UID) {
		int level = st == VideoPowerOn ? 0 : st == VideoPowerStandBy ? 1 : st == VideoPowerSuspend ? 2 : 3;

		if (!(dx->gi.caps & GW_CAP_BLANK) && level)
			return ERROR_INVALID_FUNCTION;
		gwnt_lock();
		gwcore_blank(dx->adapter, level);
		gwnt_unlock();
		dx->monitor_power = st;
		return NO_ERROR;
	}
	return ERROR_INVALID_PARAMETER;
}

/*
 * 2000 and later take the largest width and height a desktop may have from the EDID given
 * to them, and refuse the rest. With several monitors the desktop can be as wide and as high
 * as all of them, so the copy for Windows says that too: one more detailed timing, and range
 * limits that do not stop it. The driver itself always goes by the true EDIDs.
 */
static void gw_edid_span(PUCHAR e, int n)
{
	unsigned int w = 0, h = 0, i, x, y, t = 0, c;
	UCHAR *d;

	for (i = 0; i < 4; i++) {
		d = e + 54 + i * 18;
		if (!d[0] && !d[1])
			continue;
		x = d[2] | (d[4] & 0xF0) << 4;
		y = d[5] | (d[7] & 0xF0) << 4;
		if (x > w)
			w = x;
		if (y > h)
			h = y;
	}
	for (i = 38; i < 54; i += 2) {
		if (e[i] < 2)
			continue;
		x = (e[i] + 31) * 8;
		c = e[i + 1] >> 6;
		y = c == 0 ? x * 10 / 16 : c == 1 ? x * 3 / 4 : c == 2 ? x * 4 / 5 : x * 9 / 16;
		if (x > w)
			w = x;
		if (y > h)
			h = y;
	}
	if (!w || !h)
		return;
	w *= n;
	h *= n;
	if (w > 4095)
		w = 4088;
	if (h > 4095)
		h = 4095;
	/* the place of an empty descriptor, else of a text (serial number, name), else the last */
	for (i = 1; i < 4; i++) {
		static const UCHAR good[256] = { [0x10] = 5, [0xFE] = 4, [0xFF] = 3, [0xFC] = 2, [0xFD] = 0 };

		d = e + 54 + i * 18;
		if (!d[0] && !d[1] && good[d[3]] >= (t ? good[(e + 54 + t * 18)[3]] : 1))
			t = i;
		if (!d[0] && !d[1] && d[3] == 0xFD) {
			d[6] = 200;     /* Hz */
			d[7] = 255;     /* kHz */
			d[8] = 255;     /* 10 MHz */
			if (d[5] > 40)
				d[5] = 40;
		}
	}
	d = e + 54 + (t ? t : 3) * 18;
	gw_memset(d, 0, 18);
	c = (w + 160) * (h + 30) / 1000 * 60 / 10;      /* 10 kHz, 60 Hz, reduced blanking */
	if (c > 65535)
		c = 65535;
	d[0] = (UCHAR)c;
	d[1] = (UCHAR)(c >> 8);
	d[2] = (UCHAR)w;
	d[3] = 160;
	d[4] = (UCHAR)(w >> 8 << 4);
	d[5] = (UCHAR)h;
	d[6] = 30;
	d[7] = (UCHAR)(h >> 8 << 4);
	d[8] = 48;
	d[9] = 32;
	d[10] = 0x36;
	d[17] = 0x1A;
	for (c = i = 0; i < 127; i++)
		c += e[i];
	e[127] = (UCHAR)(0 - c);
}

static VP_STATUS NTAPI gw_get_child(PVOID hw, PVIDEO_CHILD_ENUM_INFO ci, PVIDEO_CHILD_TYPE type, PUCHAR desc,
				    PULONG uid, PULONG unused)
{
	GWDX *dx = hw;

	(void)unused;
	gw_log(dx, "GetChild %u\n", ci->ChildIndex);
	if (ci->ChildIndex == 0)
		return VIDEO_ENUM_INVALID_DEVICE;       /* no ACPI children */
	if (ci->ChildIndex != 1)
		return ERROR_NO_MORE_DEVICES;
	*type = Monitor;
	*uid = MONITOR_UID;
	if (desc && ci->ChildDescriptorSize >= 128) {
		if (dx->gi.edid_len >= 128) {
			static struct gwcore_display ds[8];
			int n;

			gw_memcpy(desc, dx->gi.edid, 128);
			gwnt_lock();
			n = gwcore_displays(dx->adapter, ds, 8);
			gwnt_unlock();
			if (n > 1)
				gw_edid_span(desc, n);
		} else
			gw_memset(desc, 0, 128);
	}
	return VIDEO_ENUM_MORE_DEVICES;
}

/* ---- entry ------------------------------------------------------------------------------ */

static int gw_lev40 = 40, gw_lev35 = 35, gw_lev31 = 31;

/*
 * NT 3.x/4.0 (non-PnP) VideoPortInitialize. Some video ports (NT 3.1) connect an interrupt
 * whenever the miniport has an HwInterrupt, even with no interrupt in the configuration, and
 * then fail with STATUS_INVALID_PARAMETER. GPUWIN polls by default, so on any failure other
 * than a revision mismatch it tries again without the interrupt routine.
 */
static ULONG gw_init_legacy(PVOID ctx1, PVOID ctx2, VIDEO_HW_INITIALIZATION_DATA *d, int *lev)
{
	ULONG st = VideoPortInitialize(ctx1, ctx2, d, lev);

	if (st == 0 || st == 0xC0000059L)
		return st;
	gw_log(NULL, "VideoPortInitialize level %u: %x, again without an interrupt\n", (ULONG)*lev, st);
	gw_legacy_next = 0;     /* the adapters stay probed; hand them out again */
	gw_legacy_irq = 0;
	gwnt_intx_available(0);
	gwnt_lock();
	gwcore_irq_lost(GW_IRQ_INTX);   /* INTx routes fall back to polling */
	gwnt_unlock();
	d->HwInterrupt = NULL;
	st = VideoPortInitialize(ctx1, ctx2, d, lev);
	gw_log(NULL, "VideoPortInitialize level %u: %x\n", (ULONG)*lev, st);
	return st;
}

/* an adapter that does not start: the reason goes into the log file at once, for the service
 * that writes it otherwise does not run then */
static VP_STATUS NTAPI gw_find_adapter(PVOID hw, PVOID ctx, PWSTR arg, PVIDEO_PORT_CONFIG_INFO ci, PUCHAR again)
{
	VP_STATUS st = gw_find_adapter_(hw, ctx, arg, ci, again);

	if (st != NO_ERROR) {
		gw_log(NULL, "FindAdapter: %u\n", (ULONG)st);
		gwnt_log_flush();
	}
	return st;
}

/* the end of DriverEntry */
static ULONG gw_entered(ULONG st)
{
	if (st & 0x80000000UL)
		gwnt_svc_exit();        /* not loaded after all */
	else
		gwnt_drm_hook();
	return st;
}

ULONG NTAPI DriverEntry(PVOID ctx1, PVOID ctx2)
{
	VIDEO_HW_INITIALIZATION_DATA d;
	ULONG st;

	gw_log(NULL, "DriverEntry\n");
	gwnt_bugcheck_init();
	gwnt_svc_init();
	gwnt_msi_init(ctx1);    /* ctx1: the driver object */
	gwnt_drm_init(ctx1);
	VideoPortZeroMemory(&d, sizeof(d));
	d.HwFindAdapter = gw_find_adapter;
	d.HwInitialize = gw_initialize;
	d.HwStartIO = gw_start_io;
	d.HwInterrupt = gw_interrupt;
	d.HwDeviceExtensionSize = sizeof(GWDX);

	/* Windows 2000 and later: Plug and Play miniport */
	d.HwInitDataSize = SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA;
	d.AdapterInterfaceType = PCIBus;
	d.HwSetPowerState = gw_set_power;
	d.HwGetPowerState = gw_get_power;
	d.HwGetVideoChildDescriptor = gw_get_child;
	d.HwLegacyResourceList = vga_ranges;
	d.HwLegacyResourceCount = 3;
	st = VideoPortInitialize(ctx1, ctx2, &d, NULL);   /* a PnP miniport passes no context */
	gw_log(NULL, "VideoPortInitialize: %x\n", st);
	if (st != 0xC0000059L) {                           /* STATUS_REVISION_MISMATCH */
		return gw_entered(st);
	}
	/* NT 4.0 */
	d.AdapterInterfaceType = Isa;
	d.HwInitDataSize = 0x2C;
	st = gw_init_legacy(ctx1, ctx2, &d, &gw_lev40);
	if (st != 0xC0000059L) {
		return gw_entered(st);
	}
	/* NT 3.5 and 3.51; and NT 4.0, whose structure has the same size: the build number tells */
	d.HwInitDataSize = 0x28;
	st = gw_init_legacy(ctx1, ctx2, &d, gwnt_build() >= 1200 ? &gw_lev40 : &gw_lev35);
	if (st != 0xC0000059L) {
		return gw_entered(st);
	}
	/* NT 3.1 */
	d.HwInitDataSize = 0x20;
	st = gw_init_legacy(ctx1, ctx2, &d, &gw_lev31);
	return gw_entered(st);
}
