/*
 * GPUWIN GWKMS - GPUWIN's in-kernel DRM client. DRM drivers call
 * drm_client_setup() once their device is registered; GPUWIN answers it here
 * (in place of clients/drm_client_setup.c) and puts an fb_info in front of
 * the device, so that GWCORE and the Windows front-ends drive DRM drivers as
 * they drive fbdev drivers. Unlike DRM's fbdev emulation, every mode can be
 * set: fb_check_var turns the requested timing into a DRM mode and asks the
 * driver with an atomic test commit, fb_set_par commits it.
 *
 * Every mode's framebuffer lies in one dumb buffer, made at the size of the
 * largest mode GPUWIN offers; drawing goes to its CPU mapping and the drawn
 * rectangle is flushed to the driver (shadow-buffer drivers copy it then).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include <drm/drm_client.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_dumb_buffers.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_modes.h>
#include <drm/drm_crtc.h>
#include <drm/drm_connector.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem.h>
#include <drm/drm_modeset_lock.h>
#include <drm/drm_color_mgmt.h>
#include <drm/drm_property.h>
#include <drm/drm_atomic.h>
#include <drm/drm_plane.h>
#include <drm/drm_crtc.h>
#include <linux/iosys-map.h>
#include <linux/dma-resv.h>
#include <drm/drm_print.h>
#include <drm/drm_rect.h>
#include <uapi/drm/drm_mode.h>
#include <drm/clients/drm_client_setup.h>
#include <drm/ttm/ttm_device.h>
#include <drm/ttm/ttm_placement.h>
#include <drm/ttm/ttm_resource.h>
#include <linux/pci.h>
#include "../GWOS/GWOS.H"
#include "GWCORE.H"
#include "GWGLUE.H"
#include "GWMODE.H"
#include "GWKMS.H"

/* drivers/gpu/drm/drm_crtc_internal.h */
int drm_mode_create_dumb(struct drm_device *dev, struct drm_mode_create_dumb *args, struct drm_file *file_priv);

#define GWKMS_MAX_W 7680               /* of one monitor */
#define GWKMS_MAX_H 4320
#define GWKMS_MIN_W 2560               /* the desktop there is room for, whatever the monitors say */
#define GWKMS_MIN_H 1600
#define GWKMS_OUTS 8

struct gwkms {
	struct drm_client_dev client;
	struct fb_info *info;
	u32 handle;                         /* the dumb buffer behind every mode */
	u32 bo_pitch, bo_h;
	size_t bo_size;
	struct drm_client_buffer *base;     /* full-size view that keeps the mapping */
	struct iosys_map map;
	struct drm_client_buffer *cur;      /* framebuffer of the mode that is set */
	struct drm_display_mode *mode;
	u32 cur_format;
	u32 pitch_align;                    /* scan-out pitch alignment (64, or the glue's) */
	bool fixed_pitch;                   /* every mode at the buffer's pitch: drivers whose
					       buffer is a host resource of its own size (virtio-gpu) */
	bool c8_degamma;                    /* the 8 bpp palette as the input LUT (glue) */
	void *shadow;                       /* glue kms_shadow: the front-end's memory */
	const struct gw_glue *glue;         /* GPU drawing (kms_fill, kms_copy, kms_sync) */
	bool gpu_busy;                      /* drawing queued since the last sync */
	u32 pseudo_palette[16];
	u16 lut[3][256];
	bool started;
	/* the monitors: how they are used (GW_LAYOUT_*) and, for "only one",
	 * which; nconn is how many connectors each modeset has when it is on */
	int layout, only;
	u8 nconn[GWKMS_OUTS];
	/* A colour depth the hardware cannot show (bochs, cirrus, virtio-gpu,
	 * qxl: 32 bpp only): the front-end draws into the buffer above at its
	 * depth, and what it drew is converted into a second buffer that is on
	 * the screen. Only where the front-end tells what it drew. */
	struct gwkms_emu {
		struct drm_client_buffer *b;    /* the buffer on the screen, NULL: no conversion */
		struct iosys_map map;
		u32 handle, pitch, w, h;
	} emu;
	u32 conv[2][256];                   /* 8 bpp: the palette; 15/16 bpp: low and high byte */
	/* the hardware cursor: a 64x64 ARGB buffer on the CRTC's cursor plane */
	struct drm_client_buffer *cbuf;
	struct iosys_map cmap;
	u32 chandle;                        /* its GEM handle (legacy cursor ioctls: radeon) */
	bool cursor_on;
	int cx, cy;
	bool lut_identity;                  /* the CRTCs hold the ramp of RGB modes, or the identity */
	u16 *gamma;                         /* that ramp, [3][256]; NULL: the identity */
	/* answers of the driver's atomic check per timing: a timing that
	 * passed at some bytes per pixel passes with fewer, one that failed
	 * fails with more (the mode list asks thousands of times) */
	struct gwkms_vc {
		u32 key[6];
		u8 cpp_ok, cpp_bad;
	} vc[128];
};

static int gwkms_cursor_apply(struct gwkms *gk);
static void gwkms_span(struct gwkms *gk, u32 *nx, u32 *ny);
static void gwkms_load_lut(struct gwkms *gk, bool palette);

static struct gwkms *gwkms_of(struct fb_info *info)
{
	return info->par;
}

/* the DRM format of an fbdev colour layout */
static u32 gwkms_format(const struct fb_var_screeninfo *v)
{
	switch (v->bits_per_pixel) {
	case 8:
		return DRM_FORMAT_C8;
	case 16:
		return v->green.length == 5 ? DRM_FORMAT_XRGB1555 : DRM_FORMAT_RGB565;
	case 24:
		return DRM_FORMAT_RGB888;
	case 32:
		return DRM_FORMAT_XRGB8888;
	}
	return 0;
}

static void gwkms_set_layout(struct fb_var_screeninfo *v)
{
	memset(&v->red, 0, sizeof(v->red) * 4);
	switch (v->bits_per_pixel) {
	case 8:
		v->red.length = v->green.length = v->blue.length = 8;
		break;
	case 16:
		if (v->green.length == 5) {
			v->red.offset = 10;
			v->red.length = v->green.length = v->blue.length = 5;
			v->green.offset = 5;
		} else {
			v->red.offset = 11;
			v->red.length = 5;
			v->green.offset = 5;
			v->green.length = 6;
			v->blue.length = 5;
		}
		break;
	case 24:
	case 32:
		v->red.offset = 16;
		v->green.offset = 8;
		v->red.length = v->green.length = v->blue.length = 8;
		break;
	}
}

static bool gwkms_plane_has(struct drm_plane *plane, u32 format)
{
	const struct gw_glue *g;
	unsigned int i;

	for (i = 0; i < plane->format_count; i++)
		if (plane->format_types[i] == format)
			return true;
	/* a legacy driver's primary plane: the formats its glue adds */
	if (plane->type == DRM_PLANE_TYPE_PRIMARY && !drm_drv_uses_atomic_modeset(plane->dev) &&
	    plane->dev->dev && dev_is_pci(plane->dev->dev) && to_pci_dev(plane->dev->dev)->driver) {
		g = gwcore_glue_find(to_pci_dev(plane->dev->dev)->driver->name);
		for (i = 0; g && g->kms_formats && g->kms_formats[i]; i++)
			if (g->kms_formats[i] == format)
				return true;
	}
	return false;
}

/* fbdev timing to DRM mode (fb_videomode_to_modeline in reverse) */
static struct drm_display_mode *gwkms_mode(struct drm_device *dev, const struct fb_var_screeninfo *v)
{
	struct drm_display_mode *m = drm_mode_create(dev);

	if (!m)
		return NULL;
	m->clock = v->pixclock ? (int)(1000000000UL / v->pixclock) : 0;
	m->hdisplay = v->xres;
	m->hsync_start = m->hdisplay + v->right_margin;
	m->hsync_end = m->hsync_start + v->hsync_len;
	m->htotal = m->hsync_end + v->left_margin;
	m->vdisplay = v->yres;
	m->vsync_start = m->vdisplay + v->lower_margin;
	m->vsync_end = m->vsync_start + v->vsync_len;
	m->vtotal = m->vsync_end + v->upper_margin;
	m->flags = (v->sync & FB_SYNC_HOR_HIGH_ACT ? DRM_MODE_FLAG_PHSYNC : DRM_MODE_FLAG_NHSYNC) |
		   (v->sync & FB_SYNC_VERT_HIGH_ACT ? DRM_MODE_FLAG_PVSYNC : DRM_MODE_FLAG_NVSYNC);
	if ((v->vmode & FB_VMODE_MASK) == FB_VMODE_INTERLACED)
		m->flags |= DRM_MODE_FLAG_INTERLACE;
	if ((v->vmode & FB_VMODE_MASK) == FB_VMODE_DOUBLE)
		m->flags |= DRM_MODE_FLAG_DBLSCAN;
	if (!v->pixclock) {
		/* no timing given: a standard one (CVT) at 60 Hz */
		drm_mode_destroy(dev, m);
		m = drm_cvt_mode(dev, v->xres, v->yres, 60, false, false, false);
		if (!m)
			return NULL;
	}
	m->type = DRM_MODE_TYPE_USERDEF;
	drm_mode_set_name(m);
	drm_mode_set_crtcinfo(m, CRTC_INTERLACE_HALVE_V);
	return m;
}

static int gwkms_pitch(struct gwkms *gk, u32 w, u32 format)
{
	const struct drm_format_info *fi = drm_format_info(format);

	if (gk->fixed_pitch && gk->bo_pitch)
		return gk->bo_pitch;
	return ALIGN(w * fi->cpp[0], gk->pitch_align ? gk->pitch_align : 64);
}

