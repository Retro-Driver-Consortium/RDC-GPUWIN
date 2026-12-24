/*
 * GPUWIN NT test bench: a small GDI engine (the WIN32K.SYS exports
 * GPUWIN.DLL imports) that loads the real GPUWIN.DLL (i386), enables it on
 * the GPUWIN.SYS of NTVP.C and calls its DDI functions as GDI does: mode,
 * surface, solid fills and screen-to-screen copies with simple and complex
 * clipping, a raster operation the GPU does not do, the hardware pointer,
 * and the switch to a full-screen console and back.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdarg.h>
#include <windef.h>
#include <wingdi.h>
#include <winddi.h>
#include <winioctl.h>
#include <ntddvdeo.h>
#include "../../src/COMMON/NT/GWNTIO.H"
#include "../../src/COMMON/CORE/GWCORE.H"

extern unsigned char _binary_gpuwin_dll_start[];

typedef void *(*NTVP_RESOLVE)(const char *dll, const char *name);
void ntvp_out(const char *f, ...);
void ntvp_check(int ok, const char *what);
void ntvp_shot(const char *name);
int ntvp_str_eq(const char *a, const char *b);
void *ntvp_load_pe(const unsigned char *f, NTVP_RESOLVE resolve, const char *what);
LONG ntvp_ioctl(ULONG code, PVOID in, ULONG inl, PVOID out, ULONG outl, ULONG *info);
void *gwos_alloc(unsigned int n);
void gwos_free(void *p);
void gwos_msleep(unsigned int ms);

#define out ntvp_out
#define check ntvp_check
#define STDCALL __attribute__((stdcall))

static void zero(void *p, ULONG n)
{
	BYTE *d = p;

	while (n--)
		*d++ = 0;
}

/* ---- engine objects ---------------------------------------------------------------- */

#define MAX_SURF 16

struct surf {
	SURFOBJ so;
	FLONG hooks;
	int used;
};

static struct surf surfs[MAX_SURF];
static DHPDEV cur_dhpdev;
static ULONG n_fill, n_copy, n_ptr, n_engblt;   /* what reached the miniport and the engine */

static struct surf *surf_of(HSURF h)
{
	ULONG i = (ULONG)(ULONG_PTR)h;

	return i >= 1 && i <= MAX_SURF && surfs[i - 1].used ? &surfs[i - 1] : NULL;
}

static HSURF new_surf(void)
{
	ULONG i;

	for (i = 0; i < MAX_SURF; i++)
		if (!surfs[i].used) {
			zero(&surfs[i], sizeof(surfs[i]));
			surfs[i].used = 1;
			surfs[i].so.hsurf = (HSURF)(ULONG_PTR)(i + 1);
			return surfs[i].so.hsurf;
		}
	return NULL;
}

/* a clip object with a list of rectangles (top to bottom, left to right) */
struct clip {
	CLIPOBJ co;
	ULONG n, pos, dir;
	RECTL r[16];
};

static STDCALL PVOID e_EngAllocMem(ULONG fl, ULONG n, ULONG tag)
{
	BYTE *p = gwos_alloc(n);

	(void)tag;
	if (p && (fl & FL_ZERO_MEMORY))
		zero(p, n);
	return p;
}

static STDCALL VOID e_EngFreeMem(PVOID p)
{
	gwos_free(p);
}

static STDCALL HBITMAP e_EngCreateBitmap(SIZEL sz, LONG delta, ULONG fmt, FLONG fl, PVOID bits)
{
	HSURF h = new_surf();
	struct surf *s = surf_of(h);
	ULONG bpp = fmt == BMF_1BPP ? 1 : fmt == BMF_8BPP ? 8 : fmt == BMF_16BPP ? 16 : fmt == BMF_24BPP ? 24 : 32;

	if (!s)
		return NULL;
	if (!delta)
		delta = (sz.cx * bpp + 31) / 32 * 4;
	s->so.sizlBitmap = sz;
	s->so.lDelta = delta;
	s->so.cjBits = delta * sz.cy;
	s->so.pvBits = bits ? bits : gwos_alloc(s->so.cjBits);
	s->so.pvScan0 = s->so.pvBits;
	s->so.iBitmapFormat = fmt;
	s->so.iType = STYPE_BITMAP;
	s->so.fjBitmap = (USHORT)(fl & BMF_TOPDOWN);
	return (HBITMAP)h;
}

