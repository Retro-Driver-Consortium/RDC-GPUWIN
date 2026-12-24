/*
 * GPUWIN for Windows 3.x (386 enhanced mode) and Windows 95/98/ME: the
 * interface between the display driver (GPUWIN.DRV, 16-bit) and the
 * GPUWIN VxD (GPUWIN.386), which runs the ported Linux drivers.
 *
 * The display driver gets the VxD's protected-mode API entry with
 * INT 2Fh AX=1684h BX=GWV_DEVICE_ID and calls it with AX = function and
 * the other registers as listed. Larger data goes through the mailbox, a
 * fixed, page-locked buffer the driver hands over once (GWV_SETBUF). On
 * return AX = 0 when done, else a GWV_E_* code.
 *
 * Both a 16-bit (Open Watcom) and a 32-bit (GCC) compiler read this file:
 * only char, short and long (32 bits on both) are used, no int.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWVXDAPI_H
#define GPUWIN_GWVXDAPI_H

#define GWV_DEVICE_ID   0x3C47      /* VxD device number of GPUWIN.386 and GWAMD.386 */
#define GWV_ID_INTEL    0x3C48      /* GWINTEL.386: the driver takes the number of its own file name */
#define GWV_ID_NV       0x3C49      /* GWNV.386 */
#define GWV_ID_VIRT     0x3C4A      /* GWVIRT.386 */
#define GWV_ID_OTHER    0x3C4B      /* GWOTHER.386 */
#define GWV_VERSION     1

#define GWV_GETVER      0x0000      /* -> BX = GWV_VERSION */
#define GWV_SETBUF      0x0001      /* ES:DI = mailbox, CX = its size in bytes */
#define GWV_INIT        0x0002      /* start the GPU drivers -> BX = adapters */
#define GWV_INFO        0x0003      /* BX = adapter -> mailbox: GWV_INFO_T */
#define GWV_MODES       0x0004      /* BX = adapter, CX = first -> mailbox: GWV_MODE_T[],
				       DX = entries written, SI = total */
#define GWV_SETMODE     0x0005      /* BX = adapter, mailbox: GWV_SETMODE_T -> GWV_CUR_T */
#define GWV_RESTORE     0x0006      /* BX = adapter: back to the firmware's VGA text */
#define GWV_PALETTE     0x0007      /* BX = adapter, CX = first, DX = count; mailbox: R, G, B bytes */
#define GWV_FILL        0x0008      /* BX = adapter, CX = count; mailbox: GWV_FILL_T[] */
#define GWV_COPY        0x0009      /* BX = adapter, CX = count; mailbox: GWV_COPY_T[] */
#define GWV_MONO        0x000A      /* BX = adapter; mailbox: GWV_MONO_T, then the bits */
#define GWV_SYNC        0x000B      /* BX = adapter */
#define GWV_CURSOR      0x000C      /* BX = adapter; mailbox: GWV_CURSOR_T, AND mask, XOR mask */
#define GWV_CURMOVE     0x000D      /* BX = adapter, CX = x, DX = y (signed) */
#define GWV_CURSHOW     0x000E      /* BX = adapter, CX = 0 hide, 1 show */
#define GWV_PAN         0x000F      /* BX = adapter, CX = x, DX = y */
#define GWV_BLANK       0x0010      /* BX = adapter, CX = 0 on, 1 standby, 2 suspend, 3 off */
#define GWV_LOG         0x0011      /* mailbox: text for the debug log (port E9h) */
#define GWV_LOAD        0x0012      /* Windows 3.x GPUWIN.386 only: CX = step, see GWVXD.ASM
                                       (0 begin, 1 data, 2 relocations, 3 done) */

#define GWV_FLUSH       0x0013      /* BX = adapter; mailbox: GWV_COPY_T, its dx, dy, w, h: drawn
				       into a frame buffer in system memory (GWV_CAP_FLUSH) */

#define GWV_GAMMA       0x0014      /* BX = adapter; mailbox: R, G, B bytes for each of 256 levels: the ramp of
				       a 15 to 32 bpp mode (GWV_PALETTE is for 8 bpp) */

#define GWV_FLUSHR      0x0015      /* GWV_FLUSH of adapter 0 without the mailbox, which the interrupted
				       program may be using: BX = x, CX = y, DX = w, SI = h (the pointer,
				       from the mouse interrupt) */

#define GWV_SCREEN      0x0016      /* GPUWIN.386 itself, with or without a GPU: BX = 1 Windows' screen is on in a
				       mode of the video BIOS, 0 it is not (it watches the mode sets of
				       MS-DOS boxes meanwhile) */

/* The mode list, for a file of the display driver's: testing every mode takes a
 * DRM driver (Radeon HD, GeForce 8, ...) seconds, so only the first start with
 * a card, a monitor and a driver does it. Records of GWV_MREC bytes. */
#define GWV_MODESGET    0x0017      /* BX = adapter, CX = first -> mailbox: DWORD key, records; DX = how many,
				       SI = all; CX = FFFFh: the key only */
#define GWV_MODESPUT    0x0018      /* BX = adapter, CX = first, DX = how many; mailbox: DWORD all, records */
#define GWV_MREC        16

/* several monitors on one adapter */
#define GWV_DISPLAYS    0x0019      /* BX = adapter, CX = which, from 0 -> mailbox: GWV_DISPLAY_T; DX = how many
				       there are, SI = the layout as GWV_LAYOUT takes it */
