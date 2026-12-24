/*
 * GPUWIN core (GWHW) on ported Linux fbdev drivers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include "GWCORE.H"
#include "GWNAMES.H"
#include "GWKMS.H"
#include "GWDRM.H"
#include "GWMODE.H"
#include "GWGLUE.H"

/* module_init tables: ELF builds use the linker's __start/__stop symbols,
 * PE builds sort ".lkpi_in$a/$b/$c" input sections (see LKPI.H) */
#ifdef _WIN32
static const struct lkpi_initcall gw_init_first __used LKPI_INITCALL_ALIGN __section(".lkpi_in$a") = { NULL, NULL, NULL };
static const struct lkpi_initcall gw_init_last __used LKPI_INITCALL_ALIGN __section(".lkpi_in$c") = { NULL, NULL, NULL };
#define GW_INIT_BEGIN (&gw_init_first + 1)
#define GW_INIT_END (&gw_init_last)
#else
extern const struct lkpi_initcall __start_lkpi_init[], __stop_lkpi_init[];
#define GW_INIT_BEGIN __start_lkpi_init
#define GW_INIT_END __stop_lkpi_init
#endif

#define GW_MAX_GLUES 32

static const struct gw_glue *gw_glues[GW_MAX_GLUES];
static int gw_nglues;

void gwcore_glue_register(const struct gw_glue *g)
{
	if (gw_nglues < GW_MAX_GLUES)
		gw_glues[gw_nglues++] = g;
}

const struct gw_glue *gwcore_glue_find(const char *driver)
{
	int j;

	for (j = 0; j < gw_nglues; j++)
		if (driver && !strcmp(driver, gw_glues[j]->driver))
			return gw_glues[j];
	return NULL;
}

/* nonzero: the driver is not to probe this device (another driver
 * GPUWIN builds takes it) */
static int gw_probe_hook(struct pci_dev *pd, struct pci_driver *drv)
{
	int j;

	for (j = 0; j < gw_nglues; j++) {
		if (strcmp(drv->name, gw_glues[j]->driver))
			continue;
		if (gw_glues[j]->accept && !gw_glues[j]->accept(pd))
			return -ENODEV;
		if (gw_glues[j]->save)
			gw_glues[j]->save(pd);
	}
	return 0;
}

#define GW_MAX_ADAPTERS 8

struct gw_adapter {
	struct fb_info *info;
	const struct gw_glue *glue;
	struct gwcore_mode mode;
	u32 saved_pal[16];
	int cursor_on;
	int opened;             /* fb_open done (drivers that save the firmware state there) */
	int layout, only;       /* the user's choice (GW_LAYOUT_*), and which monitor for _ONLY */
	int shown;              /* the layout of the mode that is set */
	int in_text;            /* the glue's restore ran last */
	int vga_had_it;         /* the video BIOS may have set a mode since the driver did */
};

/* fbdev drivers save the state the firmware left when they are first
 * opened (rivafb, nvidiafb, ...) and put it back on the last release;
 * GPUWIN opens an adapter before it sets a mode and releases it to
 * return to VGA text */
static void gw_open(struct gw_adapter *ad)
{
	if (!ad->opened && ad->info->fbops->fb_open && ad->info->fbops->fb_open(ad->info, 0) == 0)
		ad->opened = 1;
}

static struct gw_adapter gw_ad[GW_MAX_ADAPTERS];
static int gw_nad;

static struct gw_adapter *gw_get(int a)
{
	return a >= 0 && a < gw_nad ? &gw_ad[a] : NULL;
}

static int gw_started;

int gwcore_init(void)
{
	const struct lkpi_initcall *ic;
	int i, j, k;

	if (!gw_started) {
		gw_started = 1;
		lkpi_pci_probe_hook = gw_probe_hook;
		/* glue first ("@" names), then the drivers */
		for (ic = GW_INIT_BEGIN; ic < GW_INIT_END; ic++)
			if (ic->init && ic->name && ic->name[0] == '@')
				ic->init();
		for (ic = GW_INIT_BEGIN; ic < GW_INIT_END; ic++)
			if (ic->init && !(ic->name && ic->name[0] == '@'))
				ic->init();
		lkpi_sched_drain();     /* the work the probes queued */
	} else {
		lkpi_pci_rescan();
	}
	for (i = 0; i < 8 && gw_nad < GW_MAX_ADAPTERS; i++) {
		struct fb_info *info = lkpi_fb_get(i);
		struct gw_adapter *ad;

		if (!info)
			continue;
		for (k = 0; k < gw_nad && gw_ad[k].info != info; k++)
			;
		if (k < gw_nad)
			continue;   /* adapter numbers stay as they are */
		ad = &gw_ad[gw_nad++];
		memset(ad, 0, sizeof(*ad));
		ad->info = info;
		ad->vga_had_it = 1;
		info->var.accel_flags = FB_ACCELF_TEXT;
		for (j = 0; j < gw_nglues; j++)
			if (info->device && info->device->driver &&
			    !strcmp(info->device->driver->name, gw_glues[j]->driver))
				ad->glue = gw_glues[j];
		if (ad->glue && ad->glue->attach) {
			ad->glue->attach(info);
			if (gwcore_kms && gwcore_kms->is_kms(info))
				gwkms_update_accel(info);       /* what attach set up (i915: the aperture) */
		}
		gw_open(ad);
	}
	return gw_nad;
}

