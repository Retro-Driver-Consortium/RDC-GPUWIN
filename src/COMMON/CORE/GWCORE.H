/*
 * GPUWIN core interface (GWHW): what every Windows front-end (Win3.x and 9x
 * display drivers, NT miniports, WDDM kernel drivers) calls to drive a GPU.
 * It hides whether the GPU runs on a ported Linux fbdev or DRM/KMS driver.
 *
 * Only plain C types are used here, so front-end code that includes Windows
 * headers never sees a Linux header.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWCORE_H
#define GPUWIN_GWCORE_H

#define GWCORE_VERSION 1
#define GWCORE_MAX_MODES 6144

/* pixel formats */
#define GW_FMT_P8       1   /* 8-bit palette */
#define GW_FMT_RGB555   2
#define GW_FMT_RGB565   3
#define GW_FMT_RGB888   4   /* 24 bpp, B G R in memory */
#define GW_FMT_XRGB8888 5

/* accelerated operation flags returned by gwcore_info */
#define GW_CAP_FILL     0x0001
#define GW_CAP_COPY     0x0002
#define GW_CAP_MONO     0x0004   /* monochrome to colour expansion */
#define GW_CAP_CURSOR   0x0008   /* hardware cursor */
#define GW_CAP_CURSOR_NOINV 0x0100 /* ...that cannot invert: shapes with inverted pixels
                                    * are refused (the system draws those) */
#define GW_CAP_PAN      0x0010
#define GW_CAP_BLANK    0x0020   /* DPMS states */
#define GW_CAP_DIRECTLUT 0x0040  /* direct-colour modes go through the palette */
#define GW_CAP_MONO_TRANS 0x0200 /* colour expansion with a transparent background:
				    gwcore_mono with bg GW_MONO_TRANSPARENT */
#define GW_MONO_TRANSPARENT 0xFFFFFFFFu
#define GW_CAP_GAMMA    0x0400   /* a colour ramp in 15 to 32 bpp modes (gwcore_set_gamma) */
#define GW_CAP_FLUSH    0x0080   /* drawing straight into the frame buffer is
				    shown after gwcore_flush (DRM drivers
				    with a shadow buffer) */

struct gwcore_info {
	unsigned int size;              /* sizeof(struct gwcore_info) */
	unsigned short vendor, device, subvendor, subdevice;
	unsigned char revision;
	unsigned char bus, slot, func;
	char name[64];                  /* driver's chip name, e.g. "ATI264CT (Mach64 CT)" */
	char driver[16];                /* Linux driver, e.g. "atyfb" */
	unsigned long long fb_phys;     /* frame buffer */
	unsigned int fb_size;           /* bytes usable for the desktop and off-screen */
	unsigned long long mmio_phys;
	unsigned int mmio_size;
	unsigned int caps;              /* GW_CAP_* */
	unsigned int cursor_w, cursor_h;
	unsigned char edid[256];        /* 0 if none */
	unsigned int edid_len;
	void *fb_virt;                  /* kernel address of the frame buffer; the
					   only address where fb_phys is 0 (a DRM
					   buffer in system memory) */
	unsigned int irq_route;         /* GW_IRQ_* (GWOS.H): how the device's interrupt arrives */
	unsigned int vram_kb;           /* the card's memory (fb_size may be the desktop's part of it only);
					   0 for graphics in system memory */
};

struct gwcore_mode {
	unsigned short w, h;
	unsigned char bpp;              /* 8, 15, 16, 24, 32 */
	unsigned char format;           /* GW_FMT_* */
	unsigned short hz;              /* nominal refresh rate */
	unsigned short hz_x100;         /* programmed refresh rate, 1/100 Hz */
	unsigned char timing;           /* GW_TIMING_* (GWMODE.H) */
	unsigned char layout;           /* GW_LAYOUT_RIGHT, _BELOW: a desktop over several monitors */
	unsigned int pixclock_khz;
};