/* a framebuffer of the dumb buffer for a mode */
static struct drm_client_buffer *gwkms_fb(struct gwkms *gk, u32 w, u32 h, u32 format)
{
	u32 pitch = gwkms_pitch(gk, w, format);

	if ((size_t)pitch * h > gk->bo_size)
		return ERR_PTR(-ENOSPC);
	return drm_client_buffer_create(&gk->client, w, h, format, gk->handle, pitch);
}

/* the format on the screen for a front-end's format: the same, or XRGB8888
 * when the hardware lacks it and GWKMS converts; 0: neither */
static u32 gwkms_shown_format(struct gwkms *gk, u32 format)
{
	struct drm_mode_set *ms;
	bool has = true, has32 = true;

	if (gk->shadow)
		return DRM_FORMAT_XRGB8888;
	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->num_connectors && ms->crtc) {
			has &= gwkms_plane_has(ms->crtc->primary, format);
			has32 &= gwkms_plane_has(ms->crtc->primary, DRM_FORMAT_XRGB8888);
		}
	if (has)
		return format;
	return has32 && gk->info && (gk->info->flags & FBINFO_VIRTFB) ? DRM_FORMAT_XRGB8888 : 0;
}

/* bytes per line of the front-end's buffer */
static u32 gwkms_front_pitch(struct gwkms *gk, u32 w, u32 format)
{
	if (gk->shadow || gwkms_shown_format(gk, format) != format)
		return ALIGN(w * drm_format_info(format)->cpp[0], 64);
	return gwkms_pitch(gk, w, format);
}

static void gwkms_emu_free(struct gwkms *gk, struct gwkms_emu *e)
{
	if (e->b) {
		if (!iosys_map_is_null(&e->map))
			drm_client_buffer_vunmap(e->b);
		drm_client_buffer_delete(e->b);
	}
	if (e->handle)
		drm_gem_handle_delete(gk->client.file, e->handle);
	memset(e, 0, sizeof(*e));
}

/* the buffer on the screen for a converted mode of w x h */
static int gwkms_emu_new(struct gwkms *gk, struct gwkms_emu *e, u32 w, u32 h)
{
	struct drm_mode_create_dumb dumb = { .width = w, .height = h, .bpp = 32 };
	int r;

	memset(e, 0, sizeof(*e));
	r = drm_mode_create_dumb(gk->client.dev, &dumb, gk->client.file);
	if (r)
		return r;
	e->handle = dumb.handle;
	e->pitch = dumb.pitch;
	e->w = w;
	e->h = h;
	e->b = drm_client_buffer_create(&gk->client, w, h, DRM_FORMAT_XRGB8888, dumb.handle, dumb.pitch);
	if (IS_ERR(e->b)) {
		r = PTR_ERR(e->b);
		e->b = NULL;
	} else if (!gk->shadow) {       /* (else when it is on the screen, where it stays) */
		r = drm_client_buffer_vmap(e->b, &e->map);
		if (r)
			iosys_map_clear(&e->map);
	}
	if (r)
		gwkms_emu_free(gk, e);
	return r;
}

/* the conversion tables of the front-end's format */
static void gwkms_conv_load(struct gwkms *gk)
{
	u32 i;

	for (i = 0; i < 256; i++) {
		if (gk->cur_format == DRM_FORMAT_C8) {
			gk->conv[0][i] = (u32)(gk->lut[0][i] >> 8) << 16 | (gk->lut[1][i] & 0xff00) | gk->lut[2][i] >> 8;
		} else if (gk->cur_format == DRM_FORMAT_RGB565) {
			/* every bit of the pixel sets the same bits wherever it stands */
			gk->conv[0][i] = (i & 0x1f) << 3 | (i & 0x1c) >> 2 | (i & 0xe0) << 5;
			gk->conv[1][i] = (i & 0xf8) << 16 | (i & 0xe0) << 11 | (i & 7) << 13 | (i & 6) << 7;
		} else {
			gk->conv[0][i] = (i & 0x1f) << 3 | (i & 0x1c) >> 2 | (i & 0xe0) << 6 | (i & 0x80) << 1;
			gk->conv[1][i] = (i & 0x7c) << 17 | (i & 0x70) << 12 | (i & 3) << 14 | (i & 3) << 9;
		}
	}
}

/* a rectangle of the front-end's buffer into the one on the screen */
static void gwkms_convert(struct gwkms *gk, u32 x, u32 y, u32 w, u32 h)
{
	struct gwkms_emu *e = &gk->emu;
	u32 sp = gk->info->fix.line_length, cpp = drm_format_info(gk->cur_format)->cpp[0], i;
	const u32 *lo = gk->conv[0], *hi = gk->conv[1];

	if (x >= e->w || y >= e->h || iosys_map_is_null(&e->map))
		return;
	w = min(w, e->w - x);
	h = min(h, e->h - y);
	for (; h; h--, y++) {
		const u8 *s = (const u8 *)gk->map.vaddr + (size_t)y * sp + x * cpp;
		volatile u32 *d = (volatile u32 *)((u8 *)e->map.vaddr + (size_t)y * e->pitch) + x;

		switch (cpp) {
		case 1:
			for (i = 0; i < w; i++)
				d[i] = lo[s[i]];
			break;
		case 2:
			for (i = 0; i < w; i++, s += 2)
				d[i] = lo[s[0]] | hi[s[1]];
			break;
		case 3:
			for (i = 0; i < w; i++, s += 3)
				d[i] = s[0] | (u32)s[1] << 8 | (u32)s[2] << 16;
			break;
		case 4:
			for (i = 0; i < w; i++, s += 4)
				d[i] = *(const u32 *)s;
			break;
		}
	}
}

static struct gwkms_vc *gwkms_vc_find(struct gwkms *gk, const struct drm_display_mode *m, u32 vw, u32 vh)
{
	u32 key[6] = {
		(u32)m->clock, m->hdisplay | (u32)m->hsync_start << 16, m->hsync_end | (u32)m->htotal << 16,
		m->vdisplay | (u32)m->vsync_start << 16, m->vsync_end | (u32)m->vtotal << 16,
		(m->flags & 0xffff) | (vw & 0x3fff) << 16 | (vh & 3) << 30,
	};
	u32 h = 0;
	struct gwkms_vc *e;
	int i;

	for (i = 0; i < 6; i++)
		h = h * 31 + key[i];
	h ^= vh >> 2;
	e = &gk->vc[h % ARRAY_SIZE(gk->vc)];
	if (memcmp(e->key, key, sizeof(key))) {
		memcpy(e->key, key, sizeof(key));
		e->cpp_ok = e->cpp_bad = 0;
	}
	return e;
}

/* how many monitors stand side by side and below each other */
static void gwkms_span(struct gwkms *gk, u32 *nx, u32 *ny)
{
	struct drm_mode_set *ms;
	u32 n = 0;

	*nx = *ny = 1;
	if (gk->layout != GW_LAYOUT_RIGHT && gk->layout != GW_LAYOUT_BELOW)
		return;
	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->num_connectors && ms->crtc)
			n++;
	if (n > 1)
		*(gk->layout == GW_LAYOUT_RIGHT ? nx : ny) = n;
}

/* point every CRTC of the client at a mode (no check, no commit); a desktop
 * over several monitors: each shows its part of the same frame buffer */
static void gwkms_modesets(struct gwkms *gk, struct drm_display_mode *mode, struct drm_framebuffer *fb, u32 x, u32 y)
{
	struct drm_client_dev *client = &gk->client;
	struct drm_mode_set *ms;
	u32 nx, ny, n = 0;

	gwkms_span(gk, &nx, &ny);
	mutex_lock(&client->modeset_mutex);
	drm_client_for_each_modeset(ms, client) {
		if (!ms->num_connectors)
			continue;
		if (ms->mode)
			drm_mode_destroy(client->dev, ms->mode);
		ms->mode = drm_mode_duplicate(client->dev, mode);
		ms->fb = fb;
		ms->x = x + (nx > 1 ? n * mode->hdisplay : 0);
		ms->y = y + (ny > 1 ? n * mode->vdisplay : 0);
		n++;
	}
	mutex_unlock(&client->modeset_mutex);
}

/* try (test only) or set a mode on every CRTC of the client */
static int gwkms_commit(struct gwkms *gk, struct drm_display_mode *mode, struct drm_framebuffer *fb, u32 x, u32 y,
			bool test)
{
	gwkms_modesets(gk, mode, fb, x, y);
	return test ? drm_client_modeset_check(&gk->client) : drm_client_modeset_commit(&gk->client);
}