void gwcore_exit(void)
{
	const struct lkpi_initcall *ic;

	for (ic = GW_INIT_BEGIN; ic < GW_INIT_END; ic++)
		if (ic->exit)
			ic->exit();
	gw_nad = 0;
	gw_nglues = 0;
	gw_started = 0;
}

int gwcore_count(void)
{
	return gw_nad;
}

int gwcore_find(unsigned bus, unsigned slot, unsigned func)
{
	int i;

	for (i = 0; i < gw_nad; i++) {
		struct pci_dev *pd = gw_ad[i].info->device ? to_pci_dev(gw_ad[i].info->device) : NULL;

		if (pd && pd->bus->number == bus && pd->devfn == PCI_DEVFN(slot, func))
			return i;
	}
	return -1;
}

const struct gw_kms_ops *gwcore_kms;
int (*gwcore_collect)(int adapter, unsigned x, unsigned y, unsigned w, unsigned h);

int gwcore_offer(struct fb_info *info, unsigned x, unsigned y, unsigned w, unsigned h)
{
	int i;

	for (i = 0; i < GW_MAX_ADAPTERS; i++)
		if (gw_ad[i].info == info)
			return gwcore_collect(i, x, y, w, h);
	return 0;
}

/*
 * The service: the OS runs it, with the core locked, when a device's interrupt route
 * kicked it and every poll period (GWOS.H, gwos_service_*). The handlers run, then the
 * work they queued and the timers that are due.
 */
void gwcore_service(void)
{
	lkpi_sched_drain();     /* yields: due timers, interrupt handlers, queued work */
}

/* the front end's debug level: 2 and more add the DRM debug output */
void gwcore_set_debug(int level)
{
	lkpi_debug = level;
}

/* the OS can no longer deliver interrupts by this route (GW_IRQ_*): they are polled */
void gwcore_irq_lost(int route)
{
	lkpi_irq_route_lost(route);
}

/* the adapter's name as its maker sells it (GWNAMES.H); without one, the
 * driver's label */
static void gw_adapter_name(struct gwcore_info *gi, const char *label)
{
	unsigned int i;

	for (i = 0; i < gw_names_n; i++) {
		const struct gw_name *n = &gw_names[i];

		if (n->vendor == gi->vendor && n->device == gi->device && (n->rev < 0 || n->rev == (short)gi->revision)) {
			strscpy(gi->name, gw_names_text + n->text, sizeof(gi->name));
			return;
		}
	}
	strscpy(gi->name, label, sizeof(gi->name));
	if (!strncmp(gi->name, "ATY ", 4))
		gi->name[2] = 'I';      /* fbdev's label for ATI */
}