static STDCALL HSURF e_EngCreateDeviceSurface(DHSURF dh, SIZEL sz, ULONG fmt)
{
	HSURF h = new_surf();
	struct surf *s = surf_of(h);

	if (!s)
		return NULL;
	s->so.dhsurf = dh;
	s->so.sizlBitmap = sz;
	s->so.iBitmapFormat = fmt;
	s->so.iType = STYPE_DEVICE;
	return h;
}

static STDCALL BOOL e_EngAssociateSurface(HSURF h, HDEV hdev, FLONG hooks)
{
	struct surf *s = surf_of(h);

	if (!s)
		return FALSE;
	s->so.hdev = hdev;
	s->so.dhpdev = cur_dhpdev;
	s->hooks = hooks;
	return TRUE;
}

static STDCALL BOOL e_EngDeleteSurface(HSURF h)
{
	struct surf *s = surf_of(h);

	if (s)
		s->used = 0;
	return TRUE;
}

static STDCALL SURFOBJ *e_EngLockSurface(HSURF h)
{
	struct surf *s = surf_of(h);

	return s ? &s->so : NULL;
}

static STDCALL VOID e_EngUnlockSurface(SURFOBJ *so)
{
	(void)so;
}

static STDCALL HPALETTE e_EngCreatePalette(ULONG mode, ULONG n, ULONG *colors, FLONG r, FLONG g, FLONG b)
{
	(void)mode;
	(void)n;
	(void)colors;
	(void)r;
	(void)g;
	(void)b;
	return (HPALETTE)1;
}

static STDCALL BOOL e_EngDeletePalette(HPALETTE h)
{
	(void)h;
	return TRUE;
}

static STDCALL ULONG e_PALOBJ_cGetColors(PALOBJ *p, ULONG start, ULONG n, ULONG *out)
{
	(void)p;
	(void)start;
	(void)out;
	return n;
}

static STDCALL DWORD e_EngDeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD inl, LPVOID outb, DWORD outl,
					   LPDWORD ret)
{
	ULONG info = 0;
	LONG st;

	(void)h;
	if (code == IOCTL_GW_FILL)
		n_fill += inl / sizeof(GWNT_FILL);
	else if (code == IOCTL_GW_COPY)
		n_copy += inl / sizeof(GWNT_COPY);
	else if (code == IOCTL_VIDEO_SET_POINTER_ATTR || code == IOCTL_VIDEO_SET_POINTER_POSITION)
		n_ptr++;
	st = ntvp_ioctl(code, in, inl, outb, outl, &info);
	if (ret)
		*ret = info;
	return (DWORD)st;
}

static STDCALL ULONG e_CLIPOBJ_cEnumStart(CLIPOBJ *co, BOOL all, ULONG type, ULONG dir, ULONG limit)
{
	struct clip *c = (struct clip *)co;

	(void)all;
	(void)type;
	(void)limit;
	c->pos = 0;
	c->dir = dir;
	return c->n;
}

static STDCALL BOOL e_CLIPOBJ_bEnum(CLIPOBJ *co, ULONG cj, ULONG *buf)
{
	struct clip *c = (struct clip *)co;
	ENUMRECTS *e = (ENUMRECTS *)buf;
	ULONG room = (cj - sizeof(ULONG)) / sizeof(RECTL), k = 0;

	/* the list is top to bottom: upward directions get it reversed */
	while (k < room && c->pos < c->n) {
		ULONG i = (c->dir == CD_RIGHTUP || c->dir == CD_LEFTUP) ? c->n - 1 - c->pos : c->pos;

		e->arcl[k++] = c->r[i];
		c->pos++;
	}
	e->c = k;
	return c->pos < c->n;
}

