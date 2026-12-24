/*
 * GWSND - sound of the monitor (HDMI, DisplayPort): the HD Audio function of a graphics
 * card, driven by GPUWIN's own driver. One request structure for every Windows: NT passes
 * it to the driver's device (IOCTL_GWDRM_SND), the 16-bit driver to the VxD (GWV_SND).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWSND_H
#define GPUWIN_GWSND_H

#define GWSND_MAGIC  0x31444E53UL       /* "SND1" */
#define GWSND_OUTS   8

#define GWSND_QUERY  0                  /* -> data: GWSND_OUT for each output; n = how many */
#define GWSND_OPEN   1                  /* out, rate, bits, channels -> size = the buffer's bytes */
#define GWSND_WRITE  2                  /* n bytes at data -> n = how many were taken; pos, queued */
#define GWSND_POS    3                  /* -> pos = bytes played since OPEN or RESET, queued */
#define GWSND_PAUSE  4                  /* n = 1 stop, 0 go on */
#define GWSND_RESET  5                  /* what is queued is dropped, the position is 0 */
#define GWSND_CLOSE  6

#define GWSND_OK      0
#define GWSND_E_NONE  1                 /* no sound function, or it is another driver's */
#define GWSND_E_BUSY  2                 /* open already */
#define GWSND_E_FORMAT 3
#define GWSND_E_PARAM 4
#define GWSND_E_FAILED 5

typedef struct {
	unsigned int magic;
	unsigned short op, out;
	unsigned int result;
	unsigned int rate;
	unsigned short bits, channels;
	unsigned int n;
	unsigned int size;
	unsigned int queued;            /* bytes given and not yet played */
	unsigned int pos, pos_hi;
	unsigned int reserved[2];
	/* data follows */
} GWSND_REQ;                            /* 48 bytes */

typedef struct {
	char name[32];                  /* "HDMI 1", "DisplayPort 2" */
	unsigned char present;          /* a monitor is connected */
	unsigned char displayport;
	unsigned char channels;         /* at most */
	unsigned char bits24;
	unsigned int rates;             /* bit 0 32000, 1 44100, 2 48000, 3 88200, 4 96000, 5 176400, 6 192000 */
} GWSND_OUT;                            /* 40 bytes */

/* the driver core's side: one request for an adapter; len: the bytes at r, data included */
void gwsnd_request(int adapter, GWSND_REQ *r, unsigned int len);
/* regularly while something plays (the service, or before a request) */
void gwsnd_tick(void);
/* the driver ends, or the computer sleeps */
void gwsnd_stop(void);

#endif /* GPUWIN_GWSND_H */