/* How the monitors of an adapter are used. A desktop over several monitors is one
 * mode as wide (RIGHT) or as high (BELOW) as all of them, each in the same
 * mode. With more than one monitor gwcore_modes offers those sizes after the
 * usual ones, and gwcore_set_mode takes the layout a size needs: the choice
 * of gwcore_set_layout comes first where several fit. */
#define GW_LAYOUT_SAME  0       /* the same picture on every monitor */
#define GW_LAYOUT_RIGHT 1       /* one desktop, the monitors side by side */
#define GW_LAYOUT_BELOW 2       /* one desktop, the monitors below each other */
#define GW_LAYOUT_ONLY  3       /* one monitor, the others dark */

struct gwcore_display {
	char connector[16];             /* "HDMI-A-1", "DP-2", "VGA-1" */
	unsigned char on;
	unsigned char reserved[3];
	short x, y;                     /* its part of the desktop */
	unsigned short w, h, hz_x100;
	unsigned short width_mm, height_mm;
	unsigned short edid_len;
	unsigned char edid[256];
};

struct gwcore_cur {                     /* the mode that is set */
	struct gwcore_mode mode;
	unsigned int pitch;             /* bytes per line */
	unsigned int offset;            /* first visible byte in the frame buffer */
	unsigned int red_mask, green_mask, blue_mask;
};

/* Start every ported driver (their module_init calls) on the PCI functions
 * the OS gave GPUWIN; returns the number of adapters found. Called again
 * after the OS gave another function, it starts that one; adapter numbers
 * already handed out do not change. */
int gwcore_init(void);
void gwcore_exit(void);
void gwcore_service(void);        /* GWOS service: interrupts, polling, timers */
void gwcore_irq_lost(int route);
void gwcore_set_debug(int level);   /* before gwcore_init: 2 adds the DRM debug output */  /* the OS lost a route (GW_IRQ_*): polled from now on */

int gwcore_count(void);
/* adapter number of a PCI function, -1 if no driver runs it */
int gwcore_find(unsigned bus, unsigned slot, unsigned func);
int gwcore_info(int adapter, struct gwcore_info *info);

/* Mode list with monitor limits; all_rates also offers rates beyond the
 * default caps when the monitor has no EDID. */
int gwcore_modes(int adapter, int all_rates, struct gwcore_mode *out, int max);
/* what gwcore_modes' answer depends on (the driver, the frame buffer, the
 * monitor, this build): a front-end may keep the list under it and skip the
 * slow mode tests at the next start */
unsigned int gwcore_modes_key(int adapter, int all_rates);
int gwcore_set_mode(int adapter, unsigned w, unsigned h, unsigned bpp, unsigned hz, struct gwcore_cur *cur);
int gwcore_get_mode(int adapter, struct gwcore_cur *cur);
/* The connected monitors (their number; 1 without a name for drivers that know one only)
 * and how the next mode set uses them; which: the monitor of GW_LAYOUT_ONLY, from 0.
 * When other monitors are used than before, the screen is dark until that mode set. */
int gwcore_displays(int adapter, struct gwcore_display *out, int max);
int gwcore_set_layout(int adapter, int layout, int which);
/* Back to the state the firmware left (VGA text) before the OS takes over. */
int gwcore_restore(int adapter);

int gwcore_set_palette(int adapter, unsigned first, unsigned count, const unsigned char *rgb);
/* The colour ramp of 15 to 32 bpp modes: R, G, B for each of 256 levels. It stays
 * over mode sets of DRM drivers; fbdev drivers get it again after one. */
int gwcore_set_gamma(int a, const unsigned char *rgb);
int gwcore_pan(int adapter, unsigned x, unsigned y);
int gwcore_blank(int adapter, int level);   /* 0 on, 1 standby, 2 suspend, 3 off */

/* Accelerated drawing in the visible frame buffer, colours in the mode's
 * pixel format (palette index in 8 bpp). rop is a GDI ROP2 code (R2_*). */