/* the engine's own drawing, 32 bpp only: what the driver hands back */
static BOOL eng_draw(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *co, RECTL *rd, POINTL *ps, BRUSHOBJ *bo, ROP4 rop)
{
	LONG x, y;

	n_engblt++;
	if (!dst || dst->iBitmapFormat != BMF_32BPP || (co && co->iDComplexity == DC_COMPLEX))
		return TRUE;
	for (y = rd->top; y < rd->bottom; y++)
		for (x = rd->left; x < rd->right; x++) {
			ULONG *d = (ULONG *)((BYTE *)dst->pvScan0 + y * dst->lDelta) + x;

			if (co && co->iDComplexity == DC_RECT &&
			    (x < co->rclBounds.left || x >= co->rclBounds.right || y < co->rclBounds.top ||
			     y >= co->rclBounds.bottom))
				continue;
			if (rop == 0xF0F0 && bo)
				*d = bo->iSolidColor;
			else if (rop == 0x5A5A && bo)
				*d ^= bo->iSolidColor;
			else if (rop == 0xCCCC && src && ps)
				*d = *((ULONG *)((BYTE *)src->pvScan0 + (ps->y + y - rd->top) * src->lDelta) +
				       ps->x + x - rd->left);
		}
	return TRUE;
}

static STDCALL BOOL e_EngBitBlt(SURFOBJ *dst, SURFOBJ *src, SURFOBJ *msk, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd,
				POINTL *ps, POINTL *pm, BRUSHOBJ *bo, POINTL *pb, ROP4 rop)
{
	(void)msk;
	(void)xo;
	(void)pm;
	(void)pb;
	return eng_draw(dst, src, co, rd, ps, bo, rop);
}

static STDCALL BOOL e_EngCopyBits(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd, POINTL *ps)
{
	(void)xo;
	return eng_draw(dst, src, co, rd, ps, NULL, 0xCCCC);
}

static STDCALL BOOL e_true(void)
{
	return TRUE;
}

static STDCALL VOID e_PATHOBJ_vGetBounds(PATHOBJ *po, RECTFX *r)
{
	(void)po;
	zero(r, sizeof(*r));
}

/* text the tests do not draw: no glyphs */
static STDCALL VOID e_STROBJ_vEnumStart(STROBJ *so)
{
	(void)so;
}

static STDCALL BOOL e_STROBJ_bEnum(STROBJ *so, ULONG *n, GLYPHPOS **gp)
{
	(void)so;
	*n = 0;
	*gp = NULL;
	return FALSE;
}

struct import { const char *name; void *fn; };

static const struct import eng_imports[] = {
	{ "EngAllocMem", e_EngAllocMem },
	{ "EngFreeMem", e_EngFreeMem },
	{ "EngCreateBitmap", e_EngCreateBitmap },
	{ "EngCreateDeviceSurface", e_EngCreateDeviceSurface },
	{ "EngAssociateSurface", e_EngAssociateSurface },
	{ "EngDeleteSurface", e_EngDeleteSurface },
	{ "EngLockSurface", e_EngLockSurface },
	{ "EngUnlockSurface", e_EngUnlockSurface },
	{ "EngCreatePalette", e_EngCreatePalette },
	{ "EngDeletePalette", e_EngDeletePalette },
	{ "PALOBJ_cGetColors", e_PALOBJ_cGetColors },
	{ "EngDeviceIoControl", e_EngDeviceIoControl },
	{ "CLIPOBJ_cEnumStart", e_CLIPOBJ_cEnumStart },
	{ "CLIPOBJ_bEnum", e_CLIPOBJ_bEnum },
	{ "EngBitBlt", e_EngBitBlt },
	{ "EngCopyBits", e_EngCopyBits },
	{ "PATHOBJ_vGetBounds", e_PATHOBJ_vGetBounds },
	{ "STROBJ_vEnumStart", e_STROBJ_vEnumStart },
	{ "STROBJ_bEnum", e_STROBJ_bEnum },
	/* drawing the tests do not reach */
	{ "EngFillPath", e_true },
	{ "EngPaint", e_true },
	{ "EngStretchBlt", e_true },
	{ "EngStrokeAndFillPath", e_true },
	{ "EngStrokePath", e_true },
	{ "EngTextOut", e_true },
};

