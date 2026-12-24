/*
 * GPUWIN's WDDM display miniport: Windows Vista, 7, 8 and 8.1 (i386, amd64).
 *
 * The ported Linux drivers run in this driver through GWCORE, as they do in the
 * NT miniport (NT/MINI/GWMINI.C); this file speaks WDDM 1.0 to dxgkrnl.sys.
 *
 * Memory: one aperture segment. Windows' memory manager gives it pages of
 * system memory; what is mapped where is kept in a page table of our own
 * (gwm_*), and every surface is ordinary, cached memory for the programs, the
 * user-mode driver and GDI. 3D runs in the user-mode driver, which has the
 * GPU's DRM device (GWDRMNT.C) for it, as Mesa has on Linux.
 *
 * Commands: DMA buffers hold none. Copies, fills and page table changes are
 * GWOPs in the buffer's private data; the engine thread carries them out in
 * order and reports each fence as an interrupt would.
 *
 * Display: the desktop's buffer is the one the Linux driver set the mode with;
 * what Windows shows (the primary at the address it asked for) is copied
 * there, and only the changed part where Windows says what changed.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef DXGKDDI_INTERFACE_VERSION
#define DXGKDDI_INTERFACE_VERSION 0x1052        /* DXGKDDI_INTERFACE_VERSION_VISTA */
#endif
#include <ntddk.h>
#include <windef.h>
#include "GWSAL.H"
#include <dispmprt.h>
#include <d3dkmdt.h>
#include <d3dkmddi.h>
#include <stdarg.h>
#include "../GWOS/GWOS.H"
#include "../GWOS/NT/GWOSNT.H"
#include "../SND/GWSND.H"
#include "../CORE/GWCORE.H"
#include "GWWDDM.H"

#ifndef GW_BASE_NAME
#define GW_BASE_NAME "GPUWIN"
#endif

#define GWW_TAG 0x44575747u                     /* "GWWD" */
#define GWW_QUEUE 512                           /* submissions under way */
#define GWW_CHILD 0x4700u                       /* ChildUid of the first monitor */
#define GWW_BLT_RECTS 60                        /* rectangles in one GWOP */
#define GWW_MAX_ALLOC (256u << 20)

/* ---- memory: the aperture's page table --------------------------------------------------- */

typedef struct gwm_map {                        /* one MapApertureSegment */
	LIST_ENTRY link;                        /* the mapped ones, last used first */
	ULONG first, pages;                     /* place in the aperture */
	void *va;                               /* kernel address, once needed */
	ULONG left;                             /* pages not unmapped yet */
	MDL mdl;                                /* the frames follow */
} GWMMAP;

typedef struct {                                /* a surface as the engine sees it */
	unsigned long long addr;                /* place in the aperture */
	ULONG w, h, pitch, bpp, format, size, flags;
} GWSURF;

/* what the engine does; in the DMA buffer's private data */
#define GWOP_BLT    1
#define GWOP_FILL   2                           /* a colour into rectangles */
#define GWOP_MAP    3
#define GWOP_UNMAP  4
#define GWOP_MOVE   5                           /* paging: aperture <-> pages of a list */
#define GWOP_SET    6                           /* paging: a pattern */
typedef struct {
	ULONG op, size;                         /* bytes of this GWOP */
	GWSURF src, dst;
	RECT srect, drect;
	ULONG color, nrects;
	ULONG first, pages, bytes, offset;
	void *data;                             /* GWOP_MAP: the new GWMMAP; GWOP_MOVE: the MDL */
	ULONG to_mdl;
	RECT rects[1];
} GWOP;

typedef struct {                                /* one submission */
	ULONG fence, kind;                      /* GWQ_* */
	UCHAR *ops, *end;
} GWQ;
#define GWQ_DMA     1
#define GWQ_PREEMPT 2

typedef struct { GWALLOC a; } GWKALLOC;
typedef struct { GWKALLOC *ka; D3DKMT_HANDLE h; } GWOPENALLOC;
typedef struct gww GWW;
typedef struct { GWW *w; HANDLE h; ULONG is_system; } GWDEVICE;
typedef struct { GWDEVICE *d; ULONG node; } GWCONTEXT;

struct gww {
	DXGKRNL_INTERFACE k;
	PDEVICE_OBJECT pdo;
	int started, adapter;
	ULONG bus, dev, fn;
	struct gwcore_info gi;
	struct gwcore_mode *modes;
	ULONG nmodes;
	struct gwcore_cur cc;
	int mode_set, visible;
	int debug, all_rates, hw_cursor;
	/* the aperture */
	ULONG ap_pages;
	GWMMAP **ap;                            /* by page */
	LIST_ENTRY maps;
	SIZE_T mapped, mapped_max;
	/* the engine */
	KSPIN_LOCK qlock;
	GWQ q[GWW_QUEUE];
	ULONG qhead, qtail;
	KEVENT qevent, qidle;
	PVOID thread;
	int stop;
	ULONG last_fence;
	/* what is shown */
	unsigned long long scan, scan_done;     /* the primary's address asked for, and reached */
	ULONG scan_pitch, scan_bpp, scan_w, scan_h, scan_format;
	GWSURF scan_surf;
	volatile LONG scan_new;
	LONG dl, dt, dr, db;                    /* in the frame buffer, not shown yet */
	/* vertical blanks */
	KTIMER vtimer;
	KDPC vdpc;
	int vsync_on;
	ULONG vsyncs;
	gw_u64 vnext, vperiod, vlast;           /* ns */
	/* pointer */
	int ptr_shape, ptr_on;
	LONG ptr_x, ptr_y, ptr_hx, ptr_hy;
};

/* GWOSNT.C stalls through the video port, which is not there under dxgkrnl: what its
 * import would point to */
static VOID NTAPI gww_stall(ULONG us)
{
	KeStallExecutionProcessor(us);
}
#ifdef _WIN64
VOID (NTAPI *gww_imp_stall)(ULONG) __asm__("__imp_VideoPortStallExecution") = gww_stall;
#else
VOID (NTAPI *gww_imp_stall)(ULONG) __asm__("__imp__VideoPortStallExecution@4") = gww_stall;
#endif

static GWW *gww_one[8];
static DRIVER_OBJECT *gww_driver;

/* ---- helpers ----------------------------------------------------------------------------- */

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);

static void gw_log(GWW *w, const char *f, ...)
{
	char b[200], *o = b, *end = b + sizeof(b) - 2, t[24];
	va_list ap;
	int n;

	if (w && !w->debug)
		return;
	va_start(ap, f);
	for (; *f && o < end; f++) {
		if (*f != '%') {
			*o++ = *f;
			continue;
		}
		f++;
		if (*f == 's') {
			const char *s = va_arg(ap, const char *);

			while (s && *s && o < end)
				*o++ = *s++;
		} else if (*f == 'u' || *f == 'x' || *f == 'd') {
			ULONG v = va_arg(ap, ULONG), base = *f == 'x' ? 16 : 10;

			if (*f == 'd' && (LONG)v < 0) {
				*o++ = '-';
				v = 0 - v;
			}
			n = 0;
			do {
				t[n++] = "0123456789abcdef"[v % base];
				v /= base;
			} while (v);
			while (n && o < end)
				*o++ = t[--n];
		} else
			*o++ = *f;
	}
	*o = 0;
	va_end(ap);
	gwos_log("WDDM: ");
	gwos_log(b);
}
#define ERR(...) gw_log(NULL, __VA_ARGS__)

static void *gww_alloc(SIZE_T n)
{
	void *p = ExAllocatePoolWithTag(NonPagedPool, n, GWW_TAG);

	if (p)
		memset(p, 0, n);
	return p;
}

static void gww_free(void *p)
{
	if (p)
		ExFreePoolWithTag(p, GWW_TAG);
}

static ULONG gww_format_bpp(ULONG f)
{
	switch (f) {
	case D3DDDIFMT_A8R8G8B8: case D3DDDIFMT_X8R8G8B8: case D3DDDIFMT_A8B8G8R8: case D3DDDIFMT_X8B8G8R8:
	case D3DDDIFMT_A2R10G10B10: case D3DDDIFMT_A2B10G10R10:
		return 32;
	case D3DDDIFMT_R8G8B8:
		return 24;
	case D3DDDIFMT_R5G6B5: case D3DDDIFMT_X1R5G5B5: case D3DDDIFMT_A1R5G5B5:
		return 16;
	case D3DDDIFMT_P8: case D3DDDIFMT_A8: case D3DDDIFMT_L8:
		return 8;
	}
	return 32;
}

/* ---- the aperture -------------------------------------------------------------------------- */

/* kernel address of a place in the aperture; *n: bytes in one piece from there. Engine thread. */
static UCHAR *gwm_at(GWW *w, unsigned long long addr, SIZE_T *n)
{
	ULONG page = (ULONG)(addr >> PAGE_SHIFT);
	GWMMAP *m;

	if (page >= w->ap_pages || !(m = w->ap[page])) {
		*n = 0;
		return NULL;
	}
	if (!m->va) {
		SIZE_T bytes = (SIZE_T)m->pages << PAGE_SHIFT;

		/* no more kernel addresses in use than fit: the longest unused go */
		while (w->mapped + bytes > w->mapped_max && !IsListEmpty(&w->maps)) {
			GWMMAP *o = CONTAINING_RECORD(w->maps.Blink, GWMMAP, link);

			MmUnmapLockedPages(o->va, &o->mdl);
			o->va = NULL;
			w->mapped -= (SIZE_T)o->pages << PAGE_SHIFT;
			RemoveEntryList(&o->link);
		}
		m->mdl.MdlFlags = MDL_PAGES_LOCKED;
		m->va = MmMapLockedPagesSpecifyCache(&m->mdl, KernelMode, MmCached, NULL, FALSE, HighPagePriority);
		if (!m->va) {
			*n = 0;
			return NULL;
		}
		w->mapped += bytes;
		InsertHeadList(&w->maps, &m->link);
	} else if (w->maps.Flink != &m->link) {
		RemoveEntryList(&m->link);
		InsertHeadList(&w->maps, &m->link);
	}
	*n = ((SIZE_T)(m->first + m->pages - page) << PAGE_SHIFT) - (SIZE_T)(addr & (PAGE_SIZE - 1));
	return (UCHAR *)m->va + ((SIZE_T)(page - m->first) << PAGE_SHIFT) + (SIZE_T)(addr & (PAGE_SIZE - 1));
}

static GWMMAP *gwm_new(ULONG first, ULONG pages, MDL *mdl, ULONG mdl_offset)
{
	GWMMAP *m = gww_alloc(sizeof(*m) + (SIZE_T)pages * sizeof(PFN_NUMBER));

	if (!m)
		return NULL;
	m->first = first;
	m->pages = m->left = pages;
	m->mdl.Size = (CSHORT)(sizeof(MDL) + (pages < 4000 ? pages : 4000) * sizeof(PFN_NUMBER));
	m->mdl.MdlFlags = MDL_PAGES_LOCKED;
	m->mdl.ByteCount = pages << PAGE_SHIFT;
	memcpy(MmGetMdlPfnArray(&m->mdl), MmGetMdlPfnArray(mdl) + mdl_offset, (SIZE_T)pages * sizeof(PFN_NUMBER));
	return m;
}

static void gwm_unmap(GWW *w, ULONG first, ULONG pages)
{
	ULONG i;

	for (i = first; i < first + pages && i < w->ap_pages; i++) {
		GWMMAP *m = w->ap[i];

		w->ap[i] = NULL;
		if (!m || --m->left)
			continue;
		if (m->va) {
			MmUnmapLockedPages(m->va, &m->mdl);
			w->mapped -= (SIZE_T)m->pages << PAGE_SHIFT;
			RemoveEntryList(&m->link);
		}
		gww_free(m);
	}
}

static void gwm_map(GWW *w, GWMMAP *m)
{
	ULONG i;

	gwm_unmap(w, m->first, m->pages);
	for (i = 0; i < m->pages; i++)
		if (m->first + i < w->ap_pages)
			w->ap[m->first + i] = m;
}

/* ---- the engine: copies -------------------------------------------------------------------- */