static int gwkms_check_var(struct fb_var_screeninfo *v, struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_device *dev = gk->client.dev;
	struct drm_client_buffer *b;
	struct drm_display_mode *m;
	struct gwkms_vc *vc;
	u32 format;
	u8 cpp;
	int r;

	if (v->bits_per_pixel != 16)
		v->green.length = 0;
	gwkms_set_layout(v);
	format = gwkms_format(v);
	if (!format || v->xres > GWKMS_MAX_W || v->yres > GWKMS_MAX_H)
		return -EINVAL;
	format = gwkms_shown_format(gk, format);        /* the hardware's side of it from here on */
	if (!format)
		return -EINVAL;
	if (v->xres_virtual < v->xres)
		v->xres_virtual = v->xres;
	if (v->yres_virtual < v->yres)
		v->yres_virtual = v->yres;
	if ((size_t)gwkms_pitch(gk, v->xres_virtual, format) * v->yres_virtual > gk->bo_size)
		return -ENOMEM;
	m = gwkms_mode(dev, v);
	if (!m)
		return -ENOMEM;
	if (drm_mode_validate_driver(dev, m) != MODE_OK) {
		drm_mode_destroy(dev, m);
		return -EINVAL;
	}
	cpp = drm_format_info(format)->cpp[0];
	vc = gwkms_vc_find(gk, m, v->xres_virtual, v->yres_virtual);
	if ((vc->cpp_ok && cpp <= vc->cpp_ok) || (vc->cpp_bad && cpp >= vc->cpp_bad)) {
		r = vc->cpp_ok && cpp <= vc->cpp_ok ? 0 : -EINVAL;
		drm_mode_destroy(dev, m);
		return r;
	}
	b = gwkms_fb(gk, v->xres_virtual, v->yres_virtual, format);
	if (IS_ERR(b)) {
		drm_mode_destroy(dev, m);
		return PTR_ERR(b);
	}
	if (format == DRM_FORMAT_C8 && gk->cur_format != DRM_FORMAT_C8)
		gwkms_load_lut(gk, false);      /* the identity: RGB modes look the same */
	r = gwkms_commit(gk, m, b->fb, 0, 0, true);
	if (r) {
		if (!vc->cpp_bad || cpp < vc->cpp_bad)
			vc->cpp_bad = cpp;
	} else if (cpp > vc->cpp_ok) {
		vc->cpp_ok = cpp;
	}
	/* the mode that is set goes back into the modesets (before the test
	 * framebuffer goes away) */
	if (gk->mode && gk->cur)
		gwkms_modesets(gk, gk->mode, gk->cur->fb, info->var.xoffset, info->var.yoffset);
	drm_client_buffer_delete(b);
	drm_mode_destroy(dev, m);
	return r ? -EINVAL : 0;
}

static void gwkms_update_fix(struct gwkms *gk)
{
	struct fb_info *info = gk->info;

	info->fix.line_length = gwkms_front_pitch(gk, info->var.xres_virtual, gk->cur_format);
	info->fix.visual = info->var.bits_per_pixel == 8 ? FB_VISUAL_PSEUDOCOLOR : FB_VISUAL_TRUECOLOR;
}

static int gwkms_sync(struct fb_info *info);

static int gwkms_set_par_(struct fb_info *info);

/* a new mode: the GPU's drawing in the old layout done first */
static int gwkms_set_par(struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);
	int r;

	gwkms_sync(info);
	r = gwkms_set_par_(info);
	if (!r)
		gwkms_update_accel(info);
	else
		info->flags &= ~(FBINFO_HWACCEL_FILLRECT | FBINFO_HWACCEL_COPYAREA);
	(void)gk;
	return r;
}

/* drawing the GPU does (the glue's), in a frame buffer in video memory, as
 * the glue finds it now (after a mode set, after the glue's attach) */
void gwkms_update_accel(struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);

	info->flags &= ~(FBINFO_HWACCEL_FILLRECT | FBINFO_HWACCEL_COPYAREA);
	if (!(info->flags & FBINFO_VIRTFB) && gk->glue && gk->glue->kms_accel && gk->glue->kms_accel(info)) {
		if (gk->glue->kms_fill)
			info->flags |= FBINFO_HWACCEL_FILLRECT;
		if (gk->glue->kms_copy)
			info->flags |= FBINFO_HWACCEL_COPYAREA;
	}
}

static int gwkms_set_par_(struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_device *dev = gk->client.dev;
	struct drm_client_buffer *b;
	struct drm_display_mode *m;
	struct gwkms_emu emu = { };
	u32 format = gwkms_format(&info->var), shown = gwkms_shown_format(gk, format);
	int r;

	if (!shown)
		return -EINVAL;
	m = gwkms_mode(dev, &info->var);
	if (!m)
		return -ENOMEM;
	if (gk->shadow || shown != format) {
		r = gwkms_emu_new(gk, &emu, info->var.xres_virtual, info->var.yres_virtual);
		b = r ? ERR_PTR(r) : emu.b;
	} else {
		b = gwkms_fb(gk, info->var.xres_virtual, info->var.yres_virtual, format);
	}
	if (IS_ERR(b)) {
		drm_mode_destroy(dev, m);
		return PTR_ERR(b);
	}
	/* 8 bpp: the palette; else the identity (a palette left from 8 bpp
	 * would colour RGB modes) */
	gwkms_load_lut(gk, shown == DRM_FORMAT_C8);
	r = gwkms_commit(gk, m, b->fb, info->var.xoffset, info->var.yoffset, false);
	if (r) {
		drm_err(dev, "GPUWIN: mode %s not set (%d)\n", m->name, r);
		if (emu.b)
			gwkms_emu_free(gk, &emu);
		else
			drm_client_buffer_delete(b);
		drm_mode_destroy(dev, m);
		return r;
	}
	if (gk->emu.b)
		gwkms_emu_free(gk, &gk->emu);
	else if (gk->cur)
		drm_client_buffer_delete(gk->cur);
	if (gk->shadow && drm_client_buffer_vmap(emu.b, &emu.map)) {
		drm_err(dev, "GPUWIN: the buffer on the screen cannot be mapped\n");
		iosys_map_clear(&emu.map);
	}
	if (gk->mode)
		drm_mode_destroy(dev, gk->mode);
	gk->cur = b;
	gk->emu = emu;
	gk->mode = m;
	gk->cur_format = format;
	gwkms_update_fix(gk);
	if (emu.b)
		gwkms_conv_load(gk);
	if (gk->cursor_on)
		gwkms_cursor_apply(gk);
	return 0;
}

static int gwkms_pan_display(struct fb_var_screeninfo *v, struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);

	if (!gk->cur || !gk->mode)
		return -EINVAL;
	return gwkms_commit(gk, gk->mode, gk->cur->fb, v->xoffset, v->yoffset, false);
}

/* palette: the colour map of 8 bpp modes goes to the CRTC's LUT */
static int gwkms_setcolreg(unsigned int regno, unsigned int red, unsigned int green, unsigned int blue,
			   unsigned int transp, struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);

	(void)transp;
	if (regno >= 256)
		return -EINVAL;
	gk->lut[0][regno] = red;
	gk->lut[1][regno] = green;
	gk->lut[2][regno] = blue;
	if (info->fix.visual == FB_VISUAL_TRUECOLOR && regno < 16) {
		const struct fb_var_screeninfo *v = &info->var;

		gk->pseudo_palette[regno] = (red >> (16 - v->red.length)) << v->red.offset |
					    (green >> (16 - v->green.length)) << v->green.offset |
					    (blue >> (16 - v->blue.length)) << v->blue.offset;
	}
	return 0;
}

/* a legacy LUT as drm_mode_gamma_set_ioctl sets it: the driver's gamma_set,
 * or GAMMA_LUT in an atomic commit (DEGAMMA_LUT and CTM reset) */
static int gwkms_crtc_gamma(struct drm_crtc *crtc, u16 *r, u16 *g, u16 *b, struct drm_modeset_acquire_ctx *ctx,
			    bool as_degamma)
{
	struct drm_device *dev = crtc->dev;
	struct drm_atomic_commit *state;
	struct drm_crtc_state *cs;
	struct drm_property_blob *blob;
	struct drm_color_lut *lut;
	int i, ret;

	if (crtc->funcs->gamma_set && !r)
		return 0;                       /* "no LUT": a legacy driver keeps its own */
	if (crtc->funcs->gamma_set) {
		/* as the ioctl: gamma_store first (radeon loads its LUT from there) */
		if (crtc->gamma_store && crtc->gamma_size == 256) {
			memcpy(crtc->gamma_store, r, 256 * sizeof(u16));
			memcpy(crtc->gamma_store + 256, g, 256 * sizeof(u16));
			memcpy(crtc->gamma_store + 512, b, 256 * sizeof(u16));
		}
		return crtc->funcs->gamma_set(crtc, r, g, b, 256, ctx);
	}
	state = drm_atomic_commit_alloc(dev);
	if (!state)
		return -ENOMEM;
	if (!r) {
		/* no LUT at all: the hardware's identity */
		blob = NULL;
		goto commit;
	}
	blob = drm_property_create_blob(dev, sizeof(struct drm_color_lut) * 256, NULL);
	if (IS_ERR(blob)) {
		drm_atomic_commit_put(state);
		return PTR_ERR(blob);
	}
	lut = blob->data;
	for (i = 0; i < 256; i++) {
		lut[i].red = r[i];
		lut[i].green = g[i];
		lut[i].blue = b[i];
	}
commit:
	state->acquire_ctx = ctx;
	cs = drm_atomic_get_crtc_state(state, crtc);
	if (IS_ERR(cs)) {
		ret = PTR_ERR(cs);
	} else {
		/* the palette as the input LUT where the glue asks for it
		 * (nouveau GF119+: legacy gamma with C8 would take the output
		 * LUT from every window, the cursor's included) */
		bool replaced = drm_property_replace_blob(&cs->degamma_lut, as_degamma ? blob : NULL);

		replaced |= drm_property_replace_blob(&cs->ctm, NULL);
		replaced |= drm_property_replace_blob(&cs->gamma_lut, as_degamma ? NULL : blob);
		cs->color_mgmt_changed |= replaced;
		ret = drm_atomic_commit(state);
	}
	drm_atomic_commit_put(state);
	if (blob)
		drm_property_blob_put(blob);
	return ret;
}

/* a property attached to the CRTC (drm_crtc_enable_color_mgmt) */
static bool gwkms_has_prop(struct drm_crtc *crtc, struct drm_property *p)
{
	int i;

	for (i = 0; p && crtc->base.properties && i < crtc->base.properties->count; i++)
		if (crtc->base.properties->properties[i] == p)
			return true;
	return false;
}

static bool gwkms_has_degamma(struct drm_crtc *crtc)
{
	return gwkms_has_prop(crtc, crtc->dev->mode_config.degamma_lut_property);
}

/* the CRTCs' legacy 256-entry LUT: the palette of 8 bpp modes, the
 * identity otherwise (C8 needs a LUT in the state, as with i915) */
