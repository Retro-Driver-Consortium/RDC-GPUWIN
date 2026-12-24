/*
 * GPUWIN.386 - the C part of the GPUWIN VxD (Windows 3.x 386 enhanced mode,
 * Windows 95/98/ME): the protected-mode API the display driver calls,
 * on GWCORE and the ported Linux drivers.
 *
 * Linked to a flat binary at a fixed address inside the VxD (BUILD.PY);
 * the VxD calls the jump table at its start (GWVXDE.S, cdecl):
 *   +0  int gwv_setup(const struct gwvxd_svc *s, int debug)
 *   +5  void gwv_api(struct gwv_crs *client, unsigned char *mbox, gw_u32 size)
 *   +10 void gwv_tick(void), as asked for with svc->later
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../../GWOS/GWOS.H"
#include "../../GWOS/VXD/GWOSVXD.H"
#include "../../CORE/GWCORE.H"
#include "../../SND/GWSND.H"
#include "../GWVXDAPI.H"

/* Client_Reg_Struc of the VMM */
struct gwv_crs {
	gw_u32 edi, esi, ebp, res0, ebx, edx, ecx, eax, error, eip;
	gw_u16 cs, r1;
	gw_u32 eflags, esp;
	gw_u16 ss, r2, es, r3, ds, r4, fs, r5, gs, r6;
};

#define LO16(r) ((gw_u16)(r))
#define SET16(r, v) ((r) = ((r) & 0xffff0000u) | (gw_u16)(v))

static int gwv_started, gwv_nad;
static struct gwcore_mode *gwv_modes;
static int gwv_nmodes, gwv_modes_of = -1;
static GWV_SETMODE_T gwv_last;          /* the mode that is set, and whose */
static int gwv_last_of = -1;
static unsigned int gwv_layout;         /* GWV_LAYOUT's last */

/*
 * Adapters with the frame buffer in system memory (GW_CAP_FLUSH): the first area drawn is
 * shown at once, what comes until the monitor's next refresh is collected and shown then.
 * Every single one would be a command of its own for the card, hundreds for one window.
 */
static void (*gwv_later)(gw_u32 ms);
static struct { int l, t, r, b, armed, a; gw_u32 ms; } gwv_dirty = { .ms = 16 };

static int gwv_collect(int a, unsigned x, unsigned y, unsigned w, unsigned h)
{
	int l = (int)x, t = (int)y, r = (int)(x + w), b = (int)(y + h);

	if (gwv_last_of != a || !gwv_later)
		return 0;
	if (!gwv_dirty.armed) {
		gwv_dirty.armed = 1;
		gwv_dirty.a = a;
		gwv_dirty.l = gwv_dirty.r = 0;
		gwv_later(gwv_dirty.ms);
		return 0;               /* shown at once */
	}
	if (gwv_dirty.l >= gwv_dirty.r) {
		gwv_dirty.l = l; gwv_dirty.t = t; gwv_dirty.r = r; gwv_dirty.b = b;
	} else {
		if (l < gwv_dirty.l) gwv_dirty.l = l;
		if (t < gwv_dirty.t) gwv_dirty.t = t;
		if (r > gwv_dirty.r) gwv_dirty.r = r;
		if (b > gwv_dirty.b) gwv_dirty.b = b;
	}
	return 1;
}

static void gwv_dirty_drop(void)
{
	gwv_dirty.l = gwv_dirty.r = 0;
}

void gwv_tick(void)
{
	int l = gwv_dirty.l, t = gwv_dirty.t, r = gwv_dirty.r, b = gwv_dirty.b;

	gwv_dirty.armed = 0;
	if (l >= r || gwv_last_of != gwv_dirty.a)
		return;
	gwv_dirty_drop();
	gwv_dirty.armed = 1;
	gwv_later(gwv_dirty.ms);
	gwcore_flush(gwv_dirty.a, l, t, r - l, b - t);
}