/* pixels between the formats of desktops and windows */
static ULONG gwe_to_rgb(const UCHAR *p, ULONG f)
{
	ULONG v;

	switch (f) {
	case D3DDDIFMT_R5G6B5:
		v = *(const USHORT *)p;
		return (v & 0xF800) << 8 | (v & 0xE000) << 3 | (v & 0x7E0) << 5 | (v & 0x600) >> 1 | (v & 0x1F) << 3 | (v & 0x1C) >> 2 | 0xFF000000;
	case D3DDDIFMT_X1R5G5B5: case D3DDDIFMT_A1R5G5B5:
		v = *(const USHORT *)p;
		return (v & 0x7C00) << 9 | (v & 0x7000) << 4 | (v & 0x3E0) << 6 | (v & 0x380) << 1 | (v & 0x1F) << 3 | (v & 0x1C) >> 2 | 0xFF000000;
	case D3DDDIFMT_A8B8G8R8: case D3DDDIFMT_X8B8G8R8:
		v = *(const ULONG *)p;
		return (v & 0xFF00FF00) | (v & 0xFF) << 16 | (v >> 16 & 0xFF);
	case D3DDDIFMT_A2R10G10B10:
		v = *(const ULONG *)p;
		return (v >> 22 & 0xFF) << 16 | (v >> 12 & 0xFF) << 8 | (v >> 2 & 0xFF) | (v >> 30) * 0x55u << 24;
	case D3DDDIFMT_A2B10G10R10:
		v = *(const ULONG *)p;
		return (v >> 2 & 0xFF) << 16 | (v >> 12 & 0xFF) << 8 | (v >> 22 & 0xFF) | (v >> 30) * 0x55u << 24;
	case D3DDDIFMT_R8G8B8:
		return p[0] | p[1] << 8 | p[2] << 16 | 0xFF000000;
	}
	return *(const ULONG *)p;
}

static void gwe_from_rgb(UCHAR *p, ULONG f, ULONG c)
{
	switch (f) {
	case D3DDDIFMT_R5G6B5:
		*(USHORT *)p = (USHORT)((c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 0x1F));
		return;
	case D3DDDIFMT_X1R5G5B5: case D3DDDIFMT_A1R5G5B5:
		*(USHORT *)p = (USHORT)((c >> 9 & 0x7C00) | (c >> 6 & 0x3E0) | (c >> 3 & 0x1F) | 0x8000);
		return;
	case D3DDDIFMT_A8B8G8R8: case D3DDDIFMT_X8B8G8R8:
		*(ULONG *)p = (c & 0xFF00FF00) | (c & 0xFF) << 16 | (c >> 16 & 0xFF);
		return;
	case D3DDDIFMT_A2R10G10B10:
		*(ULONG *)p = (c >> 16 & 0xFF) << 22 | (c >> 8 & 0xFF) << 12 | (c & 0xFF) << 2 | (c >> 30) << 30;
		return;
	case D3DDDIFMT_A2B10G10R10:
		*(ULONG *)p = (c >> 16 & 0xFF) << 2 | (c >> 8 & 0xFF) << 12 | (c & 0xFF) << 22 | (c >> 30) << 30;
		return;
	case D3DDDIFMT_R8G8B8:
		p[0] = (UCHAR)c;
		p[1] = (UCHAR)(c >> 8);
		p[2] = (UCHAR)(c >> 16);
		return;
	}
	*(ULONG *)p = c;
}

/* a surface's line; the bytes asked for in one piece, or NULL */
static UCHAR *gwe_line(GWW *w, const GWSURF *s, LONG x, LONG y, ULONG bytes)
{
	unsigned long long a = s->addr + (unsigned long long)s->pitch * (ULONG)y + (ULONG)x * (s->bpp / 8);
	SIZE_T n;
	UCHAR *p = gwm_at(w, a, &n);

	return p && n >= bytes ? p : NULL;
}

/* same kind of pixels? (alpha does not matter for a copy) */
static int gwe_alike(ULONG a, ULONG b)
{
	if (a == b)
		return 1;
	if ((a == D3DDDIFMT_A8R8G8B8 || a == D3DDDIFMT_X8R8G8B8) && (b == D3DDDIFMT_A8R8G8B8 || b == D3DDDIFMT_X8R8G8B8))
		return 1;
	if ((a == D3DDDIFMT_A8B8G8R8 || a == D3DDDIFMT_X8B8G8R8) && (b == D3DDDIFMT_A8B8G8R8 || b == D3DDDIFMT_X8B8G8R8))
		return 1;
	return 0;
}

/* the desktop's buffer: its line y from x */
static UCHAR *gwe_screen(GWW *w, LONG x, LONG y)
{
	return (UCHAR *)w->gi.fb_virt + w->cc.offset + w->cc.pitch * (ULONG)y + (ULONG)x * ((w->cc.mode.bpp + 7) / 8);
}

/* a part of the shown surface to the screen */
static void gwe_show(GWW *w, const GWSURF *s, LONG l, LONG t, LONG r, LONG b)
{
	ULONG sf = w->cc.mode.bpp == 32 ? D3DDDIFMT_X8R8G8B8 : w->cc.mode.bpp == 16 ? D3DDDIFMT_R5G6B5 :
		   w->cc.mode.bpp == 15 ? D3DDDIFMT_X1R5G5B5 : w->cc.mode.bpp == 24 ? D3DDDIFMT_R8G8B8 : D3DDDIFMT_P8;
	LONG y, x;

	if (!w->mode_set || !w->visible || !w->gi.fb_virt)
		return;
	if (l < 0) l = 0;
	if (t < 0) t = 0;
	if (r > (LONG)w->cc.mode.w) r = w->cc.mode.w;
	if (b > (LONG)w->cc.mode.h) b = w->cc.mode.h;
	if (r > (LONG)s->w) r = s->w;
	if (b > (LONG)s->h) b = s->h;
	if (l >= r || t >= b)
		return;
	for (y = t; y < b; y++) {
		UCHAR *d = gwe_screen(w, l, y), *p = gwe_line(w, s, l, y, (ULONG)(r - l) * (s->bpp / 8));

		if (!p)
			continue;
		if (gwe_alike(sf, s->format))
			memcpy(d, p, (SIZE_T)(r - l) * (s->bpp / 8));
		else
			for (x = l; x < r; x++, p += s->bpp / 8, d += (w->cc.mode.bpp + 7) / 8)
				gwe_from_rgb(d, sf, gwe_to_rgb(p, s->format));
	}
	if (w->dl >= w->dr) {
		w->dl = l; w->dt = t; w->dr = r; w->db = b;
	} else {
		if (l < w->dl) w->dl = l;
		if (t < w->dt) w->dt = t;
		if (r > w->dr) w->dr = r;
		if (b > w->db) w->db = b;
	}
}

/* the drawn part of the frame buffer to the monitor (drivers with a shadow) */
static void gwe_flush(GWW *w)
{
	if (w->dl >= w->dr)
		return;
	if (w->gi.caps & GW_CAP_FLUSH) {
		gwnt_lock();
		gwcore_flush(w->adapter, w->dl, w->dt, w->dr - w->dl, w->db - w->dt);
		gwnt_unlock();
	}
	w->dl = w->dr = 0;
}

static int gwe_scans(GWW *w, const GWSURF *s)
{
	return w->mode_set && s->addr == w->scan_surf.addr && s->pitch == w->scan_surf.pitch;
}

/* what changed, for the programs that have the surface open */
static void gwe_tail(GWW *w, const GWSURF *d, const RECT *r)
{
	SIZE_T n;
	GWTAIL *t = (GWTAIL *)gwm_at(w, d->addr + ((d->size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1)) - PAGE_SIZE, &n);
	LONG s;

	if (!t || n < sizeof(*t))
		return;
	s = InterlockedIncrement((volatile LONG *)&t->serial);
	t->rect[(ULONG)s % GWA_TAIL_RECTS].l = r->left;
	t->rect[(ULONG)s % GWA_TAIL_RECTS].t = r->top;
	t->rect[(ULONG)s % GWA_TAIL_RECTS].r = r->right;
	t->rect[(ULONG)s % GWA_TAIL_RECTS].b = r->bottom;
	t->rect[(ULONG)s % GWA_TAIL_RECTS].serial = s;
}

/* one rectangle of the destination, from the part of the source it shows */
static void gwe_blt_rect(GWW *w, const GWOP *o, RECT r)
{
	const GWSURF *s = &o->src, *d = &o->dst;
	LONG sw = o->srect.right - o->srect.left, sh = o->srect.bottom - o->srect.top;
	LONG dw = o->drect.right - o->drect.left, dh = o->drect.bottom - o->drect.top;
	ULONG db = d->bpp / 8, sb = s->bpp / 8;
	LONG y, x;

	if (r.left < o->drect.left) r.left = o->drect.left;
	if (r.top < o->drect.top) r.top = o->drect.top;
	if (r.right > o->drect.right) r.right = o->drect.right;
	if (r.bottom > o->drect.bottom) r.bottom = o->drect.bottom;
	if (r.left < 0) r.left = 0;
	if (r.top < 0) r.top = 0;
	if (r.right > (LONG)d->w) r.right = d->w;
	if (r.bottom > (LONG)d->h) r.bottom = d->h;
	if (r.left >= r.right || r.top >= r.bottom || dw <= 0 || dh <= 0)
		return;
	if (o->op == GWOP_FILL) {
		for (y = r.top; y < r.bottom; y++) {
			UCHAR *p = gwe_line(w, d, r.left, y, (ULONG)(r.right - r.left) * db);

			for (x = r.left; p && x < r.right; x++, p += db)
				if (db == 1)
					*p = (UCHAR)o->color;
				else
					gwe_from_rgb(p, d->format, o->color);
		}
	} else if (sw == dw && sh == dh) {
		LONG ox = o->srect.left - o->drect.left, oy = o->srect.top - o->drect.top;
		int up = s->addr == d->addr && oy < 0;  /* over itself, downwards: from the last line */
		LONG n = r.bottom - r.top, i;

		if (r.left + ox < 0) r.left = -ox;
		if (r.right + ox > (LONG)s->w) r.right = (LONG)s->w - ox;
		if (r.left >= r.right)
			return;
		for (i = 0; i < n; i++) {
			UCHAR *p, *q;
			ULONG bytes = (ULONG)(r.right - r.left) * db;

			y = up ? r.bottom - 1 - i : r.top + i;
			if (y + oy < 0 || y + oy >= (LONG)s->h)
				continue;
			p = gwe_line(w, d, r.left, y, bytes);
			q = gwe_line(w, s, r.left + ox, y + oy, (ULONG)(r.right - r.left) * sb);
			if (!p || !q)
				continue;
			if (gwe_alike(s->format, d->format) && sb == db) {
				if (p > q && p < q + bytes) {
					while (bytes--)
						p[bytes] = q[bytes];
				} else
					memcpy(p, q, bytes);
			} else
				for (x = r.left; x < r.right; x++, p += db, q += sb)
					gwe_from_rgb(p, d->format, gwe_to_rgb(q, s->format));
		}
	} else {
		/* another size: the nearest pixel's centre */
		for (y = r.top; y < r.bottom; y++) {
			LONG sy = o->srect.top + (LONG)(((long long)(2 * (y - o->drect.top) + 1) * sh) / (2 * dh));
			UCHAR *p = gwe_line(w, d, r.left, y, (ULONG)(r.right - r.left) * db), *q;

			if (!p || sy < 0 || sy >= (LONG)s->h)
				continue;
			q = gwe_line(w, s, 0, sy, s->w * sb);
			if (!q)
				continue;
			for (x = r.left; x < r.right; x++, p += db) {
				LONG sx = o->srect.left + (LONG)(((long long)(2 * (x - o->drect.left) + 1) * sw) / (2 * dw));

				if (sx < 0 || sx >= (LONG)s->w)
					continue;
				if (db == sb && gwe_alike(s->format, d->format)) {
					if (db == 4)
						*(ULONG *)p = *(ULONG *)(q + sx * 4);
					else if (db == 2)
						*(USHORT *)p = *(USHORT *)(q + sx * 2);
					else
						memcpy(p, q + sx * sb, db);
				} else
					gwe_from_rgb(p, d->format, gwe_to_rgb(q + sx * sb, s->format));
			}
		}
	}
	if (d->flags & GWA_F_TAIL)
		gwe_tail(w, d, &r);
	if (gwe_scans(w, d))
		gwe_show(w, d, r.left, r.top, r.right, r.bottom);
}

static void gwe_move(GWW *w, const GWOP *o)
{
	MDL *mdl = o->data;
	SIZE_T left = o->bytes, off = 0;
	UCHAR *m = MmGetSystemAddressForMdlSafe(mdl, HighPagePriority);

	if (!m)
		return;
	m += o->offset;
	while (left) {
		SIZE_T n;
		UCHAR *p = gwm_at(w, (o->to_mdl ? o->src.addr : o->dst.addr) + off, &n);

		if (!p)
			return;
		if (n > left)
			n = left;
		if (o->to_mdl)
			memcpy(m + off, p, n);
		else
			memcpy(p, m + off, n);
		off += n;
		left -= n;
	}
}

