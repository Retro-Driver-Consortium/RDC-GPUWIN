/*
 * GPUWIN for Windows NT: requests of the display driver (GPUWIN.DLL) and
 * the control panel to the miniport (GPUWIN.SYS), beside the standard
 * IOCTL_VIDEO_* ones.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWNTIO_H
#define GPUWIN_GWNTIO_H

#define GWNT_CTL(f) (((0x23UL) << 16) | ((0x900UL + (f)) << 2))  /* FILE_DEVICE_VIDEO, METHOD_BUFFERED */

#define IOCTL_GW_GET_INFO     GWNT_CTL(0)   /* out: GWNT_INFO */
#define IOCTL_GW_FILL         GWNT_CTL(1)   /* in: GWNT_FILL[n] */
#define IOCTL_GW_COPY         GWNT_CTL(2)   /* in: GWNT_COPY[n] */
#define IOCTL_GW_MONO         GWNT_CTL(3)   /* in: GWNT_MONO + bits */
#define IOCTL_GW_SYNC         GWNT_CTL(4)
#define IOCTL_GW_PAN          GWNT_CTL(5)   /* in: ULONG x, y */
#define IOCTL_GW_BLANK        GWNT_CTL(6)   /* in: ULONG level 0..3 */
#define IOCTL_GW_GET_DISPLAYS GWNT_CTL(13)  /* out: GWNT_DISPLAYS */
#define IOCTL_GW_SET_LAYOUT   GWNT_CTL(14)  /* in: GWNT_LAYOUT; kept in the registry (Gpuwin.Layout) */
#define IOCTL_GW_GET_OPTIONS  GWNT_CTL(7)   /* out: GWNT_OPTIONS */
#define IOCTL_GW_DEBUG        GWNT_CTL(8)   /* in: text for the debug log (display driver) */
#define IOCTL_GW_SET_START    GWNT_CTL(9)   /* in: ULONG byte offset of the display start (DirectDraw flip) */
#define IOCTL_GW_SET_BANK     GWNT_CTL(10)  /* banked modes: not offered by GPUWIN, always fails */
#define IOCTL_GW_FLUSH        GWNT_CTL(11)  /* in: GWNT_RECT drawn into a frame buffer in system
                                               memory (GW_CAP_FLUSH): shown at the next refresh */

#define IOCTL_GW_SET_GAMMA    GWNT_CTL(12)  /* in: 768 bytes, 256 red, 256 green, 256 blue: the display's
                                               colour ramp in 15 to 32 bpp modes (GW_CAP_GAMMA) */

/* registry values in the device key of the miniport (NT 3.x/4.0:
   Services\gpuwin\Device0, 2000/XP: Control\Video\{..}\0000) */
#define GW_REG_DEBUG     L"Gpuwin.Debug"      /* DWORD: debug output to port E9h */
#define GW_REG_LAYOUT    L"Gpuwin.Layout"     /* DWORD: several monitors, GWNT_LAYOUT_* | which << 8 */
#define GW_REG_ALLRATES  L"Gpuwin.AllRates"   /* DWORD: refresh rates beyond the monitor's limits */
#define GW_REG_HWCURSOR  L"Gpuwin.HwCursor"   /* DWORD: hardware pointer (default 1) */
#define GW_REG_ACCEL     L"Gpuwin.Accel"      /* DWORD: GPU drawing for GDI (default 1) */
#define GW_REG_IRQROUTE  L"Gpuwin.IrqRoute"   /* DWORD: best interrupt route allowed: 4 MSI-X (default),
						 3 MSI, 2 INTx, 1 polling only */
#define GW_REG_POLLUS    L"Gpuwin.PollUs"     /* DWORD: poll period without an interrupt, us (default 1000) */
#define GW_REG_ROTATE    L"Gpuwin.Rotate"     /* DWORD: 0, 90, 180, 270 degrees clockwise */
#define GW_REG_SHADOW    L"Gpuwin.Shadow"     /* DWORD: shadow frame buffer: 0 auto, 1 on, 2 off */
#define GW_REG_GAMMA     L"Gpuwin.Gamma"      /* DWORD: 1/100 (100 = 1.0, 30 - 300) */
#define GW_REG_BRIGHT    L"Gpuwin.Brightness" /* DWORD: -100 .. 100, stored + 1000 */
#define GW_REG_CONTRAST  L"Gpuwin.Contrast"   /* DWORD: percent (100 = normal, 20 - 300) */
#define GW_REG_LUT       L"Gpuwin.Lut"        /* REG_BINARY 768: red, green, blue tables made from the three above */
#define GW_REG_SCALE     L"Gpuwin.Scale"      /* DWORD: small modes scaled to the native mode: 0 off, 1 aspect, 2 full */

/* VIDEO_MODE_INFORMATION.DriverSpecificAttributeFlags */
#define GW_BANKED_FLAG   0x80000000UL       /* never set by GPUWIN */
#define GW_SCALED_FLAG   0x40000000UL       /* desktop scaled into VideoMemoryBitmapWidth x Height */
#define GW_TURNED_FLAG   0x20000000UL       /* the display driver's turned copy of a mode */