int gwcore_info(int a, struct gwcore_info *gi)
{
	int cw = 0, ch = 0;
	struct gw_adapter *ad = gw_get(a);
	struct fb_info *info;
	unsigned int sz = gi->size;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	info = ad->info;
	memset(gi, 0, sizeof(*gi));
	gi->size = sz;
	if (info->device) {
		struct pci_dev *pd = to_pci_dev(info->device);

		gi->vendor = pd->vendor;
		gi->device = pd->device;
		gi->subvendor = pd->subsystem_vendor;
		gi->subdevice = pd->subsystem_device;
		gi->revision = pd->revision;
		gi->bus = pd->bus->number;
		gi->slot = PCI_SLOT(pd->devfn);
		gi->func = PCI_FUNC(pd->devfn);
		gi->irq_route = lkpi_irq_route_of(gi->bus, gi->slot, gi->func);
		if (pd->driver)
			strscpy(gi->driver, pd->driver->name, sizeof(gi->driver));
	}
	gw_adapter_name(gi, info->fix.id);
	gi->fb_phys = info->fix.smem_start;
	gi->fb_size = info->fix.smem_len;
	gi->mmio_phys = info->fix.mmio_start;
	gi->mmio_size = info->fix.mmio_len;
	/* drawing the GPU does; drivers that draw with the CPU (cfb, i740fb)
	 * leave it to the front-end, which draws in its own memory as fast */
	if (!(info->flags & FBINFO_HWACCEL_DISABLED)) {
		if (info->fbops->fb_fillrect && (info->flags & FBINFO_HWACCEL_FILLRECT))
			gi->caps |= GW_CAP_FILL;
		if (info->fbops->fb_copyarea && (info->flags & FBINFO_HWACCEL_COPYAREA))
			gi->caps |= GW_CAP_COPY;
		if (info->fbops->fb_imageblit && (info->flags & FBINFO_HWACCEL_IMAGEBLIT)) {
			gi->caps |= GW_CAP_MONO;
			if (ad->glue && ad->glue->mono_trans)
				gi->caps |= GW_CAP_MONO_TRANS;
		}
	}
	if (info->fbops->fb_cursor && ad->glue && ad->glue->cursor_shape) {
		gi->caps |= GW_CAP_CURSOR | (ad->glue->cursor_noinv ? GW_CAP_CURSOR_NOINV : 0);
		gi->cursor_w = ad->glue->cursor_w;
		gi->cursor_h = ad->glue->cursor_h;
	} else if (gwkms_cursor_size(info, &cw, &ch)) {
		gi->caps |= GW_CAP_CURSOR | GW_CAP_CURSOR_NOINV;   /* a DRM driver's cursor plane (ARGB) */
		gi->cursor_w = cw;
		gi->cursor_h = ch;
	}
	if (info->fbops->fb_pan_display)
		gi->caps |= GW_CAP_PAN;
	if (info->fbops->fb_blank)
		gi->caps |= GW_CAP_BLANK;
	if (info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		gi->caps |= GW_CAP_DIRECTLUT;
	if (info->fix.visual == FB_VISUAL_DIRECTCOLOR || (ad->glue && ad->glue->ramp))
		gi->caps |= GW_CAP_GAMMA;
	{
		int n;
		const u8 *e = lkpi_fb_edid(info, &n);

		if (n > (int)sizeof(gi->edid))
			n = sizeof(gi->edid);
		if (e && n) {
			memcpy(gi->edid, e, n);
			gi->edid_len = n;
		}
	}
	gi->fb_virt = (void *)info->screen_base;
	if (gwcore_kms && gwcore_kms->is_kms(info)) {
		if (gwcore_kms->needs_flush(info))
			gi->caps |= GW_CAP_FLUSH;
		gi->vram_kb = gwcore_kms->vram_kb(info);
		if (!gwcore_kms->gamma(info, NULL))
			gi->caps |= GW_CAP_GAMMA;
	} else if (gi->vendor != 0x8086 || !strcmp(gi->driver, "i740fb")) {
		gi->vram_kb = gi->fb_size >> 10;        /* (Intel's chipsets draw in system memory) */
	}
	return 0;
}

static unsigned char gw_format(unsigned bpp)
{
	switch (bpp) {
	case 8: return GW_FMT_P8;
	case 15: return GW_FMT_RGB555;
	case 16: return GW_FMT_RGB565;
	case 24: return GW_FMT_RGB888;
	}
	return GW_FMT_XRGB8888;
}

static unsigned int gw_fnv(unsigned int h, const void *p, unsigned int n)
{
	const unsigned char *b = p;

	while (n--)
		h = (h ^ *b++) * 16777619u;
	return h;
}

unsigned int gwcore_modes_key(int a, int all_rates)
{
	static const char build[] = __DATE__ " " __TIME__;
	struct gw_adapter *ad;
	const struct fb_monspecs *m;
	unsigned int h = 2166136261u, i, v[4];

	lkpi_sched_drain();
	ad = gw_get(a);
	if (!ad)
		return 0;
	m = &ad->info->monspecs;
	h = gw_fnv(h, build, sizeof(build));
	h = gw_fnv(h, ad->info->fix.id, sizeof(ad->info->fix.id));
	v[0] = ad->info->fix.smem_len;
	v[1] = all_rates;
	v[2] = ad->glue && ad->glue->max_pixclock_khz ? ad->glue->max_pixclock_khz(ad->info) : 0;
	v[3] = m->modedb_len;
	h = gw_fnv(h, v, sizeof(v));
	h = gw_fnv(h, m->manufacturer, sizeof(m->manufacturer));
	h = gw_fnv(h, m->monitor, sizeof(m->monitor));
	h = gw_fnv(h, m->serial_no, sizeof(m->serial_no));
	v[0] = m->hfmin;
	v[1] = m->hfmax;
	v[2] = m->vfmin | (unsigned int)m->vfmax << 16;
	v[3] = m->dclkmax;
	h = gw_fnv(h, v, sizeof(v));
	for (i = 0; m->modedb && i < m->modedb_len; i++) {
		v[0] = m->modedb[i].xres;
		v[1] = m->modedb[i].yres;
		v[2] = m->modedb[i].refresh;
		v[3] = m->modedb[i].pixclock;
		h = gw_fnv(h, v, sizeof(v));
	}
	if (gwcore_kms && gwcore_kms->is_kms(ad->info) && gwcore_kms->displays_key)
		h = gwcore_kms->displays_key(ad->info, h);
	return h ? h : 1;
}

static int gw_use_layout(struct gw_adapter *ad, int layout, int which)
{
	if (gwcore_kms && gwcore_kms->set_layout && gwcore_kms->is_kms(ad->info))
		return gwcore_kms->set_layout(ad->info, layout, which);
	return layout == GW_LAYOUT_SAME || (layout == GW_LAYOUT_ONLY && !which) ? 0 : -ENODEV;
}

/* how many monitors are connected */
static int gw_monitors(struct gw_adapter *ad)
{
	static struct gwcore_display d[8];

	return gwcore_kms && gwcore_kms->displays && gwcore_kms->is_kms(ad->info) ? gwcore_kms->displays(ad->info, d, 8) : 1;
}

/* a mode in the layout its size needs, the user's choice first */
static int gw_set_in_layout(struct gw_adapter *ad, unsigned w, unsigned h, unsigned bpp, unsigned hz)
{
	int order[4], n = 0, i, r = -EINVAL;

	order[n++] = ad->layout;
	if (ad->layout != GW_LAYOUT_ONLY && gw_monitors(ad) > 1)
		for (i = GW_LAYOUT_SAME; i <= GW_LAYOUT_BELOW; i++)
			if (i != ad->layout)
				order[n++] = i;
	for (i = 0; i < n; i++) {
		int m = gw_monitors(ad);

		/* a desktop of 800x600 is not made of two halves: the same on every monitor */
		if (n > 1 && ((order[i] == GW_LAYOUT_RIGHT && w / m < 640) || (order[i] == GW_LAYOUT_BELOW && h / m < 480)))
			continue;
		r = gw_use_layout(ad, order[i], ad->only);
		if (!r)
			r = gw_mode_set(ad->info, w, h, bpp, hz);
		if (!r) {
			ad->shown = order[i];
			return 0;
		}
	}
	gw_use_layout(ad, ad->shown, ad->only);
	return r;
}

int gwcore_modes(int a, int all_rates, struct gwcore_mode *out, int max)
{
	static struct gw_mode tmp[GWCORE_MAX_MODES];
	struct gw_adapter *ad = gw_get(a);
	struct gw_limits lim;
	int n, i, n1, n2, multi;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	gw_mode_limits(ad->info, all_rates, &lim);
	if (ad->glue && ad->glue->max_pixclock_khz) {
		unsigned int m = ad->glue->max_pixclock_khz(ad->info);

		if (m && (!lim.dclkmax || m < lim.dclkmax))
			lim.dclkmax = m;
	}
	max = min(max, GWCORE_MAX_MODES);
	gw_use_layout(ad, ad->layout == GW_LAYOUT_ONLY ? GW_LAYOUT_ONLY : GW_LAYOUT_SAME, ad->only);
	multi = ad->layout != GW_LAYOUT_ONLY && gw_monitors(ad) > 1;
	n = gw_mode_list(ad->info, &lim, tmp, multi && max > 3000 ? max - 1500 : max);
	n1 = n2 = n;
	if (n > 0 && multi) {
		int k;

		/* the sizes of a desktop over all of them, side by side first */
		if (!gw_use_layout(ad, GW_LAYOUT_RIGHT, 0) && (k = gw_mode_list(ad->info, &lim, tmp + n, max - n)) > 0)
			n += k;
		n2 = n;
		if (!gw_use_layout(ad, GW_LAYOUT_BELOW, 0) && (k = gw_mode_list(ad->info, &lim, tmp + n, max - n)) > 0)
			n += k;
	}
	gw_use_layout(ad, ad->shown, ad->only);
	for (i = 0; i < n; i++) {
		out[i].layout = i < n1 ? GW_LAYOUT_SAME : i < n2 ? GW_LAYOUT_RIGHT : GW_LAYOUT_BELOW;
		out[i].w = tmp[i].w;
		out[i].h = tmp[i].h;
		out[i].bpp = tmp[i].bpp;
		out[i].format = gw_format(tmp[i].bpp);
		out[i].hz = tmp[i].hz;
		out[i].hz_x100 = tmp[i].hz_x100;
		out[i].timing = tmp[i].timing;
		out[i].pixclock_khz = tmp[i].pixclock_khz;
	}
	return n;
}

static void gw_identity_lut(struct fb_info *info)
{
	int i;

	unsigned rl = info->var.red.length, gl = info->var.green.length, bl = info->var.blue.length;
	unsigned rm, gm, bm, n;

	if (info->fix.visual != FB_VISUAL_DIRECTCOLOR || !info->fbops->fb_setcolreg)
		return;
	if (!rl || !gl || !bl || rl > 8 || gl > 8 || bl > 8)
		return;
	/* entry i of each channel maps the component value i (of its own
	 * width) to the full range, as fbdev's default direct-colour map */
	rm = (1u << rl) - 1;
	gm = (1u << gl) - 1;
	bm = (1u << bl) - 1;
	n = max(rm, max(gm, bm)) + 1;
	for (i = 0; i < (int)n; i++)
		info->fbops->fb_setcolreg(i, min((unsigned)i, rm) * 0xffffu / rm, min((unsigned)i, gm) * 0xffffu / gm,
					  min((unsigned)i, bm) * 0xffffu / bm, 0, info);
}

int gwcore_get_mode(int a, struct gwcore_cur *cur)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_info *info;
	unsigned int bpp;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	info = ad->info;
	bpp = info->var.bits_per_pixel;
	if (bpp == 16 && info->var.green.length == 5)
		bpp = 15;
	memset(cur, 0, sizeof(*cur));
	cur->mode = ad->mode;
	cur->mode.w = info->var.xres;
	cur->mode.h = info->var.yres;
	if (gwcore_kms && gwcore_kms->span && gwcore_kms->is_kms(info)) {
		unsigned int nx, ny;

		gwcore_kms->span(info, &nx, &ny);
		cur->mode.w *= nx;
		cur->mode.h *= ny;
	}
	cur->mode.bpp = bpp;
	cur->mode.format = gw_format(bpp);
	cur->mode.hz_x100 = gw_mode_refresh_x100(&info->var);
	cur->mode.pixclock_khz = info->var.pixclock ? 1000000000u / info->var.pixclock : 0;
	cur->pitch = info->fix.line_length;
	cur->offset = info->var.yoffset * info->fix.line_length +
		      info->var.xoffset * DIV_ROUND_UP(info->var.bits_per_pixel, 8);
	if (bpp > 8) {
		cur->red_mask = ((1u << info->var.red.length) - 1) << info->var.red.offset;
		cur->green_mask = ((1u << info->var.green.length) - 1) << info->var.green.offset;
		cur->blue_mask = ((1u << info->var.blue.length) - 1) << info->var.blue.offset;
	}
	return 0;
}

