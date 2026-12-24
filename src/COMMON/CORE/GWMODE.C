/*
 * GPUWIN mode list: every resolution, colour depth and refresh rate the GPU,
 * its driver and the monitor accept.
 *
 * Timings come from, in order: the monitor's own detailed timings (EDID),
 * the VESA DMT table, CVT (CVT with reduced blanking for rates the normal
 * blanking cannot reach) and GTF. The driver then checks the result with
 * fb_check_var; a mode is offered only if the refresh rate it programs is
 * within 0.5 % of the requested one.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include "GWMODE.H"
#include "GWCORE.H"

static const unsigned short gw_res[][2] = {
	{ 320, 200 }, { 320, 240 }, { 400, 300 }, { 512, 384 }, { 640, 400 }, { 640, 480 },
	{ 720, 480 }, { 720, 576 }, { 800, 480 }, { 800, 600 }, { 848, 480 }, { 960, 540 },
	{ 960, 720 }, { 1024, 576 }, { 1024, 600 }, { 1024, 768 }, { 1152, 864 }, { 1152, 870 },
	{ 1280, 720 }, { 1280, 768 }, { 1280, 800 }, { 1280, 960 }, { 1280, 1024 }, { 1360, 768 },
	{ 1366, 768 }, { 1400, 1050 }, { 1440, 900 }, { 1440, 1080 }, { 1600, 900 },
	{ 1600, 1024 }, { 1600, 1200 }, { 1680, 1050 }, { 1792, 1344 }, { 1856, 1392 },
	{ 1920, 1080 }, { 1920, 1200 }, { 1920, 1440 }, { 2048, 1152 }, { 2048, 1536 },
	{ 2560, 1080 }, { 2560, 1440 }, { 2560, 1600 }, { 2880, 1800 }, { 3200, 1800 },
	{ 3440, 1440 }, { 3840, 1600 }, { 3840, 2160 }, { 4096, 2160 }, { 5120, 1440 },
	{ 5120, 2160 }, { 5120, 2880 }, { 6016, 3384 }, { 7680, 2160 }, { 7680, 4320 },
};

static const unsigned short gw_hz[] = {
	24, 25, 30, 48, 50, 56, 60, 65, 66, 67, 70, 72, 75, 80, 85, 90, 95, 100, 110, 119, 120,
	130, 140, 144, 150, 160, 165, 170, 175, 180, 200, 210, 220, 240, 280, 300, 330, 360,
	390, 420, 480, 500, 540, 600,
};

static const unsigned char gw_bpp[] = { 8, 15, 16, 24, 32 };

unsigned int gw_mode_refresh_x100(const struct fb_var_screeninfo *v)
{
	u64 htot = v->xres + v->left_margin + v->right_margin + v->hsync_len;
	u64 vtot = v->yres + v->upper_margin + v->lower_margin + v->vsync_len;

	if (v->vmode & FB_VMODE_INTERLACED)
		vtot /= 2;
	if (v->vmode & FB_VMODE_DOUBLE)
		vtot *= 2;
	if (!v->pixclock || !htot || !vtot)
		return 0;
	return (unsigned int)(100000000000000ULL / ((u64)v->pixclock * htot * vtot));
}

static void gw_set_depth(struct fb_var_screeninfo *var, unsigned bpp)
{
	memset(&var->red, 0, sizeof(var->red) * 4);
	var->bits_per_pixel = bpp == 15 ? 16 : bpp;
	switch (bpp) {
	case 15:
		var->red.offset = 10; var->red.length = 5;
		var->green.offset = 5; var->green.length = 5;
		var->blue.length = 5;
		break;
	case 16:
		var->red.offset = 11; var->red.length = 5;
		var->green.offset = 5; var->green.length = 6;
		var->blue.length = 5;
		break;
	case 24:
	case 32:
		var->red.offset = 16; var->red.length = 8;
		var->green.offset = 8; var->green.length = 8;
		var->blue.length = 8;
		break;
	default:
		var->red.length = var->green.length = var->blue.length = 8;
		break;
	}
}

static const struct fb_videomode *gw_find_dmt(unsigned w, unsigned h, unsigned hz)
{
	int i;

	for (i = 0; i < VESA_MODEDB_SIZE; i++) {
		const struct fb_videomode *m = &vesa_modes[i];

		if (m->xres == w && m->yres == h && m->refresh == hz && !(m->vmode & FB_VMODE_INTERLACED))
			return m;
	}
	return NULL;
}

static const struct fb_videomode *gw_find_edid(struct fb_info *info, unsigned w, unsigned h, unsigned hz)
{
	int i;

	for (i = 0; info->monspecs.modedb && i < info->monspecs.modedb_len; i++) {
		const struct fb_videomode *m = &info->monspecs.modedb[i];

		if (m->xres == w && m->yres == h && m->refresh == hz && !(m->vmode & FB_VMODE_INTERLACED))
			return m;
	}
	return NULL;
}

static int gw_try(struct fb_info *info, struct fb_var_screeninfo *var, unsigned hz)
{
	struct fb_var_screeninfo test = *var;
	unsigned int got;

	test.activate = FB_ACTIVATE_TEST;
	if (info->fbops->fb_check_var(&test, info))
		return -EINVAL;
	/* the depth and colour layout asked for, not one the driver chose
	 * instead (rivafb: 24 as 32 bpp, 5-6-5 as 5-5-5 on the Riva 128) */
	if (test.bits_per_pixel != var->bits_per_pixel ||
	    (var->bits_per_pixel > 8 && test.green.length != var->green.length))
		return -EINVAL;
	got = gw_mode_refresh_x100(&test);
	if (got + hz < hz * 100 || got > hz * 100 + hz)   /* within 1 % */
		return -ERANGE;
	*var = test;
	return 0;
}