static void gwkms_load_lut(struct gwkms *gk, bool palette)
{
	static u16 id[256];
	struct drm_device *dev = gk->client.dev;
	struct drm_mode_set *ms;
	unsigned int i;

	if (!palette && gk->lut_identity)
		return;
	gk->lut_identity = !palette;
	if (!id[255])
		for (i = 0; i < 256; i++)
			id[i] = (u16)(i * 0x101);
	drm_client_for_each_modeset(ms, &gk->client) {
		struct drm_crtc *crtc = ms->crtc;
		struct drm_modeset_acquire_ctx ctx;
		int ret;

		if (!ms->num_connectors || !crtc || crtc->gamma_size != 256)
			continue;
		DRM_MODESET_LOCK_ALL_BEGIN(dev, ctx, 0, ret);
		if (palette)
			ret = gwkms_crtc_gamma(crtc, gk->lut[0], gk->lut[1], gk->lut[2], &ctx,
					       gk->c8_degamma && gwkms_has_degamma(crtc));
		else if (gk->gamma)
			ret = gwkms_crtc_gamma(crtc, gk->gamma, gk->gamma + 256, gk->gamma + 512, &ctx, false);
		else
			ret = gwkms_crtc_gamma(crtc, gk->c8_degamma ? NULL : id, id, id, &ctx, false);
		DRM_MODESET_LOCK_ALL_END(dev, ctx, ret);
	}
}

/* the colour ramp of 15 to 32 bpp modes (gw_kms_ops.gamma) */
static int gwkms_gamma(struct fb_info *info, const unsigned char *rgb)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_mode_set *ms;
	bool have = false, id = true;
	unsigned int i, c;

	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->crtc && ms->crtc->gamma_size == 256 &&
		    (ms->crtc->funcs->gamma_set || gwkms_has_prop(ms->crtc, gk->client.dev->mode_config.gamma_lut_property)))
			have = true;
	if (!have)
		return -ENODEV;
	if (!rgb)
		return 0;
	for (i = 0; i < 768; i++)
		if (rgb[i] != i / 3)
			id = false;
	if (id) {
		if (!gk->gamma)
			return 0;
		kfree(gk->gamma);
		gk->gamma = NULL;
	} else {
		if (!gk->gamma)
			gk->gamma = kmalloc(768 * sizeof(u16), GFP_KERNEL);
		if (!gk->gamma)
			return -ENOMEM;
		for (c = 0; c < 3; c++)
			for (i = 0; i < 256; i++)
				gk->gamma[c * 256 + i] = (u16)(rgb[i * 3 + c] * 0x101);
	}
	if (info->fix.visual != FB_VISUAL_PSEUDOCOLOR) {        /* (8 bpp shows its palette) */
		gk->lut_identity = false;
		gwkms_load_lut(gk, false);
	}
	return 0;
}

static void gwkms_damage(struct fb_info *info, u32 x, u32 y, u32 w, u32 h);
static int gwkms_needs_flush(struct fb_info *info);
static void gwkms_show(struct fb_info *info, u32 x, u32 y, u32 w, u32 h);

static int gwkms_setcmap(struct fb_cmap *cmap, struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);
	unsigned int i;

	for (i = 0; i < cmap->len; i++)
		gwkms_setcolreg(cmap->start + i, cmap->red[i], cmap->green[i], cmap->blue[i], 0, info);
	if (info->fix.visual != FB_VISUAL_PSEUDOCOLOR)
		return 0;
	if (gk->emu.b) {                /* the whole screen in the new colours */
		gwkms_conv_load(gk);
		gwkms_damage(info, 0, 0, gk->emu.w, gk->emu.h);
		return 0;
	}
	gwkms_load_lut(gk, true);
	return 0;
}

static int gwkms_blank(int blank, struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);
	int dpms = blank == FB_BLANK_UNBLANK ? DRM_MODE_DPMS_ON :
		   blank == FB_BLANK_NORMAL ? DRM_MODE_DPMS_STANDBY :
		   blank == FB_BLANK_HSYNC_SUSPEND ? DRM_MODE_DPMS_STANDBY :
		   blank == FB_BLANK_VSYNC_SUSPEND ? DRM_MODE_DPMS_SUSPEND : DRM_MODE_DPMS_OFF;

	return drm_client_modeset_dpms(&gk->client, dpms);
}

/* drm_atomic_helper_dirtyfb without its wait for the next vertical blank: an
 * unsynced commit (as a legacy cursor update), so that the front-end's drawing
 * reaches a shadow-buffer driver's screen at once and nobody waits a frame */
static int gwkms_dirty_nowait(struct drm_framebuffer *fb, struct drm_mode_rect *rect)
{
	struct drm_modeset_acquire_ctx ctx;
	struct drm_property_blob *damage;
	struct drm_atomic_commit *state;
	struct drm_plane *plane;
	int ret = 0;

	drm_modeset_acquire_init(&ctx, 0);
	state = drm_atomic_commit_alloc(fb->dev);
	if (!state) {
		drm_modeset_acquire_fini(&ctx);
		return -ENOMEM;
	}
	state->acquire_ctx = &ctx;
	state->legacy_cursor_update = true;
	damage = drm_property_create_blob(fb->dev, sizeof(*rect), rect);
	if (IS_ERR(damage)) {
		ret = PTR_ERR(damage);
		damage = NULL;
		goto out;
	}
retry:
	drm_for_each_plane(plane, fb->dev) {
		struct drm_plane_state *ps;

		ret = drm_modeset_lock(&plane->mutex, state->acquire_ctx);
		if (ret)
			goto out;
		if (plane->state->fb != fb) {
			drm_modeset_unlock(&plane->mutex);
			continue;
		}
		ps = drm_atomic_get_plane_state(state, plane);
		if (IS_ERR(ps)) {
			ret = PTR_ERR(ps);
			goto out;
		}
		drm_property_replace_blob(&ps->fb_damage_clips, damage);
	}
	ret = drm_atomic_commit(state);
out:
	if (ret == -EDEADLK) {
		drm_atomic_commit_clear(state);
		ret = drm_modeset_backoff(&ctx);
		if (!ret)
			goto retry;
	}
	drm_property_blob_put(damage);
	drm_atomic_commit_put(state);
	drm_modeset_drop_locks(&ctx);
	drm_modeset_acquire_fini(&ctx);
	return ret;
}

/* drawn rectangles go to the driver (shadow-buffer drivers copy them then) */
static void gwkms_damage(struct fb_info *info, u32 x, u32 y, u32 w, u32 h)
{
	if (gwcore_collect && gwkms_needs_flush(info) && gwcore_offer(info, x, y, w, h))
		return;
	gwkms_show(info, x, y, w, h);
}

static void gwkms_show(struct fb_info *info, u32 x, u32 y, u32 w, u32 h)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_framebuffer *fb;
	struct drm_mode_rect mr;
	struct drm_rect r;

	if (!gk->cur || !w || !h)
		return;
	if (gk->emu.b)
		gwkms_convert(gk, x, y, w, h);
	fb = gk->cur->fb;
	if (fb && fb->funcs->dirty && drm_drv_uses_atomic_modeset(fb->dev)) {
		mr.x1 = x;
		mr.y1 = y;
		mr.x2 = x + w;
		mr.y2 = y + h;
		if (!gwkms_dirty_nowait(fb, &mr))
			return;
	}
	drm_rect_init(&r, x, y, w, h);
	drm_client_buffer_flush(gk->cur, &r);
}

/* the GPU's queued drawing done: before the CPU reads or writes the
 * frame buffer (fb_sync, and every CPU drawing here) */
static int gwkms_sync(struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);

	if (gk->gpu_busy && gk->glue && gk->glue->kms_sync)
		gk->glue->kms_sync(info);
	gk->gpu_busy = false;
	return 0;
}

static bool gwkms_gpu_ok(struct fb_info *info)
{
	return !(info->flags & (FBINFO_VIRTFB | FBINFO_HWACCEL_DISABLED)) &&
	       info->var.bits_per_pixel >= 8 && !(info->var.bits_per_pixel & 7);
}

static void gwkms_fillrect(struct fb_info *info, const struct fb_fillrect *rect)
{
	struct gwkms *gk = gwkms_of(info);

	if (gk->glue && gk->glue->kms_fill && gwkms_gpu_ok(info) && rect->rop == ROP_COPY) {
		u32 cpp = info->var.bits_per_pixel / 8, v;

		v = (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR) ?
		    ((u32 *)info->pseudo_palette)[rect->color & 15] : rect->color;
		if (cpp == 1)
			v = (v & 0xff) * 0x01010101u;
		else if (cpp == 2)
			v = (v & 0xffff) * 0x00010001u;
		if (!gk->glue->kms_fill(info, info->fix.line_length, cpp, rect->dx, rect->dy, rect->width,
					rect->height, v)) {
			gk->gpu_busy = true;
			gwkms_damage(info, rect->dx, rect->dy, rect->width, rect->height);
			return;
		}
	}
	gwkms_sync(info);
	if (info->flags & FBINFO_VIRTFB)
		sys_fillrect(info, rect);
	else
		cfb_fillrect(info, rect);
	gwkms_damage(info, rect->dx, rect->dy, rect->width, rect->height);
}

static void gwkms_copyarea(struct fb_info *info, const struct fb_copyarea *area)
{
	struct gwkms *gk = gwkms_of(info);

	if (gk->glue && gk->glue->kms_copy && gwkms_gpu_ok(info) &&
	    !gk->glue->kms_copy(info, info->fix.line_length, info->var.bits_per_pixel / 8, area->dx, area->dy,
				area->sx, area->sy, area->width, area->height)) {
		gk->gpu_busy = true;
		gwkms_damage(info, area->dx, area->dy, area->width, area->height);
		return;
	}
	gwkms_sync(info);
	if (info->flags & FBINFO_VIRTFB)
		sys_copyarea(info, area);
	else
		cfb_copyarea(info, area);
	gwkms_damage(info, area->dx, area->dy, area->width, area->height);
}