static void gwe_set(GWW *w, const GWOP *o)
{
	SIZE_T left = o->bytes, off = 0;

	while (left) {
		SIZE_T n, i;
		UCHAR *p = gwm_at(w, o->dst.addr + off, &n);

		if (!p)
			return;
		if (n > left)
			n = left;
		for (i = 0; i + 4 <= n; i += 4)
			*(ULONG *)(p + i) = o->color;
		off += n;
		left -= n;
	}
}

static void gwe_run(GWW *w, GWQ *q)
{
	UCHAR *p = q->ops;
	ULONG i;

	while (p && p + sizeof(GWOP) <= q->end) {
		GWOP *o = (GWOP *)p;

		if (!o->op || o->size < FIELD_OFFSET(GWOP, rects) || p + o->size > q->end)
			break;
		switch (o->op) {
		case GWOP_BLT:
		case GWOP_FILL:
			if (!o->nrects)
				gwe_blt_rect(w, o, o->drect);
			for (i = 0; i < o->nrects; i++)
				gwe_blt_rect(w, o, o->rects[i]);
			break;
		case GWOP_MAP:
			gwm_map(w, o->data);
			break;
		case GWOP_UNMAP:
			gwm_unmap(w, o->first, o->pages);
			break;
		case GWOP_MOVE:
			gwe_move(w, o);
			break;
		case GWOP_SET:
			gwe_set(w, o);
			break;
		}
		p += o->size;
	}
}

/* ---- reports to dxgkrnl, as from an interrupt -------------------------------------------------- */

typedef struct { GWW *w; DXGKARGCB_NOTIFY_INTERRUPT_DATA d; } GWNOTE;

static BOOLEAN NTAPI gww_note_sync(PVOID ctx)
{
	GWNOTE *n = ctx;

	n->w->k.DxgkCbNotifyInterrupt(n->w->k.DeviceHandle, &n->d);
	n->w->k.DxgkCbQueueDpc(n->w->k.DeviceHandle);
	return TRUE;
}

static void gww_note(GWNOTE *n)
{
	BOOLEAN r;

	n->w->k.DxgkCbSynchronizeExecution(n->w->k.DeviceHandle, gww_note_sync, n, 0, &r);
}

static VOID NTAPI gww_thread(PVOID ctx)
{
	GWW *w = ctx;
	KIRQL irql;

	KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
	for (;;) {
		LARGE_INTEGER to;
		GWQ q;
		int have = 0;

		to.QuadPart = -20 * 10000;
		KeWaitForSingleObject(&w->qevent, Executive, KernelMode, FALSE, &to);
		if (w->stop)
			break;
		if (InterlockedExchange(&w->scan_new, 0)) {
			/* another primary, or the same one after a mode set: all of it */
			w->scan_surf.addr = w->scan;
			gwe_show(w, &w->scan_surf, 0, 0, w->scan_surf.w, w->scan_surf.h);
			w->scan_done = w->scan_surf.addr;
		}
		for (;;) {
			KeAcquireSpinLock(&w->qlock, &irql);
			have = w->qhead != w->qtail;
			if (have)
				q = w->q[w->qtail % GWW_QUEUE];
			KeReleaseSpinLock(&w->qlock, irql);
			if (!have)
				break;
			if (q.kind == GWQ_DMA)
				gwe_run(w, &q);
			KeAcquireSpinLock(&w->qlock, &irql);
			w->qtail++;
			KeReleaseSpinLock(&w->qlock, irql);
			{
				GWNOTE n;

				memset(&n, 0, sizeof(n));
				n.w = w;
				if (q.kind == GWQ_DMA) {
					n.d.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
					n.d.DmaCompleted.SubmissionFenceId = q.fence;
					w->last_fence = q.fence;
				} else {
					n.d.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
					n.d.DmaPreempted.PreemptionFenceId = q.fence;
					n.d.DmaPreempted.LastCompletedFenceId = w->last_fence;
				}
				gww_note(&n);
			}
			if (w->scan_new)
				KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
		}
		gwe_flush(w);
		KeSetEvent(&w->qidle, IO_NO_INCREMENT, FALSE);
	}
	PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS gww_queue(GWW *w, ULONG kind, ULONG fence, UCHAR *ops, UCHAR *end)
{
	KIRQL irql;
	GWQ *q;

	KeAcquireSpinLock(&w->qlock, &irql);
	if (w->qhead - w->qtail >= GWW_QUEUE) {
		KeReleaseSpinLock(&w->qlock, irql);
		ERR("queue full\n");
		return STATUS_UNSUCCESSFUL;
	}
	q = &w->q[w->qhead % GWW_QUEUE];
	q->kind = kind;
	q->fence = fence;
	q->ops = ops;
	q->end = end;
	w->qhead++;
	KeReleaseSpinLock(&w->qlock, irql);
	KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
	return STATUS_SUCCESS;
}

/* the monitor's vertical blanks, by the clock: at the mode's rate, without drift */
static VOID NTAPI gww_vblank(PKDPC dpc, PVOID ctx, PVOID a1, PVOID a2)
{
	GWW *w = ctx;
	gw_u64 now = gwos_time_ns();
	LARGE_INTEGER due;

	(void)dpc; (void)a1; (void)a2;
	if (w->stop || !w->started)
		return;
	if (now >= w->vnext) {
		w->vlast = now;
		w->vsyncs++;
		do
			w->vnext += w->vperiod;
		while (w->vnext <= now);
		if (w->vsync_on && w->mode_set) {
			GWNOTE n;

			memset(&n, 0, sizeof(n));
			n.w = w;
			n.d.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
			n.d.CrtcVsync.VidPnTargetId = GWW_CHILD;
			n.d.CrtcVsync.PhysicalAddress.QuadPart = (LONGLONG)w->scan;
			gww_note(&n);
		}
		now = gwos_time_ns();
	}
	due.QuadPart = -(LONGLONG)((w->vnext > now ? w->vnext - now : 1) / 100) - 1;
	KeSetTimer(&w->vtimer, due, &w->vdpc);
}

static void gww_vblank_rate(GWW *w)
{
	ULONG hz = w->cc.mode.hz_x100 ? w->cc.mode.hz_x100 : 6000;
	LARGE_INTEGER due;

	w->vperiod = 100000000000ULL / hz;
	w->vnext = gwos_time_ns() + w->vperiod;
	due.QuadPart = -1;
	KeSetTimer(&w->vtimer, due, &w->vdpc);
}

/* ---- modes ------------------------------------------------------------------------------------- */

static void gww_load_modes(GWW *w)
{
	struct gwcore_mode *all;
	int n, i;

	if (w->modes)
		return;
	all = gww_alloc(sizeof(*all) * GWCORE_MAX_MODES);
	if (!all)
		return;
	gwnt_lock();
	n = gwcore_modes(w->adapter, w->all_rates, all, GWCORE_MAX_MODES);
	gwnt_unlock();
	w->nmodes = 0;
	for (i = 0; i < n; i++) {
		struct gwcore_mode m = all[i];
		ULONG j;

		/* 32 bits per pixel is what the desktop is shown with; 16 is converted */
		if (m.bpp != 32 || m.layout || m.w < 640 || m.h < 480 || !m.hz)
			continue;
		for (j = 0; j < w->nmodes; j++)
			if (all[j].w == m.w && all[j].h == m.h && all[j].hz == m.hz)
				break;
		if (j == w->nmodes)
			all[w->nmodes++] = m;           /* never past i */
	}
	w->modes = all;
	ERR("%u modes of %u\n", w->nmodes, (ULONG)n);
}

static void gww_signal(const struct gwcore_mode *m, D3DKMDT_VIDEO_SIGNAL_INFO *v)
{
	ULONG x100 = m->hz_x100 ? m->hz_x100 : m->hz * 100u;
	/* the blanking of the mode is the driver's matter; these are plausible totals */
	ULONG tw = m->w + m->w / 4, th = m->h + m->h / 24;

	memset(v, 0, sizeof(*v));
	v->VideoStandard = D3DKMDT_VSS_OTHER;
	v->TotalSize.cx = tw;
	v->TotalSize.cy = th;
	v->ActiveSize.cx = m->w;
	v->ActiveSize.cy = m->h;
	v->VSyncFreq.Numerator = m->hz * 1000;
	v->VSyncFreq.Denominator = 1000;
	v->HSyncFreq.Numerator = m->hz * th;
	v->HSyncFreq.Denominator = 1;
	v->PixelRate = (SIZE_T)(((unsigned long long)x100 * tw * th) / 100);
	v->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}

static int gww_same_size(const D3DKMDT_VIDPN_SOURCE_MODE *s, const D3DKMDT_VIDPN_TARGET_MODE *t)
{
	return s->Format.Graphics.PrimSurfSize.cx == t->VideoSignalInfo.ActiveSize.cx &&
	       s->Format.Graphics.PrimSurfSize.cy == t->VideoSignalInfo.ActiveSize.cy;
}

static NTSTATUS gww_add_sources(GWW *w, D3DKMDT_HVIDPNSOURCEMODESET set, const DXGK_VIDPNSOURCEMODESET_INTERFACE *si,
				const D3DKMDT_VIDPN_TARGET_MODE *only)
{
	static const D3DDDIFORMAT fmts[] = { D3DDDIFMT_X8R8G8B8, D3DDDIFMT_R5G6B5 };
	ULONG i, j, f;
	NTSTATUS st;

	for (i = 0; i < w->nmodes; i++) {
		const struct gwcore_mode *m = &w->modes[i];

		if (only && (only->VideoSignalInfo.ActiveSize.cx != m->w || only->VideoSignalInfo.ActiveSize.cy != m->h))
			continue;
		for (j = 0; j < i; j++)
			if (w->modes[j].w == m->w && w->modes[j].h == m->h)
				break;
		if (j < i)
			continue;
		for (f = 0; f < 2; f++) {
			D3DKMDT_VIDPN_SOURCE_MODE *s;

			st = si->pfnCreateNewModeInfo(set, &s);
			if (!NT_SUCCESS(st))
				return st;
			s->Type = D3DKMDT_RMT_GRAPHICS;
			s->Format.Graphics.PrimSurfSize.cx = s->Format.Graphics.VisibleRegionSize.cx = m->w;
			s->Format.Graphics.PrimSurfSize.cy = s->Format.Graphics.VisibleRegionSize.cy = m->h;
			s->Format.Graphics.PixelFormat = fmts[f];
			s->Format.Graphics.Stride = (m->w * (f ? 2 : 4) + 63) & ~63u;
			s->Format.Graphics.ColorBasis = D3DKMDT_CB_SCRGB;
			s->Format.Graphics.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
			st = si->pfnAddMode(set, s);
			if (!NT_SUCCESS(st)) {
				si->pfnReleaseModeInfo(set, s);
				if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)
					return st;
			}
		}
	}
	return STATUS_SUCCESS;
}