#define GWV_LAYOUT      0x001A      /* BX = adapter, CX = GW_LAYOUT_* of GWCORE.H (0 the same picture, 1 one
				       desktop side by side, 2 below each other, 3 one only) | which << 8;
				       the mode that is set is set again when its size fits */

#define GWV_MODESOF     0x001B      /* BX = adapter, CX = width, DX = height -> mailbox: the modes of this size only
				       (GWV_MODE_T, as many as fit); DX = how many */

#define GWV_SND         0x001C      /* BX = adapter, ES:DI = GWSND_REQ and its data (SND/GWSND.H), CX = their bytes
				       (not the mailbox: the sound driver works beside the display driver) */

/* GWDOS.COM only (Windows 1.x/2.x and real mode): the driver reaches video
 * memory through these; offsets count from the first visible byte */
#define GWV_PUT         0x0020      /* ES:DI = bytes, CX = how many, DX:BX = offset */
#define GWV_GET         0x0021      /* the same, screen to ES:DI */
#define GWV_GETLOG      0x0022      /* ES:DI, CX = room, DX:BX = from -> CX = bytes, DX:BX = next */

/* GWDOS.COM is there: INT 2Fh AX=GWD_MUX BX=GWD_MAGIC answers AX = GWD_MAGIC,
 * ES:DI = the entry (far, real mode), called as the VxD's */
#define GWD_MUX         0xB57E
#define GWD_MAGIC       0x4757

#define GWV_E_FUNC      0x0001      /* unknown function */
#define GWV_E_NOBUF     0x0002      /* no mailbox, or too small */
#define GWV_E_ADAPTER   0x0003      /* no such adapter */
#define GWV_E_FAILED    0x0004      /* the driver refused */
#define GWV_E_NOTLOADED 0x0005      /* Windows 3.x: GPUWIN.BIN not handed over yet (GWV_LOAD) */
#define GWV_E_V86       0x0006      /* GWDOS.COM: the processor is in virtual 8086 mode */
#define GWV_E_BUSY      0x0007      /* GWDOS.COM: called while a call runs */

/* capabilities (the same bits as GW_CAP_* of GWCORE.H) */
#define GWV_CAP_FILL    0x0001
#define GWV_CAP_COPY    0x0002
#define GWV_CAP_MONO    0x0004
#define GWV_CAP_CURSOR  0x0008
#define GWV_CAP_PAN     0x0010
#define GWV_CAP_BLANK   0x0020
#define GWV_CAP_FLUSH   0x0080   /* drawing is shown after GWV_FLUSH */
#define GWV_CAP_GAMMA   0x0400   /* GWV_GAMMA works */
#define GWV_CAP_MONO_TRANS 0x0200   /* GWV_MONO with bg GWV_MONO_TRANSPARENT leaves the background */
#define GWV_MONO_TRANSPARENT 0xFFFFFFFFUL

#pragma pack(push, 1)

typedef struct {
	unsigned short vendor, device, subvendor, subdevice;
	unsigned char revision, bus, slot, func;
	char name[64];
	char driver[16];
	unsigned long fb_phys;          /* frame buffer (below 4 GB) */
	unsigned long fb_phys_hi;
	unsigned long fb_size;
	unsigned long caps;             /* GWV_CAP_* */
	unsigned short cursor_w, cursor_h;
	unsigned short edid_len;
	unsigned char edid[256];
	unsigned long fb_virt;          /* fb_phys is 0: the kernel address (GWV_CAP_FLUSH) */
	unsigned long vram_kb;          /* the card's memory, 0: system memory */
	unsigned short irq_used;        /* 4 MSI-X, 3 MSI, 2 INTx, 1 polling, 0 none */
} GWV_INFO_T;

typedef struct {
	unsigned short w, h;
	unsigned char bpp;              /* 8, 15, 16, 24, 32 */
	unsigned char format;
	unsigned short hz;              /* nominal */
	unsigned short hz_x100;         /* programmed, 1/100 Hz */
	unsigned short timing;
	unsigned long pixclock_khz;
} GWV_MODE_T;

typedef struct {                        /* the same as GWNT_DISPLAY of GWNTIO.H */
	char connector[16];
	unsigned long on;
	long x, y;
	unsigned long w, h, hz_x100;
	unsigned long width_mm, height_mm;
	unsigned long edid_len;
	unsigned char edid[256];
} GWV_DISPLAY_T;

typedef struct {
	unsigned short w, h, bpp, hz;
} GWV_SETMODE_T;

typedef struct {
	GWV_MODE_T mode;
	unsigned long pitch;            /* bytes per line */
	unsigned long offset;           /* first visible byte */
	unsigned long red_mask, green_mask, blue_mask;
} GWV_CUR_T;

typedef struct {
	short x, y, w, h;
	unsigned long color;            /* in the mode's pixel format */
} GWV_FILL_T;

typedef struct {
	short dx, dy, sx, sy, w, h;
} GWV_COPY_T;

typedef struct {
	short x, y, w, h;
	unsigned long fg, bg;
	unsigned short stride;          /* bytes per line of the bits that follow */
} GWV_MONO_T;

typedef struct {
	unsigned short w, h;            /* the masks follow: (w + 7) / 8 bytes per line, h lines each */
} GWV_CURSOR_T;

#pragma pack(pop)

#endif /* GPUWIN_GWVXDAPI_H */
