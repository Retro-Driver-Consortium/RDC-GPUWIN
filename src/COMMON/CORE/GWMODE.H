/*
 * GPUWIN mode list: every resolution, colour depth and refresh rate the GPU,
 * its driver and the monitor accept, with exact timings.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWMODE_H
#define GPUWIN_GWMODE_H

struct fb_info;
struct fb_var_screeninfo;

#define GW_TIMING_DMT  1   /* VESA Display Monitor Timings entry */
#define GW_TIMING_CVT  2   /* VESA Coordinated Video Timings */
#define GW_TIMING_CVTR 3   /* CVT with reduced blanking (digital displays) */
#define GW_TIMING_GTF  4   /* VESA Generalized Timing Formula */
#define GW_TIMING_EDID 5   /* detailed timing from the monitor */

struct gw_mode {
	unsigned short w, h;
	unsigned char bpp;          /* 8, 15, 16, 24, 32 */
	unsigned char timing;       /* GW_TIMING_* */
	unsigned short hz_x100;     /* refresh rate the driver programs, 1/100 Hz */
	unsigned short hz;          /* nominal refresh rate */
	unsigned int pixclock_khz;
};

/* Fill var with exact timings for w x h at hz; returns 0 or -EINVAL. */
int gw_mode_timing(struct fb_info *info, unsigned w, unsigned h, unsigned bpp, unsigned hz,
		   struct fb_var_screeninfo *var, int *timing);

/* Refresh rate in 1/100 Hz of the timings in var. */
unsigned int gw_mode_refresh_x100(const struct fb_var_screeninfo *var);

/* Monitor limits; zero fields mean "no limit known". */
struct gw_limits {
	unsigned int hfmin, hfmax;      /* horizontal frequency, Hz */
	unsigned int vfmin, vfmax;      /* vertical frequency, Hz */
	unsigned int dclkmax;           /* pixel clock, kHz */
};

/* Limits from the monitor's EDID, or GPUWIN's defaults when there is none
 * (31.5-135 kHz, 50-240 Hz); all_rates removes the default caps. */
void gw_mode_limits(struct fb_info *info, int all_rates, struct gw_limits *lim);

/* Build the list of modes; returns the number written to out. */
int gw_mode_list(struct fb_info *info, const struct gw_limits *lim, struct gw_mode *out, int max);

/* Program a mode from the list (or any w, h, bpp, hz). */
int gw_mode_set(struct fb_info *info, unsigned w, unsigned h, unsigned bpp, unsigned hz);

#endif /* GPUWIN_GWMODE_H */