int gwcore_fill(int adapter, int x, int y, int w, int h, unsigned int color, int rop2);
int gwcore_copy(int adapter, int dx, int dy, int sx, int sy, int w, int h);
int gwcore_mono(int adapter, int x, int y, int w, int h, const unsigned char *bits, int stride,
		unsigned int fg, unsigned int bg);
int gwcore_sync(int adapter);
/* a rectangle the front-end drew straight into the frame buffer
 * (GW_CAP_FLUSH): the driver shows it */
int gwcore_flush(int adapter, unsigned x, unsigned y, unsigned w, unsigned h);
/* What the driver core draws itself (fills, copies, images) on an adapter that needs
 * gwcore_flush is offered here first: a front end that collects the areas and shows them
 * once a refresh returns 1, and calls gwcore_flush later. NULL: shown at once. */
extern int (*gwcore_collect)(int adapter, unsigned x, unsigned y, unsigned w, unsigned h);

/* GWKMS, GPUWIN's DRM client, registers these when the build has DRM */
struct fb_info;
struct gw_kms_ops {
	int (*is_kms)(struct fb_info *info);
	int (*needs_flush)(struct fb_info *info);
	void (*flush)(struct fb_info *info, unsigned x, unsigned y, unsigned w, unsigned h);
	/* the connected displays (each EDID) into a hash, for gwcore_modes_key */
	unsigned int (*displays_key)(struct fb_info *info, unsigned int h);
	int (*off)(struct fb_info *info);       /* every CRTC off: the next mode is set in full */
	unsigned int (*vram_kb)(struct fb_info *info);  /* the card's memory */
	/* the ramp of 15 to 32 bpp modes (NULL: is there one?); 0 done */
	int (*gamma)(struct fb_info *info, const unsigned char *rgb);
	/* the monitors side by side and below each other in one desktop */
	void (*span)(struct fb_info *info, unsigned int *nx, unsigned int *ny);
	int (*set_layout)(struct fb_info *info, int layout, int which);
	int (*displays)(struct fb_info *info, struct gwcore_display *out, int max);
};
extern const struct gw_kms_ops *gwcore_kms;

/* Hardware cursor: 1 bit per pixel AND and XOR planes, Windows layout. */
int gwcore_cursor_shape(int adapter, int w, int h, int hot_x, int hot_y,
			const unsigned char *and_mask, const unsigned char *xor_mask);
int gwcore_cursor_move(int adapter, int x, int y);
int gwcore_cursor_show(int adapter, int show);

/* GWDRM: the adapter's DRM device for user-mode drivers (Mesa), as a DRM
 * file: open (render node), ioctl, the pages of an mmap, close. -ENODEV
 * for fbdev adapters. Pointers in an ioctl's argument are the calling
 * process's; the front-end maps a mapping's frames into that process. */
struct gwdrm_file;
struct gwdrm_map;
#define GW_DRM_MAP_IO      1    /* every page in a PCI aperture (video memory): write-combined */
#define GW_DRM_MAP_MIXED   2    /* apertures and system memory: uncached */
int gwcore_drm_open(int adapter, struct gwdrm_file **f);
/* the ioctl's result: 0 or a negative Linux errno */
int gwcore_drm_ioctl(struct gwdrm_file *f, unsigned int cmd, void *arg);
/* phys: the physical address of each page, up to max_pages (the mapping's
 * size / 4096); flags: GW_DRM_MAP_* */
int gwcore_drm_map(struct gwdrm_file *f, unsigned long long offset, __SIZE_TYPE__ size, struct gwdrm_map **m,
		   unsigned long long *phys, __SIZE_TYPE__ max_pages, unsigned int *flags);
void gwcore_drm_unmap(struct gwdrm_file *f, struct gwdrm_map *m);
void gwcore_drm_close(struct gwdrm_file *f);

#endif /* GPUWIN_GWCORE_H */