static int gwv_flush(int a, int x, int y, int w, int h)
{
	if (x < 0 || y < 0 || w <= 0 || h <= 0 || gwv_collect(a, x, y, w, h))
		return 0;
	return gwcore_flush(a, x, y, w, h) ? GWV_E_FAILED : 0;
}

static void gwv_copy(void *d, const void *s, gw_u32 n)
{
	unsigned char *p = d;
	const unsigned char *q = s;

	while (n--)
		*p++ = *q++;
}

static void gwv_zero(void *d, gw_u32 n)
{
	unsigned char *p = d;

	while (n--)
		*p++ = 0;
}

int gwv_setup(const struct gwvxd_svc *s, int debug)
{
	gwv_later = s->later;
	gwcore_collect = gwv_collect;
	gwvxd_init(s, debug);
	gwcore_set_debug(debug);
	gwos_log("GPUWIN.386: ready\n");
	return 1;
}

/* Windows 3.x and 9x have no Plug and Play for the GPU driver: GPUWIN takes
 * every display controller a ported driver knows */
static void gwv_start(void)
{
	unsigned bus, dev, fn;

	if (gwv_started)
		return;
	gwv_started = 1;
	for (bus = 0; bus < 256; bus++)
		for (dev = 0; dev < 32; dev++)
			for (fn = 0; fn < 8; fn++) {
				gw_u32 id, cls, hdr;

				gwos_pci_read(bus, dev, fn, 0, 4, &id);
				if ((id & 0xffff) == 0xffff || !(id & 0xffff)) {
					if (!fn)
						break;
					continue;
				}
				gwos_pci_read(bus, dev, fn, 8, 4, &cls);
				gwos_pci_read(bus, dev, fn, 0x0e, 1, &hdr);
				if ((cls >> 24) == 3)
					gwvxd_own_add(bus, dev, fn);
				if (!fn && !(hdr & 0x80))
					break;
			}
	gwv_nad = gwcore_init();
}

typedef char gwv_mrec_size[sizeof(struct gwcore_mode) == GWV_MREC ? 1 : -1];

static int gwv_load_modes(int a)
{
	struct gwcore_mode *all;
	int n, i;

	if (gwv_modes_of == a)
		return gwv_nmodes;
	if (!gwv_modes)
		gwv_modes = gwos_alloc(sizeof(*gwv_modes) * GWCORE_MAX_MODES);
	all = gwos_alloc(sizeof(*all) * GWCORE_MAX_MODES);
	if (!gwv_modes || !all) {
		gwos_free(all);
		return 0;
	}
	n = gwcore_modes(a, 0, all, GWCORE_MAX_MODES);
	gwv_nmodes = 0;
	for (i = 0; i < n; i++)
		if (all[i].w >= 640 && all[i].h >= 480 && all[i].bpp >= 8)
			gwv_modes[gwv_nmodes++] = all[i];
	gwos_free(all);
	gwv_modes_of = a;
	return gwv_nmodes;
}

static void gwv_mode_out(GWV_MODE_T *o, const struct gwcore_mode *m)
{
	o->w = m->w;
	o->h = m->h;
	o->bpp = m->bpp;
	o->format = m->format;
	o->hz = m->hz;
	o->hz_x100 = m->hz_x100;
	o->timing = m->timing;
	o->pixclock_khz = m->pixclock_khz;
}