static void *resolve_eng(const char *dll, const char *name)
{
	ULONG k;

	(void)dll;
	for (k = 0; k < sizeof(eng_imports) / sizeof(eng_imports[0]); k++)
		if (ntvp_str_eq(eng_imports[k].name, name))
			return eng_imports[k].fn;
	return NULL;
}

/* ---- the DDI as GDI calls it -------------------------------------------------------- */

typedef BOOL (STDCALL *PFN_ENABLEDRIVER)(ULONG, ULONG, DRVENABLEDATA *);
typedef DHPDEV (STDCALL *PFN_ENABLEPDEV)(DEVMODEW *, LPWSTR, ULONG, HSURF *, ULONG, ULONG *, ULONG, DEVINFO *,
					 HDEV, LPWSTR, HANDLE);
typedef VOID (STDCALL *PFN_COMPLETEPDEV)(DHPDEV, HDEV);
typedef HSURF (STDCALL *PFN_ENABLESURFACE)(DHPDEV);
typedef VOID (STDCALL *PFN_DISABLESURFACE)(DHPDEV);
typedef BOOL (STDCALL *PFN_ASSERTMODE)(DHPDEV, BOOL);
typedef BOOL (STDCALL *PFN_BITBLT)(SURFOBJ *, SURFOBJ *, SURFOBJ *, CLIPOBJ *, XLATEOBJ *, RECTL *, POINTL *,
				   POINTL *, BRUSHOBJ *, POINTL *, ROP4);
typedef BOOL (STDCALL *PFN_COPYBITS)(SURFOBJ *, SURFOBJ *, CLIPOBJ *, XLATEOBJ *, RECTL *, POINTL *);
typedef ULONG (STDCALL *PFN_SETPOINTERSHAPE)(SURFOBJ *, SURFOBJ *, SURFOBJ *, XLATEOBJ *, LONG, LONG, LONG, LONG,
					     RECTL *, FLONG);
typedef VOID (STDCALL *PFN_MOVEPOINTER)(SURFOBJ *, LONG, LONG, RECTL *);
typedef ULONG (STDCALL *PFN_GETMODES)(HANDLE, ULONG, DEVMODEW *);

static PFN drv_fn(DRVENABLEDATA *ded, ULONG index)
{
	ULONG i;

	for (i = 0; i < ded->c; i++)
		if (ded->pdrvfn[i].iFunc == index)
			return ded->pdrvfn[i].pfn;
	return NULL;
}

static ULONG px(SURFOBJ *so, LONG x, LONG y)
{
	return *((ULONG *)((BYTE *)so->pvScan0 + y * so->lDelta) + x);
}

static void set_rect(RECTL *r, LONG l, LONG t, LONG rt, LONG b)
{
	r->left = l;
	r->top = t;
	r->right = rt;
	r->bottom = b;
}