static void gwkms_imageblit(struct fb_info *info, const struct fb_image *image)
{
	gwkms_sync(info);
	if (info->flags & FBINFO_VIRTFB)
		sys_imageblit(info, image);
	else
		cfb_imageblit(info, image);
	gwkms_damage(info, image->dx, image->dy, image->width, image->height);
}

/* ---- hardware cursor ---------------------------------------------------------- */

#define GWKMS_CURSOR 64

static struct drm_crtc *gwkms_crtc(struct gwkms *gk)
{
	struct drm_mode_set *ms;

	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->crtc && ms->num_connectors && ms->mode)
			return ms->crtc;
	return NULL;
}

/* where a CRTC's part of the desktop begins */
static void gwkms_crtc_at(struct gwkms *gk, struct drm_crtc *crtc, int *x, int *y)
{
	struct drm_mode_set *ms;

	*x = *y = 0;
	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->crtc == crtc) {
			*x = ms->x - gk->info->var.xoffset;
			*y = ms->y - gk->info->var.yoffset;
		}
}

/* a driver without a cursor plane (not atomic: radeon) takes the legacy
 * cursor calls, as the DRM_IOCTL_MODE_CURSOR2 ioctl gives them: the
 * buffer's GEM handle and the hot spot, then the position */
static bool gwkms_legacy_cursor(struct drm_crtc *crtc)
{
	return crtc && !crtc->cursor && crtc->funcs->cursor_move &&
	       (crtc->funcs->cursor_set2 || crtc->funcs->cursor_set);
}

static int gwkms_cursor_apply_legacy(struct gwkms *gk, struct drm_crtc *crtc)
{
	struct drm_device *dev = gk->client.dev;
	struct drm_modeset_acquire_ctx ctx;
	u32 h = gk->cursor_on ? gk->chandle : 0;
	int ret, ox, oy;

	gwkms_crtc_at(gk, crtc, &ox, &oy);

	DRM_MODESET_LOCK_ALL_BEGIN(dev, ctx, 0, ret);
	if (crtc->funcs->cursor_set2)
		ret = crtc->funcs->cursor_set2(crtc, gk->client.file, h, GWKMS_CURSOR, GWKMS_CURSOR, 0, 0);
	else
		ret = crtc->funcs->cursor_set(crtc, gk->client.file, h, GWKMS_CURSOR, GWKMS_CURSOR);
	if (!ret && gk->cursor_on)
		ret = crtc->funcs->cursor_move(crtc, gk->cx - ox, gk->cy - oy);
	DRM_MODESET_LOCK_ALL_END(dev, ctx, ret);
	return ret;
}

/* the cursor plane of one CRTC shows the buffer at the position, or nothing */
static int gwkms_cursor_apply_crtc(struct gwkms *gk, struct drm_crtc *crtc)
{
	struct drm_device *dev = gk->client.dev;
	struct drm_modeset_acquire_ctx ctx;
	struct drm_plane *plane = crtc ? crtc->cursor : NULL;
	int ret, ox, oy;
	bool on;

	if (gk->cbuf && gwkms_legacy_cursor(crtc))
		return gwkms_cursor_apply_legacy(gk, crtc);
	if (!plane || !gk->cbuf)
		return -ENODEV;
	gwkms_crtc_at(gk, crtc, &ox, &oy);
	/* on a monitor the pointer is not on, the plane is off */
	on = gk->cursor_on && gk->mode && gk->cx - ox < (int)gk->mode->hdisplay && gk->cy - oy < (int)gk->mode->vdisplay &&
	     gk->cx - ox > -GWKMS_CURSOR && gk->cy - oy > -GWKMS_CURSOR;
	if (!on && !plane->fb && !(plane->state && plane->state->fb))
		return 0;
	DRM_MODESET_LOCK_ALL_BEGIN(dev, ctx, 0, ret);
	if (on)
		ret = plane->funcs->update_plane(plane, crtc, gk->cbuf->fb, gk->cx - ox, gk->cy - oy, GWKMS_CURSOR,
						 GWKMS_CURSOR, 0, 0, GWKMS_CURSOR << 16, GWKMS_CURSOR << 16, &ctx);
	else
		ret = plane->funcs->disable_plane(plane, &ctx);
	DRM_MODESET_LOCK_ALL_END(dev, ctx, ret);
	return ret;
}

/* on every monitor that is on: the same picture has the pointer everywhere, a
 * desktop over several monitors where it is */
static int gwkms_cursor_apply(struct gwkms *gk)
{
	struct drm_mode_set *ms;
	int r, ret = -ENODEV;

	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->crtc && ms->num_connectors && ms->mode) {
			r = gwkms_cursor_apply_crtc(gk, ms->crtc);
			if (ret)
				ret = r;
		}
	return ret;
}

/* whether the driver has a cursor plane GWKMS can use (ARGB, 64x64) */
int gwkms_cursor_size(struct fb_info *info, int *w, int *h)
{
	struct gwkms *gk;
	struct drm_crtc *crtc;
	struct drm_device *dev;

	if (!gwkms_is_kms(info))
		return 0;
	gk = gwkms_of(info);
	dev = gk->client.dev;
	crtc = gwkms_crtc(gk);
	if (!crtc || (dev->mode_config.cursor_width && dev->mode_config.cursor_width < GWKMS_CURSOR))
		return 0;
	if (!gwkms_legacy_cursor(crtc) && (!crtc->cursor || !gwkms_plane_has(crtc->cursor, DRM_FORMAT_ARGB8888)))
		return 0;
	*w = *h = GWKMS_CURSOR;
	return 1;
}

/* a new buffer can still have the driver's clear queued on the GPU (amdgpu
 * fills new video memory with SDMA): CPU writes made before it ran would
 * be wiped, so wait until the buffer is idle first */
static void gwkms_buf_idle(struct drm_client_buffer *b)
{
	if (b && b->gem && b->gem->resv)
		dma_resv_wait_timeout(b->gem->resv, DMA_RESV_USAGE_KERNEL, false, 2 * HZ);
}

/* the cursor buffer, made on first use */
static int gwkms_cursor_buf(struct gwkms *gk)
{
	struct drm_device *dev = gk->client.dev;

	if (!gk->cbuf) {
		struct drm_mode_create_dumb dumb = { .width = GWKMS_CURSOR, .height = GWKMS_CURSOR, .bpp = 32 };
		struct drm_client_buffer *b;
		int r = drm_mode_create_dumb(dev, &dumb, gk->client.file);

		if (r)
			return r;
		b = drm_client_buffer_create(&gk->client, GWKMS_CURSOR, GWKMS_CURSOR, DRM_FORMAT_ARGB8888,
					     dumb.handle, dumb.pitch);
		if (IS_ERR(b))
			return PTR_ERR(b);
		gwkms_buf_idle(b);
		r = drm_client_buffer_vmap(b, &gk->cmap);
		if (r) {
			drm_client_buffer_delete(b);
			return r;
		}
		gk->cbuf = b;
		gk->chandle = dumb.handle;
	}
	return 0;
}

static void gwkms_cursor_load(struct gwkms *gk, const u32 *px)
{
	iosys_map_memcpy_to(&gk->cmap, 0, px, GWKMS_CURSOR * GWKMS_CURSOR * sizeof(u32));
	if (gk->cursor_on)
		gwkms_cursor_apply(gk);
}

/* Windows AND/XOR planes to premultiplied ARGB: AND 0 XOR 0 black, AND 0
 * XOR 1 white, AND 1 XOR 0 transparent; AND 1 XOR 1 inverts, which ARGB
 * cannot do: such shapes are refused (GW_CAP_CURSOR_NOINV), the system
 * draws them */
int gwkms_cursor_shape(struct fb_info *info, int w, int h, const unsigned char *and_mask,
		       const unsigned char *xor_mask)
{
	struct gwkms *gk;
	int bpr = (w + 7) / 8, x, y, r;
	u32 *px;

	if (!gwkms_is_kms(info) || w > GWKMS_CURSOR || h > GWKMS_CURSOR)
		return -EINVAL;
	gk = gwkms_of(info);
	for (y = 0; y < h; y++)
		for (x = 0; x < bpr; x++)
			if (and_mask[y * bpr + x] & xor_mask[y * bpr + x] &
			    (u8)(0xff00 >> (w - x * 8 >= 8 ? 8 : w - x * 8)))
				return -EOPNOTSUPP;
	r = gwkms_cursor_buf(gk);
	if (r)
		return r;
	px = kcalloc(GWKMS_CURSOR * GWKMS_CURSOR, sizeof(u32), GFP_KERNEL);
	if (!px)
		return -ENOMEM;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			int a = (and_mask[y * bpr + x / 8] >> (7 - (x & 7))) & 1;
			int v = (xor_mask[y * bpr + x / 8] >> (7 - (x & 7))) & 1;

			px[y * GWKMS_CURSOR + x] = a ? 0 : v ? 0xffffffffu : 0xff000000u;
		}
	gwkms_cursor_load(gk, px);
	kfree(px);
	return 0;
}