int gwcore_displays(int a, struct gwcore_display *out, int max)
{
	struct gw_adapter *ad = gw_get(a);
	struct gwcore_info in;
	struct gwcore_cur c;

	lkpi_sched_drain();
	if (!ad)
		return -ENODEV;
	if (max < 1)
		return -EINVAL;
	if (gwcore_kms && gwcore_kms->displays && gwcore_kms->is_kms(ad->info))
		return gwcore_kms->displays(ad->info, out, max);
	memset(out, 0, sizeof(*out));           /* an fbdev driver shows one picture on all its outputs */
	memset(&in, 0, sizeof(in));
	in.size = sizeof(in);
	if (!gwcore_info(a, &in) && in.edid_len) {
		out->edid_len = min_t(unsigned int, in.edid_len, sizeof(out->edid));
		memcpy(out->edid, in.edid, out->edid_len);
	}
	if (!gwcore_get_mode(a, &c)) {
		out->on = 1;
		out->w = c.mode.w;
		out->h = c.mode.h;
		out->hz_x100 = c.mode.hz_x100;
	}
	return 1;
}

int gwcore_set_layout(int a, int layout, int which)
{
	struct gw_adapter *ad = gw_get(a);
	int r;

	lkpi_sched_drain();
	if (!ad)
		return -ENODEV;
	r = gw_use_layout(ad, layout, which);
	if (!r) {
		ad->layout = ad->shown = layout;
		ad->only = which;
	}
	return r;
}