/* a desktop over several monitors: so many modes side by side and below each other */
static void gw_span(struct fb_info *info, unsigned int *nx, unsigned int *ny)
{
	*nx = *ny = 1;
	if (gwcore_kms && gwcore_kms->span && gwcore_kms->is_kms(info))
		gwcore_kms->span(info, nx, ny);
}

/* w, h: of one monitor */
int gw_mode_timing(struct fb_info *info, unsigned w, unsigned h, unsigned bpp, unsigned hz,
		   struct fb_var_screeninfo *var, int *timing)
{
	const struct fb_videomode *m;
	struct fb_videomode cvt;
	struct fb_var_screeninfo base = info->var;
	static const int order[] = { GW_TIMING_EDID, GW_TIMING_DMT, GW_TIMING_CVT, GW_TIMING_CVTR, GW_TIMING_GTF };
	unsigned int nx, ny;
	int i;

	gw_span(info, &nx, &ny);
	base.xres = w;
	base.yres = h;
	base.xres_virtual = w * nx;
	base.yres_virtual = h * ny;
	base.xoffset = base.yoffset = 0;
	gw_set_depth(&base, bpp);
	base.accel_flags = info->var.accel_flags;

	for (i = 0; i < (int)ARRAY_SIZE(order); i++) {
		int t = order[i];

		*var = base;
		m = NULL;
		switch (t) {
		case GW_TIMING_EDID:
			m = gw_find_edid(info, w, h, hz);
			break;
		case GW_TIMING_DMT:
			m = gw_find_dmt(w, h, hz);
			break;
		case GW_TIMING_CVT:
		case GW_TIMING_CVTR:
			memset(&cvt, 0, sizeof(cvt));
			cvt.xres = w;
			cvt.yres = h;
			cvt.refresh = hz;
			if (!fb_find_mode_cvt(&cvt, 0, t == GW_TIMING_CVTR))
				m = &cvt;
			break;
		case GW_TIMING_GTF:
			var->xres = w;
			var->yres = h;
			if (!fb_get_mode(FB_VSYNCTIMINGS | FB_IGNOREMON, hz, var, info) && !gw_try(info, var, hz)) {
				*timing = t;
				return 0;
			}
			break;
		}
		if (!m)
			continue;
		fb_videomode_to_var(var, m);
		var->xres_virtual = base.xres_virtual;
		var->yres_virtual = base.yres_virtual;
		var->bits_per_pixel = base.bits_per_pixel;
		var->red = base.red;
		var->green = base.green;
		var->blue = base.blue;
		if (!gw_try(info, var, hz)) {
			*timing = t;
			return 0;
		}
	}
	return -EINVAL;
}