void nteng_run(ULONG engine)
{
	PFN_ENABLEDRIVER enable = ntvp_load_pe(_binary_gpuwin_dll_start, resolve_eng, "GPUWIN.DLL");
	static DRVENABLEDATA ded;
	static GDIINFO gi;
	static DEVINFO di;
	static DEVMODEW dm;
	static HSURF pat[HS_DDI_MAX];
	static WCHAR devname[] = L"\\Device\\Video0";
	PFN_ENABLEPDEV enable_pdev;
	DHPDEV dhpdev;
	HSURF hs;
	struct surf *scr;
	SURFOBJ *so;
	BRUSHOBJ bo;
	XLATEOBJ xo;
	struct clip cl;
	RECTL rd;
	POINTL ps;
	ULONG f0, c0, e0, caps = 0;
	int accel;

	out("== GPUWIN.DLL, engine %x\n", engine);
	if (!enable) {
		check(0, "GPUWIN.DLL loads");
		return;
	}
	check(enable(engine, sizeof(ded), &ded) && ded.c > 10, "DrvEnableDriver");
	enable_pdev = (PFN_ENABLEPDEV)drv_fn(&ded, INDEX_DrvEnablePDEV);
	{
		PFN_GETMODES gm = (PFN_GETMODES)drv_fn(&ded, INDEX_DrvGetModes);
		ULONG need = gm ? gm((HANDLE)1, 0, NULL) : 0;

		out("DrvGetModes: %u bytes, %u modes\n", need, need / sizeof(DEVMODEW));
		check(need / sizeof(DEVMODEW) > 1000, "DrvGetModes lists every mode");
	}
	zero(&dm, sizeof(dm));
	dm.dmSize = sizeof(dm);
	dm.dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
	dm.dmPelsWidth = 1024;
	dm.dmPelsHeight = 768;
	dm.dmBitsPerPel = 32;
	dm.dmDisplayFrequency = 85;
	dhpdev = enable_pdev(&dm, NULL, HS_DDI_MAX, pat, sizeof(gi), (ULONG *)&gi, sizeof(di), &di, (HDEV)0x77,
			     devname, (HANDLE)1);
	cur_dhpdev = dhpdev;
	check(dhpdev != NULL, "DrvEnablePDEV");
	if (!dhpdev)
		return;
	out("GDIINFO %ux%u %u bpp %u Hz\n", gi.ulHorzRes, gi.ulVertRes, gi.cBitsPixel, gi.ulVRefresh);
	check(gi.ulHorzRes == 1024 && gi.ulVertRes == 768 && gi.cBitsPixel == 32 && gi.ulVRefresh == 85, "GDIINFO");
	((PFN_COMPLETEPDEV)drv_fn(&ded, INDEX_DrvCompletePDEV))(dhpdev, (HDEV)0x77);
	hs = ((PFN_ENABLESURFACE)drv_fn(&ded, INDEX_DrvEnableSurface))(dhpdev);
	scr = surf_of(hs);
	{
		static GWNT_INFO ni;
		ULONG info;

		ntvp_ioctl(IOCTL_GW_GET_INFO, NULL, 0, &ni, sizeof(ni), &info);
		caps = ni.caps;
	}
	accel = (caps & (GW_CAP_FILL | GW_CAP_COPY)) == (GW_CAP_FILL | GW_CAP_COPY);
	if (accel)
		check(scr && scr->so.iType == STYPE_BITMAP && (scr->hooks & (HOOK_BITBLT | HOOK_COPYBITS)) ==
		      (HOOK_BITBLT | HOOK_COPYBITS), "DrvEnableSurface: frame buffer, fills and copies hooked");
	else
		check(scr && scr->so.iType == STYPE_BITMAP && !(scr->hooks & (HOOK_BITBLT | HOOK_COPYBITS)),
		      "DrvEnableSurface: frame buffer, the engine draws (no GPU drawing)");
	if (!scr)
		return;
	so = &scr->so;
	out("surface %ux%u, delta %u, bits %x\n", so->sizlBitmap.cx, so->sizlBitmap.cy, so->lDelta,
	    (ULONG)so->pvScan0);

	if (!accel) {
		/* what GDI does without hooks: the engine draws in the frame buffer */
		bo.iSolidColor = 0x000000;
		set_rect(&rd, 0, 0, 1024, 768);
		e_EngBitBlt(so, NULL, NULL, NULL, NULL, &rd, NULL, NULL, &bo, NULL, 0xF0F0);
		bo.iSolidColor = 0x00c03020;
		set_rect(&rd, 100, 100, 300, 200);
		e_EngBitBlt(so, NULL, NULL, NULL, NULL, &rd, NULL, NULL, &bo, NULL, 0xF0F0);
		check(n_fill == 0 && n_copy == 0 && px(so, 150, 150) == 0xc03020, "no GPU drawing, engine fill");
		out("EXPECT 150 150 192 48 32\n");
		out("EXPECT 360 120 0 0 0\n");
	} else {
		/* solid fills: whole screen, then through a complex clip */
		zero(&bo, sizeof(bo));
		f0 = n_fill;
		e0 = n_engblt;
		bo.iSolidColor = 0x000000;
		set_rect(&rd, 0, 0, 1024, 768);
		check(((PFN_BITBLT)drv_fn(&ded, INDEX_DrvBitBlt))(so, NULL, NULL, NULL, NULL, &rd, NULL, NULL, &bo, NULL,
								     0xF0F0), "DrvBitBlt PATCOPY");
		bo.iSolidColor = 0x00c03020;
		zero(&cl, sizeof(cl));
		cl.co.iDComplexity = DC_COMPLEX;
		set_rect(&cl.co.rclBounds, 100, 100, 500, 400);
		cl.n = 3;
		set_rect(&cl.r[0], 100, 100, 300, 200);
		set_rect(&cl.r[1], 350, 150, 500, 250);
		set_rect(&cl.r[2], 100, 300, 500, 400);
		set_rect(&rd, 50, 50, 450, 350);
		((PFN_BITBLT)drv_fn(&ded, INDEX_DrvBitBlt))(so, NULL, NULL, &cl.co, NULL, &rd, NULL, NULL, &bo, NULL, 0xF0F0);
		out("fills on the GPU: %u, by the engine: %u\n", n_fill - f0, n_engblt - e0);
		check(n_fill - f0 == 4 && n_engblt == e0, "fills went to the GPU");
		check(px(so, 150, 150) == 0xc03020 && px(so, 400, 200) == 0xc03020 && px(so, 420, 320) == 0xc03020 &&
		      px(so, 320, 180) == 0 && px(so, 470, 320) == 0, "clipped fill");

		/* screen-to-screen copy to the right, overlapping, through two clip
		 * rectangles one above the other */
		c0 = n_copy;
		zero(&xo, sizeof(xo));
		xo.flXlate = XO_TRIVIAL;
		zero(&cl, sizeof(cl));
		cl.co.iDComplexity = DC_COMPLEX;
		set_rect(&cl.co.rclBounds, 140, 100, 340, 400);
		cl.n = 2;
		set_rect(&cl.r[0], 140, 100, 340, 250);
		set_rect(&cl.r[1], 140, 250, 340, 400);
		set_rect(&rd, 140, 100, 340, 400);
		ps.x = 100;
		ps.y = 100;
		check(((PFN_COPYBITS)drv_fn(&ded, INDEX_DrvCopyBits))(so, so, &cl.co, &xo, &rd, &ps), "DrvCopyBits");
		out("copies on the GPU: %u\n", n_copy - c0);
		check(n_copy - c0 == 2 && px(so, 330, 150) == 0xc03020 && px(so, 340, 150) == 0 && px(so, 145, 150) == 0xc03020 &&
		      px(so, 330, 330) == 0xc03020, "overlapping copy");

		/* PATINVERT: not the GPU's, the engine draws it */
		e0 = n_engblt;
		f0 = n_fill;
		bo.iSolidColor = 0x00ffffff;
		set_rect(&rd, 600, 100, 700, 200);
		((PFN_BITBLT)drv_fn(&ded, INDEX_DrvBitBlt))(so, NULL, NULL, NULL, NULL, &rd, NULL, NULL, &bo, NULL, 0x5A5A);
		check(n_engblt - e0 == 1 && n_fill == f0 && px(so, 650, 150) == 0xffffff, "PATINVERT drawn by the engine");
		out("EXPECT 150 150 192 48 32\n");
		out("EXPECT 320 180 192 48 32\n");     /* copied */
		out("EXPECT 360 120 0 0 0\n");
		out("EXPECT 330 330 192 48 32\n");
		out("EXPECT 650 150 255 255 255\n");
	}

	/* the pointer: 32x32 arrow-like block, monochrome */
	{
		static BYTE mask[4 * 64];
		HSURF hm;
		struct surf *ms;
		SIZEL sz;
		ULONG r, y;

		for (y = 0; y < 32; y++) {
			/* AND: 0 inside an 16x16 square, XOR: 1 there (white) */
			mask[y * 4] = mask[y * 4 + 1] = y < 16 ? 0x00 : 0xff;
			mask[y * 4 + 2] = mask[y * 4 + 3] = 0xff;
			mask[128 + y * 4] = mask[128 + y * 4 + 1] = y < 16 ? 0xff : 0x00;
		}
		sz.cx = 32;
		sz.cy = 64;
		hm = (HSURF)e_EngCreateBitmap(sz, 4, BMF_1BPP, BMF_TOPDOWN, mask);
		ms = surf_of(hm);
		r = ((PFN_SETPOINTERSHAPE)drv_fn(&ded, INDEX_DrvSetPointerShape))(so, &ms->so, NULL, NULL, 2, 2, 600,
										   300, NULL, 0);
		if (!(caps & GW_CAP_CURSOR)) {
			check(r == SPS_DECLINE, "DrvSetPointerShape: no hardware pointer, GDI draws it");
			ntvp_shot("dll-1024x768-32_85");
			goto console;
		}
		check(r == SPS_ACCEPT_NOEXCLUDE, "DrvSetPointerShape: hardware pointer");
		((PFN_MOVEPOINTER)drv_fn(&ded, INDEX_DrvMovePointer))(so, 702, 502, NULL);
		out("EXPECT 705 505 255 255 255\n");    /* hot spot 2,2: the square starts at 700,500 */
		out("EXPECT 698 505 0 0 0\n");
		ntvp_shot("dll-1024x768-32_85");
		/* a pointer half off the left edge */
		((PFN_MOVEPOINTER)drv_fn(&ded, INDEX_DrvMovePointer))(so, -6, 502, NULL);
		out("EXPECT 4 505 255 255 255\n");
		out("EXPECT 12 505 0 0 0\n");
		ntvp_shot("dll-pointer-left-edge");
	}

console:
	/* full-screen console and back */
	check(((PFN_ASSERTMODE)drv_fn(&ded, INDEX_DrvAssertMode))(dhpdev, FALSE), "DrvAssertMode off");
	out("EXPECTSIZE 720 400\n");
	ntvp_shot("dll-console");
	check(((PFN_ASSERTMODE)drv_fn(&ded, INDEX_DrvAssertMode))(dhpdev, TRUE), "DrvAssertMode on");
	bo.iSolidColor = 0x00208040;
	set_rect(&rd, 0, 0, 1024, 768);
	if (accel)
		((PFN_BITBLT)drv_fn(&ded, INDEX_DrvBitBlt))(so, NULL, NULL, NULL, NULL, &rd, NULL, NULL, &bo, NULL,
							     0xF0F0);
	else
		e_EngBitBlt(so, NULL, NULL, NULL, NULL, &rd, NULL, NULL, &bo, NULL, 0xF0F0);
	out("EXPECTSIZE 1024 768\n");
	out("EXPECT 100 100 32 128 64\n");
	if (caps & GW_CAP_CURSOR) {
		((PFN_MOVEPOINTER)drv_fn(&ded, INDEX_DrvMovePointer))(so, 302, 202, NULL);
		out("EXPECT 305 205 255 255 255\n");    /* the pointer is back */
	}
	ntvp_shot("dll-back");
	((PFN_DISABLESURFACE)drv_fn(&ded, INDEX_DrvDisableSurface))(dhpdev);
}
