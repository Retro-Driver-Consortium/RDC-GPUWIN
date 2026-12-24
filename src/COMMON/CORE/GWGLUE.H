/*
 * GPUWIN core: per-driver glue. A ported Linux driver whose fbdev
 * interface does not cover something GWCORE needs (the Windows cursor
 * format, the firmware state for a switch back to VGA text) gets a small
 * glue file that registers these functions from an initcall.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWGLUE_H
#define GPUWIN_GWGLUE_H

struct fb_info;
struct pci_dev;

struct file;

struct gw_glue {
	const char *driver;     /* pci_driver name */
	bool ramp;              /* fbdev: FB_VISUAL_DIRECTCOLOR above 8 bpp, i.e. the palette is
				 * the colour ramp of those modes (known before one is set) */
	int cursor_w, cursor_h; /* size of the hardware cursor sprite */
	/* cursor in the driver's own format from 1 bpp AND/XOR planes
	 * (Windows layout); 0 if done */
	int (*cursor_shape)(struct fb_info *info, int w, int h, const unsigned char *and_mask,
			    const unsigned char *xor_mask);
	/* cursor_shape's cursor cannot invert: such shapes are refused, the
	 * system draws them (GW_CAP_CURSOR_NOINV) */
	bool cursor_noinv;
	/* hardware back to the state the firmware left (VGA text) */
	int (*restore)(struct fb_info *info);
	/* before GPUWIN sets a mode after restore: undo what restore did
	 * behind the driver's back, so that the driver finds the hardware as
	 * it left it (optional) */
	void (*leave_text)(struct fb_info *info);
	/* right before the driver's probe: firmware state that the driver
	 * itself does not save (optional) */
	void (*save)(struct pci_dev *pdev);
	/* once per adapter, before GPUWIN sets a mode: what the glue adds to
	 * the driver (fb_ops with acceleration or a cursor, reserved video
	 * memory); optional */
	void (*attach)(struct fb_info *info);
	/* highest pixel clock the driver can set (kHz), for drivers whose
	 * check_var accepts more than set_par can program; optional */
	unsigned int (*max_pixclock_khz)(struct fb_info *info);
	/* whether the driver is to take this device, where two drivers GPUWIN
	 * builds both match it (rivafb and nvidiafb); optional, yes if absent */
	int (*accept)(struct pci_dev *pdev);
	/* colour expansion that leaves the background: image->fg_color where
	 * a bit is set, nothing where it is clear (transparent text); 0 if
	 * drawn. fbdev's fb_imageblit always draws the background too.
	 * Optional */
	int (*mono_trans)(struct fb_info *info, const struct fb_image *image);
	/* DRM drivers that are not atomic (radeon): pixel formats the CRTC
	 * scans out beyond its primary plane's list (the legacy primary
	 * helper advertises XRGB8888 and ARGB8888 alone); 0-terminated,
	 * optional */
	const u32 *kms_formats;
	/* DRM drivers: the scan-out pitch alignment in bytes (0: 64) */
	u32 kms_pitch_align;
	/* DRM drivers: front-ends draw into system memory of GWKMS's own, in
	 * every depth, and what they drew goes into the buffer on the screen,
	 * which is XRGB8888 (vmwgfx moves buffers when it shows them) */
	bool kms_shadow;
	/* DRM drivers: the 8 bpp palette goes into DEGAMMA_LUT where the CRTC
	 * has one, GAMMA_LUT stays the identity */
	bool kms_c8_degamma;
	/* DRM drivers: drawing with the GPU in the frame buffer (gwkms_bo),
	 * queued; pitch in bytes, cpp bytes a pixel, value the pixel (its
	 * bits repeated to 32 for 8 and 16 bpp). 0 when queued; otherwise
	 * GWKMS draws with the CPU (after kms_sync). kms_sync: the queued
	 * drawing done, before the CPU touches the frame buffer */
	int (*kms_fill)(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value);
	int (*kms_copy)(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy,
			u32 w, u32 h);
	void (*kms_sync)(struct fb_info *info);
	/* whether kms_fill and kms_copy draw on this device in the mode set */
	bool (*kms_accel)(struct fb_info *info);
	/* DRM drivers: the GPU did not finish the work of a program (its DRM
	 * file) in time: what the rings and queues wait for, into the log */
	void (*kms_report)(struct file *filp);
};

void gwcore_glue_register(const struct gw_glue *g);
/* the glue of a pci_driver name, NULL if none */
const struct gw_glue *gwcore_glue_find(const char *driver);

/* registers a glue ahead of every driver initcall, so that its save hook
 * sees the probe of a driver built in the same file */
#define gw_glue_initcall(fn) \
	static const struct lkpi_initcall __lkpi_ic_##fn __used LKPI_INITCALL_ALIGN __section(LKPI_INIT_SECTION) = \
		{ fn, NULL, "@" #fn }

#endif /* GPUWIN_GWGLUE_H */