/* an fbdev cursor image (1 bpp, colour map indices, a mask) */
static int gwkms_cursor_image(struct fb_info *info, const struct fb_cursor *c)
{
	struct gwkms *gk = gwkms_of(info);
	const u8 *img = (const u8 *)c->image.data, *msk = (const u8 *)c->mask;
	int w = c->image.width, h = c->image.height, bpr = (w + 7) / 8, x, y, r;
	u32 fg, bg, *px;

	if (w > GWKMS_CURSOR || h > GWKMS_CURSOR || !img)
		return -EINVAL;
	r = gwkms_cursor_buf(gk);
	if (r)
		return r;
#define GWKMS_CMAP(i) ((i) < info->cmap.len ? 0xff000000u | (info->cmap.red[i] >> 8) << 16 | \
		       (info->cmap.green[i] >> 8) << 8 | info->cmap.blue[i] >> 8 : 0xffffffffu)
	fg = GWKMS_CMAP(c->image.fg_color);
	bg = GWKMS_CMAP(c->image.bg_color);
#undef GWKMS_CMAP
	px = kcalloc(GWKMS_CURSOR * GWKMS_CURSOR, sizeof(u32), GFP_KERNEL);
	if (!px)
		return -ENOMEM;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			int on = (img[y * bpr + x / 8] >> (7 - (x & 7))) & 1;
			int m = msk ? (msk[y * bpr + x / 8] >> (7 - (x & 7))) & 1 : 1;

			if (m)
				px[y * GWKMS_CURSOR + x] = on ? fg : bg;
		}
	gwkms_cursor_load(gk, px);
	kfree(px);
	return 0;
}

/* position (the hot spot subtracted, as fbdev drivers do) and on/off */
static int gwkms_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct gwkms *gk = gwkms_of(info);
	int w, h;

	if (!gwkms_cursor_size(info, &w, &h))
		return -ENODEV;
	if ((c->set & (FB_CUR_SETIMAGE | FB_CUR_SETSHAPE)) && c->image.data) {
		int r = gwkms_cursor_image(info, c);

		if (r)
			return r;
	}
	if (!gk->cbuf)
		return -ENODEV;
	if (c->set & FB_CUR_SETPOS) {
		gk->cx = (int)c->image.dx - c->hot.x;
		gk->cy = (int)c->image.dy - c->hot.y;
	}
	gk->cursor_on = c->enable;
	return gwkms_cursor_apply(gk);
}

static const struct fb_ops gwkms_ops = {
	.owner = THIS_MODULE,
	.fb_check_var = gwkms_check_var,
	.fb_set_par = gwkms_set_par,
	.fb_setcolreg = gwkms_setcolreg,
	.fb_setcmap = gwkms_setcmap,
	.fb_blank = gwkms_blank,
	.fb_pan_display = gwkms_pan_display,
	.fb_fillrect = gwkms_fillrect,
	.fb_copyarea = gwkms_copyarea,
	.fb_imageblit = gwkms_imageblit,
	.fb_sync = gwkms_sync,
	.fb_cursor = gwkms_cursor,
};

/* GWCORE: a rectangle the front-end drew directly into the frame buffer */
void gwkms_flush(struct fb_info *info, unsigned int x, unsigned int y, unsigned int w, unsigned int h)
{
	if (gwkms_is_kms(info))
		gwkms_show(info, x, y, w, h);
}

int gwkms_is_kms(struct fb_info *info)
{
	/* (a glue with a pointer of its own puts a copy of gwkms_ops there) */
	return info && info->fbops && info->fbops->fb_set_par == gwkms_set_par;
}

struct drm_device *gwkms_drm(struct fb_info *info)
{
	return gwkms_is_kms(info) ? gwkms_of(info)->client.dev : NULL;
}

struct drm_gem_object *gwkms_bo(struct fb_info *info)
{
	struct gwkms *gk;

	if (!gwkms_is_kms(info))
		return NULL;
	gk = gwkms_of(info);
	return drm_gem_object_lookup(gk->client.file, gk->handle);
}

void gwkms_set_aperture(struct fb_info *info, unsigned long long phys, void __iomem *virt)
{
	if (!gwkms_is_kms(info) || !virt)
		return;
	info->flags &= ~FBINFO_VIRTFB;
	info->screen_base = virt;
	info->fix.smem_start = (unsigned long)phys;
}

int gwkms_off(struct fb_info *info)
{
	struct gwkms *gk;
	struct drm_mode_set *ms;
	unsigned int n[8];
	int i, r;

	if (gwkms_is_kms(info))
		gwkms_sync(info);

	if (!gwkms_is_kms(info))
		return -EINVAL;
	gk = gwkms_of(info);
	/* a CRTC off: no mode, no frame buffer, no connectors (DRM wants all
	 * three); the connectors come back for the next mode */
	mutex_lock(&gk->client.modeset_mutex);
	i = 0;
	drm_client_for_each_modeset(ms, &gk->client) {
		if (ms->mode)
			drm_mode_destroy(gk->client.dev, ms->mode);
		ms->mode = NULL;
		ms->fb = NULL;
		if (i < 8)
			n[i++] = ms->num_connectors;
		ms->num_connectors = 0;
	}
	mutex_unlock(&gk->client.modeset_mutex);
	r = drm_client_modeset_commit(&gk->client);
	mutex_lock(&gk->client.modeset_mutex);
	i = 0;
	drm_client_for_each_modeset(ms, &gk->client)
		if (i < 8)
			ms->num_connectors = n[i++];
	mutex_unlock(&gk->client.modeset_mutex);
	return r;
}

/* the frequency range descriptor of an EDID (0xFD, with the offsets of EDID 1.4) */
static int gwkms_edid_range(const u8 *e, struct fb_monspecs *s)
{
	int i;

	for (i = 54; i < 126; i += 18) {
		const u8 *d = e + i;

		if (d[0] || d[1] || d[3] != 0xFD)
			continue;
		s->vfmin = d[5] + ((d[4] & 3) == 3 ? 255 : 0);
		s->vfmax = d[6] + (d[4] & 2 ? 255 : 0);
		s->hfmin = (d[7] + ((d[4] & 12) == 12 ? 255 : 0)) * 1000;
		s->hfmax = (d[8] + (d[4] & 8 ? 255 : 0)) * 1000;
		s->dclkmax = d[9] && d[9] != 255 ? d[9] * 10000000u : 0;
		return s->hfmax != 0;
	}
	return 0;
}

/*
 * The monitor on the first connector in use: its EDID, limits and own modes,
 * where the fbdev drivers keep them (info->monspecs), for the mode list. The
 * modes are the connector's (CTA-861 and DisplayID timings too). Without a
 * range in the EDID (panels, many TVs) there are no limits: the driver says
 * what it can show, panels are scaled.
 */
static void gwkms_monitor(struct gwkms *gk, struct fb_info *info)
{
	struct drm_connector *c = NULL;
	struct drm_mode_set *ms;
	struct drm_display_mode *m;
	const struct drm_property_blob *e;
	struct fb_videomode *db;
	int n = 0;

	drm_client_for_each_modeset(ms, &gk->client)
		if (ms->mode && ms->num_connectors && !c)
			c = ms->connectors[0];
	if (!c)
		return;
	e = c->edid_blob_ptr;
	if (e && e->length >= 128) {
		u8 *copy = kmemdup(e->data, e->length, GFP_KERNEL);

		if (!copy)
			return;
		fb_edid_to_monspecs(copy, &info->monspecs);
		lkpi_edid_note(copy, (int)e->length);
		if (!gwkms_edid_range(copy, &info->monspecs)) {
			info->monspecs.hfmin = info->monspecs.hfmax = 0;
			info->monspecs.vfmin = info->monspecs.vfmax = 0;
			info->monspecs.dclkmax = 0;
		}
		kfree(copy);
	}
	list_for_each_entry(m, &c->modes, head)
		n++;
	if (!e || !n)
		return;         /* no EDID: DRM's list is a guess, GWMODE's own is longer */
	db = kcalloc(n, sizeof(*db), GFP_KERNEL);
	if (!db)
		return;
	n = 0;
	list_for_each_entry(m, &c->modes, head) {
		if (m->status != MODE_OK || !m->clock || (m->flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)))
			continue;
		db[n].xres = m->hdisplay;
		db[n].yres = m->vdisplay;
		db[n].refresh = drm_mode_vrefresh(m);
		db[n].pixclock = 1000000000UL / m->clock;
		db[n].right_margin = m->hsync_start - m->hdisplay;
		db[n].hsync_len = m->hsync_end - m->hsync_start;
		db[n].left_margin = m->htotal - m->hsync_end;
		db[n].lower_margin = m->vsync_start - m->vdisplay;
		db[n].vsync_len = m->vsync_end - m->vsync_start;
		db[n].upper_margin = m->vtotal - m->vsync_end;
		db[n].sync = (m->flags & DRM_MODE_FLAG_PHSYNC ? FB_SYNC_HOR_HIGH_ACT : 0) |
			     (m->flags & DRM_MODE_FLAG_PVSYNC ? FB_SYNC_VERT_HIGH_ACT : 0);
		db[n].flag = m->type & DRM_MODE_TYPE_PREFERRED ? FB_MODE_IS_FIRST | FB_MODE_IS_DETAILED : 0;
		n++;
	}
	if (info->monspecs.modedb)
		fb_destroy_modedb(info->monspecs.modedb);
	info->monspecs.modedb = db;
	info->monspecs.modedb_len = n;
}

static void gwkms_buffer_free(struct gwkms *gk)
{
	if (gk->emu.b) {
		gwkms_emu_free(gk, &gk->emu);
		gk->cur = NULL;
	}
	if (gk->cur && gk->cur != gk->base)
		drm_client_buffer_delete(gk->cur);
	gk->cur = NULL;
	if (gk->shadow) {
		kvfree(gk->shadow);
		gk->shadow = NULL;
		iosys_map_clear(&gk->map);
	}
	if (gk->base) {
		if (!iosys_map_is_null(&gk->map))
			drm_client_buffer_vunmap(gk->base);
		drm_client_buffer_delete(gk->base);
	}
	gk->base = NULL;
	iosys_map_clear(&gk->map);
	if (gk->handle)
		drm_gem_handle_delete(gk->client.file, gk->handle);
	gk->handle = 0;
}