int gwcore_set_mode(int a, unsigned w, unsigned h, unsigned bpp, unsigned hz, struct gwcore_cur *cur)
{
	struct gw_adapter *ad = gw_get(a);
	int r;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	gw_open(ad);
	if (ad->in_text && ad->glue && ad->glue->leave_text)
		ad->glue->leave_text(ad->info);
	ad->in_text = 0;
	ad->info->var.accel_flags = FB_ACCELF_TEXT;
	/* DRM programs only what differs from its last commit: after a mode set
	 * of the video BIOS (text, a boot screen) that must be everything */
	if (ad->vga_had_it && gwcore_kms && gwcore_kms->is_kms(ad->info) && gwcore_kms->off)
		gwcore_kms->off(ad->info);
	ad->vga_had_it = 0;
	r = gw_set_in_layout(ad, w, h, bpp, hz);
	if (r)
		return r;
	if (ad->info->fbops->fb_blank)
		fb_blank(ad->info, FB_BLANK_UNBLANK);
	gw_identity_lut(ad->info);
	ad->mode.hz = hz;
	return cur ? gwcore_get_mode(a, cur) : 0;
}

int gwcore_restore(int a)
{
	struct gw_adapter *ad = gw_get(a);

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	if (ad->cursor_on)
		gwcore_cursor_show(a, 0);
	gwcore_sync(a);
	ad->vga_had_it = 1;
	/* the state the firmware left: the glue's, or the driver's own on its
	 * last release; without either the front-end calls the video BIOS
	 * (mode 3) itself */
	if (ad->glue && ad->glue->restore) {
		int r = ad->glue->restore(ad->info);

		ad->in_text = r == 0;
		return r;
	}
	if (ad->opened && ad->info->fbops->fb_release) {
		ad->opened = 0;
		return ad->info->fbops->fb_release(ad->info, 0);
	}
	return -EOPNOTSUPP;
}