static int gwv_info(int a, GWV_INFO_T *o)
{
	struct gwcore_info gi;

	gi.size = sizeof(gi);
	if (gwcore_info(a, &gi))
		return GWV_E_ADAPTER;
	gwv_zero(o, sizeof(*o));
	o->vendor = gi.vendor;
	o->device = gi.device;
	o->subvendor = gi.subvendor;
	o->subdevice = gi.subdevice;
	o->revision = gi.revision;
	o->bus = gi.bus;
	o->slot = gi.slot;
	o->func = gi.func;
	gwv_copy(o->name, gi.name, sizeof(o->name));
	gwv_copy(o->driver, gi.driver, sizeof(o->driver));
	o->fb_phys = (gw_u32)gi.fb_phys;
	o->fb_phys_hi = (gw_u32)(gi.fb_phys >> 32);
	o->fb_size = gi.fb_size;
	o->caps = gi.caps;
	o->cursor_w = gi.cursor_w;
	o->cursor_h = gi.cursor_h;
	o->edid_len = gi.edid_len;
	gwv_copy(o->edid, gi.edid, sizeof(o->edid));
	o->fb_virt = (gw_u32)(gw_size)gi.fb_virt;
	o->vram_kb = gi.vram_kb;
	o->irq_used = (unsigned short)gi.irq_route;
	return 0;
}