/* the dumb buffer of w x h at 32 bpp behind every mode, and its mapping */
static int gwkms_buffer(struct gwkms *gk, u32 w, u32 h)
{
	struct drm_client_dev *client = &gk->client;
	struct drm_mode_create_dumb dumb = { .width = w, .height = h, .bpp = 32 };
	int r = drm_mode_create_dumb(client->dev, &dumb, client->file);

	if (r)
		return r;
	gk->handle = dumb.handle;
	gk->bo_pitch = dumb.pitch;
	gk->bo_h = h;
	gk->bo_size = dumb.size;
	gk->base = drm_client_buffer_create(client, dumb.pitch / 4, h, DRM_FORMAT_XRGB8888, dumb.handle, dumb.pitch);
	if (IS_ERR(gk->base)) {
		r = PTR_ERR(gk->base);
		gk->base = NULL;
	} else if (gk->glue && gk->glue->kms_shadow) {
		gk->shadow = kvzalloc(gk->bo_size, GFP_KERNEL | __GFP_NOWARN);
		if (gk->shadow)
			iosys_map_set_vaddr(&gk->map, gk->shadow);
		else
			r = -ENOMEM;
	} else {
		gwkms_buf_idle(gk->base);
		r = drm_client_buffer_vmap(gk->base, &gk->map);
		if (r)
			iosys_map_clear(&gk->map);
	}
	if (r)
		gwkms_buffer_free(gk);
	return r;
}

/* a buffer that is given back is free only when the card has answered (virtio-gpu, vmwgfx)
 * and the work queued for that has run: before the next one is asked for */
static void gwkms_buffer_gone(struct gwkms *gk)
{
	int i;

	gwkms_buffer_free(gk);
	for (i = 0; i < 5; i++) {
		lkpi_sched_drain();
		msleep(2);
	}
	lkpi_sched_drain();
}

/* the largest size below area pixels to try when memory is short (some
 * drivers keep two or three copies): the monitor's own size or a common one */
static int gwkms_smaller(u32 area, u32 pw, u32 ph, u32 *w, u32 *h)
{
	static const u16 sz[][2] = { { 7680, 2160 }, { 5120, 2160 }, { 3840, 2160 }, { 3840, 1200 }, { 2560, 1600 }, { 1920, 1200 }, { 1920, 1080 }, { 1600, 1200 }, { 1280, 1024 }, { 1024, 768 },
				     { 800, 600 } };
	u32 best = 0;
	int i;

	for (i = -1; i < (int)ARRAY_SIZE(sz); i++) {
		u32 x = i < 0 ? pw : sz[i][0], y = i < 0 ? ph : sz[i][1];

		if (x * y < area && x * y > best) {
			best = x * y;
			*w = x;
			*h = y;
		}
	}
	return best != 0;
}

static bool gwkms_room_for(struct gwkms *gk, size_t bytes);

/* A frame buffer in system memory (bochs, virtio-gpu, ...) must leave room for
 * the driver's other copies of the screen and for Windows itself, which on a
 * computer with 16 MB has little: whether that much is there */
static bool gwkms_room(struct gwkms *gk, u32 pw, u32 ph)
{
	return gwkms_room_for(gk, (size_t)pw * ph * 4 * 3 + SZ_4M);
}

static bool gwkms_room_for(struct gwkms *gk, size_t bytes)
{
	void *p;

	if (gk->map.is_iomem)
		return true;
	p = kvmalloc(bytes, GFP_KERNEL | __GFP_NOWARN);
	if (!p)
		return false;
	kvfree(p);
	return true;
}

/* first hotplug: the dumb buffer, its mapping, the fb_info at the preferred mode */
static int gwkms_start(struct gwkms *gk)
{
	struct drm_client_dev *client = &gk->client;
	struct drm_device *dev = client->dev;
	struct drm_mode_set *ms;
	struct fb_info *info;
	u32 w = GWKMS_MIN_W, h = GWKMS_MIN_H, pw = 0, ph = 0, n = 0, i = 0;
	int r;

	r = drm_client_modeset_probe(client, 0, 0);
	if (r)
		return r;
	drm_client_for_each_modeset(ms, client)
		if (ms->mode && !pw) {
			pw = ms->mode->hdisplay;
			ph = ms->mode->vdisplay;
		}
	drm_client_for_each_modeset(ms, client) {
		if (i < GWKMS_OUTS)
			gk->nconn[i++] = ms->num_connectors;
		n += ms->num_connectors && ms->crtc;
	}
	/* room for all monitors side by side, each in its largest mode */
	drm_client_for_each_modeset(ms, client) {
		struct drm_display_mode *m;

		if (!ms->num_connectors)
			continue;
		list_for_each_entry(m, &ms->connectors[0]->modes, head)
			if (m->status == MODE_OK && m->hdisplay <= GWKMS_MAX_W && m->vdisplay <= GWKMS_MAX_H) {
				w = max_t(u32, w, m->hdisplay * n);
				h = max_t(u32, h, m->vdisplay);
			}
	}
	w = min_t(u32, w, dev->mode_config.max_width);
	h = min_t(u32, h, dev->mode_config.max_height);
	if (!pw) {
		pw = 1024;
		ph = 768;
	}
	/* virtio-gpu copies a buffer to its host resource row by row at the
	 * resource's width: the modes' rows must lie at that pitch */
	gk->fixed_pitch = !strcmp(dev->driver->name, "virtio_gpu");
	/* one buffer for every mode: the largest at 32 bpp */
	r = gwkms_buffer(gk, w, h);
again:
	for (;;) {
		u32 sw = w, sh = h;

		if (!r && gwkms_room(gk, pw, ph))
			break;
		if ((r && r != -ENOMEM) || !gwkms_smaller(w * h, pw, ph, &sw, &sh) || (!r && sw * sh < pw * ph))
			break;                  /* (never below the monitor's own size while there is a buffer) */
		if (!r)
			gwkms_buffer_gone(gk);
		w = sw;
		h = sh;
		r = gwkms_buffer(gk, w, h);
	}
	/* little memory and several monitors: rather a row wide enough for all of them in
	 * their own size (or a common one), with less room left, than none at all */
	if (!r && n > 1 && w < pw * n && !gk->map.is_iomem) {
		const u32 try[3][2] = { { pw * n, ph }, { 1024 * n, 768 }, { 800 * n, 600 } };

		for (i = 0; i < 3; i++) {
			if (try[i][0] <= w || try[i][0] > pw * n || try[i][1] > ph)
				continue;
			/* (twice: it, and the copy for other depths; while the small one is there) */
			if (!gwkms_room_for(gk, try[i][0] * try[i][1] * 4 * 2 + SZ_2M))
				continue;
			gwkms_buffer_gone(gk);
			r = gwkms_buffer(gk, try[i][0], try[i][1]);
			if (!r) {
				w = try[i][0];
				h = try[i][1];
				break;
			}
			r = gwkms_buffer(gk, w, h);     /* the small one again */
			if (r)
				break;
		}
	}
	if (r)
		return r;
	if (pw > w || ph > h) {         /* not even the monitor's own size */
		pw = w;
		ph = h;
	}

	info = framebuffer_alloc(0, dev->dev);
	if (!info)
		return -ENOMEM;
	gk->info = info;
	info->par = gk;
	info->fbops = &gwkms_ops;
	info->pseudo_palette = gk->pseudo_palette;
	info->flags = gk->map.is_iomem ? 0 : FBINFO_VIRTFB;

	if (gk->map.is_iomem)
		info->screen_base = gk->map.vaddr_iomem;
	else
		info->screen_buffer = gk->map.vaddr;
	info->screen_size = gk->bo_size;
	strscpy(info->fix.id, dev->driver->name, sizeof(info->fix.id));
	info->fix.type = FB_TYPE_PACKED_PIXELS;
	info->fix.accel = FB_ACCEL_NONE;
	info->fix.smem_len = gk->bo_size;
	/* the physical address where the buffer lies in a PCI aperture;
	 * otherwise front-ends take the kernel address (and flush) */
	info->fix.smem_start = gk->map.is_iomem ? lkpi_iomem_to_phys(gk->map.vaddr_iomem) : 0;
	if (fb_alloc_cmap(&info->cmap, 256, 0))
		return -ENOMEM;
	info->var.xres = info->var.xres_virtual = pw;
	info->var.yres = info->var.yres_virtual = ph;
	info->var.bits_per_pixel = 32;
	info->var.activate = FB_ACTIVATE_NOW;
	gwkms_set_layout(&info->var);
	drm_client_for_each_modeset(ms, client)
		if (ms->mode) {
			const struct drm_display_mode *m = ms->mode;

			info->var.pixclock = m->clock ? 1000000000UL / m->clock : 0;
			info->var.right_margin = m->hsync_start - m->hdisplay;
			info->var.hsync_len = m->hsync_end - m->hsync_start;
			info->var.left_margin = m->htotal - m->hsync_end;
			info->var.lower_margin = m->vsync_start - m->vdisplay;
			info->var.vsync_len = m->vsync_end - m->vsync_start;
			info->var.upper_margin = m->vtotal - m->vsync_end;
			info->var.sync = (m->flags & DRM_MODE_FLAG_PHSYNC ? FB_SYNC_HOR_HIGH_ACT : 0) |
					 (m->flags & DRM_MODE_FLAG_PVSYNC ? FB_SYNC_VERT_HIGH_ACT : 0);
			break;
		}
	r = gwkms_set_par(info);
	if (r) {
		/* no room for the driver's own copy of the screen: smaller */
		gwkms_buffer_free(gk);
		fb_dealloc_cmap(&info->cmap);
		framebuffer_release(info);
		gk->info = NULL;
		if (r == -ENOMEM)
			goto again;
		return r;
	}
	gwkms_monitor(gk, info);
	return register_framebuffer(info);
}