int gwcore_set_palette(int a, unsigned first, unsigned count, const unsigned char *rgb)
{
	struct gw_adapter *ad = gw_get(a);
	unsigned int i;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad || (!ad->info->fbops->fb_setcolreg && !ad->info->fbops->fb_setcmap))
		return -ENODEV;
	/* as fb_set_cmap: the driver's fb_setcmap loads the whole range at once
	 * (GWKMS: the CRTCs' LUT), else entry by entry */
	if (ad->info->fbops->fb_setcmap && count <= 256) {
		static u16 r[256], g[256], b[256];
		struct fb_cmap cmap = { .start = first, .len = count, .red = r, .green = g, .blue = b };

		for (i = 0; i < count; i++) {
			r[i] = rgb[i * 3] * 0x101;
			g[i] = rgb[i * 3 + 1] * 0x101;
			b[i] = rgb[i * 3 + 2] * 0x101;
		}
		return ad->info->fbops->fb_setcmap(&cmap, ad->info);
	}
	for (i = 0; i < count; i++)
		ad->info->fbops->fb_setcolreg(first + i, rgb[i * 3] * 0x101, rgb[i * 3 + 1] * 0x101,
					      rgb[i * 3 + 2] * 0x101, 0, ad->info);
	return 0;
}

/* the brightness ramp of a mode with more than 256 colours: R, G, B for each of
 * 256 levels. A driver's fb_setcmap (GWKMS: the CRTCs' LUT) takes all of them;
 * fb_setcolreg counts in levels of the pixel format (5 or 6 bits a channel) */
int gwcore_set_gamma(int a, const unsigned char *rgb)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_var_screeninfo *v;
	unsigned int i, n;

	if (!ad || ad->info->var.bits_per_pixel <= 8)
		return -EINVAL;
	if (gwcore_kms && gwcore_kms->is_kms(ad->info)) {
		lkpi_sched_drain();
		return gwcore_kms->gamma(ad->info, rgb);
	}
	if (ad->info->fix.visual != FB_VISUAL_DIRECTCOLOR)
		return -ENODEV;                 /* no palette behind these modes */
	if (ad->info->fbops->fb_setcmap)
		return gwcore_set_palette(a, 0, 256, rgb);
	if (!ad->info->fbops->fb_setcolreg)
		return -ENODEV;
	lkpi_sched_drain();
	v = &ad->info->var;
	n = 1u << (v->green.length ? v->green.length : 8);
	for (i = 0; i < n && i < 256; i++) {
		unsigned int nr = 1u << (v->red.length ? v->red.length : 8);
		unsigned int nb = 1u << (v->blue.length ? v->blue.length : 8);
		unsigned int r = (i < nr ? i : nr - 1) * 255 / (nr - 1);
		unsigned int g = i * 255 / (n - 1);
		unsigned int b = (i < nb ? i : nb - 1) * 255 / (nb - 1);

		ad->info->fbops->fb_setcolreg(i, rgb[r * 3] * 0x101, rgb[g * 3 + 1] * 0x101, rgb[b * 3 + 2] * 0x101,
					      0, ad->info);
	}
	return 0;
}

int gwcore_pan(int a, unsigned x, unsigned y)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_var_screeninfo var;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	var = ad->info->var;
	var.xoffset = x;
	var.yoffset = y;
	return fb_pan_display(ad->info, &var);
}

int gwcore_blank(int a, int level)
{
	lkpi_sched_drain();     /* work earlier calls queued runs first */
	static const int map[4] = { FB_BLANK_UNBLANK, FB_BLANK_VSYNC_SUSPEND, FB_BLANK_HSYNC_SUSPEND,
				    FB_BLANK_POWERDOWN };
	struct gw_adapter *ad = gw_get(a);

	if (!ad || level < 0 || level > 3)
		return -EINVAL;
	return fb_blank(ad->info, map[level]);
}