void gw_mode_limits(struct fb_info *info, int all_rates, struct gw_limits *lim)
{
	const struct fb_monspecs *m = &info->monspecs;

	memset(lim, 0, sizeof(*lim));
	if (m->hfmax) {
		lim->hfmin = m->hfmin;
		lim->hfmax = m->hfmax;
		lim->vfmin = m->vfmin;
		lim->vfmax = m->vfmax;
		lim->dclkmax = m->dclkmax / 1000;
	} else if (!all_rates) {
		lim->hfmin = 31000;
		lim->hfmax = 135000;
		lim->vfmin = 50;
		lim->vfmax = 240;
	}
}

static int gw_within(const struct gw_limits *lim, const struct fb_var_screeninfo *v)
{
	u64 htot = v->xres + v->left_margin + v->right_margin + v->hsync_len;
	u64 hf = v->pixclock ? 1000000000000ULL / v->pixclock / htot : 0;
	unsigned int vf = gw_mode_refresh_x100(v) / 100;
	unsigned int dclk = v->pixclock ? 1000000000u / v->pixclock : 0;

	if (lim->hfmax && (hf < lim->hfmin || hf > lim->hfmax))
		return 0;
	if (lim->vfmax && (vf < lim->vfmin || vf > lim->vfmax))
		return 0;
	if (lim->dclkmax && dclk > lim->dclkmax)
		return 0;
	return 1;
}

/* the resolutions: GPUWIN's own and the monitor's, ascending */
#define GW_RES_MAX 160
#define GW_HZ_MAX 96

static int gw_all_res(struct fb_info *info, unsigned short out[][2])
{
	int n = ARRAY_SIZE(gw_res), i, k;

	memcpy(out, gw_res, sizeof(gw_res));
	for (i = 0; info->monspecs.modedb && i < info->monspecs.modedb_len; i++) {
		const struct fb_videomode *m = &info->monspecs.modedb[i];

		if ((m->vmode & FB_VMODE_INTERLACED) || m->xres < 320 || m->yres < 200 || m->xres > 16384 ||
		    m->yres > 16384)
			continue;
		for (k = 0; k < n; k++)
			if (out[k][0] > m->xres || (out[k][0] == m->xres && out[k][1] >= m->yres))
				break;
		if ((k < n && out[k][0] == m->xres && out[k][1] == m->yres) || n == GW_RES_MAX)
			continue;
		memmove(out[k + 1], out[k], (n - k) * sizeof(out[0]));
		out[k][0] = m->xres;
		out[k][1] = m->yres;
		n++;
	}
	return n;
}

/* the refresh rates for one of them, ascending, with the monitor's own */
static int gw_all_hz(struct fb_info *info, unsigned w, unsigned h, unsigned short *out)
{
	int n = ARRAY_SIZE(gw_hz), i, k;

	memcpy(out, gw_hz, sizeof(gw_hz));
	for (i = 0; info->monspecs.modedb && i < info->monspecs.modedb_len; i++) {
		const struct fb_videomode *m = &info->monspecs.modedb[i];

		if (m->xres != w || m->yres != h || (m->vmode & FB_VMODE_INTERLACED) || !m->refresh || m->refresh > 1000)
			continue;
		for (k = 0; k < n && out[k] < m->refresh; k++)
			;
		if ((k < n && out[k] == m->refresh) || n == GW_HZ_MAX)
			continue;
		memmove(out + k + 1, out + k, (n - k) * sizeof(out[0]));
		out[k] = m->refresh;
		n++;
	}
	return n;
}

/* a desktop over several monitors: the usual rates and depths are enough */
static bool gw_span_rate(unsigned int hz)
{
	static const u16 usual[] = { 60, 70, 75, 85, 100, 120, 144, 165, 240 };
	int i;

	for (i = 0; i < (int)ARRAY_SIZE(usual); i++)
		if (usual[i] == hz)
			return true;
	return false;
}