#define GWNT_INFO_VERSION 2

typedef struct {
	unsigned int version;           /* GWNT_INFO_VERSION */
	unsigned int caps;              /* GW_CAP_* (GWCORE.H) */
	unsigned short vendor, device, subvendor, subdevice;
	unsigned char revision, bus, slot, func;
	char name[64];
	char driver[16];
	unsigned int fb_size;
	unsigned int cursor_w, cursor_h;
	unsigned int edid_len;
	unsigned char edid[256];
	unsigned int nmodes;
	unsigned int cur_mode;          /* index of the mode that is set, ~0 if none */
	unsigned int cur_pitch;
	unsigned int cur_hz_x100;       /* refresh rate that is programmed */
	unsigned int cur_pixclock_khz;
	unsigned int vram_kb;           /* the card's memory, 0: system memory */
	unsigned int irq_used;          /* how its interrupt arrives: 4 MSI-X, 3 MSI, 2 INTx, 1 polling, 0 none */
} GWNT_INFO;

/* every mode of the driver (NT 3.1 has no function that lists them) */
typedef struct {
	unsigned short w, h, bpp, hz;
} GWNT_MODE;
typedef struct {
	unsigned int n;                 /* all there are; as many as fit follow */
	GWNT_MODE m[1];
} GWNT_MODES;

typedef struct {
	int l, t, r, b;
} GWNT_RECT;

typedef struct {
	int x, y, w, h;
	unsigned int color;             /* in the pixel format of the mode */
} GWNT_FILL;

typedef struct {
	int dx, dy, sx, sy, w, h;
} GWNT_COPY;

typedef struct {
	int x, y, w, h;
	unsigned int fg, bg;
	unsigned int stride;            /* bytes per line of bits[] */
	/* followed by stride * h bytes of 1 bpp bits, MSB first */
} GWNT_MONO;

/* ExtEscape codes of the display driver (GWPANEL and other tools) */
#define GWESC_GET_INFO      0x47570001      /* out: GWNT_INFO */
#define GWESC_GET_OPTIONS   0x47570002      /* out: GWNT_OPTIONS */
#define GWESC_GET_MODES     0x47570003      /* out: GWNT_MODES */
#define GWESC_GET_DISPLAYS  0x47570005      /* out: GWNT_DISPLAYS */
#define GWESC_SET_LAYOUT    0x47570006      /* in: GWNT_LAYOUT; the mode is set again at once when
                                             * its size stays; a desktop over several monitors is
                                             * a mode of its own (GWNT_MODES lists its size) */

/* the monitors of the adapter and how they are used */
#define GWESC_WANT_MODE     0x47570007      /* in: GWNT_MODE; NT 4.0, whose list is short: this mode is in it from
					       now on (the same size and depth; hz 0 = every rate) */
#define GWNT_LAYOUT_SAME  0     /* the same picture on every monitor */
#define GWNT_LAYOUT_RIGHT 1     /* one desktop, side by side */
#define GWNT_LAYOUT_BELOW 2     /* one desktop, below each other */
#define GWNT_LAYOUT_ONLY  3     /* only one: which, from 0 */
#define GWNT_WHICH_LATER  0x80  /* added to "which": the caller sets another size right after,
				   so the screen is not set again in the old one */
typedef struct {
	unsigned int layout, which;
} GWNT_LAYOUT;
typedef struct {
	char connector[16];             /* "HDMI-A-1", "VGA-1"; empty: the driver knows one monitor only */
	unsigned int on;
	int x, y;                       /* its part of the desktop */
	unsigned int w, h, hz_x100;
	unsigned int width_mm, height_mm;
	unsigned int edid_len;
	unsigned char edid[256];
} GWNT_DISPLAY;
typedef struct {
	unsigned int size;              /* sizeof(GWNT_DISPLAYS) */
	unsigned int n;
	GWNT_LAYOUT layout;
	GWNT_DISPLAY d[8];
} GWNT_DISPLAYS;

/* the options of the registry values above, as the miniport read them */
typedef struct {
	unsigned int size;              /* sizeof(GWNT_OPTIONS) */
	unsigned int debug;
	unsigned int all_rates;
	unsigned int hw_cursor;
	unsigned int accel;
	unsigned int rotate;            /* 0, 90, 180, 270 */
	unsigned int shadow;            /* 1: shadow frame buffer (auto resolved) */
	unsigned int gamma;             /* 1/100 */
	int bright;                     /* -100 .. 100 */
	unsigned int contrast;          /* percent */
	unsigned int scale;             /* 0 off, 1 keep aspect, 2 full screen */
	unsigned int emulator;          /* a virtual machine's adapter */
	unsigned int lut_on;            /* lut is not the identity */
	unsigned char lut[3][256];      /* red, green, blue */
	unsigned int irq_route;         /* GW_IRQ_* allowed (Gpuwin.IrqRoute) */
	unsigned int poll_us;           /* Gpuwin.PollUs */
} GWNT_OPTIONS;

#endif /* GPUWIN_GWNTIO_H */