/* fbdev takes colours as pseudo-palette indices in true- and direct-colour
 * modes: two spare entries carry the requested pixel values */
static u32 gw_color(struct gw_adapter *ad, int slot, u32 pixel)
{
	struct fb_info *info = ad->info;

	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR) {
		u32 *pal = info->pseudo_palette;

		ad->saved_pal[slot] = pal[14 + slot];
		pal[14 + slot] = pixel;
		return 14 + slot;
	}
	return pixel;
}

static void gw_color_done(struct gw_adapter *ad, int slots)
{
	struct fb_info *info = ad->info;
	int i;

	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		for (i = 0; i < slots; i++)
			((u32 *)info->pseudo_palette)[14 + i] = ad->saved_pal[i];
}

#define GW_R2_COPYPEN 13

int gwcore_fill(int a, int x, int y, int w, int h, unsigned int color, int rop2)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_fillrect r;

	if (!ad || !ad->info->fbops->fb_fillrect || w <= 0 || h <= 0)
		return -EINVAL;
	r.dx = x;
	r.dy = y;
	r.width = w;
	r.height = h;
	/* fbdev drivers only promise ROP_COPY fills; other ROPs are drawn by
	 * the front-end on the CPU */
	if (rop2 != GW_R2_COPYPEN)
		return -EINVAL;
	r.rop = ROP_COPY;
	r.color = gw_color(ad, 0, color);
	ad->info->fbops->fb_fillrect(ad->info, &r);
	gw_color_done(ad, 1);
	return 0;
}

int gwcore_copy(int a, int dx, int dy, int sx, int sy, int w, int h)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_copyarea c;

	if (!ad || !ad->info->fbops->fb_copyarea || w <= 0 || h <= 0)
		return -EINVAL;
	c.dx = dx;
	c.dy = dy;
	c.sx = sx;
	c.sy = sy;
	c.width = w;
	c.height = h;
	ad->info->fbops->fb_copyarea(ad->info, &c);
	return 0;
}

int gwcore_mono(int a, int x, int y, int w, int h, const unsigned char *bits, int stride,
		unsigned int fg, unsigned int bg)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_image img;
	u8 *tmp = NULL;
	int bytes = (w + 7) / 8, bpr, align, i;

	if (!ad || !ad->info->fbops->fb_imageblit || w <= 0 || h <= 0)
		return -EINVAL;
	/* rows as the driver wants them (pixmap.scan_align, rivafb: 4) */
	align = ad->info->pixmap.scan_align > 1 ? ad->info->pixmap.scan_align : 1;
	bpr = (bytes + align - 1) / align * align;
	if (stride != bpr || ((unsigned long)bits & 3)) {
		tmp = kzalloc(bpr * h + 4, GFP_KERNEL);
		if (!tmp)
			return -ENOMEM;
		for (i = 0; i < h; i++)
			memcpy(tmp + i * bpr, bits + i * stride, bytes);
		bits = tmp;
	}
	memset(&img, 0, sizeof(img));
	img.dx = x;
	img.dy = y;
	img.width = w;
	img.height = h;
	img.depth = 1;
	img.data = (const char *)bits;
	img.fg_color = gw_color(ad, 0, fg);
	if (bg == GW_MONO_TRANSPARENT) {
		int r = ad->glue && ad->glue->mono_trans ? ad->glue->mono_trans(ad->info, &img) : -EOPNOTSUPP;

		gw_color_done(ad, 1);
		kfree(tmp);
		return r;
	}
	img.bg_color = gw_color(ad, 1, bg);
	ad->info->fbops->fb_imageblit(ad->info, &img);
	gw_color_done(ad, 2);
	kfree(tmp);
	return 0;
}

int gwcore_sync(int a)
{
	struct gw_adapter *ad = gw_get(a);

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	if (ad->info->fbops->fb_sync)
		ad->info->fbops->fb_sync(ad->info);
	return 0;
}

int gwcore_flush(int a, unsigned x, unsigned y, unsigned w, unsigned h)
{
	struct gw_adapter *ad = gw_get(a);

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (!ad)
		return -ENODEV;
	if (gwcore_kms && gwcore_kms->is_kms(ad->info))
		gwcore_kms->flush(ad->info, x, y, w, h);
	return 0;
}