static NTSTATUS gww_add_targets(GWW *w, D3DKMDT_HVIDPNTARGETMODESET set, const DXGK_VIDPNTARGETMODESET_INTERFACE *ti,
				const D3DKMDT_VIDPN_SOURCE_MODE *only)
{
	ULONG i;
	NTSTATUS st;

	for (i = 0; i < w->nmodes; i++) {
		const struct gwcore_mode *m = &w->modes[i];
		D3DKMDT_VIDPN_TARGET_MODE *t;

		if (only && (only->Format.Graphics.PrimSurfSize.cx != m->w || only->Format.Graphics.PrimSurfSize.cy != m->h))
			continue;
		st = ti->pfnCreateNewModeInfo(set, &t);
		if (!NT_SUCCESS(st))
			return st;
		gww_signal(m, &t->VideoSignalInfo);
		t->Preference = D3DKMDT_MP_NOTPREFERRED;
		st = ti->pfnAddMode(set, t);
		if (!NT_SUCCESS(st)) {
			ti->pfnReleaseModeInfo(set, t);
			if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)
				return st;
		}
	}
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_is_supported_vidpn(CONST HANDLE ha, DXGKARG_ISSUPPORTEDVIDPN *a)
{
	GWW *w = ha;
	const DXGK_VIDPN_INTERFACE *vi;
	const DXGK_VIDPNTOPOLOGY_INTERFACE *ti;
	D3DKMDT_HVIDPNTOPOLOGY top;
	SIZE_T n = 0;
	NTSTATUS st;

	a->IsVidPnSupported = FALSE;
	if (!a->hDesiredVidPn) {
		a->IsVidPnSupported = TRUE;             /* nothing shown */
		return STATUS_SUCCESS;
	}
	st = w->k.DxgkCbQueryVidPnInterface(a->hDesiredVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, &vi);
	if (!NT_SUCCESS(st))
		return st;
	st = vi->pfnGetTopology(a->hDesiredVidPn, &top, &ti);
	if (!NT_SUCCESS(st))
		return st;
	st = ti->pfnGetNumPaths(top, &n);
	if (!NT_SUCCESS(st))
		return st;
	a->IsVidPnSupported = n <= 1;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_recommend_functional(CONST HANDLE ha, CONST DXGKARG_RECOMMENDFUNCTIONALVIDPN *CONST a)
{
	(void)ha; (void)a;
	return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS APIENTRY gww_recommend_topology(CONST HANDLE ha, CONST DXGKARG_RECOMMENDVIDPNTOPOLOGY *CONST a)
{
	(void)ha; (void)a;
	return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}

static NTSTATUS APIENTRY gww_enum_cofunc(CONST HANDLE ha, CONST DXGKARG_ENUMVIDPNCOFUNCMODALITY *CONST a)
{
	GWW *w = ha;
	const DXGK_VIDPN_INTERFACE *vi;
	const DXGK_VIDPNTOPOLOGY_INTERFACE *ti;
	D3DKMDT_HVIDPNTOPOLOGY top;
	const D3DKMDT_VIDPN_PRESENT_PATH *path;
	NTSTATUS st;

	st = w->k.DxgkCbQueryVidPnInterface(a->hConstrainingVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, &vi);
	if (!NT_SUCCESS(st))
		return st;
	st = vi->pfnGetTopology(a->hConstrainingVidPn, &top, &ti);
	if (!NT_SUCCESS(st))
		return st;
	st = ti->pfnAcquireFirstPathInfo(top, &path);
	while (st == STATUS_SUCCESS && path) {
		const D3DKMDT_VIDPN_PRESENT_PATH *next = NULL;
		D3DKMDT_HVIDPNSOURCEMODESET ss = NULL;
		D3DKMDT_HVIDPNTARGETMODESET ts = NULL;
		const DXGK_VIDPNSOURCEMODESET_INTERFACE *si = NULL;
		const DXGK_VIDPNTARGETMODESET_INTERFACE *tsi = NULL;
		const D3DKMDT_VIDPN_SOURCE_MODE *sp = NULL;
		const D3DKMDT_VIDPN_TARGET_MODE *tp = NULL;

		st = vi->pfnAcquireSourceModeSet(a->hConstrainingVidPn, path->VidPnSourceId, &ss, &si);
		if (NT_SUCCESS(st))
			st = si->pfnAcquirePinnedModeInfo(ss, &sp);
		if (NT_SUCCESS(st))
			st = vi->pfnAcquireTargetModeSet(a->hConstrainingVidPn, path->VidPnTargetId, &ts, &tsi);
		if (NT_SUCCESS(st))
			st = tsi->pfnAcquirePinnedModeInfo(ts, &tp);
		if (!NT_SUCCESS(st)) {
			ERR("cofunc: status %x\n", (ULONG)st);
			return st;
		}
		if (!sp && !(a->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE && a->EnumPivot.VidPnSourceId == path->VidPnSourceId)) {
			D3DKMDT_HVIDPNSOURCEMODESET n;
			const DXGK_VIDPNSOURCEMODESET_INTERFACE *ni;

			st = vi->pfnCreateNewSourceModeSet(a->hConstrainingVidPn, path->VidPnSourceId, &n, &ni);
			if (NT_SUCCESS(st)) {
				st = gww_add_sources(w, n, ni, tp);
				if (NT_SUCCESS(st))
					st = vi->pfnAssignSourceModeSet(a->hConstrainingVidPn, path->VidPnSourceId, n);
				if (!NT_SUCCESS(st))
					vi->pfnReleaseSourceModeSet(a->hConstrainingVidPn, n);
			}
			if (!NT_SUCCESS(st))
				ERR("cofunc: sources: status %x\n", (ULONG)st);
		}
		if (NT_SUCCESS(st) && !tp &&
		    !(a->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET && a->EnumPivot.VidPnTargetId == path->VidPnTargetId)) {
			D3DKMDT_HVIDPNTARGETMODESET n;
			const DXGK_VIDPNTARGETMODESET_INTERFACE *ni;

			st = vi->pfnCreateNewTargetModeSet(a->hConstrainingVidPn, path->VidPnTargetId, &n, &ni);
			if (NT_SUCCESS(st)) {
				st = gww_add_targets(w, n, ni, sp);
				if (NT_SUCCESS(st))
					st = vi->pfnAssignTargetModeSet(a->hConstrainingVidPn, path->VidPnTargetId, n);
				if (!NT_SUCCESS(st))
					vi->pfnReleaseTargetModeSet(a->hConstrainingVidPn, n);
			}
			if (!NT_SUCCESS(st))
				ERR("cofunc: targets: status %x\n", (ULONG)st);
		}
		if (sp && tp && !gww_same_size(sp, tp))
			ERR("cofunc: source %ux%u on target %ux%u\n", sp->Format.Graphics.PrimSurfSize.cx,
			    sp->Format.Graphics.PrimSurfSize.cy, tp->VideoSignalInfo.ActiveSize.cx, tp->VideoSignalInfo.ActiveSize.cy);
		if (NT_SUCCESS(st)) {
			D3DKMDT_VIDPN_PRESENT_PATH p = *path;
			int change = 0;

			if (a->EnumPivotType != D3DKMDT_EPT_SCALING && p.ContentTransformation.Scaling == D3DKMDT_VPPS_UNPINNED) {
				memset(&p.ContentTransformation.ScalingSupport, 0, sizeof(p.ContentTransformation.ScalingSupport));
				p.ContentTransformation.ScalingSupport.Identity = 1;
				change = 1;
			}
			if (a->EnumPivotType != D3DKMDT_EPT_ROTATION && p.ContentTransformation.Rotation == D3DKMDT_VPPR_UNPINNED) {
				memset(&p.ContentTransformation.RotationSupport, 0, sizeof(p.ContentTransformation.RotationSupport));
				p.ContentTransformation.RotationSupport.Identity = 1;
				change = 1;
			}
			if (change)
				st = ti->pfnUpdatePathSupportInfo(top, &p);
		}
		if (sp) si->pfnReleaseModeInfo(ss, sp);
		if (tp) tsi->pfnReleaseModeInfo(ts, tp);
		if (ss) vi->pfnReleaseSourceModeSet(a->hConstrainingVidPn, ss);
		if (ts) vi->pfnReleaseTargetModeSet(a->hConstrainingVidPn, ts);
		if (!NT_SUCCESS(st)) {
			ti->pfnReleasePathInfo(top, path);
			return st;
		}
		st = ti->pfnAcquireNextPathInfo(top, path, &next);
		ti->pfnReleasePathInfo(top, path);
		path = next;
	}
	return NT_SUCCESS(st) ? STATUS_SUCCESS : st;
}

static NTSTATUS APIENTRY gww_recommend_monitor(CONST HANDLE ha, CONST DXGKARG_RECOMMENDMONITORMODES *CONST a)
{
	GWW *w = ha;
	ULONG i;
	NTSTATUS st;

	/* what the driver offers has passed the monitor's limits already */
	for (i = 0; i < w->nmodes; i++) {
		D3DKMDT_MONITOR_SOURCE_MODE *m;

		st = a->pMonitorSourceModeSetInterface->pfnCreateNewModeInfo(a->hMonitorSourceModeSet, &m);
		if (!NT_SUCCESS(st))
			return STATUS_SUCCESS;
		gww_signal(&w->modes[i], &m->VideoSignalInfo);
		m->ColorBasis = D3DKMDT_CB_SRGB;
		m->ColorCoeffDynamicRanges.FirstChannel = m->ColorCoeffDynamicRanges.SecondChannel =
			m->ColorCoeffDynamicRanges.ThirdChannel = 8;
		m->Origin = D3DKMDT_MCO_DRIVER;
		m->Preference = D3DKMDT_MP_NOTPREFERRED;
		st = a->pMonitorSourceModeSetInterface->pfnAddMode(a->hMonitorSourceModeSet, m);
		if (!NT_SUCCESS(st))
			a->pMonitorSourceModeSetInterface->pfnReleaseModeInfo(a->hMonitorSourceModeSet, m);
	}
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_commit_vidpn(CONST HANDLE ha, CONST DXGKARG_COMMITVIDPN *CONST a)
{
	GWW *w = ha;
	const DXGK_VIDPN_INTERFACE *vi;
	const DXGK_VIDPNTOPOLOGY_INTERFACE *ti;
	D3DKMDT_HVIDPNTOPOLOGY top;
	const D3DKMDT_VIDPN_PRESENT_PATH *path = NULL;
	D3DKMDT_HVIDPNSOURCEMODESET ss = NULL;
	D3DKMDT_HVIDPNTARGETMODESET ts = NULL;
	const DXGK_VIDPNSOURCEMODESET_INTERFACE *si = NULL;
	const DXGK_VIDPNTARGETMODESET_INTERFACE *tsi = NULL;
	const D3DKMDT_VIDPN_SOURCE_MODE *sp = NULL;
	const D3DKMDT_VIDPN_TARGET_MODE *tp = NULL;
	NTSTATUS st;
	ULONG hz, i, best = 0;
	int e, cw, ch;

	st = w->k.DxgkCbQueryVidPnInterface(a->hFunctionalVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, &vi);
	if (!NT_SUCCESS(st))
		return st;
	st = vi->pfnGetTopology(a->hFunctionalVidPn, &top, &ti);
	if (!NT_SUCCESS(st))
		return st;
	st = ti->pfnAcquireFirstPathInfo(top, &path);
	if (st != STATUS_SUCCESS || !path) {
		/* nothing shown any more */
		w->visible = 0;
		gwnt_lock();
		gwcore_blank(w->adapter, 3);
		gwnt_unlock();
		return STATUS_SUCCESS;
	}
	st = vi->pfnAcquireSourceModeSet(a->hFunctionalVidPn, path->VidPnSourceId, &ss, &si);
	if (NT_SUCCESS(st))
		st = si->pfnAcquirePinnedModeInfo(ss, &sp);
	if (NT_SUCCESS(st))
		st = vi->pfnAcquireTargetModeSet(a->hFunctionalVidPn, path->VidPnTargetId, &ts, &tsi);
	if (NT_SUCCESS(st))
		st = tsi->pfnAcquirePinnedModeInfo(ts, &tp);
	if (NT_SUCCESS(st) && sp && tp) {
		cw = (int)sp->Format.Graphics.PrimSurfSize.cx;
		ch = (int)sp->Format.Graphics.PrimSurfSize.cy;
		hz = tp->VideoSignalInfo.VSyncFreq.Denominator ?
		     (tp->VideoSignalInfo.VSyncFreq.Numerator + tp->VideoSignalInfo.VSyncFreq.Denominator / 2) /
			     tp->VideoSignalInfo.VSyncFreq.Denominator : 60;
		for (i = 0; i < w->nmodes; i++)
			if ((int)w->modes[i].w == cw && (int)w->modes[i].h == ch && w->modes[i].hz <= hz + 1 && w->modes[i].hz > best)
				best = w->modes[i].hz;
		KeClearEvent(&w->qidle);
		w->mode_set = 0;
		gwnt_lock();
		e = gwcore_set_mode(w->adapter, cw, ch, 32, best ? best : hz, &w->cc);
		if (!e)
			gwcore_info(w->adapter, &w->gi);
		gwnt_unlock();
		ERR("mode %ux%u %u Hz, source format %u: %d, pitch %u\n", (ULONG)cw, (ULONG)ch, best ? best : hz,
		    (ULONG)sp->Format.Graphics.PixelFormat, (ULONG)e, w->cc.pitch);
		if (e)
			st = STATUS_GRAPHICS_INVALID_VIDPN_TOPOLOGY;
		else {
			w->scan_surf.w = cw;
			w->scan_surf.h = ch;
			w->scan_surf.format = sp->Format.Graphics.PixelFormat;
			w->scan_surf.bpp = gww_format_bpp(sp->Format.Graphics.PixelFormat);
			w->scan_surf.pitch = sp->Format.Graphics.Stride;
			w->mode_set = 1;
			w->visible = 1;
			gww_vblank_rate(w);
		}
	} else
		ERR("commit: status %x, source %s, target %s\n", (ULONG)st, sp ? "pinned" : "none", tp ? "pinned" : "none");
	if (sp) si->pfnReleaseModeInfo(ss, sp);
	if (tp) tsi->pfnReleaseModeInfo(ts, tp);
	if (ss) vi->pfnReleaseSourceModeSet(a->hFunctionalVidPn, ss);
	if (ts) vi->pfnReleaseTargetModeSet(a->hFunctionalVidPn, ts);
	ti->pfnReleasePathInfo(top, path);
	return st;
}

static NTSTATUS APIENTRY gww_update_path(CONST HANDLE ha, CONST DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *CONST a)
{
	GWW *w = ha;
	const D3DKMDT_GAMMA_RAMP *g = &a->VidPnPresentPathInfo.GammaRamp;

	if (g->Type == D3DDDI_GAMMARAMP_RGB256x3x16 && g->Data.pRgb256x3x16) {
		UCHAR *rgb = gww_alloc(768);
		int i;

		if (rgb) {
			for (i = 0; i < 256; i++) {
				rgb[i * 3] = (UCHAR)(g->Data.pRgb256x3x16->Red[i] >> 8);
				rgb[i * 3 + 1] = (UCHAR)(g->Data.pRgb256x3x16->Green[i] >> 8);
				rgb[i * 3 + 2] = (UCHAR)(g->Data.pRgb256x3x16->Blue[i] >> 8);
			}
			gwnt_lock();
			gwcore_set_gamma(w->adapter, rgb);
			gwnt_unlock();
			gww_free(rgb);
		}
	}
	return STATUS_SUCCESS;
}

/* the primary Windows wants shown; at device interrupt level for a flip */
static NTSTATUS APIENTRY gww_set_address(CONST HANDLE ha, CONST DXGKARG_SETVIDPNSOURCEADDRESS *CONST a)
{
	GWW *w = ha;

	if (a->VidPnSourceId)
		return STATUS_INVALID_PARAMETER;
	if (a->Flags.ModeChange && a->hAllocation) {
		GWKALLOC *ka = a->hAllocation;

		w->scan_surf.pitch = ka->a.pitch;
	}
	w->scan = (unsigned long long)a->PrimaryAddress.QuadPart;
	InterlockedExchange(&w->scan_new, 1);
	if (KeGetCurrentIrql() <= DISPATCH_LEVEL)
		KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
	else
		w->k.DxgkCbQueueDpc(w->k.DeviceHandle);
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_set_visibility(CONST HANDLE ha, CONST DXGKARG_SETVIDPNSOURCEVISIBILITY *CONST a)
{
	GWW *w = ha;

	w->visible = a->Visible;
	if (w->mode_set) {
		gwnt_lock();
		gwcore_blank(w->adapter, a->Visible ? 0 : 1);
		gwnt_unlock();
	}
	if (a->Visible) {
		InterlockedExchange(&w->scan_new, 1);
		KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
	}
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_scan_line(CONST HANDLE ha, DXGKARG_GETSCANLINE *a)
{
	GWW *w = ha;
	gw_u64 now = gwos_time_ns(), in = w->vperiod ? (now - w->vlast) % w->vperiod : 0;
	ULONG total = w->cc.mode.h + w->cc.mode.h / 24 + 1, line = w->vperiod ? (ULONG)(in * total / w->vperiod) : 0;

	/* the blank comes first */
	a->InVerticalBlank = line < total - w->cc.mode.h;
	a->ScanLine = a->InVerticalBlank ? 0 : line - (total - w->cc.mode.h);
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_control_interrupt(CONST HANDLE ha, CONST DXGK_INTERRUPT_TYPE t, BOOLEAN on)
{
	GWW *w = ha;

	if (t == DXGK_INTERRUPT_CRTC_VSYNC) {
		w->vsync_on = on;
		return STATUS_SUCCESS;
	}
	return STATUS_NOT_SUPPORTED;
}

/* ---- pointer ------------------------------------------------------------------------------------ */

static NTSTATUS APIENTRY gww_pointer_pos(CONST HANDLE ha, CONST DXGKARG_SETPOINTERPOSITION *CONST a)
{
	GWW *w = ha;

	if (!w->ptr_shape)
		return STATUS_SUCCESS;
	w->ptr_x = a->X + w->ptr_hx;
	w->ptr_y = a->Y + w->ptr_hy;
	gwnt_lock();
	gwcore_cursor_move(w->adapter, w->ptr_x, w->ptr_y);
	if ((int)a->Flags.Visible != w->ptr_on) {
		w->ptr_on = a->Flags.Visible;
		gwcore_cursor_show(w->adapter, w->ptr_on);
	}
	gwnt_unlock();
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_pointer_shape(CONST HANDLE ha, CONST DXGKARG_SETPOINTERSHAPE *CONST a)
{
	GWW *w = ha;
	int e = -1;

	if (a->Flags.Monochrome && a->Width <= w->gi.cursor_w && a->Height <= w->gi.cursor_h && a->Width && !(a->Width & 7)) {
		ULONG n = a->Width / 8 * a->Height, y;
		UCHAR *b = gww_alloc(n * 2);

		if (b) {
			for (y = 0; y < a->Height * 2; y++)
				memcpy(b + y * (a->Width / 8), (const UCHAR *)a->pPixels + y * a->Pitch, a->Width / 8);
			gwnt_lock();
			e = gwcore_cursor_shape(w->adapter, a->Width, a->Height, a->XHot, a->YHot, b, b + n);
			gwnt_unlock();
			gww_free(b);
		}
	}
	w->ptr_shape = !e;
	w->ptr_hx = a->XHot;
	w->ptr_hy = a->YHot;
	return e ? STATUS_NO_MEMORY : STATUS_SUCCESS;   /* Windows draws this one itself */
}

/* ---- allocations -------------------------------------------------------------------------------- */

static NTSTATUS APIENTRY gww_create_allocation(CONST HANDLE ha, DXGKARG_CREATEALLOCATION *a)
{
	GWW *w = ha;
	UINT i;

	(void)w;
	for (i = 0; i < a->NumAllocations; i++) {
		DXGK_ALLOCATIONINFO *ai = &a->pAllocationInfo[i];
		const GWALLOC *g = ai->pPrivateDriverData;
		GWKALLOC *ka;

		if (!g || ai->PrivateDriverDataSize < sizeof(GWALLOC) || g->magic != GWA_MAGIC || !g->size || g->size > GWW_MAX_ALLOC) {
			ERR("allocation refused: %u bytes of data\n", ai->PrivateDriverDataSize);
			goto fail;
		}
		ka = gww_alloc(sizeof(*ka));
		if (!ka)
			goto fail;
		ka->a = *g;
		ai->Alignment = 0;
		ai->Size = (g->size + PAGE_SIZE - 1) & ~(SIZE_T)(PAGE_SIZE - 1);
		ai->PitchAlignedSize = 0;
		ai->HintedBank.Value = 0;
		ai->PreferredSegment.Value = 0;
		ai->PreferredSegment.SegmentId0 = 1;
		ai->SupportedReadSegmentSet = 1;
		ai->SupportedWriteSegmentSet = 1;
		ai->EvictionSegmentSet = 0;
		ai->MaximumRenamingListLength = 0;
		ai->hAllocation = ka;
		ai->Flags.Value = 0;
		ai->Flags.CpuVisible = 1;
		ai->Flags.Cached = 1;
		ai->pAllocationUsageHint = NULL;
		ai->AllocationPriority = g->kind == GWA_PRIMARY ? D3DDDI_ALLOCATIONPRIORITY_MAXIMUM : D3DDDI_ALLOCATIONPRIORITY_NORMAL;
		continue;
fail:
		while (i--) {
			gww_free(a->pAllocationInfo[i].hAllocation);
			a->pAllocationInfo[i].hAllocation = NULL;
		}
		return STATUS_INVALID_PARAMETER;
	}
	if (a->Flags.Resource && !a->hResource)
		a->hResource = (HANDLE)(ULONG_PTR)GWA_MAGIC;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_destroy_allocation(CONST HANDLE ha, CONST DXGKARG_DESTROYALLOCATION *CONST a)
{
	UINT i;

	(void)ha;
	for (i = 0; i < a->NumAllocations; i++)
		gww_free(a->pAllocationList[i]);
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_describe_allocation(CONST HANDLE ha, DXGKARG_DESCRIBEALLOCATION *a)
{
	GWW *w = ha;
	const GWKALLOC *ka = a->hAllocation;

	a->Width = ka->a.w;
	a->Height = ka->a.h;
	a->Format = ka->a.format;
	a->MultisampleMethod.NumSamples = 0;
	a->MultisampleMethod.NumQualityLevels = 0;
	a->RefreshRate.Numerator = ka->a.hz_num;
	a->RefreshRate.Denominator = ka->a.hz_den;
	if (!ka->a.hz_den) {
		a->RefreshRate.Numerator = (w->cc.mode.hz ? w->cc.mode.hz : 60) * 1000;
		a->RefreshRate.Denominator = 1000;
	}
	a->PrivateDriverFormatAttribute = 0;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_standard_allocation(CONST HANDLE ha, DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *a)
{
	GWALLOC g;

	(void)ha;
	memset(&g, 0, sizeof(g));
	g.magic = GWA_MAGIC;
	switch (a->StandardAllocationType) {
	case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE: {
		D3DKMDT_SHAREDPRIMARYSURFACEDATA *p = a->pCreateSharedPrimarySurfaceData;

		g.kind = GWA_PRIMARY;
		g.w = p->Width;
		g.h = p->Height;
		g.format = p->Format;
		g.hz_num = p->RefreshRate.Numerator;
		g.hz_den = p->RefreshRate.Denominator;
		g.source = p->VidPnSourceId;
		break;
	}
	case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
		g.kind = GWA_SHADOW;
		g.w = a->pCreateShadowSurfaceData->Width;
		g.h = a->pCreateShadowSurfaceData->Height;
		g.format = a->pCreateShadowSurfaceData->Format;
		break;
	case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE:
		g.kind = GWA_STAGING;
		g.w = a->pCreateStagingSurfaceData->Width;
		g.h = a->pCreateStagingSurfaceData->Height;
		g.format = D3DDDIFMT_A8R8G8B8;
		break;
	default:
		ERR("standard allocation %u\n", (ULONG)a->StandardAllocationType);
		return STATUS_NOT_SUPPORTED;
	}
	g.bpp = gww_format_bpp(g.format);
	g.pitch = (g.w * g.bpp / 8 + 63) & ~63u;
	g.size = g.pitch * g.h;
	if (g.kind == GWA_PRIMARY) {
		g.size = ((g.size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1)) + PAGE_SIZE;
		g.flags = GWA_F_TAIL;
	}
	if (a->StandardAllocationType == D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE)
		a->pCreateShadowSurfaceData->Pitch = g.pitch;
	else if (a->StandardAllocationType == D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE)
		a->pCreateStagingSurfaceData->Pitch = g.pitch;
	if (a->pAllocationPrivateDriverData && a->AllocationPrivateDriverDataSize >= sizeof(g))
		*(GWALLOC *)a->pAllocationPrivateDriverData = g;
	a->AllocationPrivateDriverDataSize = sizeof(g);
	a->ResourcePrivateDriverDataSize = 0;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_open_allocation(CONST HANDLE hd, CONST DXGKARG_OPENALLOCATION *CONST a)
{
	GWDEVICE *d = hd;
	UINT i;

	for (i = 0; i < a->NumAllocations; i++) {
		DXGKARGCB_GETHANDLEDATA g;
		GWOPENALLOC *o = gww_alloc(sizeof(*o));

		if (!o) {
			while (i--)
				gww_free(a->pOpenAllocation[i].hDeviceSpecificAllocation);
			return STATUS_NO_MEMORY;
		}
		memset(&g, 0, sizeof(g));
		g.hObject = a->pOpenAllocation[i].hAllocation;
		g.Type = DXGK_HANDLE_ALLOCATION;
		o->h = g.hObject;
		o->ka = d->w->k.DxgkCbGetHandleData(&g);
		a->pOpenAllocation[i].hDeviceSpecificAllocation = o;
	}
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_close_allocation(CONST HANDLE hd, CONST DXGKARG_CLOSEALLOCATION *CONST a)
{
	UINT i;

	(void)hd;
	for (i = 0; i < a->NumAllocations; i++)
		gww_free(a->pOpenHandleList[i]);
	return STATUS_SUCCESS;
}

/* ---- commands --------------------------------------------------------------------------------------- */

static void gww_surf(GWSURF *s, const DXGK_ALLOCATIONLIST *l)
{
	const GWOPENALLOC *o = l->hDeviceSpecificAllocation;

	memset(s, 0, sizeof(*s));
	if (!o || !o->ka)
		return;
	s->w = o->ka->a.w;
	s->h = o->ka->a.h;
	s->pitch = o->ka->a.pitch;
	s->bpp = o->ka->a.bpp;
	s->format = o->ka->a.format;
	s->size = o->ka->a.size;
	s->flags = o->ka->a.flags;
	s->addr = (unsigned long long)l->PhysicalAddress.QuadPart;
}

static void gww_patch_at(DXGKARG_PRESENT *a, UINT index)
{
	D3DDDI_PATCHLOCATIONLIST *p = a->pPatchLocationListOut;

	memset(p, 0, sizeof(*p));
	p->AllocationIndex = index;
	p->PatchOffset = 0;
	a->pPatchLocationListOut++;
	a->PatchLocationListOutSize--;
}

static NTSTATUS APIENTRY gww_present(CONST HANDLE hc, DXGKARG_PRESENT *a)
{
	GWOP *o = a->pDmaBufferPrivateData;
	ULONG room, n, i;

	(void)hc;
	if (a->Flags.Flip) {
		/* no command: Windows calls SetVidPnSourceAddress */
		a->pDmaBuffer = (UCHAR *)a->pDmaBuffer + 8;
		return STATUS_SUCCESS;
	}
	if (a->DmaBufferPrivateDataSize < sizeof(GWOP) || a->PatchLocationListOutSize < 2 || a->DmaSize < 8)
		return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
	room = (a->DmaBufferPrivateDataSize - FIELD_OFFSET(GWOP, rects)) / sizeof(RECT);
	n = a->SubRectCnt > a->MultipassOffset ? a->SubRectCnt - a->MultipassOffset : 0;
	if (n > room)
		n = room;
	memset(o, 0, FIELD_OFFSET(GWOP, rects));
	o->op = a->Flags.ColorFill ? GWOP_FILL : GWOP_BLT;
	o->drect = a->DstRect;
	o->srect = a->SrcRect;
	o->color = a->Color;
	gww_surf(&o->dst, &a->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX]);
	if (!a->Flags.ColorFill) {
		gww_surf(&o->src, &a->pAllocationList[DXGK_PRESENT_SOURCE_INDEX]);
		gww_patch_at(a, DXGK_PRESENT_SOURCE_INDEX);
	}
	gww_patch_at(a, DXGK_PRESENT_DESTINATION_INDEX);
	o->nrects = n;
	for (i = 0; i < n; i++)
		o->rects[i] = a->pDstSubRects[a->MultipassOffset + i];
	o->size = (FIELD_OFFSET(GWOP, rects) + (n ? n : 1) * sizeof(RECT) + 7) & ~7u;
	a->pDmaBufferPrivateData = (UCHAR *)o + o->size;
	a->pDmaBuffer = (UCHAR *)a->pDmaBuffer + 8;
	if (a->MultipassOffset + n < a->SubRectCnt) {
		a->MultipassOffset += n;
		return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
	}
	return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmCopyVirtualMemory(PEPROCESS from, const void *src, PEPROCESS to, void *dst, SIZE_T n,
				   KPROCESSOR_MODE mode, SIZE_T *done);

static NTSTATUS APIENTRY gww_render(CONST HANDLE hc, DXGKARG_RENDER *a)
{
	GWOP *o = a->pDmaBufferPrivateData;
	ULONG at = a->MultipassOffset, room = a->DmaBufferPrivateDataSize;
	UCHAR *cmd = NULL;
	SIZE_T got = 0;
	NTSTATUS st = STATUS_SUCCESS;

	(void)hc;
	if (a->DmaSize < 8)
		return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
	if (a->CommandLength) {
		/* the program's memory: copied by the kernel's own guarded copy */
		if ((ULONG_PTR)a->pCommand >= (ULONG_PTR)MmHighestUserAddress || a->CommandLength > 0x100000)
			return STATUS_INVALID_USER_BUFFER;
		cmd = gww_alloc(a->CommandLength);
		if (!cmd)
			return STATUS_NO_MEMORY;
		st = MmCopyVirtualMemory(PsGetCurrentProcess(), a->pCommand, PsGetCurrentProcess(), cmd, a->CommandLength,
					 KernelMode, &got);
		if (!NT_SUCCESS(st) || got != a->CommandLength) {
			gww_free(cmd);
			return STATUS_INVALID_USER_BUFFER;
		}
	}
	while (at + sizeof(GWCMD) <= a->CommandLength) {
		const GWCMD *c = (const GWCMD *)(cmd + at);

		if (c->size < sizeof(*c) || c->size > a->CommandLength - at || (c->size & 3)) {
			st = STATUS_INVALID_USER_BUFFER;
			break;
		}
		if (c->op == GWC_COPY) {
			ULONG size = (sizeof(GWOP) + 7) & ~7u;

			if (c->src >= a->AllocationListSize || c->dst >= a->AllocationListSize) {
				st = STATUS_INVALID_PARAMETER;
				break;
			}
			if (room < size || a->PatchLocationListOutSize < 2) {
				a->MultipassOffset = at;
				st = STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
				break;
			}
			memset(o, 0, sizeof(*o));
			o->op = GWOP_BLT;
			o->size = size;
			gww_surf(&o->src, &a->pAllocationList[c->src]);
			gww_surf(&o->dst, &a->pAllocationList[c->dst]);
			o->first = c->src + 1;                  /* for gww_patch */
			o->pages = c->dst + 1;
			o->srect.left = c->sl; o->srect.top = c->st; o->srect.right = c->sr; o->srect.bottom = c->sb;
			o->drect.left = c->dl; o->drect.top = c->dt; o->drect.right = c->dr; o->drect.bottom = c->db;
			memset(a->pPatchLocationListOut, 0, 2 * sizeof(*a->pPatchLocationListOut));
			a->pPatchLocationListOut[0].AllocationIndex = c->src;
			a->pPatchLocationListOut[1].AllocationIndex = c->dst;
			a->pPatchLocationListOut += 2;
			a->PatchLocationListOutSize -= 2;
			o = (GWOP *)((UCHAR *)o + size);
			room -= size;
		}
		at += c->size;
	}
	gww_free(cmd);
	if (!NT_SUCCESS(st) && st != STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
		return st;
	a->pDmaBufferPrivateData = o;
	a->pDmaBuffer = (UCHAR *)a->pDmaBuffer + 8;
	return st;
}

/* where the surfaces are now */
static NTSTATUS APIENTRY gww_patch(CONST HANDLE ha, CONST DXGKARG_PATCH *CONST a)
{
	UCHAR *p = a->pDmaBufferPrivateData, *end;

	(void)ha;
	if (!p || a->Flags.Paging)
		return STATUS_SUCCESS;
	end = p + a->DmaBufferPrivateDataSubmissionEndOffset;
	p += a->DmaBufferPrivateDataSubmissionStartOffset;
	while (p + sizeof(GWOP) <= end) {
		GWOP *o = (GWOP *)p;
		ULONG si, di;

		if (!o->op || o->size < FIELD_OFFSET(GWOP, rects))
			break;
		si = o->first ? o->first - 1 : DXGK_PRESENT_SOURCE_INDEX;
		di = o->pages ? o->pages - 1 : DXGK_PRESENT_DESTINATION_INDEX;
		if (o->op == GWOP_BLT && si < a->AllocationListSize)
			o->src.addr = (unsigned long long)a->pAllocationList[si].PhysicalAddress.QuadPart;
		if ((o->op == GWOP_BLT || o->op == GWOP_FILL) && di < a->AllocationListSize)
			o->dst.addr = (unsigned long long)a->pAllocationList[di].PhysicalAddress.QuadPart;
		p += o->size;
	}
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_submit(CONST HANDLE ha, CONST DXGKARG_SUBMITCOMMAND *CONST a)
{
	UCHAR *p = a->pDmaBufferPrivateData;

	return gww_queue(ha, GWQ_DMA, a->SubmissionFenceId, p ? p + a->DmaBufferPrivateDataSubmissionStartOffset : NULL,
			 p ? p + a->DmaBufferPrivateDataSubmissionEndOffset : NULL);
}

static NTSTATUS APIENTRY gww_preempt(CONST HANDLE ha, CONST DXGKARG_PREEMPTCOMMAND *CONST a)
{
	return gww_queue(ha, GWQ_PREEMPT, a->PreemptionFenceId, NULL, NULL);
}

static NTSTATUS APIENTRY gww_paging(CONST HANDLE ha, DXGKARG_BUILDPAGINGBUFFER *a)
{
	GWW *w = ha;
	GWOP *o = a->pDmaBufferPrivateData;
	ULONG size = (sizeof(GWOP) + 7) & ~7u;

	(void)w;
	if (a->DmaBufferPrivateDataSize < size || a->DmaSize < 8)
		return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
	memset(o, 0, sizeof(*o));
	o->size = size;
	switch (a->Operation) {
	case DXGK_OPERATION_MAP_APERTURE_SEGMENT:
		o->op = GWOP_MAP;
		o->data = gwm_new((ULONG)a->MapApertureSegment.OffsetInPages, (ULONG)a->MapApertureSegment.NumberOfPages,
				  a->MapApertureSegment.pMdl, a->MapApertureSegment.MdlOffset);
		if (!o->data)
			return STATUS_NO_MEMORY;
		break;
	case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
		o->op = GWOP_UNMAP;
		o->first = (ULONG)a->UnmapApertureSegment.OffsetInPages;
		o->pages = (ULONG)a->UnmapApertureSegment.NumberOfPages;
		break;
	case DXGK_OPERATION_FILL:
		o->op = GWOP_SET;
		o->dst.addr = (unsigned long long)a->Fill.Destination.SegmentAddress.QuadPart;
		o->bytes = (ULONG)a->Fill.FillSize;
		o->color = a->Fill.FillPattern;
		break;
	case DXGK_OPERATION_TRANSFER:
		if (a->Transfer.Flags.Value & 3)
			return STATUS_NOT_SUPPORTED;
		o->op = GWOP_MOVE;
		o->bytes = (ULONG)a->Transfer.TransferSize;
		if (!a->Transfer.Source.SegmentId && a->Transfer.Destination.SegmentId) {
			o->data = a->Transfer.Source.pMdl;
			o->dst.addr = (unsigned long long)a->Transfer.Destination.SegmentAddress.QuadPart + a->Transfer.TransferOffset;
		} else if (a->Transfer.Source.SegmentId && !a->Transfer.Destination.SegmentId) {
			o->data = a->Transfer.Destination.pMdl;
			o->to_mdl = 1;
			o->src.addr = (unsigned long long)a->Transfer.Source.SegmentAddress.QuadPart + a->Transfer.TransferOffset;
		} else {
			ERR("transfer %u to %u\n", a->Transfer.Source.SegmentId, a->Transfer.Destination.SegmentId);
			return STATUS_NOT_SUPPORTED;
		}
		o->offset = a->Transfer.MdlOffset * PAGE_SIZE;
		break;
	case DXGK_OPERATION_DISCARD_CONTENT:
	case DXGK_OPERATION_READ_PHYSICAL:
	case DXGK_OPERATION_WRITE_PHYSICAL:
		return STATUS_SUCCESS;
	default:
		ERR("paging operation %u\n", (ULONG)a->Operation);
		return STATUS_NOT_SUPPORTED;
	}
	a->pDmaBufferPrivateData = (UCHAR *)o + size;
	a->pDmaBuffer = (UCHAR *)a->pDmaBuffer + 8;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_current_fence(CONST HANDLE ha, DXGKARG_QUERYCURRENTFENCE *a)
{
	a->CurrentFence = ((GWW *)ha)->last_fence;
	return STATUS_SUCCESS;
}

/* the engine is a thread of this driver: Windows waited too long for it, nothing hangs in a GPU */
static NTSTATUS APIENTRY gww_reset_timeout(CONST HANDLE ha)
{
	GWW *w = ha;
	LARGE_INTEGER to;

	ERR("timeout: fence %u done, %u waiting\n", w->last_fence, w->qhead - w->qtail);
	to.QuadPart = -2 * 10000000LL;
	KeClearEvent(&w->qidle);
	KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
	KeWaitForSingleObject(&w->qidle, Executive, KernelMode, FALSE, &to);
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_restart_timeout(CONST HANDLE ha)
{
	(void)ha;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_debug_info(CONST HANDLE ha, CONST DXGKARG_COLLECTDBGINFO *CONST a)
{
	(void)ha; (void)a;
	return STATUS_SUCCESS;
}

/* ---- devices and contexts ------------------------------------------------------------------------------ */

static NTSTATUS APIENTRY gww_create_device(CONST HANDLE ha, DXGKARG_CREATEDEVICE *a)
{
	GWDEVICE *d = gww_alloc(sizeof(*d));

	if (!d)
		return STATUS_NO_MEMORY;
	d->w = ha;
	d->h = a->hDevice;
	d->is_system = a->Flags.SystemDevice;
	a->hDevice = d;
	/* (no DXGK_DEVICEINFO: this driver has contexts) */
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_destroy_device(CONST HANDLE hd)
{
	gww_free(hd);
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_create_context(CONST HANDLE hd, DXGKARG_CREATECONTEXT *a)
{
	GWCONTEXT *c = gww_alloc(sizeof(*c));

	if (!c)
		return STATUS_NO_MEMORY;
	c->d = hd;
	c->node = a->NodeOrdinal;
	a->hContext = c;
	a->ContextInfo.DmaBufferSize = 64 * 1024;
	a->ContextInfo.DmaBufferSegmentSet = 0;         /* system memory */
	a->ContextInfo.DmaBufferPrivateDataSize = 16 * 1024;
	a->ContextInfo.AllocationListSize = 1024;
	a->ContextInfo.PatchLocationListSize = 1024;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_destroy_context(CONST HANDLE hc)
{
	gww_free(hc);
	return STATUS_SUCCESS;
}

/* ---- what the driver can do ------------------------------------------------------------------------------ */

static NTSTATUS APIENTRY gww_query_adapter(CONST HANDLE ha, CONST DXGKARG_QUERYADAPTERINFO *CONST a)
{
	GWW *w = ha;

	switch (a->Type) {
	case DXGKQAITYPE_UMDRIVERPRIVATE: {
		GWUMINFO *u = a->pOutputData;

		if (a->OutputDataSize < sizeof(*u))
			return STATUS_BUFFER_TOO_SMALL;
		memset(u, 0, sizeof(*u));
		u->magic = GWUM_MAGIC;
		u->version = 1;
		u->adapter = w->adapter;
		u->vendor = w->gi.vendor;
		u->device = w->gi.device;
		u->subvendor = w->gi.subvendor;
		u->subdevice = w->gi.subdevice;
		u->revision = w->gi.revision;
		u->vram_kb = w->gi.vram_kb;
		u->caps = w->gi.caps;
		memcpy(u->name, w->gi.name, sizeof(u->name));
		memcpy(u->driver, w->gi.driver, sizeof(u->driver));
		return STATUS_SUCCESS;
	}
	case DXGKQAITYPE_DRIVERCAPS: {
		DXGK_DRIVERCAPS *c = a->pOutputData;

		/* Windows 7 asks with its own, larger structure */
		if (a->OutputDataSize < sizeof(*c)) {
			ERR("driver caps: %u bytes, not %u\n", a->OutputDataSize, (ULONG)sizeof(*c));
			return STATUS_BUFFER_TOO_SMALL;
		}
		memset(c, 0, sizeof(*c));
		c->HighestAcceptableAddress.QuadPart = -1;
		c->MaxAllocationListSlotId = 1;
		c->ApertureSegmentCommitLimit = (SIZE_T)w->ap_pages << PAGE_SHIFT;
		if (w->hw_cursor && (w->gi.caps & GW_CAP_CURSOR)) {
			c->MaxPointerWidth = w->gi.cursor_w;
			c->MaxPointerHeight = w->gi.cursor_h;
			c->PointerCaps.Monochrome = 1;
		}
		c->GammaRampCaps.Gamma_Rgb256x3x16 = (w->gi.caps & GW_CAP_GAMMA) != 0;
		c->PresentationCaps.Value = 0;
		c->MaxQueuedFlipOnVSync = 1;
		c->FlipCaps.FlipOnVSyncMmIo = 1;
		c->FlipCaps.FlipImmediateMmIo = 1;
		c->SchedulingCaps.MultiEngineAware = 1;
		c->GpuEngineTopology.NbAsymetricProcessingNodes = 1;
		return STATUS_SUCCESS;
	}
	case DXGKQAITYPE_QUERYSEGMENT: {
		DXGK_QUERYSEGMENTOUT *s = a->pOutputData;
		DXGK_SEGMENTDESCRIPTOR *d;

		if (a->OutputDataSize < sizeof(*s))
			return STATUS_BUFFER_TOO_SMALL;
		if (!s->pSegmentDescriptor) {
			s->NbSegment = 1;
			return STATUS_SUCCESS;
		}
		d = s->pSegmentDescriptor;
		memset(d, 0, sizeof(*d));
		d->BaseAddress.QuadPart = 0;
		d->Size = (SIZE_T)w->ap_pages << PAGE_SHIFT;
		d->CommitLimit = d->Size;
		d->Flags.Aperture = 1;
		d->Flags.CacheCoherent = 1;
		s->NbSegment = 1;
		s->PagingBufferSegmentId = 0;
		s->PagingBufferSize = 64 * 1024;
		s->PagingBufferPrivateDataSize = 16 * 1024;
		return STATUS_SUCCESS;
	}
	default:
		ERR("adapter info %u\n", (ULONG)a->Type);
		return STATUS_NOT_SUPPORTED;
	}
}

static NTSTATUS APIENTRY gww_escape(CONST HANDLE ha, CONST DXGKARG_ESCAPE *CONST a)
{
	(void)ha; (void)a;
	return STATUS_NOT_SUPPORTED;            /* GWPANEL and Mesa use \\.\GPUWIN<n> */
}

static NTSTATUS APIENTRY gww_set_palette(CONST HANDLE ha, CONST DXGKARG_SETPALETTE *CONST a)
{
	(void)ha; (void)a;
	return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY gww_acquire_swizzle(CONST HANDLE ha, DXGKARG_ACQUIRESWIZZLINGRANGE *a)
{
	(void)ha; (void)a;
	return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY gww_release_swizzle(CONST HANDLE ha, CONST DXGKARG_RELEASESWIZZLINGRANGE *CONST a)
{
	(void)ha; (void)a;
	return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY gww_stop_capture(CONST HANDLE ha, CONST DXGKARG_STOPCAPTURE *CONST a)
{
	(void)ha; (void)a;
	return STATUS_SUCCESS;
}

/* ---- the device ------------------------------------------------------------------------------------------- */

static void gww_service(void)
{
	gwcore_service();
	gwsnd_tick();
}

static ULONG gww_option(GWW *w, const WCHAR *name, ULONG def)
{
	DXGK_DEVICE_INFO di;
	OBJECT_ATTRIBUTES oa;
	UNICODE_STRING n;
	HANDLE k;
	ULONG v = def, got;
	UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8];
	KEY_VALUE_PARTIAL_INFORMATION *p = (void *)b;

	if (!NT_SUCCESS(w->k.DxgkCbGetDeviceInformation(w->k.DeviceHandle, &di)))
		return def;
	InitializeObjectAttributes(&oa, &di.DeviceRegistryPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
	if (!NT_SUCCESS(ZwOpenKey(&k, KEY_READ, &oa)))
		return def;
	RtlInitUnicodeString(&n, name);
	if (NT_SUCCESS(ZwQueryValueKey(k, &n, KeyValuePartialInformation, p, sizeof(b), &got)) && p->Type == REG_DWORD)
		v = *(ULONG *)p->Data;
	ZwClose(k);
	return v;
}

static NTSTATUS NTAPI gww_add_device(CONST PDEVICE_OBJECT pdo, PVOID *ctx)
{
	GWW *w = gww_alloc(sizeof(*w));

	if (!w)
		return STATUS_NO_MEMORY;
	w->pdo = pdo;
	w->adapter = -1;
	*ctx = w;
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_start(CONST PVOID ctx, PDXGK_START_INFO si, PDXGKRNL_INTERFACE k, PULONG sources, PULONG children)
{
	GWW *w = ctx;
	DXGK_DEVICE_INFO di;
	NTSTATUS st;
	ULONG got, i, addr = 0, irq = 0, mem_mb;
	HANDLE th;

	(void)si;
	w->k = *k;
	w->debug = 1;
	st = w->k.DxgkCbGetDeviceInformation(w->k.DeviceHandle, &di);
	if (!NT_SUCCESS(st))
		return st;
	st = IoGetDeviceProperty(w->pdo, DevicePropertyBusNumber, sizeof(w->bus), &w->bus, &got);
	if (NT_SUCCESS(st))
		st = IoGetDeviceProperty(w->pdo, DevicePropertyAddress, sizeof(addr), &addr, &got);
	if (!NT_SUCCESS(st))
		return st;
	w->dev = addr >> 16;
	w->fn = addr & 0xFFFF;
	if (di.TranslatedResourceList)
		for (i = 0; i < di.TranslatedResourceList->List[0].PartialResourceList.Count; i++)
			if (di.TranslatedResourceList->List[0].PartialResourceList.PartialDescriptors[i].Type == CmResourceTypeInterrupt)
				irq = 1;
	w->debug = (int)gww_option(w, L"Gpuwin.Debug", 0);
	w->all_rates = (int)gww_option(w, L"Gpuwin.AllRates", 1);
	w->hw_cursor = (int)gww_option(w, L"Gpuwin.HwCursor", 1);
	ERR("start: %x:%x.%x, interrupt %u\n", w->bus, w->dev, w->fn, irq);
	gwnt_boot_picture_off();
	gwnt_lock();
	gwnt_init(w->debug);
	gwnt_own_add(w->bus, w->dev, w->fn, irq ? 1 : -1);
	gwnt_set_max_route(GW_IRQ_INTX);
	gwnt_intx_available(irq);
	gwcore_init();
	w->adapter = gwcore_find(w->bus, w->dev, w->fn);
	if (w->adapter >= 0) {
		memset(&w->gi, 0, sizeof(w->gi));
		w->gi.size = sizeof(w->gi);
		gwcore_info(w->adapter, &w->gi);
		gwnt_drm_add(w->adapter);
	}
	gwnt_unlock();
	gwnt_log_flush();
	if (w->adapter < 0) {
		ERR("no driver runs this adapter\n");
		gwnt_log_flush();
		return STATUS_UNSUCCESSFUL;
	}
	gwnt_svc_start(gww_service);
	gww_load_modes(w);
	/* the aperture: as much as Windows may give for graphics, half the memory */
	mem_mb = (ULONG)(di.SystemMemorySize.QuadPart >> 20);
	mem_mb = mem_mb ? mem_mb / 2 : 256;
	if (mem_mb < 128) mem_mb = 128;
#ifdef _WIN64
	if (mem_mb > 4096) mem_mb = 4096;
	w->mapped_max = (SIZE_T)4096 << 20;
#else
	if (mem_mb > 1024) mem_mb = 1024;
	w->mapped_max = (SIZE_T)192 << 20;
#endif
	w->ap_pages = mem_mb << (20 - PAGE_SHIFT);
	w->ap = gww_alloc((SIZE_T)w->ap_pages * sizeof(*w->ap));
	if (!w->ap || !w->modes || !w->nmodes)
		return STATUS_NO_MEMORY;
	InitializeListHead(&w->maps);
	KeInitializeSpinLock(&w->qlock);
	KeInitializeEvent(&w->qevent, SynchronizationEvent, FALSE);
	KeInitializeEvent(&w->qidle, NotificationEvent, FALSE);
	KeInitializeTimer(&w->vtimer);
	KeInitializeDpc(&w->vdpc, gww_vblank, w);
	w->stop = 0;
	st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, gww_thread, w);
	if (!NT_SUCCESS(st))
		return st;
	ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, NULL, KernelMode, &w->thread, NULL);
	ZwClose(th);
	for (i = 0; i < 8; i++)
		if (!gww_one[i]) {
			gww_one[i] = w;
			break;
		}
	w->started = 1;
	gww_vblank_rate(w);
	*sources = 1;
	*children = 1;
	ERR("started: %s (%s), aperture %u MB, %u modes\n", w->gi.name, w->gi.driver, mem_mb, w->nmodes);
	gwnt_log_flush();
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_stop(CONST PVOID ctx)
{
	GWW *w = ctx;
	int i;

	if (!w->started)
		return STATUS_SUCCESS;
	ERR("stop\n");
	w->started = 0;
	KeCancelTimer(&w->vtimer);
	KeFlushQueuedDpcs();
	w->stop = 1;
	KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
	if (w->thread) {
		KeWaitForSingleObject(w->thread, Executive, KernelMode, FALSE, NULL);
		ObDereferenceObject(w->thread);
		w->thread = NULL;
	}
	gwm_unmap(w, 0, w->ap_pages);
	gww_free(w->ap);
	gww_free(w->modes);
	w->ap = NULL;
	w->modes = NULL;
	w->mode_set = 0;
	gwnt_intx_available(0);
	gwnt_lock();
	gwcore_restore(w->adapter);
	gwnt_unlock();
	for (i = 0; i < 8; i++)
		if (gww_one[i] == w)
			gww_one[i] = NULL;
	gwnt_log_flush();
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_remove(CONST PVOID ctx)
{
	gww_free(ctx);
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_dispatch_io(CONST PVOID ctx, ULONG source, PVIDEO_REQUEST_PACKET p)
{
	(void)ctx; (void)source;
	p->StatusBlock->Status = STATUS_NOT_SUPPORTED;
	return STATUS_NOT_SUPPORTED;
}

static BOOLEAN NTAPI gww_isr(CONST PVOID ctx, ULONG message)
{
	(void)ctx; (void)message;
	return gwnt_interrupt() ? TRUE : FALSE;
}

static VOID NTAPI gww_dpc(CONST PVOID ctx)
{
	GWW *w = ctx;

	if (!w->started)
		return;
	w->k.DxgkCbNotifyDpc(w->k.DeviceHandle);
	if (w->scan_new)
		KeSetEvent(&w->qevent, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS NTAPI gww_children(CONST PVOID ctx, PDXGK_CHILD_DESCRIPTOR c, ULONG size)
{
	GWW *w = ctx;
	struct gwcore_display *d = gww_alloc(sizeof(*d) * 4);
	D3DKMDT_VIDEO_OUTPUT_TECHNOLOGY t = D3DKMDT_VOT_HD15;

	if (d) {
		gwnt_lock();
		if (gwcore_displays(w->adapter, d, 4) > 0) {
			const char *n = d[0].connector;

			if (n[0] == 'H') t = D3DKMDT_VOT_HDMI;
			else if (n[0] == 'D' && n[1] == 'P') t = D3DKMDT_VOT_DISPLAYPORT_EXTERNAL;
			else if (n[0] == 'D' && n[1] == 'V') t = D3DKMDT_VOT_DVI;
			else if (n[0] == 'e' || n[0] == 'L' || (n[0] == 'D' && n[1] == 'S')) t = D3DKMDT_VOT_INTERNAL;
		}
		gwnt_unlock();
		gww_free(d);
	}
	if (size >= sizeof(*c)) {
		c->ChildDeviceType = TypeVideoOutput;
		c->ChildCapabilities.HpdAwareness = HpdAwarenessInterruptible;
		c->ChildCapabilities.Type.VideoOutput.InterfaceTechnology = t;
		c->ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
		c->ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
		c->AcpiUid = 0;
		c->ChildUid = GWW_CHILD;
	}
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_child_status(CONST PVOID ctx, PDXGK_CHILD_STATUS s, BOOLEAN gentle)
{
	(void)ctx; (void)gentle;
	if (s->Type == StatusConnection) {
		s->HotPlug.Connected = TRUE;
		return STATUS_SUCCESS;
	}
	if (s->Type == StatusRotation)
		return STATUS_INVALID_PARAMETER;
	return STATUS_NOT_SUPPORTED;
}

static NTSTATUS NTAPI gww_descriptor(CONST PVOID ctx, ULONG uid, PDXGK_DEVICE_DESCRIPTOR d)
{
	GWW *w = ctx;

	(void)uid;
	if (!w->gi.edid_len || d->DescriptorOffset >= w->gi.edid_len)
		return w->gi.edid_len ? STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA : STATUS_MONITOR_NO_DESCRIPTOR;
	if (d->DescriptorLength > w->gi.edid_len - d->DescriptorOffset)
		d->DescriptorLength = w->gi.edid_len - d->DescriptorOffset;
	memcpy(d->DescriptorBuffer, w->gi.edid + d->DescriptorOffset, d->DescriptorLength);
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_power(CONST PVOID ctx, ULONG uid, DEVICE_POWER_STATE s, POWER_ACTION action)
{
	GWW *w = ctx;

	(void)action;
	if (!w->started)
		return STATUS_SUCCESS;
	if (uid == DISPLAY_ADAPTER_HW_ID || uid == GWW_CHILD) {
		gwnt_lock();
		gwcore_blank(w->adapter, s == PowerDeviceD0 ? 0 : s == PowerDeviceD1 ? 1 : s == PowerDeviceD2 ? 2 : 3);
		gwnt_unlock();
	}
	return STATUS_SUCCESS;
}

static NTSTATUS NTAPI gww_acpi(CONST PVOID ctx, DXGK_EVENT_TYPE t, ULONG ev, PVOID arg, PULONG flags)
{
	(void)ctx; (void)t; (void)ev; (void)arg;
	*flags = 0;
	return STATUS_SUCCESS;
}

/* the end of Windows (a blue screen, too): the picture the firmware knows */
static VOID NTAPI gww_reset(CONST PVOID ctx)
{
	GWW *w = ctx;

	w->started = 0;
	if (KeGetCurrentIrql() == PASSIVE_LEVEL)
		gwcore_restore(w->adapter);
}

static VOID NTAPI gww_unload(VOID)
{
	gwnt_svc_exit();
}

static NTSTATUS NTAPI gww_interface(CONST PVOID ctx, PQUERY_INTERFACE q)
{
	(void)ctx; (void)q;
	return STATUS_NOT_SUPPORTED;
}

static VOID NTAPI gww_etw(BOOLEAN on, ULONG flags, UCHAR level)
{
	(void)on; (void)flags; (void)level;
}

/* ---- dxgkrnl.sys: its entry, as Microsoft's displib.lib finds it ------------------------------------------- */

typedef NTSTATUS (NTAPI *GWW_DXGKINIT)(PDRIVER_OBJECT, PUNICODE_STRING, PDRIVER_INITIALIZATION_DATA);
#define IOCTL_GWW_DXGKINIT CTL_CODE(FILE_DEVICE_VIDEO, 0xF, METHOD_NEITHER, FILE_ANY_ACCESS)

static NTSTATUS gww_dxgk_init(PDRIVER_OBJECT drv, PUNICODE_STRING reg, DRIVER_INITIALIZATION_DATA *d)
{
	UNICODE_STRING n;
	PFILE_OBJECT fo;
	PDEVICE_OBJECT dev;
	KEVENT ev;
	IO_STATUS_BLOCK io;
	GWW_DXGKINIT init = NULL;
	NTSTATUS st;
	PIRP irp;

	RtlInitUnicodeString(&n, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl");
	st = ZwLoadDriver(&n);
	if (!NT_SUCCESS(st) && st != STATUS_IMAGE_ALREADY_LOADED)
		return st;
	RtlInitUnicodeString(&n, L"\\Device\\DxgKrnl");
	st = IoGetDeviceObjectPointer(&n, FILE_ALL_ACCESS, &fo, &dev);
	if (!NT_SUCCESS(st))
		return st;
	KeInitializeEvent(&ev, NotificationEvent, FALSE);
	irp = IoBuildDeviceIoControlRequest(IOCTL_GWW_DXGKINIT, dev, NULL, 0, &init, sizeof(init), TRUE, &ev, &io);
	if (!irp) {
		ObDereferenceObject(fo);
		return STATUS_INSUFFICIENT_RESOURCES;
	}
	st = IoCallDriver(dev, irp);
	if (st == STATUS_PENDING) {
		KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
		st = io.Status;
	}
	ObDereferenceObject(fo);
	if (NT_SUCCESS(st))
		st = init ? init(drv, reg, d) : STATUS_UNSUCCESSFUL;
	return st;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
	DRIVER_INITIALIZATION_DATA d;
	NTSTATUS st;

	gww_driver = drv;
	gwnt_bugcheck_init();
	gwnt_svc_init();
	gwnt_msi_init(drv);
	gwnt_drm_init(drv);
	memset(&d, 0, sizeof(d));
	d.Version = DXGKDDI_INTERFACE_VERSION;
	d.DxgkDdiAddDevice = gww_add_device;
	d.DxgkDdiStartDevice = gww_start;
	d.DxgkDdiStopDevice = gww_stop;
	d.DxgkDdiRemoveDevice = gww_remove;
	d.DxgkDdiDispatchIoRequest = gww_dispatch_io;
	d.DxgkDdiInterruptRoutine = gww_isr;
	d.DxgkDdiDpcRoutine = gww_dpc;
	d.DxgkDdiQueryChildRelations = gww_children;
	d.DxgkDdiQueryChildStatus = gww_child_status;
	d.DxgkDdiQueryDeviceDescriptor = gww_descriptor;
	d.DxgkDdiSetPowerState = gww_power;
	d.DxgkDdiNotifyAcpiEvent = gww_acpi;
	d.DxgkDdiResetDevice = gww_reset;
	d.DxgkDdiUnload = gww_unload;
	d.DxgkDdiQueryInterface = gww_interface;
	d.DxgkDdiControlEtwLogging = gww_etw;
	d.DxgkDdiQueryAdapterInfo = gww_query_adapter;
	d.DxgkDdiCreateDevice = gww_create_device;
	d.DxgkDdiCreateAllocation = gww_create_allocation;
	d.DxgkDdiDestroyAllocation = gww_destroy_allocation;
	d.DxgkDdiDescribeAllocation = gww_describe_allocation;
	d.DxgkDdiGetStandardAllocationDriverData = gww_standard_allocation;
	d.DxgkDdiAcquireSwizzlingRange = gww_acquire_swizzle;
	d.DxgkDdiReleaseSwizzlingRange = gww_release_swizzle;
	d.DxgkDdiPatch = gww_patch;
	d.DxgkDdiSubmitCommand = gww_submit;
	d.DxgkDdiPreemptCommand = gww_preempt;
	d.DxgkDdiBuildPagingBuffer = gww_paging;
	d.DxgkDdiSetPalette = gww_set_palette;
	d.DxgkDdiSetPointerPosition = gww_pointer_pos;
	d.DxgkDdiSetPointerShape = gww_pointer_shape;
	d.DxgkDdiResetFromTimeout = gww_reset_timeout;
	d.DxgkDdiRestartFromTimeout = gww_restart_timeout;
	d.DxgkDdiEscape = gww_escape;
	d.DxgkDdiCollectDbgInfo = gww_debug_info;
	d.DxgkDdiQueryCurrentFence = gww_current_fence;
	d.DxgkDdiIsSupportedVidPn = gww_is_supported_vidpn;
	d.DxgkDdiRecommendFunctionalVidPn = gww_recommend_functional;
	d.DxgkDdiEnumVidPnCofuncModality = gww_enum_cofunc;
	d.DxgkDdiSetVidPnSourceAddress = gww_set_address;
	d.DxgkDdiSetVidPnSourceVisibility = gww_set_visibility;
	d.DxgkDdiCommitVidPn = gww_commit_vidpn;
	d.DxgkDdiUpdateActiveVidPnPresentPath = gww_update_path;
	d.DxgkDdiRecommendMonitorModes = gww_recommend_monitor;
	d.DxgkDdiRecommendVidPnTopology = gww_recommend_topology;
	d.DxgkDdiGetScanLine = gww_scan_line;
	d.DxgkDdiStopCapture = gww_stop_capture;
	d.DxgkDdiControlInterrupt = gww_control_interrupt;
	d.DxgkDdiCreateOverlay = NULL;
	d.DxgkDdiDestroyDevice = gww_destroy_device;
	d.DxgkDdiOpenAllocation = gww_open_allocation;
	d.DxgkDdiCloseAllocation = gww_close_allocation;
	d.DxgkDdiRender = gww_render;
	d.DxgkDdiPresent = gww_present;
	d.DxgkDdiCreateContext = gww_create_context;
	d.DxgkDdiDestroyContext = gww_destroy_context;
	d.DxgkDdiLinkDevice = NULL;
	d.DxgkDdiSetDisplayPrivateDriverFormat = NULL;
	st = gww_dxgk_init(drv, reg, &d);
	if (NT_SUCCESS(st))
		gwnt_drm_hook();
	else {
		ERR("dxgkrnl: status %x\n", (ULONG)st);
		gwnt_log_flush();
		gwnt_svc_exit();
	}
	return st;
}