int gw_mode_list(struct fb_info *info, const struct gw_limits *lim, struct gw_mode *out, int max)
{
	static unsigned short res[GW_RES_MAX + 1][2], hz[GW_HZ_MAX + 1];
	unsigned int d;
	int n = 0, r, z, nres = gw_all_res(info, res);
	/* a DRM driver checks a mode as a whole (display controller, bandwidth,
	 * watermarks), which takes it a thousand times as long as an fbdev driver;
	 * what works at 32 bits per pixel does at every smaller depth */
	bool kms = gwcore_kms && gwcore_kms->is_kms(info);
	unsigned int nx, ny;

	gw_span(info, &nx, &ny);
	lkpi_quiet++;
	for (r = 0; r < nres && n < max; r++) {
		unsigned w = res[r][0], h = res[r][1];
		int misses = 0, nhz = gw_all_hz(info, w, h, hz), last_edid = -1;

		/* the monitor's highest own rate is always tried */
		for (z = 0; z < nhz; z++)
			if (gw_find_edid(info, w, h, hz[z]))
				last_edid = z;
		for (z = 0; z < nhz && n < max; z++) {
			struct fb_var_screeninfo base;
			int t, found = 0, all = 0, own = gw_find_edid(info, w, h, hz[z]) != NULL;

			if (nx * ny > 1 && ((!own && !gw_span_rate(hz[z])) || w < 640 || h < 480))
				continue;
			if (!own && lim->vfmax && (hz[z] < lim->vfmin || hz[z] > lim->vfmax))
				continue;
			if (kms && (u64)w * h * nx * ny * 4 <= info->fix.smem_len &&
			    !gw_mode_timing(info, w, h, 32, hz[z], &base, &t))
				found = all = 1;
			/* timings are found once with the smallest depth, then checked per depth */
			for (d = 0; d < ARRAY_SIZE(gw_bpp) && n < max; d++) {
				u64 need = (u64)w * h * nx * ny * (gw_bpp[d] == 15 ? 2 : DIV_ROUND_UP(gw_bpp[d], 8));
				struct fb_var_screeninfo var;

				if (need > info->fix.smem_len || (nx * ny > 1 && (gw_bpp[d] == 15 || gw_bpp[d] == 24)))
					continue;
				if (!found) {
					if (gw_mode_timing(info, w, h, gw_bpp[d], hz[z], &base, &t))
						continue;
					found = 1;
					var = base;
				} else {
					var = base;
					var.xres_virtual = w * nx;
					var.yres_virtual = h * ny;
					gw_set_depth(&var, gw_bpp[d]);
					if (!all && gw_try(info, &var, hz[z]) &&
					    gw_mode_timing(info, w, h, gw_bpp[d], hz[z], &var, &t))
						continue;
				}
				/* the monitor's own timings need no check against its limits */
				if (t != GW_TIMING_EDID && !gw_within(lim, &var))
					continue;
				out[n].w = w * nx;
				out[n].h = h * ny;
				out[n].bpp = gw_bpp[d];
				out[n].timing = t;
				out[n].hz = hz[z];
				out[n].hz_x100 = gw_mode_refresh_x100(&var);
				out[n].pixclock_khz = var.pixclock ? 1000000000u / var.pixclock : 0;
				n++;
			}
			/* the pixel clock only grows with the refresh rate: stop after
			 * a run of rates the GPU cannot reach at any depth */
			if (!found && hz[z] >= 60 && ++misses >= 4 && z >= last_edid)
				break;
			if (found)
				misses = 0;
		}
	}
	lkpi_quiet--;
	return n;
}

int gw_mode_set(struct fb_info *info, unsigned w, unsigned h, unsigned bpp, unsigned hz)
{
	struct fb_var_screeninfo var;
	unsigned int nx, ny;
	int t, r;

	gw_span(info, &nx, &ny);
	if (w % nx || h % ny)
		return -EINVAL;
	r = gw_mode_timing(info, w / nx, h / ny, bpp, hz, &var, &t);
	if (r)
		return r;
	var.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
	return fb_set_var(info, &var);
}