int gwcore_cursor_shape(int a, int w, int h, int hot_x, int hot_y,
			const unsigned char *and_mask, const unsigned char *xor_mask)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_cursor c;
	static const u8 one[8] = { 0 };
	int r, cw, ch;

	lkpi_sched_drain();     /* work earlier calls queued runs first */
	if (ad && (!ad->glue || !ad->glue->cursor_shape) && gwkms_cursor_size(ad->info, &cw, &ch)) {
		/* a DRM driver: GWKMS's cursor plane */
		r = gwkms_cursor_shape(ad->info, w, h, and_mask, xor_mask);
		if (!r) {
			memset(&c, 0, sizeof(c));
			c.enable = ad->cursor_on;
			ad->info->fbops->fb_cursor(ad->info, &c);
		}
		(void)hot_x;
		(void)hot_y;
		return r;
	}
	if (!ad || !ad->glue || !ad->glue->cursor_shape)
		return -ENOSYS;
	if (ad->glue->cursor_noinv) {
		int i, n = (w + 7) / 8 * h;

		for (i = 0; i < n; i++)
			if (and_mask[i] & xor_mask[i])
				return -EOPNOTSUPP;
	}
	/* colours: black and white through the driver's own colour map path */
	memset(&c, 0, sizeof(c));
	c.set = FB_CUR_SETCMAP | FB_CUR_SETHOT;
	c.enable = ad->cursor_on;
	c.hot.x = hot_x;
	c.hot.y = hot_y;
	c.image.width = 8;
	c.image.height = 1;
	c.image.depth = 1;
	c.image.data = (const char *)one;
	c.mask = (const char *)one;
	c.image.bg_color = 0;
	c.image.fg_color = 15;
	ad->info->fbops->fb_cursor(ad->info, &c);
	r = ad->glue->cursor_shape(ad->info, w, h, and_mask, xor_mask);
	return r;
}

int gwcore_cursor_move(int a, int x, int y)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_cursor c;

	if (!ad || !ad->info->fbops->fb_cursor)
		return -ENOSYS;
	memset(&c, 0, sizeof(c));
	c.set = FB_CUR_SETPOS;
	c.enable = ad->cursor_on;
	/* the whole sprite the glue wrote (transparent outside the shape);
	 * left of or above the screen through the hot spot, which fbdev
	 * drivers subtract from the position */
	c.image.width = ad->glue && ad->glue->cursor_w ? ad->glue->cursor_w : 64;
	c.image.height = ad->glue && ad->glue->cursor_h ? ad->glue->cursor_h : 64;
	c.image.dx = x < 0 ? 0 : x;
	c.image.dy = y < 0 ? 0 : y;
	c.hot.x = x < 0 ? -x : 0;
	c.hot.y = y < 0 ? -y : 0;
	return ad->info->fbops->fb_cursor(ad->info, &c);
}

int gwcore_cursor_show(int a, int show)
{
	struct gw_adapter *ad = gw_get(a);
	struct fb_cursor c;
	int r;

	if (!ad || !ad->info->fbops->fb_cursor)
		return -ENOSYS;
	ad->cursor_on = !!show;
	memset(&c, 0, sizeof(c));
	c.enable = ad->cursor_on;
	r = ad->info->fbops->fb_cursor(ad->info, &c);
	/* the work the change queued (the cursor buffer moved to video memory,
	 * a commit) runs now, so the cursor shows at once; moves stay quick */
	lkpi_sched_drain();
	return r;
}

/* ---- GWDRM (GWDRM.C) ---- */

int gwcore_drm_open(int a, struct gwdrm_file **f)
{
	struct gw_adapter *ad = gw_get(a);

	*f = NULL;
	if (!ad)
		return -ENODEV;
	lkpi_sched_drain();     /* work earlier calls queued runs first */
	return gwdrm_open(ad->info, f);
}

int gwcore_drm_ioctl(struct gwdrm_file *f, unsigned int cmd, void *arg)
{
	return f ? (int)gwdrm_ioctl(f, cmd, arg) : -EBADF;
}

int gwcore_drm_map(struct gwdrm_file *f, unsigned long long offset, __SIZE_TYPE__ size, struct gwdrm_map **m,
		   unsigned long long *phys, __SIZE_TYPE__ max_pages, unsigned int *flags)
{
	const unsigned long *pfns;
	unsigned long i, n = (size + PAGE_SIZE - 1) >> PAGE_SHIFT;
	int r;

	*m = NULL;
	if (!f)
		return -EBADF;
	if (n > max_pages)
		return -EINVAL;
	r = gwdrm_map(f, offset, size, m, &pfns, flags);
	if (r)
		return r;
	for (i = 0; i < n; i++)
		phys[i] = (unsigned long long)pfns[i] << PAGE_SHIFT;
	return 0;
}

void gwcore_drm_unmap(struct gwdrm_file *f, struct gwdrm_map *m)
{
	if (f)
		gwdrm_unmap(f, m);
}

void gwcore_drm_close(struct gwdrm_file *f)
{
	gwdrm_close(f);
}