void gwv_api(struct gwv_crs *c, unsigned char *mbox, gw_u32 size)
{
	gw_u16 fn = LO16(c->eax);
	int a = (gw_s16)LO16(c->ebx), r = 0;
	gw_u32 cx = LO16(c->ecx), dx = LO16(c->edx);

	if (fn == GWV_FLUSHR) {
		int x = (gw_s16)LO16(c->ebx), y = (gw_s16)cx, w = (gw_s16)dx, h = (gw_s16)LO16(c->esi);

		if (gwv_nad > 0)
			r = gwv_flush(0, x, y, w, h);
		SET16(c->eax, r);
		return;
	}
	if (fn > GWV_INIT && fn != GWV_LOG && (a < 0 || a >= gwv_nad)) {
		SET16(c->eax, GWV_E_ADAPTER);
		return;
	}
	switch (fn) {
	case GWV_GETVER:
		SET16(c->ebx, GWV_VERSION);
		break;
	case GWV_INIT:
		gwv_start();
		SET16(c->ebx, gwv_nad);
		break;
	case GWV_INFO:
		if (!mbox || size < sizeof(GWV_INFO_T)) {
			r = GWV_E_NOBUF;
			break;
		}
		r = gwv_info(a, (GWV_INFO_T *)mbox);
		break;
	case GWV_MODES: {
		int n = gwv_load_modes(a), i, k = 0;
		GWV_MODE_T *o = (GWV_MODE_T *)mbox;

		if (!mbox) {
			r = GWV_E_NOBUF;
			break;
		}
		for (i = (int)cx; i < n && (gw_u32)(k + 1) * sizeof(GWV_MODE_T) <= size; i++, k++)
			gwv_mode_out(&o[k], &gwv_modes[i]);
		SET16(c->edx, k);
		SET16(c->esi, n);
		break;
	}
	case GWV_SND:           /* mbox: where ES:DI points (GWVXD.ASM) */
		if (!mbox) {
			r = GWV_E_NOBUF;
			break;
		}
		gwsnd_request(a, (GWSND_REQ *)mbox, cx);
		break;
	case GWV_MODESOF: {
		int n = gwv_load_modes(a), i, k = 0;
		GWV_MODE_T *o = (GWV_MODE_T *)mbox;

		if (!mbox) {
			r = GWV_E_NOBUF;
			break;
		}
		for (i = 0; i < n && (gw_u32)(k + 1) * sizeof(GWV_MODE_T) <= size; i++)
			if (gwv_modes[i].w == cx && gwv_modes[i].h == dx)
				gwv_mode_out(&o[k++], &gwv_modes[i]);
		SET16(c->edx, k);
		break;
	}
	case GWV_MODESGET: {
		int n, i, k = 0;
		gw_u32 *o = (gw_u32 *)mbox;

		if (!mbox || size < 4 + GWV_MREC) {
			r = GWV_E_NOBUF;
			break;
		}
		n = cx == 0xffff ? 0 : gwv_load_modes(a);
		o[0] = gwcore_modes_key(a, 0);
		for (i = (int)cx; i < n && 4 + (gw_u32)(k + 1) * GWV_MREC <= size; i++, k++)
			gwv_copy(&o[1 + k * (GWV_MREC / 4)], &gwv_modes[i], GWV_MREC);
		SET16(c->edx, k);
		SET16(c->esi, n);
		break;
	}
	case GWV_MODESPUT: {
		gw_u32 *o = (gw_u32 *)mbox;

		if (!mbox || size < 4 + dx * GWV_MREC || o[0] > GWCORE_MAX_MODES || cx + dx > o[0]) {
			r = GWV_E_NOBUF;
			break;
		}
		if (!gwv_modes)
			gwv_modes = gwos_alloc(sizeof(*gwv_modes) * GWCORE_MAX_MODES);
		if (!gwv_modes) {
			r = GWV_E_FAILED;
			break;
		}
		gwv_modes_of = -1;
		gwv_copy(&gwv_modes[cx], &o[1], dx * GWV_MREC);
		if (cx + dx == o[0]) {
			gwv_nmodes = (int)o[0];
			gwv_modes_of = a;
		}
		break;
	}
	case GWV_SETMODE: {
		GWV_SETMODE_T req;
		GWV_CUR_T *o = (GWV_CUR_T *)mbox;
		struct gwcore_cur cur;

		if (!mbox || size < sizeof(GWV_CUR_T)) {
			r = GWV_E_NOBUF;
			break;
		}
		gwv_copy(&req, mbox, sizeof(req));
		if (gwcore_set_mode(a, req.w, req.h, req.bpp, req.hz, &cur)) {
			r = GWV_E_FAILED;
			break;
		}
		gwv_last = req;
		gwv_last_of = a;
		gwv_dirty_drop();
		gwv_dirty.ms = cur.mode.hz > 30 ? 1000 / cur.mode.hz : 16;
		gwv_mode_out(&o->mode, &cur.mode);
		o->pitch = cur.pitch;
		o->offset = cur.offset;
		o->red_mask = cur.red_mask;
		o->green_mask = cur.green_mask;
		o->blue_mask = cur.blue_mask;
		break;
	}
	case GWV_DISPLAYS: {
		static struct gwcore_display d[8];
		GWV_DISPLAY_T *o = (GWV_DISPLAY_T *)mbox;
		int n;

		if (!mbox || size < sizeof(*o)) {
			r = GWV_E_NOBUF;
			break;
		}
		n = gwcore_displays(a, d, 8);
		if (n < 0)
			n = 0;
		SET16(c->edx, n);
		SET16(c->esi, gwv_layout);
		if ((int)cx >= n) {
			r = GWV_E_FAILED;
			break;
		}
		gwv_copy(o->connector, d[cx].connector, sizeof(o->connector));
		o->on = d[cx].on;
		o->x = d[cx].x;
		o->y = d[cx].y;
		o->w = d[cx].w;
		o->h = d[cx].h;
		o->hz_x100 = d[cx].hz_x100;
		o->width_mm = d[cx].width_mm;
		o->height_mm = d[cx].height_mm;
		o->edid_len = d[cx].edid_len;
		gwv_copy(o->edid, d[cx].edid, sizeof(o->edid));
		break;
	}
	case GWV_LAYOUT:
		if (gwcore_set_layout(a, (int)(cx & 0xff), (int)(cx >> 8 & 0x7f))) {
			r = GWV_E_FAILED;
			break;
		}
		gwv_layout = cx & 0x7fff;
		if (gwv_last_of == a && !(cx & 0x8000)) {     /* bit 15: another size follows */
			struct gwcore_cur cur;

			if (!gwcore_set_mode(a, gwv_last.w, gwv_last.h, gwv_last.bpp, gwv_last.hz, &cur))
				gwcore_flush(a, 0, 0, gwv_last.w, gwv_last.h);
		}
		break;
	case GWV_RESTORE:
		gwv_last_of = -1;
		gwv_dirty_drop();
		r = gwcore_restore(a) ? GWV_E_FAILED : 0;
		break;
	case GWV_PALETTE:
		if (!mbox || dx * 3 > size) {
			r = GWV_E_NOBUF;
			break;
		}
		r = gwcore_set_palette(a, cx, dx, mbox) ? GWV_E_FAILED : 0;
		break;
	case GWV_GAMMA:
		if (!mbox || size < 768) {
			r = GWV_E_NOBUF;
			break;
		}
		r = gwcore_set_gamma(a, mbox) ? GWV_E_FAILED : 0;
		break;
	case GWV_FILL: {
		const GWV_FILL_T *f = (const GWV_FILL_T *)mbox;
		gw_u32 i;

		if (!mbox || cx * sizeof(*f) > size) {
			r = GWV_E_NOBUF;
			break;
		}
		for (i = 0; i < cx && !r; i++)
			r = gwcore_fill(a, f[i].x, f[i].y, f[i].w, f[i].h, f[i].color, 13) ? GWV_E_FAILED : 0;
		gwcore_sync(a);         /* the DIB engine draws on the CPU next */
		break;
	}
	case GWV_COPY: {
		const GWV_COPY_T *p = (const GWV_COPY_T *)mbox;
		gw_u32 i;

		if (!mbox || cx * sizeof(*p) > size) {
			r = GWV_E_NOBUF;
			break;
		}
		for (i = 0; i < cx && !r; i++)
			r = gwcore_copy(a, p[i].dx, p[i].dy, p[i].sx, p[i].sy, p[i].w, p[i].h) ? GWV_E_FAILED : 0;
		gwcore_sync(a);
		break;
	}
	case GWV_MONO: {
		const GWV_MONO_T *m = (const GWV_MONO_T *)mbox;

		if (!mbox || size < sizeof(*m) || m->h < 0 || m->w < 0 ||
		    size - sizeof(*m) < (gw_u32)m->stride * m->h) {
			r = GWV_E_NOBUF;
			break;
		}
		r = gwcore_mono(a, m->x, m->y, m->w, m->h, (const unsigned char *)(m + 1), m->stride, m->fg, m->bg) ?
		    GWV_E_FAILED : 0;
		gwcore_sync(a);
		break;
	}
	case GWV_SYNC:
		gwcore_sync(a);
		break;
	case GWV_CURSOR: {
		const GWV_CURSOR_T *cu = (const GWV_CURSOR_T *)mbox;
		gw_u32 plane;

		if (!mbox || size < sizeof(*cu)) {
			r = GWV_E_NOBUF;
			break;
		}
		plane = (gw_u32)(cu->w + 7) / 8 * cu->h;
		if (size - sizeof(*cu) < 2 * plane) {
			r = GWV_E_NOBUF;
			break;
		}
		r = gwcore_cursor_shape(a, cu->w, cu->h, 0, 0, (const unsigned char *)(cu + 1),
					(const unsigned char *)(cu + 1) + plane) ? GWV_E_FAILED : 0;
		break;
	}
	case GWV_CURMOVE:
		gwcore_cursor_move(a, (gw_s16)cx, (gw_s16)dx);
		break;
	case GWV_CURSHOW:
		gwcore_cursor_show(a, cx != 0);
		break;
	case GWV_PAN:
		r = gwcore_pan(a, cx, dx) ? GWV_E_FAILED : 0;
		break;
	case GWV_BLANK:
		r = gwcore_blank(a, cx) ? GWV_E_FAILED : 0;
		break;
	case GWV_FLUSH: {
		const GWV_COPY_T *p = (const GWV_COPY_T *)mbox;

		if (!mbox || size < sizeof(*p)) {
			r = GWV_E_NOBUF;
			break;
		}
		r = gwv_flush(a, p->dx, p->dy, p->w, p->h);
		break;
	}
	case GWV_LOG:
		if (mbox && size) {
			mbox[size - 1] = 0;
			gwos_log((const char *)mbox);
		}
		break;
	default:
		r = GWV_E_FUNC;
		break;
	}
	SET16(c->eax, r);
}