static int gwkms_hotplug(struct drm_client_dev *client)
{
	struct gwkms *gk = container_of(client, struct gwkms, client);
	int r;

	if (gk->started) {
		memset(gk->vc, 0, sizeof(gk->vc));     /* another monitor: other answers */
		return 0;   /* monitors that come and go: the mode stays as it is */
	}
	r = gwkms_start(gk);
	if (r) {
		drm_err(client->dev, "GPUWIN: no display (%d)\n", r);
		return r;
	}
	gk->started = true;
	return 0;
}

static void gwkms_unregister(struct drm_client_dev *client)
{
	struct gwkms *gk = container_of(client, struct gwkms, client);

	if (gk->info) {
		unregister_framebuffer(gk->info);
		fb_dealloc_cmap(&gk->info->cmap);
		framebuffer_release(gk->info);
	}
	if (gk->emu.b) {
		gwkms_emu_free(gk, &gk->emu);
		gk->cur = NULL;
	}
	if (gk->cur)
		drm_client_buffer_delete(gk->cur);
	if (gk->base) {
		drm_client_buffer_vunmap(gk->base);
		drm_client_buffer_delete(gk->base);
	}
	if (gk->mode)
		drm_mode_destroy(client->dev, gk->mode);
	drm_client_release(client);
	kfree(gk);
}

static const struct drm_client_funcs gwkms_client_funcs = {
	.owner = THIS_MODULE,
	.unregister = gwkms_unregister,
	.hotplug = gwkms_hotplug,
};

static int gwkms_needs_flush(struct fb_info *info)
{
	struct gwkms *gk = gwkms_of(info);

	/* (asked before the first mode as well: the buffer behind the modes
	 * tells it then) */
	if (gk->shadow || gk->emu.b)
		return 1;
	if (gk->cur)
		return !!gk->cur->fb->funcs->dirty;
	return gk->base && gk->base->fb->funcs->dirty;
}

static void gwkms_flush_hook(struct fb_info *info, unsigned x, unsigned y, unsigned w, unsigned h)
{
	gwkms_flush(info, x, y, w, h);
}

static int gwkms_is_kms_hook(struct fb_info *info)
{
	return gwkms_is_kms(info);
}

static unsigned int gwkms_displays_key(struct fb_info *info, unsigned int h)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_connector_list_iter it;
	struct drm_connector *c;

	drm_connector_list_iter_begin(gk->client.dev, &it);
	drm_for_each_connector_iter(c, &it) {
		const struct drm_property_blob *e = c->edid_blob_ptr;
		const unsigned char *b = e ? e->data : NULL;
		size_t n = e ? e->length : 0;

		h = (h ^ (unsigned int)c->status) * 16777619u;
		h = (h ^ (unsigned int)(gk->layout * 16 + gk->only)) * 16777619u;
		while (n--)
			h = (h ^ *b++) * 16777619u;
	}
	drm_connector_list_iter_end(&it);
	return h;
}

/* The card's memory: TTM's manager of it (amdgpu, radeon, nouveau, qxl,
 * vmwgfx); without one, drivers whose frame buffer is all there is (bochs,
 * cirrus). 0 for graphics in system memory. */
extern struct ttm_global ttm_glob __attribute__((weak));

static unsigned int gwkms_vram_kb(struct fb_info *info)
{
	struct drm_device *dev = gwkms_of(info)->client.dev;
	struct ttm_device *bdev;

	if (&ttm_glob && ttm_glob.device_list.next) {
		list_for_each_entry(bdev, &ttm_glob.device_list, device_list) {
			struct ttm_resource_manager *man;

			if (!dev->anon_inode || bdev->dev_mapping != dev->anon_inode->i_mapping)
				continue;
			man = ttm_manager_type(bdev, TTM_PL_VRAM);
			if (man && man->size)   /* bytes, or pages (the range manager) */
				return man->size < (1ull << 24) ? (unsigned int)(man->size << (PAGE_SHIFT - 10)) :
				       (unsigned int)(man->size >> 10);
			return 0;
		}
	}
	if (dev_is_pci(dev->dev) && to_pci_dev(dev->dev)->vendor != 0x8086)
		return (unsigned int)(pci_resource_len(to_pci_dev(dev->dev), 0) >> 10);
	return 0;
}

/* ---- monitors ------------------------------------------------------------------ */

static void gwkms_span_hook(struct fb_info *info, unsigned int *nx, unsigned int *ny)
{
	gwkms_span(gwkms_of(info), nx, ny);
}

/* which monitors the client drives from the next mode set on */
static int gwkms_layout_set(struct fb_info *info, int layout, int which)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_mode_set *ms;
	int i = 0, k = 0, found = 0, changed = 0;

	if (layout < GW_LAYOUT_SAME || layout > GW_LAYOUT_ONLY)
		return -EINVAL;
	if (layout == GW_LAYOUT_ONLY) {
		for (i = 0; i < GWKMS_OUTS; i++)
			if (gk->nconn[i])
				found += k++ == which;
		if (!found)
			return -ENODEV;
	}
	/* another set of monitors: everything off first, so that one that goes dark
	 * leaves the screen. The same ones in another order need no dark moment */
	i = k = 0;
	drm_client_for_each_modeset(ms, &gk->client) {
		int on = i < GWKMS_OUTS && gk->nconn[i];

		changed |= !!ms->num_connectors != (on && (layout != GW_LAYOUT_ONLY || k == which));
		k += on;
		i++;
	}
	if (gk->layout == layout && !changed)
		return 0;
	if (gk->mode && changed)
		gwkms_off(info);
	i = k = 0;
	mutex_lock(&gk->client.modeset_mutex);
	drm_client_for_each_modeset(ms, &gk->client) {
		int on = i < GWKMS_OUTS && gk->nconn[i];

		if (i < GWKMS_OUTS)
			ms->num_connectors = on && (layout != GW_LAYOUT_ONLY || k == which) ? gk->nconn[i] : 0;
		k += on;
		i++;
	}
	mutex_unlock(&gk->client.modeset_mutex);
	gk->layout = layout;
	gk->only = which;
	memset(gk->vc, 0, sizeof(gk->vc));
	if (changed)
		gwkms_monitor(gk, info);
	return 0;
}

static int gwkms_displays(struct fb_info *info, struct gwcore_display *out, int max)
{
	struct gwkms *gk = gwkms_of(info);
	struct drm_mode_set *ms;
	int n = 0, i = 0;

	drm_client_for_each_modeset(ms, &gk->client) {
		struct gwcore_display *d = &out[n];
		struct drm_connector *c;

		if (i >= GWKMS_OUTS || n >= max)
			break;
		if (!gk->nconn[i++] || !ms->connectors[0])
			continue;
		c = ms->connectors[0];
		memset(d, 0, sizeof(*d));
		strscpy(d->connector, c->name, sizeof(d->connector));
		d->on = ms->num_connectors && ms->mode;
		if (d->on) {
			d->x = ms->x - info->var.xoffset;
			d->y = ms->y - info->var.yoffset;
			d->w = ms->mode->hdisplay;
			d->h = ms->mode->vdisplay;
			d->hz_x100 = gw_mode_refresh_x100(&info->var);
		}
		d->width_mm = c->display_info.width_mm;
		d->height_mm = c->display_info.height_mm;
		if (c->edid_blob_ptr && c->edid_blob_ptr->length >= 128) {
			d->edid_len = min_t(u32, c->edid_blob_ptr->length, sizeof(d->edid));
			memcpy(d->edid, c->edid_blob_ptr->data, d->edid_len);
		}
		n++;
	}
	return n;
}

static const struct gw_kms_ops gwkms_gw_ops = {
	.span = gwkms_span_hook,
	.set_layout = gwkms_layout_set,
	.displays = gwkms_displays,
	.is_kms = gwkms_is_kms_hook,
	.needs_flush = gwkms_needs_flush,
	.flush = gwkms_flush_hook,
	.displays_key = gwkms_displays_key,
	.off = gwkms_off,
	.vram_kb = gwkms_vram_kb,
	.gamma = gwkms_gamma,
};

/* clients/drm_client_setup.c's interface: GPUWIN's client for every DRM driver */
void drm_client_setup(struct drm_device *dev, const struct drm_format_info *format)
{
	struct gwkms *gk;
	int r;

	(void)format;
	if (!drm_core_check_feature(dev, DRIVER_MODESET))
		return;
	gwcore_kms = &gwkms_gw_ops;
	gk = kzalloc(sizeof(*gk), GFP_KERNEL);
	if (!gk)
		return;
	if (dev->dev && dev_is_pci(dev->dev) && to_pci_dev(dev->dev)->driver) {
		const struct gw_glue *g = gwcore_glue_find(to_pci_dev(dev->dev)->driver->name);

		if (g) {
			gk->pitch_align = g->kms_pitch_align;
			gk->c8_degamma = g->kms_c8_degamma;
			gk->glue = g;
		}
	}
	r = drm_client_init(dev, &gk->client, "gpuwin", &gwkms_client_funcs);
	if (r) {
		drm_err(dev, "GPUWIN: client not set up (%d)\n", r);
		kfree(gk);
		return;
	}
	drm_client_register(&gk->client);
}

void drm_client_setup_with_fourcc(struct drm_device *dev, u32 fourcc)
{
	drm_client_setup(dev, drm_format_info(fourcc));
}

void drm_client_setup_with_color_mode(struct drm_device *dev, unsigned int color_mode)
{
	(void)color_mode;
	drm_client_setup(dev, NULL);
}
